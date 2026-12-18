#pragma once

#include <QColor>
#include <QFont>
#include <QList>
#include <QPair>
#include <QObject>
#include <QString>

class QApplication;
class QWidget;

class QPainter;
class QRectF;

namespace tandem {

struct Theme {
    QString id;         // file name without .json, e.g. "nord"
    QString name;       // shown in Settings
    bool dark = true;
    QColor window, base, altBase, text, dimText, accent, accentText;
    QColor mark, markBg, cursorActive, cursorInactive, dropTarget;
    QColor border, header, headerActive, error, success;
    QColor gitModified, gitAdded, gitUntracked;
    QColor imageBackground = Qt::white;
    QColor control;     // borders of inputs, buttons and checkboxes: visible, unlike @border
    // File name colours by type ("files" in the file; see FileColors.h).
    QList<QPair<QString, QColor>> files;
    quint64 serial = 0;  // counts up with every applyTheme()
    QFont listFont;     // file list
    QFont numberFont;   // tabular digits for sizes and dates

    QColor documentText() const;
    QString css(const QString& tmpl) const;  // replaces @window, @accent, ...
    // A row under the mouse (@hover): the selection's colour, half as strong.
    QColor hover() const
    {
        QColor c = headerActive;
        c.setAlphaF(0.5);
        return c;
    }
};

const Theme& theme();
// The configured fixed-width font, guaranteed to really be monospaced.
QFont monoFont();
// Interface size (Settings › Appearance), 1.0 = 100 %: fonts and icons.
double interfaceScale();

// The few text sizes besides the normal one, relative to a font.
enum class TextSize {
    Badge,    // tags and key caps: "SSH", [Ctrl]
    Small,    // hints, subtitles, footers
    Larger,   // what a popup or dialog is about: its field, the paths
    Heading,  // a page's title
};
QFont sized(QFont font, TextSize size);
// A key as a cap, the same everywhere: [Ctrl] [F5] [cp]. r is the whole cap;
// the text is drawn in the painter's font. onAccent draws it inverted on a
// solid accent cursor bar.
void paintKeyCap(QPainter* p, const QRectF& r, const QString& text, bool onAccent = false);

// Themes are JSON files: built in (:/themes) and the user's own in
// themesFolder(). A file names the colours it changes; the rest come from
// Tandem's own dark or light theme. A user theme with a built-in's id
// replaces it.
struct ThemeInfo {
    QString id, name;
    bool dark = true;
    bool builtIn = true;
    QColor window, base, accent;
};
QList<ThemeInfo> availableThemes();
QString themesFolder();
// Reads a theme file. Unknown keys are ignored, so files made for newer
// versions still load. False (with *error) if it isn't a theme at all.
bool loadThemeFile(const QString& path, Theme& out, QString* error = nullptr);
// A theme as a file with every colour spelled out, to start editing from.
QByteArray themeJson(const Theme& t);

// Picks the theme from the settings (view/theme: "system" or a theme id;
// in "system" mode view/themeLight and view/themeDark) and applies it to the
// whole application. Call again after changing those settings: everything
// that is shown is restyled at once.
void applyTheme(QApplication& app);

// A style sheet with @colour names that follows theme changes.
void setThemeStyle(QWidget* w, const QString& tmpl);
// What floats over the window (palette, popups, the shelf, jobs): a square
// framed block with an optional shadow, plus the widget's own style inside.
// accentBorder marks a focused quick window in the accent colour.
// No shadow for a window of its own (a Qt::Popup).
void makeFloating(QWidget* w, const QString& name, const QString& insideStyle, bool shadow = true,
                  bool accentBorder = false);

// Emits changed() after a theme was applied, for widgets that keep colours
// beyond their style sheet.
class ThemeNotifier : public QObject {
    Q_OBJECT
public:
    static ThemeNotifier& instance();
signals:
    void changed();
};

}  // namespace tandem
