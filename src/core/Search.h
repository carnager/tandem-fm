#pragma once

#include <QList>
#include <QRegularExpression>
#include <QString>
#include <QStringList>

#include "core/FileEntry.h"

#include <atomic>
#include <functional>
#include <vector>

namespace tandem {

struct SearchSpec {
    QString root;          // folder searched (recursively)
    QString query;
    bool contents = false; // false: names (fd), true: file contents (rg)
    bool all = false;      // include hidden and .gitignore'd files
    bool operator==(const SearchSpec&) const = default;
};

// Blocking (worker). Runs fd / rg (falling back to a built-in name search or
// grep) and reports paths relative to spec.root in batches as they arrive.
// Stops after `limit` results or when cancelled. Returns an error text, or
// an empty string on success.
QString runSearch(const SearchSpec& spec, const std::atomic<bool>* cancel, int limit,
                  const std::function<void(const QStringList& batch)>& onBatch);

// Finds every file and folder below root whose path matches the live
// filter's words (see PathMatcher), however many there are; no hidden or
// .gitignore'd ones unless `all`. In batches, like runSearch.
QString searchPaths(const QString& root, const QString& query, bool all, const std::atomic<bool>* cancel,
                    const std::function<void(const QStringList& batch)>& onBatch);

// Lists everything below root on a server (sftp://, smb://, …) through its
// Backend, in one request where the server can. The entries come with what
// the listing knew, their names relative to root, so nothing needs a stat later.
QString listServerTree(const QString& root, bool all, const std::atomic<bool>* cancel,
                       const std::function<void(std::vector<FileEntry>&& batch)>& onBatch);

// The live filter's matching, on paths relative to the searched folder:
// every space-separated word must be in the path ("ph 24 raw" finds
// Photos/2024/x.raw); one with * or ? is a pattern for the name itself,
// and of several patterns one is enough ("*.pdf *.odt", as in a shell).
// Ignores case unless a word has capitals.
class PathMatcher {
public:
    explicit PathMatcher(const QString& query);
    bool isEmpty() const { return m_words.isEmpty() && m_patterns.isEmpty(); }
    bool matches(const QString& path) const;

private:
    QStringList m_words;
    QList<Qt::CaseSensitivity> m_wordCase;
    QList<QRegularExpression> m_patterns;
};

}  // namespace tandem
