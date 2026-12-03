#pragma once

#include <Winux/Core/Results.h>

#include <chrono>
#include <cstddef>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace Winux::Contracts {

/*
    @summary
    Describes a filesystem change or watcher control event.
*/
enum class FileEventKind {
    Created,  ///< A path appeared under the watched root.
    Removed,  ///< A path disappeared from the watched root.
    Modified, ///< A file's contents or attributes changed.
    Renamed,  ///< A path changed from OldPath to Path.
    Overflow, ///< Events may have been lost; rescan the watched root.
    RootLost  ///< The watched root was removed or moved.
};

/*
    @summary
    Selects which content event kinds a watcher reports.
*/
enum class FileEventKinds : unsigned {
    None = 0,
    Created = 1,
    Removed = 2,
    Modified = 4,
    Renamed = 8,
    All = 15
};

constexpr FileEventKinds operator|(FileEventKinds left, FileEventKinds right) noexcept
{
    return static_cast<FileEventKinds>(
        static_cast<unsigned>(left) | static_cast<unsigned>(right));
}

constexpr FileEventKinds operator&(FileEventKinds left, FileEventKinds right) noexcept
{
    return static_cast<FileEventKinds>(
        static_cast<unsigned>(left) & static_cast<unsigned>(right));
}

/*
    @summary
    Describes one best-effort filesystem state-change hint.
*/
struct FileEvent {
    FileEventKind Kind;
    std::filesystem::path Path;      ///< Absolute affected path; new path for Renamed.
    std::filesystem::path OldPath;   ///< Absolute previous path for Renamed.
    std::optional<bool> IsDirectory; ///< Unknown when the platform does not report it.
};

/*
    @summary
    Describes a directory that could not be included in recursive coverage.
*/
struct SkippedPath {
    std::filesystem::path Path;
    std::string Reason;
};

/*
    @summary
    Reports whether recursive coverage is complete and lists skipped paths.
*/
struct WatchCoverage {
    bool Complete = true;
    std::vector<SkippedPath> Skipped;
};

/*
    @summary
    Describes whether a watcher is active or why it ended.
*/
enum class FileWatcherState {
    Active,   ///< The watcher is running.
    Stopped,  ///< The caller stopped the watcher.
    RootLost, ///< The watched root no longer exists at its original path.
    Failed    ///< The watcher encountered an unrecoverable error.
};

/*
    @summary
    Configures the directory scope, event kinds, and coverage policy.
*/
struct WatchOptions {
    bool Recursive = false; ///< Include descendants of the root.
    FileEventKinds Kinds = FileEventKinds::All; ///< Content event kinds to report.
    bool AllowPartialCoverage = false; ///< Allow creation when some recursive paths are skipped.
    std::size_t BufferSize = 64 * 1024; ///< Windows notification buffer size in bytes.
    std::chrono::milliseconds RenamePairWindow{50}; ///< Maximum wait for a matching rename half.
};

/*
    @summary
    Controls a filesystem watcher without exposing its delivery mechanism.
*/
class IFileWatcher {
public:
    virtual ~IFileWatcher() = default;

    /*
        @summary
        Stops the watcher and prevents future delivery.
    */
    virtual void Stop() = 0;

    /*
        @summary
        Returns the watcher's terminal or active state.
    */
    virtual FileWatcherState State() const noexcept = 0;

    /*
        @summary
        Checks whether the watcher is active.
    */
    virtual bool IsActive() const noexcept = 0;

    /*
        @summary
        Returns the absolute root path captured at watcher creation.
    */
    virtual const std::filesystem::path& Root() const noexcept = 0;

    /*
        @summary
        Returns a snapshot of the watcher's recursive coverage.
    */
    virtual WatchCoverage Coverage() const = 0;
};

/*
    @summary
    Provides pull-based access to filesystem events.
*/
class IPolledFileWatcher : public IFileWatcher {
public:
    /*
        @summary
        Waits for the next available event batch.

        @param timeout
        Maximum time to wait; a non-positive value polls without blocking.
    */
    virtual Core::Result<std::vector<FileEvent>> Wait(
        std::chrono::milliseconds timeout) = 0;
};

}
