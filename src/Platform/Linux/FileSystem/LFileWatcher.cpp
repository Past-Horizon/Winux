#include <Winux/Platform/Linux/Linux.h>
#include <Winux/Platform/Linux/FileSystem/LFileWatcher.h>
#include <algorithm>
#include <cerrno>
#include <chrono>
#include <cstring>
#include <limits>
#include <mutex>
#include <poll.h>
#include <sys/eventfd.h>
#include <sys/inotify.h>
#include <unistd.h>
#include <utility>
#include <Winux/Platform/General/FileWatcher.h>
#include <Winux/Utils/Logger.h>

namespace Winux::Platform::Linux::FileSystem {

LFileWatcher::LFileWatcher(
    const int descriptor,
    const int wakeDescriptor,
    std::filesystem::path root,
    const WatchOptions options)
    : m_descriptor(descriptor),
      m_wakeDescriptor(wakeDescriptor),
      m_root(std::move(root)),
      m_options(options)
{
}

LFileWatcher::~LFileWatcher()
{
    Stop();
    if (m_descriptor != -1)
    {
        close(m_descriptor);
    }
    if (m_wakeDescriptor != -1)
    {
        close(m_wakeDescriptor);
    }
}

Core::Result<std::vector<FileEvent>> LFileWatcher::Wait(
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
        return Core::Result<std::vector<FileEvent>>::Success({});
    }
    if (m_state.load(std::memory_order_acquire) == FileWatcherState::Failed)
    {
        bool expected = false;
        if (m_failureReported.compare_exchange_strong(expected, true))
        {
            std::lock_guard<std::mutex> lock(m_failureMutex);
            return Core::Result<std::vector<FileEvent>>::Failure(m_failure);
        }
        return Core::Result<std::vector<FileEvent>>::Success({});
    }

    const bool infinite = timeout == std::chrono::milliseconds::max();
    const auto started = std::chrono::steady_clock::now();
    const auto deadline = infinite
        ? std::chrono::steady_clock::time_point::max()
        : started + std::max(timeout, std::chrono::milliseconds::zero());
    std::vector<FileEvent> events;

    while (events.empty() &&
           !m_stopRequested.load(std::memory_order_acquire) &&
           m_state.load(std::memory_order_acquire) == FileWatcherState::Active)
    {
        const auto now = std::chrono::steady_clock::now();
        if (!infinite && now >= deadline)
        {
            break;
        }
        const int waitMilliseconds = PollTimeout(now, deadline, infinite);
        pollfd descriptors[2] = {
            {m_descriptor, POLLIN, 0},
            {m_wakeDescriptor, POLLIN, 0}
        };
        const int pollResult = poll(descriptors, 2, waitMilliseconds);
        if (pollResult < 0)
        {
            if (errno == EINTR)
            {
                continue;
            }
            Fail(ErrnoMessage("poll", errno));
            break;
        }
        if (descriptors[1].revents & POLLIN)
        {
            DrainWakeDescriptor();
            break;
        }
        if (pollResult == 0)
        {
            FlushExpiredMoves(events);
            continue;
        }
        if (descriptors[0].revents & (POLLERR | POLLHUP | POLLNVAL))
        {
            Fail("inotify descriptor became unavailable");
            break;
        }
        if (descriptors[0].revents & POLLIN)
        {
            ReadEvents(events);
            FlushExpiredMoves(events);
        }
    }

    if (m_stopRequested.load(std::memory_order_acquire))
    {
        return Core::Result<std::vector<FileEvent>>::Success({});
    }
    if (m_state.load(std::memory_order_acquire) == FileWatcherState::Failed)
    {
        bool expected = false;
        if (m_failureReported.compare_exchange_strong(expected, true))
        {
            std::lock_guard<std::mutex> lock(m_failureMutex);
            return Core::Result<std::vector<FileEvent>>::Failure(m_failure);
        }
        return Core::Result<std::vector<FileEvent>>::Success({});
    }
    General::FileWatcher::Coalesce(events);
    return Core::Result<std::vector<FileEvent>>::Success(std::move(events));
}

void LFileWatcher::Stop()
{
    m_stopRequested.store(true, std::memory_order_release);
    auto expected = FileWatcherState::Active;
    m_state.compare_exchange_strong(
        expected,
        FileWatcherState::Stopped,
        std::memory_order_acq_rel);
    const std::uint64_t wake = 1;
    ssize_t result;
    do
    {
        result = write(m_wakeDescriptor, &wake, sizeof(wake));
    } while (result == -1 && errno == EINTR);
    if (result == -1 && errno != EAGAIN && errno != EWOULDBLOCK)
    {
        Logger::Log(Logger::Level::Error, ErrnoMessage("eventfd write", errno));
    }
    else if (result != static_cast<ssize_t>(sizeof(wake)) && result != -1)
    {
        Logger::Log(Logger::Level::Error, "eventfd write returned a short result");
    }
}

