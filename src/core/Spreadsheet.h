#pragma once

#include <QHash>
#include <QMap>
#include <QString>
#include <QVector>
#include <atomic>

namespace tandem {

struct OfficeArchive;

struct Spreadsheet {
    struct Cell {
        static constexpr qsizetype PreviewLength = 1024;
        QString value;
        bool text = false;
    };
    struct Sheet {
        QString name;
        // Row order lets the view find text that starts left of the viewport.
        QMap<QPair<int, int>, Cell> cells;
        QHash<int, double> widths;
        double defaultWidth = 0;
        int baseWidth = 0; // XLSX digit count before padding
        int rows = 0, columns = 0;
    };
    QVector<Sheet> sheets;
    bool truncated = false;
};

Spreadsheet readSpreadsheet(const OfficeArchive& archive);
bool spreadsheetContains(const OfficeArchive& archive, const QString& query, Qt::CaseSensitivity cs,
                         const std::atomic<bool>* cancel);

} // namespace tandem
