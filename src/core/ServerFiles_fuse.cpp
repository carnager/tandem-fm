#define FUSE_USE_VERSION 31
#include <fuse.h>

#include "core/ServerFiles.h"

#include "core/Backend.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHash>

#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <cstring>
#include <memory>
#include <deque>
#include <map>
#include <mutex>
#include <thread>

namespace tandem::ServerFiles {
namespace {

using Clock = std::chrono::steady_clock;

// Fetched in blocks, so one request per round trip doesn't limit playback.
constexpr int64_t kBlock = 2 * 1024 * 1024;
constexpr size_t kBlocksKept = 4;
// An app just started may not have opened its file yet.
constexpr auto kStartGrace = std::chrono::seconds(5);

struct OpenFile {
    QString uri;
    int64_t size = 0;
    int handles = 0;
    std::unique_ptr<RandomReader> reader;
    std::mutex mutex;  // one fetch at a time; the blocks
    std::deque<std::pair<int64_t, QByteArray>> blocks;
};

struct State {
    std::mutex mutex;
    std::condition_variable changed;
    fuse* fs = nullptr;
    bool failed = false;
    bool loopDone = false;
    std::thread loop;
    QString mountDir;
    QHash<QString, QString> roots;  // folder in the mount -> "sftp://host/"
    std::map<QString, std::unique_ptr<OpenFile>> files;
    int handles = 0;
    Clock::time_point lastUse;
};

State& state()
{
    static State* s = new State;  // FUSE threads may outlive static destruction
    return *s;
}

// "/sftp_bob@host/srv/a.mkv" -> "sftp://bob@host/srv/a.mkv"; empty if unknown.
QString uriOf(const char* path)
{
    const QString p = QString::fromUtf8(path).mid(1);
    const qsizetype slash = p.indexOf(QLatin1Char('/'));
    const QString folder = slash < 0 ? p : p.left(slash);
    std::lock_guard<std::mutex> lock(state().mutex);
    const auto it = state().roots.constFind(folder);
    if (it == state().roots.cend())
        return {};
    return slash < 0 ? *it : *it + p.mid(slash + 1);
}

// Apps expect links to behave like what they point to.
int statFollowing(QString& uri, FileStat& st)
{
    Backend* b = backendFor(uri);
    if (!b)
        return ENOENT;
    for (int hops = 0; hops < 8; ++hops) {
        if (const int e = b->stat(uri, st))
            return e;
        if (!st.isLink)
            return 0;
        QString target;
        if (const int e = b->readLink(uri, target))
            return e;
        if (target.startsWith(QLatin1Char('/'))) {
            uri = normalizeLocation(locationRoot(uri) + target.mid(1));
        } else {
            const QString here = locationPath(uri);
            const QString folder = here.left(here.lastIndexOf(QLatin1Char('/')) + 1);
            uri = normalizeLocation(locationRoot(uri) + (folder + target).mid(1));
        }
    }
    return ELOOP;
}

int fsGetattr(const char* path, struct stat* out, fuse_file_info*)
{
    std::memset(out, 0, sizeof *out);
    out->st_uid = ::getuid();
    out->st_gid = ::getgid();
    out->st_nlink = 1;
    if (std::strcmp(path, "/") == 0) {
        out->st_mode = S_IFDIR | 0555;
        return 0;
    }
    QString uri = uriOf(path);
    if (uri.isEmpty())
        return -ENOENT;
    FileStat st;
    if (const int e = statFollowing(uri, st))
        return -e;
    out->st_mode = st.isDir ? S_IFDIR | 0555 : S_IFREG | 0444;
    out->st_size = st.isDir ? 0 : st.size;
    out->st_blocks = (out->st_size + 511) / 512;
    out->st_mtime = out->st_ctime = out->st_atime = time_t(st.mtime);
    return 0;
}

int fsReaddir(const char* path, void* buf, fuse_fill_dir_t fill, off_t, fuse_file_info*, fuse_readdir_flags)
{
    fill(buf, ".", nullptr, 0, fuse_fill_dir_flags(0));
    fill(buf, "..", nullptr, 0, fuse_fill_dir_flags(0));
    if (std::strcmp(path, "/") == 0) {
        std::lock_guard<std::mutex> lock(state().mutex);
        for (auto it = state().roots.cbegin(); it != state().roots.cend(); ++it)
            fill(buf, it.key().toUtf8().constData(), nullptr, 0, fuse_fill_dir_flags(0));
        return 0;
    }
    QString uri = uriOf(path);
    if (uri.isEmpty())
        return -ENOENT;
    FileStat st;
    if (const int e = statFollowing(uri, st))
        return -e;
    Backend* b = backendFor(uri);
    ListOptions options;
    options.showHidden = true;  // subtitles and the like may be hidden
    const ListResult r = b->list(uri, options, nullptr);
    if (r.error)
        return -r.error;
    for (const FileEntry& e : r.entries)
        fill(buf, e.name.toUtf8().constData(), nullptr, 0, fuse_fill_dir_flags(0));
    return 0;
}

int fsOpen(const char* path, fuse_file_info* fi)
{
    if ((fi->flags & O_ACCMODE) != O_RDONLY)
        return -EROFS;
    QString uri = uriOf(path);
    if (uri.isEmpty())
        return -ENOENT;
    FileStat st;
    if (const int e = statFollowing(uri, st))
        return -e;
    if (st.isDir)
        return -EISDIR;
    int err = 0;
    auto reader = backendFor(uri)->openRandomRead(uri, err);  // outside the lock: may log in
    if (!reader)
        return -(err ? err : EIO);
    State& s = state();
    std::lock_guard<std::mutex> lock(s.mutex);
    auto& file = s.files[uri];
    if (!file) {
        file = std::make_unique<OpenFile>();
        file->uri = uri;
        file->size = st.size;
        file->reader = std::move(reader);
    }
    ++file->handles;
    ++s.handles;
    s.lastUse = Clock::now();
    fi->fh = uint64_t(reinterpret_cast<uintptr_t>(file.get()));
    return 0;
}

int fsRelease(const char*, fuse_file_info* fi)
{
    auto* file = reinterpret_cast<OpenFile*>(uintptr_t(fi->fh));
    std::unique_ptr<OpenFile> gone;  // closed outside the lock: that's a network call
    State& s = state();
    {
        std::lock_guard<std::mutex> lock(s.mutex);
        if (--file->handles == 0) {
            auto it = s.files.find(file->uri);
            gone = std::move(it->second);
            s.files.erase(it);
        }
        --s.handles;
        s.lastUse = Clock::now();
        s.changed.notify_all();
    }
    return 0;
}

// The block starting at `start`; nullptr and err on failure.
const QByteArray* blockAt(OpenFile& f, int64_t start, int& err)
{
    for (size_t i = 0; i < f.blocks.size(); ++i) {
        if (f.blocks[i].first == start) {
            if (i)
                std::rotate(f.blocks.begin(), f.blocks.begin() + qsizetype(i), f.blocks.begin() + qsizetype(i) + 1);
            return &f.blocks.front().second;
        }
    }
    const int64_t want = qMin(kBlock, f.size - start);
    QByteArray data(qsizetype(want), Qt::Uninitialized);
    int64_t got = 0;
    while (got < want) {
        const int64_t n = f.reader->readAt(data.data() + got, want - got, start + got);
        if (n < 0) {
            err = int(-n);
            return nullptr;
        }
        if (n == 0)
            break;
        got += n;
    }
    data.resize(qsizetype(got));
    f.blocks.emplace_front(start, std::move(data));
    if (f.blocks.size() > kBlocksKept)
        f.blocks.pop_back();
    return &f.blocks.front().second;
}

int fsRead(const char*, char* buf, size_t size, off_t offset, fuse_file_info* fi)
{
    auto* file = reinterpret_cast<OpenFile*>(uintptr_t(fi->fh));
    std::lock_guard<std::mutex> lock(file->mutex);
    if (offset >= file->size)
        return 0;
    const int64_t total = qMin(int64_t(size), file->size - offset);
    int64_t done = 0;
    while (done < total) {
        const int64_t at = offset + done;
        const int64_t start = at - at % kBlock;
        int err = 0;
        const QByteArray* block = blockAt(*file, start, err);
        if (!block)
            return done ? int(done) : -err;
        const int64_t n = qMin(total - done, int64_t(block->size()) - (at - start));
        if (n <= 0)
            break;
        std::memcpy(buf + done, block->constData() + (at - start), size_t(n));
        done += n;
    }
    return int(done);
}

void* fsInit(fuse_conn_info*, fuse_config* config)
{
    // Servers change rarely while a file plays, and every stat is a round trip.
    config->entry_timeout = 5;
    config->attr_timeout = 5;
    config->negative_timeout = 1;
    return nullptr;
}

// With the state locked.
bool ensureMounted(State& s)
{
    if (s.fs)
        return true;
    if (s.failed)
        return false;
    s.failed = true;  // until it worked; no FUSE here: download, and don't retry
    const QString runtime = qEnvironmentVariable("XDG_RUNTIME_DIR");
    if (runtime.isEmpty() || !QFileInfo::exists(QStringLiteral("/dev/fuse")))
        return false;
    QDir base(runtime + QStringLiteral("/tandem-fm"));
    if (!base.mkpath(QStringLiteral(".")))
        return false;
    ::chmod(QFile::encodeName(base.path()).constData(), 0700);
    // Left by a Tandem that crashed; a mount in use refuses to go.
    for (const QString& old : base.entryList(QDir::Dirs | QDir::NoDotAndDotDot))
        base.rmdir(old);
    const QString dir = base.filePath(QString::number(::getpid()));
    if (!base.mkpath(dir))
        return false;

    static const fuse_operations ops = [] {
        fuse_operations o{};
        o.init = fsInit;
        o.getattr = fsGetattr;
        o.readdir = fsReaddir;
        o.open = fsOpen;
        o.read = fsRead;
        o.release = fsRelease;
        return o;
    }();
    char name[] = "tandem-fm", dashO[] = "-o", options[] = "ro,noatime,fsname=tandem-fm,subtype=tandem-fm,auto_unmount";
    char* argv[] = {name, dashO, options};
    fuse_args args = FUSE_ARGS_INIT(3, argv);
    fuse* fs = fuse_new(&args, &ops, sizeof ops, nullptr);
    fuse_opt_free_args(&args);
    if (!fs) {
        base.rmdir(dir);
        return false;
    }
    if (fuse_mount(fs, QFile::encodeName(dir).constData()) != 0) {
        fuse_destroy(fs);
        base.rmdir(dir);
        return false;
    }
    s.fs = fs;
    s.failed = false;
    s.loopDone = false;
    s.mountDir = dir;
    s.loop = std::thread([fs] {
        fuse_loop_mt(fs, 0);
        State& st = state();
        std::lock_guard<std::mutex> lock(st.mutex);
        st.loopDone = true;
        st.changed.notify_all();
    });
    return true;
}

}  // namespace

QString pathFor(const QString& uri)
{
    Backend* b = backendFor(uri);
    if (!b || !b->canReadAnywhere())
        return {};
    State& s = state();
    std::lock_guard<std::mutex> lock(s.mutex);
    if (!ensureMounted(s))
        return {};
    const QString root = locationRoot(uri);
    QString folder = locationAuthority(uri);
    folder.replace(QStringLiteral("://"), QStringLiteral("_"));
    folder.replace(QLatin1Char('/'), QLatin1Char('_'));
    s.roots.insert(folder, root);
    s.lastUse = Clock::now();
    return s.mountDir + QLatin1Char('/') + folder + locationPath(uri);
}

bool whenUnused(std::function<void()> done)
{
    State& s = state();
    {
        std::lock_guard<std::mutex> lock(s.mutex);
        if (!s.fs || (s.handles == 0 && Clock::now() - s.lastUse >= kStartGrace))
            return false;
    }
    std::thread([done = std::move(done)] {
        State& st = state();
        {
            std::unique_lock<std::mutex> lock(st.mutex);
            for (;;) {
                if (st.handles > 0) {
                    st.changed.wait(lock);
                    continue;
                }
                const auto until = st.lastUse + kStartGrace;
                if (Clock::now() >= until)
                    break;
                st.changed.wait_until(lock, until);
            }
        }
        done();
    }).detach();
    return true;
}

bool stop(int waitMs)
{
    State& s = state();
    std::unique_lock<std::mutex> lock(s.mutex);
    if (!s.fs)
        return true;
    fuse* fs = s.fs;
    fuse_exit(fs);
    fuse_unmount(fs);  // ends the loop's wait for requests
    if (!s.changed.wait_for(lock, std::chrono::milliseconds(waitMs), [&] { return s.loopDone; }))
        return false;
    lock.unlock();
    s.loop.join();
    lock.lock();
    fuse_destroy(fs);
    s.fs = nullptr;
    s.failed = false;
    s.roots.clear();
    QDir().rmdir(s.mountDir);
    s.mountDir.clear();
    return true;
}

}  // namespace tandem::ServerFiles