FileWatcherState LFileWatcher::State() const noexcept
{
    return m_state.load(std::memory_order_acquire);
}

bool LFileWatcher::IsActive() const noexcept
{
    return State() == FileWatcherState::Active;
}

const std::filesystem::path& LFileWatcher::Root() const noexcept
{
    return m_root;
}

WatchCoverage LFileWatcher::Coverage() const
{
    std::lock_guard<std::mutex> lock(m_coverageMutex);
    return m_coverage;
}

int LFileWatcher::PollTimeout(
    const std::chrono::steady_clock::time_point now,
    const std::chrono::steady_clock::time_point deadline,
    const bool infinite) const
{
    auto target = deadline;
    if (!m_pendingMoves.empty())
    {
        for (const auto& [cookie, pending] : m_pendingMoves)
        {
            (void)cookie;
            target = std::min(target, pending.Time + m_options.RenamePairWindow);
        }
    }
    if (infinite && target == std::chrono::steady_clock::time_point::max())
    {
        return -1;
    }
    const auto remaining = target <= now
        ? std::chrono::milliseconds::zero()
        : std::chrono::duration_cast<std::chrono::milliseconds>(target - now);
    return static_cast<int>(std::min<std::int64_t>(
        remaining.count(), std::numeric_limits<int>::max()));
}

void LFileWatcher::Fail(std::string message)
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

void LFileWatcher::DrainWakeDescriptor()
{
    std::uint64_t value = 0;
    while (read(m_wakeDescriptor, &value, sizeof(value)) == -1 && errno == EINTR)
    {
    }
}

}

namespace Winux::Platform::Linux {

using Contracts::FileEventKinds;
using Contracts::IPolledFileWatcher;
using FileSystem::ErrnoMessage;
using FileSystem::LFileWatcher;

std::string FileSystem::ErrnoMessage(const char* operation, const int error)
{
    return std::string(operation) + " failed (error " + std::to_string(error) +
        ": " + std::strerror(error) + ")";
}

Core::Result<std::unique_ptr<Contracts::IPolledFileWatcher>> Linux::Watch(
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
    if (requestedRoot.empty())
    {
        return Core::Result<std::unique_ptr<IPolledFileWatcher>>::Failure(
            "Watch root cannot be empty");
    }

    std::error_code error;
    auto root = std::filesystem::absolute(requestedRoot, error).lexically_normal();
    if (error)
    {
        return Core::Result<std::unique_ptr<IPolledFileWatcher>>::Failure(
            "Unable to resolve watch root: " + error.message());
    }
    if (!std::filesystem::is_directory(root, error) || error)
    {
        return Core::Result<std::unique_ptr<IPolledFileWatcher>>::Failure(
            "Watch root is not an accessible directory: " + root.string());
    }

    const int descriptor = inotify_init1(IN_NONBLOCK | IN_CLOEXEC);
    if (descriptor == -1)
    {
        return Core::Result<std::unique_ptr<IPolledFileWatcher>>::Failure(
            ErrnoMessage("inotify_init1", errno));
    }
    const int wakeDescriptor = eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC);
    if (wakeDescriptor == -1)
    {
        const int savedError = errno;
        close(descriptor);
        return Core::Result<std::unique_ptr<IPolledFileWatcher>>::Failure(
            ErrnoMessage("eventfd", savedError));
    }

    auto watcher = std::make_unique<LFileWatcher>(
        descriptor, wakeDescriptor, std::move(root), options);
    if (!watcher->Initialize())
    {
        return Core::Result<std::unique_ptr<IPolledFileWatcher>>::Failure(
            "Unable to attach an inotify watch to " + watcher->Root().string() +
            " (error " + std::to_string(errno) + ": " + std::strerror(errno) + ")");
    }
    if (!options.AllowPartialCoverage && !watcher->HasCompleteCoverage())
    {
        return Core::Result<std::unique_ptr<IPolledFileWatcher>>::Failure(
            watcher->CoverageFailureMessage());
    }

    return Core::Result<std::unique_ptr<IPolledFileWatcher>>::Success(
        std::move(watcher));
}

}
