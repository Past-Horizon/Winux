#pragma once

#include <Winux/Contracts/IFileWatcher.h>

#include <atomic>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

namespace Winux::Platform::Linux::FileSystem {

using Contracts::FileEvent;
using Contracts::FileEventKind;
using Contracts::FileEventKinds;
using Contracts::FileWatcherState;
using Contracts::IPolledFileWatcher;
using Contracts::WatchCoverage;
using Contracts::WatchOptions;

std::string ErrnoMessage(const char* operation, int error);

class LFileWatcher final : public IPolledFileWatcher
{
public:
    LFileWatcher(
        const int descriptor,
        const int wakeDescriptor,
        std::filesystem::path root,
        const WatchOptions options);

    ~LFileWatcher() override;

    Core::Result<std::vector<FileEvent>> Wait(
        const std::chrono::milliseconds timeout) override;

    void Stop() override;

    FileWatcherState State() const noexcept override;

    bool IsActive() const noexcept override;

    const std::filesystem::path& Root() const noexcept override;

    WatchCoverage Coverage() const override;

    bool Initialize();

    bool HasCompleteCoverage() const;

    std::string CoverageFailureMessage() const;

private:
    struct PendingMove
    {
        std::filesystem::path Path;
        bool IsDirectory = false;
        std::chrono::steady_clock::time_point Time;
    };

    int PollTimeout(
        const std::chrono::steady_clock::time_point now,
        const std::chrono::steady_clock::time_point deadline,
        const bool infinite) const;

    int FindWatch(const std::filesystem::path& path) const;

    bool AddWatch(const std::filesystem::path& path);

    void AddSkipped(const std::filesystem::path& path, const std::string& reason);

    void AddTree(
        const std::filesystem::path& directory,
        const bool synthesize,
        std::vector<FileEvent>* events);

    void RemoveSubtree(const std::filesystem::path& directory);

    void RenameSubtree(
        const std::filesystem::path& oldPath,
        const std::filesystem::path& newPath);

    void RebuildWatches(std::vector<FileEvent>& events);

    void QueueContent(
        std::vector<FileEvent>& events,
        const FileEventKind kind,
        const std::filesystem::path& path,
        const std::optional<bool> isDirectory = std::nullopt);

    void FinishMove(
        std::vector<FileEvent>& events,
        const std::filesystem::path& path,
        const bool isDirectory);

    void FlushExpiredMoves(std::vector<FileEvent>& events);

    void HandleMoveTo(
        std::vector<FileEvent>& events,
        const std::uint32_t cookie,
        const std::filesystem::path& path,
        const bool isDirectory);

    void ReadEvents(std::vector<FileEvent>& events);

    void RootLost(std::vector<FileEvent>& events);

    void Fail(std::string message);

    void DrainWakeDescriptor();

    int m_descriptor = -1;
    int m_wakeDescriptor = -1;
    std::filesystem::path m_root;
    WatchOptions m_options;
    std::atomic<FileWatcherState> m_state{FileWatcherState::Active};
    std::atomic<bool> m_stopRequested{false};
    std::atomic<bool> m_failureReported{false};
    std::atomic_flag m_waiting = ATOMIC_FLAG_INIT;
    mutable std::mutex m_coverageMutex;
    WatchCoverage m_coverage;
    mutable std::mutex m_failureMutex;
    std::string m_failure;
    std::map<int, std::filesystem::path> m_directories;
    std::map<std::uint32_t, PendingMove> m_pendingMoves;
    int m_rootWatch = -1;
};

}
