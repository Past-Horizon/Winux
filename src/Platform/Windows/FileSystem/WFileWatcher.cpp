#include <Winux/Platform/Windows/Win32.h>
#include <Winux/Platform/Windows/FileSystem/WFileWatcher.h>
#include <algorithm>
#include <chrono>
#include <cstdint>
#include <mutex>
#include <utility>
#include <vector>
#include <Winux/Platform/General/FileWatcher.h>
#include <Winux/Utils/Logger.h>
#include <windows.h>

namespace {

constexpr auto RootCheckInterval = std::chrono::milliseconds(100);

}

namespace Winux::Platform::Windows::FileSystem {

WFileWatcher::WFileWatcher(
    HANDLE directory,
    HANDLE ioEvent,
    HANDLE parentDirectory,
    HANDLE parentIoEvent,
    HANDLE stopEvent,
    std::filesystem::path root,
    const WatchOptions options)
    : m_directory(directory),
      m_ioEvent(ioEvent),
      m_parentDirectory(parentDirectory),
      m_parentIoEvent(parentIoEvent),
      m_stopEvent(stopEvent),
      m_root(std::move(root)),
      m_options(options),
      m_buffer(options.BufferSize),
      m_parentBuffer(4096)
{
    m_overlapped.hEvent = m_ioEvent;
    m_parentOverlapped.hEvent = m_parentIoEvent;
}

WFileWatcher::~WFileWatcher()
{
    Stop();
    DrainCancelledRead();
    DrainCancelledParentRead();
    if (m_directory != INVALID_HANDLE_VALUE)
    {
        CloseHandle(m_directory);
    }
    if (m_parentDirectory != INVALID_HANDLE_VALUE)
    {
        CloseHandle(m_parentDirectory);
    }
    if (m_ioEvent != nullptr)
    {
        CloseHandle(m_ioEvent);
    }
    if (m_parentIoEvent != nullptr)
    {
        CloseHandle(m_parentIoEvent);
    }
    if (m_stopEvent != nullptr)
    {
        CloseHandle(m_stopEvent);
    }
}

bool WFileWatcher::Start()
{
    if (m_parentDirectory != INVALID_HANDLE_VALUE && !IssueParentRead())
    {
        const auto error = GetLastError();
        Logger::Log(Logger::Level::Warn,
            ErrorMessage("ReadDirectoryChangesW(parent)", error));
        CloseHandle(m_parentDirectory);
        m_parentDirectory = INVALID_HANDLE_VALUE;
    }
    return IssueRead();
}

Core::Result<std::vector<FileEvent>> WFileWatcher::Wait(
    const std::chrono::milliseconds timeout)
{
    if (m_waiting.test_and_set(std::memory_order_acquire))
    {
        return Core::Result<std::vector<FileEvent>>::Failure(
            "Only one concurrent Wait is allowed per watcher");
    }
    struct WaitGuard
    {
        std::atomic_flag& flag;
        ~WaitGuard() { flag.clear(std::memory_order_release); }
    } guard{m_waiting};

    if (m_stopRequested.load(std::memory_order_acquire) ||
        m_state.load(std::memory_order_acquire) == FileWatcherState::Stopped ||
        m_state.load(std::memory_order_acquire) == FileWatcherState::RootLost)
    {
        DrainCancelledRead();
        DrainCancelledParentRead();
        return Core::Result<std::vector<FileEvent>>::Success({});
    }
    if (m_state.load(std::memory_order_acquire) == FileWatcherState::Failed)
    {
        return TakeFailure();
    }

    const bool infinite = timeout == std::chrono::milliseconds::max();
    const auto started = std::chrono::steady_clock::now();
    const auto deadline = infinite
        ? std::chrono::steady_clock::time_point::max()
        : started + std::max(timeout, std::chrono::milliseconds::zero());
    std::vector<FileEvent> events;
    CheckRootPresence(events);
    while (events.empty() &&
           !m_stopRequested.load(std::memory_order_acquire) &&
           m_state.load(std::memory_order_acquire) == FileWatcherState::Active)
    {
        const auto now = std::chrono::steady_clock::now();
        if (!infinite && now >= deadline)
        {
            FlushRename(events);
            break;
        }
        auto target = deadline;
        if (m_pendingRename)
        {
            target = std::min(target, m_pendingRename->Time + m_options.RenamePairWindow);
        }
        target = std::min(target, now + RootCheckInterval);
        const auto remaining = target <= now
            ? std::chrono::milliseconds::zero()
            : std::chrono::duration_cast<std::chrono::milliseconds>(target - now);
        const DWORD waitTime = static_cast<DWORD>(std::min<std::int64_t>(
            remaining.count(), MAXDWORD - 1));
        HANDLE handles[] = {m_ioEvent, m_parentIoEvent, m_stopEvent};
        const DWORD result = WaitForMultipleObjects(3, handles, FALSE, waitTime);
        if (result == WAIT_OBJECT_0 + 2)
        {
            DrainCancelledRead();
            DrainCancelledParentRead();
            break;
        }
        if (result == WAIT_TIMEOUT)
        {
            CheckRootPresence(events);
            FlushRename(events);
            continue;
        }
        if (result == WAIT_OBJECT_0 + 1)
        {
            CompleteParentRead(events);
            continue;
        }
        if (result != WAIT_OBJECT_0)
        {
            Fail(ErrorMessage("WaitForMultipleObjects", GetLastError()));
            break;
        }

        DWORD bytesRead = 0;
        if (!GetOverlappedResult(m_directory, &m_overlapped, &bytesRead, FALSE))
        {
            const DWORD error = GetLastError();
            m_readPending.store(false, std::memory_order_release);
            if (m_stopRequested.load(std::memory_order_acquire) ||
                error == ERROR_OPERATION_ABORTED)
            {
                break;
            }
            if (error == ERROR_NOTIFY_ENUM_DIR)
            {
                AddOverflow(events);
                if (!m_stopRequested.load(std::memory_order_acquire) &&
                    m_state.load(std::memory_order_acquire) ==
                        FileWatcherState::Active &&
                    !IssueRead())
                {
                    HandleReadError(GetLastError(), events);
                }
                continue;
            }
            HandleReadError(error, events);
            break;
        }
        m_readPending.store(false, std::memory_order_release);

        if (bytesRead > m_buffer.size())
        {
            Fail("ReadDirectoryChangesW returned an oversized buffer");
            break;
        }
        std::vector<std::byte> completed(m_buffer.begin(), m_buffer.begin() + bytesRead);
        if (bytesRead == 0)
        {
            AddOverflow(events);
        }
        if (!m_stopRequested.load(std::memory_order_acquire) &&
            m_state.load(std::memory_order_acquire) == FileWatcherState::Active &&
            !IssueRead())
        {
            HandleReadError(GetLastError(), events);
        }
        ParseEvents(completed, events);
        FlushRename(events);
    }

    if (m_stopRequested.load(std::memory_order_acquire))
    {
        DrainCancelledRead();
        return Core::Result<std::vector<FileEvent>>::Success({});
    }
    if (m_state.load(std::memory_order_acquire) == FileWatcherState::Failed)
    {
        return TakeFailure();
    }
    General::FileWatcher::Coalesce(events);
    return Core::Result<std::vector<FileEvent>>::Success(std::move(events));
}

void WFileWatcher::Stop()
{
    m_stopRequested.store(true, std::memory_order_release);
    auto expected = FileWatcherState::Active;
    m_state.compare_exchange_strong(
        expected,
        FileWatcherState::Stopped,
        std::memory_order_acq_rel);
    if (m_stopEvent != nullptr)
    {
        if (!SetEvent(m_stopEvent))
        {
            Logger::Log(Logger::Level::Error,
                ErrorMessage("SetEvent", GetLastError()));
        }
    }
    if (m_directory != INVALID_HANDLE_VALUE)
    {
        if (!CancelIoEx(m_directory, &m_overlapped))
        {
            const DWORD error = GetLastError();
            if (error != ERROR_NOT_FOUND)
            {
                Logger::Log(Logger::Level::Error,
                    ErrorMessage("CancelIoEx", error));
            }
        }
        if (m_parentDirectory != INVALID_HANDLE_VALUE)
        {
            if (!CancelIoEx(m_parentDirectory, &m_parentOverlapped))
            {
                const DWORD error = GetLastError();
                if (error != ERROR_NOT_FOUND)
                {
                    Logger::Log(Logger::Level::Error,
                        ErrorMessage("CancelIoEx(parent)", error));
                }
            }
        }
    }
}

FileWatcherState WFileWatcher::State() const noexcept
{
    return m_state.load(std::memory_order_acquire);
}

bool WFileWatcher::IsActive() const noexcept
{
    return State() == FileWatcherState::Active;
}

const std::filesystem::path& WFileWatcher::Root() const noexcept
{
    return m_root;
}

WatchCoverage WFileWatcher::Coverage() const
{
    return {};
}

bool WFileWatcher::IssueRead()
{
    if (!ResetEvent(m_ioEvent))
    {
        return false;
    }
    m_overlapped = {};
    m_overlapped.hEvent = m_ioEvent;
    DWORD filter = 0;
    if (General::FileWatcher::IsRequested(m_options.Kinds, FileEventKind::Created) ||
        General::FileWatcher::IsRequested(m_options.Kinds, FileEventKind::Removed) ||
        General::FileWatcher::IsRequested(m_options.Kinds, FileEventKind::Renamed))
    {
        filter |= FILE_NOTIFY_CHANGE_FILE_NAME | FILE_NOTIFY_CHANGE_DIR_NAME;
    }
    if (General::FileWatcher::IsRequested(m_options.Kinds, FileEventKind::Modified))
    {
        filter |= FILE_NOTIFY_CHANGE_LAST_WRITE |
            FILE_NOTIFY_CHANGE_SIZE | FILE_NOTIFY_CHANGE_ATTRIBUTES;
    }
    if (filter == 0)
    {
        filter = FILE_NOTIFY_CHANGE_FILE_NAME;
    }
    const BOOL started = ReadDirectoryChangesW(
        m_directory,
        m_buffer.data(),
        static_cast<DWORD>(m_buffer.size()),
        m_options.Recursive,
        filter,
        nullptr,
        &m_overlapped,
        nullptr);
    if (!started && GetLastError() != ERROR_IO_PENDING)
    {
        return false;
    }
    m_readPending.store(true, std::memory_order_release);
    return true;
}

bool WFileWatcher::IssueParentRead()
{
    if (!ResetEvent(m_parentIoEvent))
    {
        return false;
    }
    m_parentOverlapped = {};
    m_parentOverlapped.hEvent = m_parentIoEvent;
    const BOOL started = ReadDirectoryChangesW(
        m_parentDirectory,
        m_parentBuffer.data(),
        static_cast<DWORD>(m_parentBuffer.size()),
        FALSE,
        FILE_NOTIFY_CHANGE_DIR_NAME,
        nullptr,
        &m_parentOverlapped,
        nullptr);
    if (!started && GetLastError() != ERROR_IO_PENDING)
    {
        return false;
    }
    m_parentReadPending.store(true, std::memory_order_release);
    return true;
}

void WFileWatcher::DrainCancelledRead()
{
    if (m_directory == INVALID_HANDLE_VALUE ||
        !m_readPending.exchange(false, std::memory_order_acq_rel))
    {
        return;
    }
    CancelIoEx(m_directory, &m_overlapped);
    DWORD ignored = 0;
    GetOverlappedResult(m_directory, &m_overlapped, &ignored, TRUE);
}

void WFileWatcher::DrainCancelledParentRead()
{
    if (m_parentDirectory == INVALID_HANDLE_VALUE ||
        !m_parentReadPending.exchange(false, std::memory_order_acq_rel))
    {
        return;
    }
    CancelIoEx(m_parentDirectory, &m_parentOverlapped);
    DWORD ignored = 0;
    GetOverlappedResult(m_parentDirectory, &m_parentOverlapped, &ignored, TRUE);
}

void WFileWatcher::CompleteParentRead(std::vector<FileEvent>& events)
{
    DWORD bytesRead = 0;
    if (!GetOverlappedResult(
            m_parentDirectory, &m_parentOverlapped, &bytesRead, FALSE))
    {
        const DWORD error = GetLastError();
        m_parentReadPending.store(false, std::memory_order_release);
        if (m_stopRequested.load(std::memory_order_acquire) ||
            error == ERROR_OPERATION_ABORTED)
        {
            return;
        }
        if (error == ERROR_NOTIFY_ENUM_DIR)
        {
            AddOverflow(events);
            CheckRootPresence(events);
        }
        else
        {
            Fail(ErrorMessage("ReadDirectoryChangesW(parent)", error));
            return;
        }
    }
    else
    {
        m_parentReadPending.store(false, std::memory_order_release);
        if (bytesRead > m_parentBuffer.size())
        {
            Fail("Parent ReadDirectoryChangesW returned an oversized buffer");
            return;
        }
        if (bytesRead == 0)
        {
            AddOverflow(events);
        }
        ParseParentEvents(
            std::vector<std::byte>(
                m_parentBuffer.begin(), m_parentBuffer.begin() + bytesRead),
            events);
    }

    if (!m_stopRequested.load(std::memory_order_acquire) &&
        m_state.load(std::memory_order_acquire) == FileWatcherState::Active &&
        !IssueParentRead())
    {
        Fail(ErrorMessage("ReadDirectoryChangesW(parent)", GetLastError()));
    }
}

void WFileWatcher::HandleReadError(const DWORD error, std::vector<FileEvent>& events)
{
    if (m_stopRequested.load(std::memory_order_acquire))
    {
        return;
    }
    CheckRootPresence(events);
    if (m_state.load(std::memory_order_acquire) == FileWatcherState::RootLost)
    {
        return;
    }
    Fail(ErrorMessage("ReadDirectoryChangesW", error));
}

void WFileWatcher::CheckRootPresence(std::vector<FileEvent>& events)
{
    const DWORD attributes = GetFileAttributesW(m_root.c_str());
    if (attributes == INVALID_FILE_ATTRIBUTES ||
        (attributes & FILE_ATTRIBUTE_DIRECTORY) == 0)
    {
        ReportRootLost(events);
    }
}

void WFileWatcher::Fail(std::string message)
{
    auto expected = FileWatcherState::Active;
    if (m_state.compare_exchange_strong(
            expected,
            FileWatcherState::Failed,
            std::memory_order_acq_rel))
    {
        std::lock_guard<std::mutex> lock(m_failureMutex);
        m_failure = std::move(message);
    }
}

Core::Result<std::vector<FileEvent>> WFileWatcher::TakeFailure()
{
    bool expected = false;
    if (!m_failureReported.compare_exchange_strong(expected, true))
    {
        return Core::Result<std::vector<FileEvent>>::Success({});
    }
    std::lock_guard<std::mutex> lock(m_failureMutex);
    return Core::Result<std::vector<FileEvent>>::Failure(m_failure);
}

}

