#pragma once

class QSplitter;
class QString;
class QVBoxLayout;
class QWidget;

namespace tandem {

// Opens `window` at the size it had when last closed, and keeps that size
// for next time (state.toml, "dialogs/<key>"). Call after setting the
// default size.
void rememberSize(QWidget* window, const QString& key);

// A dialog's main layout, with the margins and spacing all dialogs share.
QVBoxLayout* dialogLayout(QWidget* dialog);

// A list beside a page, as in Servers and bookmarks: the 1-pixel divider
// between them can be dragged to make the list wider. The list starts
// `width` wide; the page gets the rest.
QSplitter* sidebarSplitter(QWidget* list, QWidget* page, int width, QWidget* parent);

}  // namespace tandem
