#import <AppKit/AppKit.h>

#include "ui/MacDrag.h"

#include <QEventLoop>
#include <QFileInfo>
#include <QImage>
#include <QPixmap>
#include <QWidget>

@interface TandemDragSource : NSObject <NSDraggingSource>
@property(nonatomic) NSDragOperation operation;
@property(nonatomic) BOOL ended;
@property(nonatomic) QEventLoop* loop;
@end

@implementation TandemDragSource
- (NSDragOperation)draggingSession:(NSDraggingSession*)session
    sourceOperationMaskForDraggingContext:(NSDraggingContext)context
{
    // Copies and links only: a file handed to an app should not leave its folder.
    return NSDragOperationCopy | NSDragOperationLink;
}

- (void)draggingSession:(NSDraggingSession*)session
           endedAtPoint:(NSPoint)point
              operation:(NSDragOperation)operation
{
    self.operation = operation;
    self.ended = YES;
    if (self.loop)
        self.loop->quit();
}
@end

namespace tandem {

std::optional<bool> macDragFiles(QWidget* source, const QStringList& paths, const QPixmap& pixmap,
                                 const std::function<void()>& started)
{
    NSEvent* event = [NSApp currentEvent];
    if (paths.isEmpty() || !event
        || (event.type != NSEventTypeLeftMouseDragged && event.type != NSEventTypeLeftMouseDown))
        return std::nullopt;
    for (const QString& p : paths)
        if (!QFileInfo(p).isAbsolute())
            return std::nullopt;
    NSView* view = (__bridge NSView*)reinterpret_cast<void*>(source->window()->winId());
    if (!view || event.window != view.window)
        return std::nullopt;

    NSImage* image = nil;
    QSizeF size(32, 32);
    if (!pixmap.isNull()) {
        size = pixmap.deviceIndependentSize();
        if (CGImageRef cg = pixmap.toImage().toCGImage()) {
            image = [[NSImage alloc] initWithCGImage:cg size:NSMakeSize(size.width(), size.height())];
            CGImageRelease(cg);
        }
    }
    const NSPoint at = [view convertPoint:event.locationInWindow fromView:nil];
    const NSRect frame = NSMakeRect(at.x - size.width() / 2, at.y - size.height() / 2, size.width(), size.height());
    NSMutableArray<NSDraggingItem*>* items = [NSMutableArray array];
    for (const QString& p : paths) {
        NSURL* url = [NSURL fileURLWithPath:p.toNSString()];
        NSDraggingItem* item = [[NSDraggingItem alloc] initWithPasteboardWriter:url];
        [item setDraggingFrame:frame contents:image];
        [items addObject:item];
    }

    TandemDragSource* dragSource = [[TandemDragSource alloc] init];
    NSDraggingSession* session = [view beginDraggingSessionWithItems:items event:event source:dragSource];
    session.animatesToStartingPositionsOnCancelOrFail = YES;
    session.draggingFormation = NSDraggingFormationStack;
    if (started)
        started();
    if (!dragSource.ended) {
        QEventLoop loop;
        dragSource.loop = &loop;
        loop.exec();
        dragSource.loop = nullptr;
    }
    return dragSource.operation != NSDragOperationNone;
}

}  // namespace tandem
