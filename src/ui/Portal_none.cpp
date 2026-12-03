#include "ui/Portal.h"

#include <cstdio>

namespace tandem {

int runPortal(QApplication&)
{
    std::fputs("tandem-fm: --portal is for Linux desktops only\n", stderr);
    return 1;
}

}  // namespace tandem
