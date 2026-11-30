#import <AppKit/AppKit.h>

#include "ui/MacAccessory.h"

namespace tandem {

void macBecomeAccessory()
{
    [NSApp setActivationPolicy:NSApplicationActivationPolicyAccessory];
    [NSApp activateIgnoringOtherApps:YES];
}

}  // namespace tandem
