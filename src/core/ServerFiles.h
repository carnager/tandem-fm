#pragma once

#include <QString>

#include <functional>

namespace tandem {

// Files on servers as real, read-only paths, so any app can open them and
// only the parts it reads travel. Implemented with FUSE on Linux
// (ServerFiles_fuse.cpp); elsewhere there is no such path and callers
// download instead (ServerFiles_none.cpp).
namespace ServerFiles {

// The local path of a server file, empty if it has none here. Blocking: call
// it on a worker.
QString pathFor(const QString& uri);

// Calls done (on another thread) once no app has a file open any more.
// false, and no call, when nothing is in use.
bool whenUnused(std::function<void()> done);

// Unmounts. false if a read is still stuck on a server after waitMs.
bool stop(int waitMs);

}  // namespace ServerFiles
}  // namespace tandem
