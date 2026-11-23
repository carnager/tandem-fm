#include "core/ServerFiles.h"

namespace tandem::ServerFiles {

QString pathFor(const QString&)
{
    return {};
}

bool whenUnused(std::function<void()>)
{
    return false;
}

bool stop(int)
{
    return true;
}

}  // namespace tandem::ServerFiles
