#include "core/OfficeInput.h"

#include <QDeadlineTimer>
#include <QDir>
#include <QFileInfo>
#include <QProcess>
#include <QStandardPaths>

namespace tandem {
namespace {

using namespace Qt::StringLiterals;

struct Converter {
    QString extension, program, package;
};

const Converter* converterFor(const QString& path)
{
    static const Converter tools[] = {
        {u".doc"_s, u"doc2docx"_s, u"msdoc2docx"_s},
        {u".xls"_s, u"xls2xlsx"_s, u"msxls2xlsx"_s},
        {u".ppt"_s, u"ppt2pptx"_s, u"ppt2pptx"_s},
    };
    for (const auto& tool : tools)
        if (path.endsWith(tool.extension, Qt::CaseInsensitive))
            return &tool;
    return nullptr;
}

QStringList toolDirs()
{
    // Finder and desktop launchers need not inherit the user's shell PATH.
    QStringList paths = qEnvironmentVariable("PATH").split(QDir::listSeparator(), Qt::SkipEmptyParts);
    paths << qEnvironmentVariable("UV_TOOL_BIN_DIR") << qEnvironmentVariable("PIPX_BIN_DIR")
          << qEnvironmentVariable("XDG_BIN_HOME");
    const auto data = qEnvironmentVariable("XDG_DATA_HOME");
    if (!data.isEmpty())
        paths << QDir::cleanPath(data + u"/../bin");
    paths << QDir::home().filePath(u".local/bin"_s);
    paths.removeIf([](const QString& path) { return !path.startsWith('/'); });
    paths.removeDuplicates();
    return paths;
}

enum class Result { Success, Failed, TimedOut, Cancelled };

Result run(const QString& program, const QStringList& args, const QString& cwd, int timeout,
           const std::atomic<bool>* cancel)
{
    if (program.isEmpty())
        return Result::Failed;
    if (cancel && cancel->load())
        return Result::Cancelled;
    QProcess process;
    process.setWorkingDirectory(cwd);
    process.setStandardInputFile(QProcess::nullDevice());
    process.setStandardOutputFile(QProcess::nullDevice());
    process.setStandardErrorFile(QProcess::nullDevice());
    QDeadlineTimer deadline(timeout);
    process.start(program, args);
    if (!process.waitForStarted(qMin(timeout, 2000)))
        return Result::Failed;
    while (process.state() != QProcess::NotRunning) {
        if ((cancel && cancel->load()) || deadline.hasExpired()) {
            process.kill();
            process.waitForFinished(1000);
            return cancel && cancel->load() ? Result::Cancelled : Result::TimedOut;
        }
        process.waitForFinished(int(qMin<qint64>(100, deadline.remainingTime())));
    }
    return process.exitStatus() == QProcess::NormalExit && process.exitCode() == 0 ? Result::Success : Result::Failed;
}

QString suggestion(const QStringList& dirs, const Converter& tool, const std::atomic<bool>* cancel)
{
    // Probe the installer only for an explicit preview, never for every search hit.
    const auto installer = [&](const QString& name, const QStringList& args) -> QString {
        auto executable = QStandardPaths::findExecutable(name, dirs);
        if (run(executable, args, QDir::homePath(), 2000, cancel) != Result::Success)
            return {};
        if (qEnvironmentVariable("PATH").split(QDir::listSeparator()).contains(QFileInfo(executable).path()))
            return name;
        // A desktop launcher may find the installer outside the shell's PATH.
        return "'" + executable.replace("'", "'\\''") + "'";
    };
    const auto uv = installer(u"uv"_s, {u"tool"_s, u"--help"_s});
    if (!uv.isEmpty())
        return uv + u" tool install " + tool.package;
    const auto pipx = installer(u"pipx"_s, {u"--version"_s});
    if (!pipx.isEmpty())
        return pipx + u" install " + tool.package;
    return {};
}

}  // namespace

OfficeInput::OfficeInput(const QString& source, OfficeArchive::Purpose purpose, const std::atomic<bool>* cancel)
{
    const auto* tool = converterFor(source);
    if (!tool) {
        path = source;
        return;
    }
    const auto dirs = toolDirs();
    const auto program = QStandardPaths::findExecutable(tool->program, dirs);
    if (program.isEmpty()) {
        if (purpose == OfficeArchive::Search)
            return;
        installCommand = suggestion(dirs, *tool, cancel);
        const auto format = tool->extension.mid(1).toUpper();
        if (!installCommand.isEmpty()) {
            error = QObject::tr("To preview %1 files, run this command in a terminal, then retry.").arg(format);
        } else {
            error = QObject::tr("To preview %1 files, install uv with your package manager, then retry.").arg(format);
            if (!QStandardPaths::findExecutable(u"brew"_s, dirs).isEmpty())
                installCommand = u"brew install uv"_s;
            else if (!QStandardPaths::findExecutable(u"pacman"_s, dirs).isEmpty() && QFileInfo::exists(u"/etc/arch-release"_s))
                installCommand = u"sudo pacman -S uv"_s;
        }
        return;
    }

    temporary = std::make_unique<QTemporaryDir>();
    if (!temporary->isValid()) {
        error = QObject::tr("Could not create a temporary folder for the preview.");
        return;
    }
    const auto output = temporary->filePath(u"preview" + tool->extension + 'x');
    QStringList args{QFileInfo(source).absoluteFilePath(), u"-o"_s, output};
    if (tool->extension == u".xls")
        args << u"--no-vba"_s << u"--no-source-archive"_s;
    const auto result = run(program, args, temporary->path(), 15000, cancel);
    const QFileInfo file(output);
    if (result == Result::Success && !file.isSymLink() && file.isFile() && file.size() > 0)
        path = output;
    else if (result == Result::TimedOut)
        error = QObject::tr("The preview took too long.");
    else
        error = QObject::tr("%1 could not convert this file. It may be damaged or password-protected.").arg(tool->program);
}

}  // namespace tandem
