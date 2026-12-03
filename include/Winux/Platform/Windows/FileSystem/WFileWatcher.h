#pragma once

#include <Winux/Contracts/IFileWatcher.h>
#include <Winux/Platform/Windows/Win32.h>

#include <windows.h>

#include <atomic>
#include <chrono>
#include <cstddef>
#include <filesystem>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

namespace Winux::Platform::Windows::FileSystem {

using Contracts::FileEvent;
using Contracts::FileEventKind;
using Contracts::FileEventKinds;
using Contracts::FileWatcherState;
using Contracts::IPolledFileWatcher;
using Contracts::WatchCoverage;
using Contracts::WatchOptions;

std::string ErrorMessage(const char* operation, DWORD error);

class WFileWatcher final : public IPolledFileWatcher
{
public:
    WFileWatcher(
        HANDLE directory,
        HANDLE ioEvent,
        HANDLE parentDirectory,
        HANDLE parentIoEvent,
        HANDLE stopEvent,
        std::filesystem::path root,
        const WatchOptions options);

    ~WFileWatcher() override;

    bool Start();

    Core::Result<std::vector<FileEvent>> Wait(
        const std::chrono::milliseconds timeout) override;

    void Stop() override;

    FileWatcherState State() const noexcept override;

    bool IsActive() const noexcept override;

    const std::filesystem::path& Root() const noexcept override;

    WatchCoverage Coverage() const override;

private:
    struct PendingRename
    {
        std::filesystem::path Path;
        std::chrono::steady_clock::time_point Time;
    };

    bool IssueRead();

    bool IssueParentRead();

    void DrainCancelledRead();

    void DrainCancelledParentRead();

    void CompleteParentRead(std::vector<FileEvent>& events);

    void QueueContent(
        std::vector<FileEvent>& events,
        const FileEventKind kind,
        const std::filesystem::path& path);

    void FlushRename(std::vector<FileEvent>& events);

    void ParseEvents(const std::vector<std::byte>& buffer, std::vector<FileEvent>& events);

    void AddOverflow(std::vector<FileEvent>& events);

    static bool IsDirectory(const std::filesystem::path& path);

    void HandleReadError(const DWORD error, std::vector<FileEvent>& events);

    void CheckRootPresence(std::vector<FileEvent>& events);

    void ParseParentEvents(
        const std::vector<std::byte>& buffer,
        std::vector<FileEvent>& events);

    void ReportRootLost(std::vector<FileEvent>& events);

    void Fail(std::string message);

    Core::Result<std::vector<FileEvent>> TakeFailure();

    HANDLE m_directory = INVALID_HANDLE_VALUE;
    HANDLE m_ioEvent = nullptr;
    HANDLE m_parentDirectory = INVALID_HANDLE_VALUE;
    HANDLE m_parentIoEvent = nullptr;
    HANDLE m_stopEvent = nullptr;
    std::filesystem::path m_root;
    WatchOptions m_options;
    std::vector<std::byte> m_buffer;
    std::vector<std::byte> m_parentBuffer;
    OVERLAPPED m_overlapped{};
    OVERLAPPED m_parentOverlapped{};
    std::atomic<FileWatcherState> m_state{FileWatcherState::Active};
    std::atomic<bool> m_stopRequested{false};
    std::atomic<bool> m_readPending{false};
    std::atomic<bool> m_parentReadPending{false};
    std::atomic<bool> m_failureReported{false};
    std::atomic_flag m_waiting = ATOMIC_FLAG_INIT;
    std::optional<PendingRename> m_pendingRename;
    std::mutex m_failureMutex;
    std::string m_failure;
};

}
