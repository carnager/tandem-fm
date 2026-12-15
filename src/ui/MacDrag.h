#pragma once

#include <QStringList>

#include <functional>
#include <optional>

class QPixmap;
class QWidget;

namespace tandem {

// Drags local files out of `source` with AppKit's own drag session, as Qt
// can't tell there whether they were dropped: true once an app took them,
// false when the drag was cancelled. `started` runs once it is under way.
// Empty when it can't be done here (no mouse event to start from, paths
// that aren't local files); the caller then drags the usual way.
std::optional<bool> macDragFiles(QWidget* source, const QStringList& paths, const QPixmap& pixmap,
                                 const std::function<void()>& started);

}  // namespace tandem
