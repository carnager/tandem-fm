#include "core/Search.h"
#include "core/OfficeArchive.h"

#include "core/Backend.h"
#include "core/DirLister.h"
#include "core/Sorting.h"
#include "core/Util.h"

#include <QDirIterator>
#include <algorithm>
#include <cstring>
#include <limits>
#include <QElapsedTimer>
#include <QProcess>
#include <QRegularExpression>
#include <QStandardPaths>

namespace tandem {

namespace {

QString findTool(std::initializer_list<const char*> names)
{
    for (const char* n : names) {
        const QString p = QStandardPaths::findExecutable(QLatin1String(n));
        if (!p.isEmpty())
            return p;
    }
    return {};
}

QString clean(QString line, const QString& prefix)
{
    if (line.startsWith(prefix))
        line = line.mid(prefix.size());
    while (line.endsWith(QLatin1Char('/')))
        line.chop(1);
    return line;
}

// Streams the NUL-separated names a process prints into batches. Names may
// contain newlines, so lines won't do.
QString runProcess(const QString& program, const QStringList& args, const QString& cwd,
                   const std::atomic<bool>* cancel, int limit,
                   const std::function<void(const QStringList&)>& onBatch,
                   const QString& prefix = QStringLiteral("./"),
                   const std::function<bool(const QString&)>& accept = {})
{
    QProcess p;
    p.setWorkingDirectory(cwd);
    p.start(program, args);
    if (!p.waitForStarted(3000))
        return QObject::tr("Could not start %1").arg(program);
    QStringList batch;
    QByteArray pending;
    int total = 0;
    QElapsedTimer sinceFlush;
    sinceFlush.start();
    auto flush = [&] {
        if (!batch.isEmpty())
            onBatch(batch);
        batch.clear();
        sinceFlush.restart();
    };
    for (;;) {
        if (cancel && cancel->load()) {
            p.kill();
            p.waitForFinished(1000);
            return {};
        }
        const bool more = p.waitForReadyRead(100) || p.bytesAvailable() > 0;
        pending += p.readAllStandardOutput();
        qsizetype nl;
        while ((nl = pending.indexOf('\0')) >= 0) {
            const QString line = clean(QFile::decodeName(pending.left(nl)), prefix);
            pending.remove(0, nl + 1);
            if (line.isEmpty() || line == QLatin1String("."))
                continue;
            if (accept) {
                if (cancel && cancel->load())
                    break;
                if (!batch.isEmpty() && sinceFlush.elapsed() > 250)
                    flush();
                if (!accept(line))
                    continue;
            }
            batch.append(line);
            if (++total >= limit) {
                flush();
                p.kill();
                p.waitForFinished(1000);
                return {};
            }
        }
        if (cancel && cancel->load())
            continue;
        if (batch.size() >= 400 || sinceFlush.elapsed() > 250)
            flush();
        if (!more && p.state() == QProcess::NotRunning)
            break;
    }
    if (!pending.isEmpty()) {
        const auto line = clean(QFile::decodeName(pending), prefix);
        if (!accept || accept(line))
            batch.append(line);
    }
    flush();
    // rg/grep exit 1 when nothing matched; that's not an error.
    if (p.exitStatus() != QProcess::NormalExit || p.exitCode() > 1) {
        const QString err = QString::fromLocal8Bit(p.readAllStandardError()).trimmed();
        return err.isEmpty() ? QObject::tr("Search failed") : err.section(QLatin1Char('\n'), 0, 0);
    }
    return {};
}

// No fd: walk the tree ourselves (substring or wildcard match on names, or
// whatever `accept` says about the path).
QString builtinNameSearch(const SearchSpec& spec, const std::atomic<bool>* cancel, int limit,
                          const std::function<void(const QStringList&)>& onBatch,
                          const std::function<bool(const QString&)>& accept = {})
{
    const bool wild = spec.query.contains(QLatin1Char('*')) || spec.query.contains(QLatin1Char('?'));
    const bool caseSensitive = spec.query != spec.query.toLower();  // smart case
    const QRegularExpression rx(wild ? QRegularExpression::wildcardToRegularExpression(spec.query)
                                     : QRegularExpression::escape(spec.query),
                                caseSensitive ? QRegularExpression::NoPatternOption
                                              : QRegularExpression::CaseInsensitiveOption);
    QDir::Filters filters = QDir::AllEntries | QDir::NoDotAndDotDot | QDir::NoSymLinks;
    if (spec.all)
        filters |= QDir::Hidden | QDir::System;
    QDirIterator it(spec.root, filters, QDirIterator::Subdirectories);
    QStringList batch;
    int total = 0;
    QElapsedTimer sinceFlush;
    sinceFlush.start();
    while (it.hasNext()) {
        if (cancel && cancel->load())
            return {};
        if (!batch.isEmpty() && (batch.size() >= 200 || sinceFlush.elapsed() > 250)) {
            onBatch(batch);
            batch.clear();
            sinceFlush.restart();
        }
        const QString path = it.next();
        const QString relative = path.mid(spec.root.size() + (spec.root.endsWith(QLatin1Char('/')) ? 0 : 1));
#ifdef Q_OS_MACOS
        // Qt on macOS doesn't hide dot folders by their name alone.
        if (!spec.all) {
            const auto parts = relative.split(QLatin1Char('/'));
            if (std::any_of(parts.begin(), parts.end(), [](const QString& part) { return part.startsWith(QLatin1Char('.')); }))
                continue;
        }
#endif
        if (accept ? !accept(relative) : !rx.match(it.fileName()).hasMatch())
            continue;
        batch.append(relative);
        if (++total >= limit)
            break;
    }
    onBatch(batch);
    return {};
}

}  // namespace

QString runSearch(const SearchSpec& spec, const std::atomic<bool>* cancel, int limit,
                  const std::function<void(const QStringList&)>& onBatch)
{
    if (spec.query.isEmpty() || limit <= 0 || (cancel && cancel->load()))
        return {};
    if (!spec.contents) {
        const QString fd = findTool({"fd", "fdfind"});
        if (fd.isEmpty())
            return builtinNameSearch(spec, cancel, limit, onBatch);
        QStringList args{QStringLiteral("--color"), QStringLiteral("never"), QStringLiteral("--print0")};
        if (spec.all)
            args << QStringLiteral("--hidden") << QStringLiteral("--no-ignore");
        const bool wild = spec.query.contains(QLatin1Char('*')) || spec.query.contains(QLatin1Char('?'));
        if (wild)
            args << QStringLiteral("--glob");
        else
            args << QStringLiteral("--fixed-strings");
        args << QStringLiteral("--") << spec.query << QStringLiteral(".");
        return runProcess(fd, args, spec.root, cancel, limit, onBatch);
    }
    const QString rg = findTool({"rg"});
    const QString grep = rg.isEmpty() ? findTool({"grep"}) : QString();
    if (rg.isEmpty() && grep.isEmpty())
        return QObject::tr("Install ripgrep (rg) to search file contents");

    int remaining = limit;
    const auto report = [&](const QStringList& batch) {
        remaining -= batch.size();
        onBatch(batch);
    };
    const Qt::CaseSensitivity cs = spec.query == spec.query.toLower() ? Qt::CaseInsensitive : Qt::CaseSensitive;
    const auto matchesDocument = [&](const QString& name) {
        return officeContains(joinPath(spec.root, name), spec.query, cs, cancel);
    };
    const QStringList extensions{QStringLiteral("doc"), QStringLiteral("docx"), QStringLiteral("odt"),
                                 QStringLiteral("xls"), QStringLiteral("xlsx"), QStringLiteral("ods"),
                                 QStringLiteral("ppt"), QStringLiteral("pptx"), QStringLiteral("odp")};
    QStringList patterns;
    for (const QString& extension : extensions) {
        QString pattern = QStringLiteral("*.");
        for (const auto c : extension)
            pattern += QStringLiteral("[%1%2]").arg(c).arg(c.toUpper());
        patterns << pattern;
    }
    if (!rg.isEmpty()) {
        // Type filters preserve ignore rules. Positive --glob patterns would
        // also include documents the user explicitly ignored.
        QStringList common{QStringLiteral("--null"), QStringLiteral("--no-messages")};
        for (const auto& pattern : patterns)
            common << QStringLiteral("--type-add") << QStringLiteral("officefiles:") + pattern;
        if (spec.all)
            common << QStringLiteral("--hidden") << QStringLiteral("--no-ignore");
        auto args = common;
        args << QStringLiteral("--files-with-matches") << QStringLiteral("--smart-case")
             << QStringLiteral("--fixed-strings") << QStringLiteral("--type-not=officefiles")
             << QStringLiteral("-e") << spec.query << QStringLiteral(".");
        const QString error = runProcess(rg, args, spec.root, cancel, remaining, report);
        if (!error.isEmpty() || remaining <= 0 || (cancel && cancel->load()))
            return error;

        common << QStringLiteral("--files") << QStringLiteral("--type=officefiles") << QStringLiteral(".");
        return runProcess(rg, common, spec.root, cancel, remaining, report, QStringLiteral("./"),
                          [&](const QString& name) {
                              if (!spec.all && (name.startsWith('.') || name.contains(QLatin1String("/."))))
                                  return false;
                              return matchesDocument(name);
                          });
    }

    QStringList args{QStringLiteral("-rlIF"), QStringLiteral("--null")};
    for (const auto& pattern : patterns)
        args << QStringLiteral("--exclude=") + pattern;
    if (cs == Qt::CaseInsensitive)
        args << QStringLiteral("-i");
    if (!spec.all)
        args << QStringLiteral("--exclude-dir=.?*");
    QString start = QStringLiteral(".");
    QString prefix = QStringLiteral("./");
#ifdef Q_OS_MACOS
    // BSD grep applies --exclude-dir to a "." start too, so start at the root itself.
    start = QDir::cleanPath(spec.root);
    prefix = start == QLatin1String("/") ? start : start + QLatin1Char('/');
#endif
    args << QStringLiteral("-e") << spec.query << QStringLiteral("--") << start;
    const QString error = runProcess(grep, args, spec.root, cancel, remaining, report, prefix);
    if (!error.isEmpty() || remaining <= 0 || (cancel && cancel->load()))
        return error;

    // Without rg, follow the same hidden-directory rules as grep.
    QDir::Filters filters = QDir::Files | QDir::NoSymLinks;
    if (spec.all)
        filters |= QDir::Hidden;
    QDirIterator it(spec.root, filters, QDirIterator::Subdirectories);
    const QDir root(spec.root);
    QStringList batch;
    while (it.hasNext()) {
        if (cancel && cancel->load())
            return {};
        const QString path = it.next();
        if (!extensions.contains(QFileInfo(path).suffix(), Qt::CaseInsensitive))
            continue;
        const QString name = root.relativeFilePath(path);
        if (matchesDocument(name)) {
            batch << name;
            if (batch.size() == remaining)
                break;
            if (batch.size() == 32) {
                report(batch);
                batch.clear();
            }
        }
    }
    if (!batch.isEmpty())
        report(batch);
    return {};
}

QString searchPaths(const QString& root, const QString& query, bool all, const std::atomic<bool>* cancel,
                    const std::function<void(const QStringList&)>& onBatch)
{
    const PathMatcher matcher(query);
    if (matcher.isEmpty() || (cancel && cancel->load()))
        return {};
    const auto accept = [&](const QString& path) { return matcher.matches(path); };
    constexpr int kNoLimit = std::numeric_limits<int>::max();
    const QString fd = findTool({"fd", "fdfind"});
    if (fd.isEmpty()) {
        SearchSpec spec;
        spec.root = root;
        spec.all = all;
        return builtinNameSearch(spec, cancel, kNoLimit, onBatch, accept);
    }
    // The matcher decides; fd only leaves out most of the rest, by the longest
    // plain word. Not by one with accents: macOS spells those differently on disk.
    QString hint;
    for (const QString& word : query.split(QLatin1Char(' '), Qt::SkipEmptyParts)) {
        const bool plain = std::all_of(word.begin(), word.end(), [](QChar c) {
            return c.unicode() < 128 && c != QLatin1Char('*') && c != QLatin1Char('?');
        });
        if (plain && word.size() > hint.size())
            hint = word;
    }
    QStringList args{QStringLiteral("--color"), QStringLiteral("never"), QStringLiteral("--print0"),
                     QStringLiteral("--full-path"), QStringLiteral("--fixed-strings"), QStringLiteral("--ignore-case")};
    if (all)
        args << QStringLiteral("--hidden") << QStringLiteral("--no-ignore");
    args << QStringLiteral("--") << hint << QStringLiteral(".");
    return runProcess(fd, args, root, cancel, kNoLimit, onBatch, QStringLiteral("./"), accept);
}

QString listServerTree(const QString& root, bool all, const std::atomic<bool>* cancel,
                       const std::function<void(std::vector<FileEntry>&& batch)>& onBatch)
{
    Backend* b = backendFor(root);
    if (!b)
        return QObject::tr("This server can't be reached");
    // Names relative to root.
    auto report = [&](const QString& folder, const std::vector<FileEntry>& entries) {
        std::vector<FileEntry> batch;
        batch.reserve(entries.size());
        for (const FileEntry& e : entries) {
            FileEntry r = e;
            r.name = folder.isEmpty() ? e.name : folder + QLatin1Char('/') + e.name;
            r.key = makeSortKey(r.name);
            batch.push_back(std::move(r));
        }
        if (!batch.empty())
            onBatch(std::move(batch));
    };
    if (Backend::Tree tree; b->listTree(root, all, tree, cancel)) {  // one request for all of it
        for (auto it = tree.cbegin(); it != tree.cend() && !(cancel && cancel->load()); ++it)
            report(it.key(), it.value());
        return {};
    }
    // Folder by folder, level by level, so the first names come quickly.
    ListOptions opt;
    opt.showHidden = all;
    QStringList level{QString()};
    while (!level.isEmpty()) {
        QStringList deeper;
        for (const QString& folder : std::as_const(level)) {
            if (cancel && cancel->load())
                return {};
            const ListResult l = b->list(folder.isEmpty() ? root : joinPath(root, folder), opt, cancel);
            if (l.error) {
                if (folder.isEmpty())
                    return l.errorText.isEmpty() ? QString::fromLocal8Bit(strerror(l.error)) : l.errorText;
                continue;  // an unreadable subfolder: the rest still counts
            }
            report(folder, l.entries);
            for (const FileEntry& e : l.entries)
                if (e.isDir && !e.isLink)
                    deeper << (folder.isEmpty() ? e.name : folder + QLatin1Char('/') + e.name);
        }
        level = deeper;
    }
    return {};
}

PathMatcher::PathMatcher(const QString& query)
{
    for (const QString& word : query.split(QLatin1Char(' '), Qt::SkipEmptyParts)) {
        const Qt::CaseSensitivity cs = word == word.toLower() ? Qt::CaseInsensitive : Qt::CaseSensitive;
        if (word.contains(QLatin1Char('*')) || word.contains(QLatin1Char('?'))) {
            m_patterns.append(QRegularExpression(QRegularExpression::wildcardToRegularExpression(word),
                                                 cs == Qt::CaseInsensitive ? QRegularExpression::CaseInsensitiveOption
                                                                           : QRegularExpression::NoPatternOption));
        } else {
            m_words.append(word);
            m_wordCase.append(cs);
        }
    }
}

bool PathMatcher::matches(const QString& path) const
{
    for (int i = 0; i < m_words.size(); ++i)
        if (!path.contains(m_words[i], m_wordCase[i]))
            return false;
    if (m_patterns.isEmpty())
        return true;
    const QString name = path.section(QLatin1Char('/'), -1);
    for (const QRegularExpression& rx : m_patterns)
        if (rx.match(name).hasMatch())
            return true;
    return false;
}

}  // namespace tandem
