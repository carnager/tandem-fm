#include "ui/Portal.h"

#include <cstdio>

namespace tandem {

PortalStartGuard::PortalStartGuard() = default;
PortalStartGuard::~PortalStartGuard() = default;

int runPortal(QApplication&)
{
    std::fputs("tandem-fm: --portal is for Linux desktops only\n", stderr);
    return 1;
}

bool portalConfigSupported() { return false; }

PortalStatus readPortalStatus() { return {}; }

PortalApplyResult setPortalEnabled(bool) { return {}; }

void setPortalTestEnv(const PortalTestEnv*) {}

}  // namespace tandem
