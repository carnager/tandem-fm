#pragma once

#include <QHash>
#include <QString>
#include <atomic>

namespace tandem {

// Office documents are ZIP packages. The main XML part can have a nonstandard name.
struct OfficeArchive {
    bool presentation = false;
    bool pptx = false;
    bool spreadsheet = false;
    bool xlsx = false;
    bool word = false;
    QString name;
    QHash<QString, QByteArray> parts;

    QString folder() const { return name.left(name.lastIndexOf('/') + 1); }
    QString relationships() const { return folder() + u"_rels/" + name.mid(folder().size()) + u".rels"; }

    enum Purpose { Preview, Search };
    static OfficeArchive read(const QString& path, Purpose purpose, const std::atomic<bool>* cancel = nullptr);
};

// Blocking. Searches stored text without loading pictures or laying out pages.
bool officeContains(const QString& path, const QString& query, Qt::CaseSensitivity cs, const std::atomic<bool>* cancel);

}  // namespace tandem