namespace Winux::Platform::Windows {

using Contracts::FileEventKinds;
using Contracts::IPolledFileWatcher;
using FileSystem::ErrorMessage;
using FileSystem::WFileWatcher;

std::string FileSystem::ErrorMessage(const char* operation, const DWORD error)
{
    return std::string(operation) + " failed (error " + std::to_string(error) + ")";
}

Core::Result<std::unique_ptr<Contracts::IPolledFileWatcher>> Win32::Watch(
    const std::filesystem::path& requestedRoot,
    Contracts::WatchOptions options)
{
    const auto kinds = static_cast<unsigned>(options.Kinds);
    if (kinds == 0 || (kinds & ~static_cast<unsigned>(FileEventKinds::All)) != 0)
    {
        return Core::Result<std::unique_ptr<IPolledFileWatcher>>::Failure(
            "Watch kinds must include at least one supported content kind");
    }
    if (options.RenamePairWindow < std::chrono::milliseconds::zero())
    {
        return Core::Result<std::unique_ptr<IPolledFileWatcher>>::Failure(
            "RenamePairWindow cannot be negative");
    }
    if (options.BufferSize < 4096 || options.BufferSize > 64 * 1024 ||
        options.BufferSize % sizeof(DWORD) != 0)
    {
        return Core::Result<std::unique_ptr<IPolledFileWatcher>>::Failure(
            "BufferSize must be DWORD-aligned and between 4096 and 65536 bytes");
    }
    if (requestedRoot.empty())
    {
        return Core::Result<std::unique_ptr<IPolledFileWatcher>>::Failure(
            "Watch root cannot be empty");
    }

    std::error_code error;
    auto root = std::filesystem::absolute(requestedRoot, error).lexically_normal();
    if (error || !std::filesystem::is_directory(root, error) || error)
    {
        return Core::Result<std::unique_ptr<IPolledFileWatcher>>::Failure(
            "Watch root is not an accessible directory: " + requestedRoot.string());
    }

    HANDLE parentDirectory = INVALID_HANDLE_VALUE;
    const auto parentPath = root.parent_path();
    if (!parentPath.empty() && parentPath != root && !root.filename().empty())
    {
        parentDirectory = CreateFileW(
            parentPath.c_str(),
            FILE_LIST_DIRECTORY,
            FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
            nullptr,
            OPEN_EXISTING,
            FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OVERLAPPED,
            nullptr);
        if (parentDirectory == INVALID_HANDLE_VALUE)
        {
            Logger::Log(Logger::Level::Warn,
                ErrorMessage("CreateFileW(parent)", GetLastError()));
        }
    }

    HANDLE directory = CreateFileW(
        root.c_str(),
        FILE_LIST_DIRECTORY,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
        nullptr,
        OPEN_EXISTING,
        FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OVERLAPPED,
        nullptr);
    if (directory == INVALID_HANDLE_VALUE)
    {
        const DWORD errorCode = GetLastError();
        if (parentDirectory != INVALID_HANDLE_VALUE)
        {
            CloseHandle(parentDirectory);
        }
        return Core::Result<std::unique_ptr<IPolledFileWatcher>>::Failure(
            ErrorMessage("CreateFileW", errorCode));
    }
    HANDLE ioEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (ioEvent == nullptr)
    {
        const DWORD errorCode = GetLastError();
        CloseHandle(directory);
        if (parentDirectory != INVALID_HANDLE_VALUE)
        {
            CloseHandle(parentDirectory);
        }
        return Core::Result<std::unique_ptr<IPolledFileWatcher>>::Failure(
            ErrorMessage("CreateEventW", errorCode));
    }
    HANDLE parentIoEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (parentIoEvent == nullptr)
    {
        const DWORD errorCode = GetLastError();
        CloseHandle(ioEvent);
        CloseHandle(directory);
        if (parentDirectory != INVALID_HANDLE_VALUE)
        {
            CloseHandle(parentDirectory);
        }
        return Core::Result<std::unique_ptr<IPolledFileWatcher>>::Failure(
            ErrorMessage("CreateEventW", errorCode));
    }
    HANDLE stopEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (stopEvent == nullptr)
    {
        const DWORD errorCode = GetLastError();
        CloseHandle(parentIoEvent);
        CloseHandle(ioEvent);
        CloseHandle(directory);
        if (parentDirectory != INVALID_HANDLE_VALUE)
        {
            CloseHandle(parentDirectory);
        }
        return Core::Result<std::unique_ptr<IPolledFileWatcher>>::Failure(
            ErrorMessage("CreateEventW", errorCode));
    }

    auto watcher = std::make_unique<WFileWatcher>(
        directory, ioEvent, parentDirectory, parentIoEvent, stopEvent,
        std::move(root), options);
    if (!watcher->Start())
    {
        return Core::Result<std::unique_ptr<IPolledFileWatcher>>::Failure(
            ErrorMessage("ReadDirectoryChangesW", GetLastError()));
    }
    return Core::Result<std::unique_ptr<IPolledFileWatcher>>::Success(
        std::move(watcher));
}

}
