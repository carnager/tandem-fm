#include "ui/ChecksumDialog.h"

#include "core/Checksums.h"
#include "core/Util.h"
#include "ui/Theme.h"
#include "ui/DialogSize.h"

#include <QApplication>
#include <QButtonGroup>
#include <QClipboard>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QPointer>
#include <QPushButton>
#include <QSettings>
#include <QShortcut>
#include <QThreadPool>
#include <QToolButton>
#include <QTreeWidget>
#include <QVBoxLayout>

namespace tandem {

namespace {
enum Col { File, Value };
}

ChecksumDialog::ChecksumDialog(QStringList paths, QWidget* parent) : QDialog(parent), m_paths(std::move(paths))
{
    m_verify = std::all_of(m_paths.begin(), m_paths.end(), [](const QString& p) {
        return isChecksumFile(baseName(p)) && QFileInfo(p).isFile();
    });
    m_base = parentPath(m_paths.first());
    setWindowTitle(m_verify ? tr("Check checksums") : tr("Checksums"));
    resize(900, 560);
    rememberSize(this, QStringLiteral("checksums"));
    setThemeStyle(this, QStringLiteral(
        "QToolButton#segment { padding: 5px 12px; border: 1px solid @control; background: @base; color: @text; }"
        "QToolButton#segment:hover:!checked { background: @altBase; border-color: @dimText; }"
        "QToolButton#segment:checked { background: @accent; color: @accentText; border-color: @accent; }"
        "QToolButton#segment[edge=\"first\"] { border-top-left-radius: 6px; border-bottom-left-radius: 6px; }"
        "QToolButton#segment[edge=\"middle\"] { border-left: none; }"
        "QToolButton#segment[edge=\"last\"] { border-top-right-radius: 6px; border-bottom-right-radius: 6px;"
        "  border-left: none; }"
        "QTreeWidget::item { padding: 3px 2px; }"));
    auto* layout = dialogLayout(this);

    if (!m_verify) {
        auto* algos = new QHBoxLayout;
        algos->setSpacing(0);
        m_algo = new QButtonGroup(this);
        const QString saved = QSettings().value(QStringLiteral("checksums/algo"), QStringLiteral("SHA-256")).toString();
        const QList<ChecksumAlgo> all = checksumAlgos();
        for (int i = 0; i < all.size(); ++i) {
            auto* b = new QToolButton(this);
            b->setObjectName(QStringLiteral("segment"));
            b->setProperty("edge", i == 0 ? QStringLiteral("first")
                                          : i == all.size() - 1 ? QStringLiteral("last") : QStringLiteral("middle"));
            b->setText(all[i].name);
            b->setCheckable(true);
            b->setChecked(all[i].name == saved);
            b->setCursor(Qt::PointingHandCursor);
            m_algo->addButton(b, i);
            algos->addWidget(b);
        }
        if (!m_algo->checkedButton())
            m_algo->button(0)->setChecked(true);
        algos->addStretch(1);
        layout->addLayout(algos);
        connect(m_algo, &QButtonGroup::idClicked, this, [this](int id) {
            QSettings().setValue(QStringLiteral("checksums/algo"), checksumAlgos().value(id).name);
            start();
        });
    }

    m_list = new QTreeWidget(this);
    m_list->setHeaderLabels({tr("File"), m_verify ? tr("Result") : tr("Checksum")});
    m_list->setRootIsDecorated(false);
    m_list->setUniformRowHeights(true);
    m_list->setAlternatingRowColors(true);
    m_list->header()->setSectionResizeMode(File, QHeaderView::Interactive);
    m_list->header()->setSectionResizeMode(Value, QHeaderView::Stretch);
    m_list->header()->resizeSection(File, 300);
    layout->addWidget(m_list, 1);

    auto* bottom = new QHBoxLayout;
    m_status = new QLabel(this);
    setThemeStyle(m_status, QStringLiteral("color: @dimText;"));
    bottom->addWidget(m_status, 1);
    auto* close = new QPushButton(tr("Close"), this);  // as in every dialog: Close, then what it does
    close->setDefault(true);
    bottom->addWidget(close);
    m_copyButton = new QPushButton(m_verify ? tr("Copy report") : tr("Copy"), this);
    m_copyButton->setToolTip(m_verify ? QString() : tr("As \"checksum  name\" lines, like sha256sum prints them"));
    bottom->addWidget(m_copyButton);
    if (!m_verify) {
        auto* each = new QPushButton(tr("Save next to each file"), this);
        each->setToolTip(tr("name.sha256 beside every file"));
        auto* one = new QPushButton(tr("Save as one file"), this);
        one->setToolTip(tr("One checksum file in this folder listing them all"));
        connect(each, &QPushButton::clicked, this, &ChecksumDialog::saveEach);
        connect(one, &QPushButton::clicked, this, &ChecksumDialog::saveOne);
        bottom->addWidget(each);
        bottom->addWidget(one);
        m_saveButtons = {each, one};
    }
    for (QPushButton* b : findChildren<QPushButton*>())
        if (b != close)
            b->setAutoDefault(false);
    layout->addLayout(bottom);
    connect(close, &QPushButton::clicked, this, &QDialog::accept);
    connect(m_copyButton, &QPushButton::clicked, this, [this] {
        QString text;
        for (int i = 0; i < m_list->topLevelItemCount(); ++i) {
            const QTreeWidgetItem* it = m_list->topLevelItem(i);
            text += m_verify ? it->text(File) + QStringLiteral(": ") + it->text(Value) + QLatin1Char('\n')
                             : it->text(Value) + QStringLiteral("  ") + it->text(File) + QLatin1Char('\n');
        }
        QApplication::clipboard()->setText(text);
        m_status->setText(tr("Copied"));
    });
    auto copyRow = [this](QTreeWidgetItem* it) {
        if (!it || it->text(Value).isEmpty())
            return;
        QApplication::clipboard()->setText(m_verify ? it->text(File) + QStringLiteral(": ") + it->text(Value)
                                                    : it->text(Value));
        m_status->setText(tr("Copied the checksum of %1").arg(it->text(File)));
    };
    connect(m_list, &QTreeWidget::itemDoubleClicked, this, copyRow);
    auto* copyOne = new QShortcut(QKeySequence::Copy, m_list);
    copyOne->setContext(Qt::WidgetShortcut);
    connect(copyOne, &QShortcut::activated, this, [this, copyRow] { copyRow(m_list->currentItem()); });

    start();
}

ChecksumDialog::~ChecksumDialog()
{
    if (m_cancel)
        m_cancel->store(true);
}

void ChecksumDialog::start()
{
    if (m_cancel)
        m_cancel->store(true);
    m_cancel = std::make_shared<std::atomic<bool>>(false);
    m_list->clear();
    m_verify ? verifyAll() : computeAll();
}

void ChecksumDialog::computeAll()
{
    const ChecksumAlgo algo = checksumAlgos().value(m_algo->checkedId());
    m_list->setFont(QFont());
    m_copyButton->setEnabled(false);
    for (QPushButton* b : std::as_const(m_saveButtons))
        b->setEnabled(false);
    m_busy = true;
    m_status->setText(tr("Computing…"));
    QPointer<ChecksumDialog> self(this);
    const QStringList rawPaths = m_paths;
    const QStringList cachedFiles = m_filesCollected ? m_files : QStringList();
    const bool alreadyCollected = m_filesCollected;
    const QString base = m_base;
    auto cancel = m_cancel;
    // Walk directories, measure sizes and hash files entirely on a worker.
    ioPool()->start([self, rawPaths, cachedFiles, alreadyCollected, base, algo, cancel] {
        QStringList files = cachedFiles;
        if (!alreadyCollected) {
            for (const QString& p : rawPaths) {
                if (cancel->load())
                    return;
                if (QFileInfo(p).isDir()) {
                    QDirIterator it(p, QDir::Files | QDir::Hidden | QDir::NoSymLinks, QDirIterator::Subdirectories);
                    QStringList inside;
                    while (it.hasNext() && !cancel->load())
                        inside << it.next();
                    inside.sort();
                    files << inside;
                } else {
                    files << p;
                }
            }
        }
        if (cancel->load())
            return;
        int64_t total = 0;
        QList<int64_t> sizes;
        sizes.reserve(files.size());
        for (const QString& f : std::as_const(files)) {
            const int64_t sz = QFileInfo(f).size();
            sizes << sz;
            total += sz;
        }
        postToUi([self, cancel, files, base] {
            if (!self || cancel->load())
                return;
            self->m_files = files;
            self->m_filesCollected = true;
            for (const QString& f : files)
                new QTreeWidgetItem(self->m_list, {QDir(base).relativeFilePath(f), QString()});
        });

        int64_t before = 0;
        for (int i = 0; i < files.size() && !cancel->load(); ++i) {
            int64_t last = 0;
            const QString sum = fileChecksum(files[i], algo.algo, cancel.get(), [&](int64_t done) {
                if (done - last < (64 << 20))
                    return;
                last = done;
                const int pct = total ? int((before + done) * 100 / total) : 0;
                postToUi([self, cancel, i, pct, n = files.size()] {
                    if (self && !cancel->load())
                        self->m_status->setText(tr("Computing %1 of %2 · %3%").arg(i + 1).arg(n).arg(pct));
                });
            });
            before += sizes[i];
            postToUi([self, cancel, i, sum] {
                if (!self || cancel->load())
                    return;
                if (QTreeWidgetItem* it = self->m_list->topLevelItem(i)) {
                    it->setText(Value, sum.isEmpty() ? tr("can't be read") : sum);
                    it->setFont(Value, sum.isEmpty() ? QFont() : monoFont());
                    if (sum.isEmpty())
                        it->setForeground(Value, theme().error);
                }
            });
        }
        postToUi([self, cancel, algo] {
            if (!self || cancel->load())
                return;
            self->m_busy = false;
            self->m_status->setText(tr("%1 of %2 files · double click copies one").arg(algo.name).arg(self->m_files.size()));
            self->m_copyButton->setEnabled(!self->m_files.isEmpty());
            for (QPushButton* b : std::as_const(self->m_saveButtons))
                b->setEnabled(!self->m_files.isEmpty());
        });
    });
}

void ChecksumDialog::verifyAll()
{
    struct Check {
        QString name, path, hash;
        QCryptographicHash::Algorithm algo;
    };
    m_copyButton->setEnabled(false);
    m_busy = true;
    m_status->setText(tr("Checking…"));
    QPointer<ChecksumDialog> self(this);
    const QStringList paths = m_paths;
    auto cancel = m_cancel;
    ioPool()->start([self, paths, cancel] {
        QList<Check> checks;
        for (const QString& file : paths) {
            if (cancel->load())
                return;
            QString bsdName;
            const QList<ChecksumLine> lines = readChecksumFile(file, &bsdName);
            for (const ChecksumLine& l : lines) {
                auto algo = algoForFile(baseName(file));
                if (!bsdName.isEmpty())
                    for (const ChecksumAlgo& a : checksumAlgos())
                        if (QString(a.name).remove(QLatin1Char('-')).compare(QString(bsdName).remove(QLatin1Char('-')),
                                                                             Qt::CaseInsensitive) == 0)
                            algo = a;
                if (!algo || algo->hexLength != l.hash.size())
                    algo = algoForHexLength(int(l.hash.size()));
                if (!algo)
                    continue;
                const QString path = QDir(parentPath(file)).absoluteFilePath(l.name);
                checks.append({l.name, path, l.hash, algo->algo});
            }
        }
        if (cancel->load())
            return;
        if (checks.isEmpty()) {
            postToUi([self, cancel] {
                if (!self || cancel->load())
                    return;
                self->m_busy = false;
                self->m_status->setText(tr("No checksums found in these files"));
            });
            return;
        }
        QStringList names;
        names.reserve(checks.size());
        for (const Check& c : std::as_const(checks))
            names << c.name;
        postToUi([self, cancel, names] {
            if (!self || cancel->load())
                return;
            for (const QString& name : names)
                new QTreeWidgetItem(self->m_list, {name, QString()});
        });
        for (int i = 0; i < checks.size() && !cancel->load(); ++i) {
            const Check& c = checks[i];
            const bool exists = QFileInfo::exists(c.path);
            const QString sum = exists ? fileChecksum(c.path, c.algo, cancel.get()) : QString();
            postToUi([self, cancel, i, exists, ok = sum == c.hash] {
                if (!self || cancel->load())
                    return;
                if (QTreeWidgetItem* it = self->m_list->topLevelItem(i)) {
                    const Theme& t = theme();
                    it->setText(Value, !exists ? tr("missing") : ok ? tr("✓ OK") : tr("✗ different"));
                    it->setForeground(Value, !exists ? t.dimText : ok ? t.success : t.error);
                    it->setData(Value, Qt::UserRole, !exists ? 2 : ok ? 0 : 1);
                }
                self->m_status->setText(tr("Checking %1 of %2 …").arg(i + 1).arg(self->m_list->topLevelItemCount()));
            });
        }
        postToUi([self, cancel] {
            if (!self || cancel->load())
                return;
            self->m_busy = false;
            self->m_copyButton->setEnabled(true);
            self->m_status->setText(self->summary());
            bool bad = false;
            for (int i = 0; i < self->m_list->topLevelItemCount(); ++i)
                bad |= self->m_list->topLevelItem(i)->data(Value, Qt::UserRole).toInt() != 0;
            setThemeStyle(self->m_status, bad ? QStringLiteral("color: @error;") : QStringLiteral("color: @text;"));
        });
    });
}

QString ChecksumDialog::summary() const
{
    int ok = 0, bad = 0, missing = 0;
    for (int i = 0; i < m_list->topLevelItemCount(); ++i) {
        const QVariant v = m_list->topLevelItem(i)->data(Value, Qt::UserRole);
        if (!v.isValid())
            continue;
        (v.toInt() == 0 ? ok : v.toInt() == 1 ? bad : missing) += 1;
    }
    return tr("%1 OK · %2 different · %3 missing").arg(ok).arg(bad).arg(missing);
}

void ChecksumDialog::saveEach()
{
    const ChecksumAlgo algo = checksumAlgos().value(m_algo->checkedId());
    int written = 0;
    for (int i = 0; i < m_list->topLevelItemCount(); ++i) {
        const QString sum = m_list->topLevelItem(i)->text(Value);
        if (sum.size() != algo.hexLength)
            continue;
        QFile f(m_files[i] + algo.extension);
        if (f.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
            f.write(checksumLines({{sum, baseName(m_files[i])}}).toUtf8());
            ++written;
        }
    }
    m_saved = m_files.value(0) + algo.extension;
    m_status->setText(plural(tr("Saved %n checksum file(s)", nullptr, written), written));
}

void ChecksumDialog::saveOne()
{
    const ChecksumAlgo algo = checksumAlgos().value(m_algo->checkedId());
    QList<ChecksumLine> lines;
    for (int i = 0; i < m_list->topLevelItemCount(); ++i) {
        const QString sum = m_list->topLevelItem(i)->text(Value);
        if (sum.size() == algo.hexLength)
            lines.append({sum, m_list->topLevelItem(i)->text(File)});
    }
    const QString name = m_files.size() == 1 ? baseName(m_files.first()) + algo.extension
                                              : (baseName(m_base).isEmpty() ? QStringLiteral("checksums") : baseName(m_base)) + algo.extension;
    QString path = joinPath(m_base, name);
    QFile f(path);
    if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        m_status->setText(tr("Cannot write %1").arg(path));
        return;
    }
    f.write(checksumLines(lines).toUtf8());
    m_saved = path;
    m_status->setText(tr("Saved %1").arg(name));
}

}  // namespace tandem
