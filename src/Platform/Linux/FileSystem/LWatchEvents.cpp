#include <Winux/Platform/Linux/FileSystem/LFileWatcher.h>
#include <algorithm>
#include <array>
#include <chrono>
#include <cerrno>
#include <cstring>
#include <sys/inotify.h>
#include <unistd.h>
#include <Winux/Platform/General/FileWatcher.h>

namespace Winux::Platform::Linux::FileSystem {

void LFileWatcher::QueueContent(
    std::vector<FileEvent>& events,
    const FileEventKind kind,
    const std::filesystem::path& path,
    const std::optional<bool> isDirectory)
{
    General::FileWatcher::AppendContent(
        events, m_options.Kinds, kind, path, isDirectory);
}

void LFileWatcher::FinishMove(
    std::vector<FileEvent>& events,
    const std::filesystem::path& path,
    const bool isDirectory)
{
    QueueContent(events, FileEventKind::Removed, path, isDirectory);
    if (isDirectory)
    {
        RemoveSubtree(path);
    }
}

void LFileWatcher::FlushExpiredMoves(std::vector<FileEvent>& events)
{
    const auto now = std::chrono::steady_clock::now();
    for (auto iterator = m_pendingMoves.begin(); iterator != m_pendingMoves.end();)
    {
        if (now - iterator->second.Time >= m_options.RenamePairWindow)
        {
            FinishMove(events, iterator->second.Path, iterator->second.IsDirectory);
            iterator = m_pendingMoves.erase(iterator);
        }
        else
        {
            ++iterator;
        }
    }
}

void LFileWatcher::HandleMoveTo(
    std::vector<FileEvent>& events,
    const std::uint32_t cookie,
    const std::filesystem::path& path,
    const bool isDirectory)
{
    const auto pending = m_pendingMoves.find(cookie);
    if (pending == m_pendingMoves.end())
    {
        QueueContent(events, FileEventKind::Created, path, isDirectory);
        if (isDirectory && m_options.Recursive)
        {
            AddTree(path, true, &events);
        }
        return;
    }

    const auto oldPath = pending->second.Path;
    const bool wasDirectory = pending->second.IsDirectory || isDirectory;
    m_pendingMoves.erase(pending);
    General::FileWatcher::AppendRename(
        events, m_options.Kinds, oldPath, path, wasDirectory);
    if (wasDirectory)
    {
        RenameSubtree(oldPath, path);
    }
}

void LFileWatcher::ReadEvents(std::vector<FileEvent>& events)
{
    alignas(inotify_event) std::array<char, 64 * 1024> buffer{};
    while (true)
    {
        if (m_stopRequested.load(std::memory_order_acquire))
        {
            return;
        }
        const ssize_t bytesRead = read(m_descriptor, buffer.data(), buffer.size());
        if (bytesRead == -1)
        {
            if (errno == EINTR)
            {
                continue;
            }
            if (errno == EAGAIN || errno == EWOULDBLOCK)
            {
                return;
            }
            Fail(ErrnoMessage("read(inotify)", errno));
            return;
        }
        if (bytesRead == 0)
        {
            return;
        }

        std::size_t offset = 0;
        const auto total = static_cast<std::size_t>(bytesRead);
        while (offset + sizeof(inotify_event) <= total)
        {
            if (m_stopRequested.load(std::memory_order_acquire))
            {
                return;
            }
            if (offset % alignof(inotify_event) != 0)
            {
                return;
            }
            const auto* event = reinterpret_cast<const inotify_event*>(
                buffer.data() + offset);
            if (event->len > total - offset - sizeof(inotify_event))
            {
                return;
            }
            const std::size_t recordSize = sizeof(inotify_event) + event->len;
            offset += recordSize;
            if (event->mask & IN_Q_OVERFLOW)
            {
                RebuildWatches(events);
                continue;
            }
            const auto parent = m_directories.find(event->wd);
            if (parent == m_directories.end())
            {
                continue;
            }
            const auto parentPath = parent->second;
            std::filesystem::path path = parentPath;
            if (event->len > 0)
            {
                const auto* name = event->name;
                const auto* terminator = static_cast<const char*>(
                    std::memchr(name, '\0', event->len));
                const std::size_t length = terminator
                    ? static_cast<std::size_t>(terminator - name)
                    : event->len;
                if (length != 0)
                {
                    path /= std::string(name, length);
                }
            }
            const bool isDirectory = (event->mask & IN_ISDIR) != 0;

            if (event->wd == m_rootWatch &&
                (event->mask & (IN_DELETE_SELF | IN_MOVE_SELF | IN_IGNORED)))
            {
                RootLost(events);
                return;
            }
            if (event->mask & IN_IGNORED)
            {
                m_directories.erase(event->wd);
                continue;
            }
            if (event->mask & IN_MOVED_FROM)
            {
                m_pendingMoves[event->cookie] = {
                    path, isDirectory, std::chrono::steady_clock::now()
                };
                continue;
            }
            if (event->mask & IN_MOVED_TO)
            {
                HandleMoveTo(events, event->cookie, path, isDirectory);
                continue;
            }
            if (event->mask & IN_CREATE)
            {
                QueueContent(events, FileEventKind::Created, path, isDirectory);
                if (isDirectory && m_options.Recursive)
                {
                    AddTree(path, true, &events);
                }
            }
            if (event->mask & IN_DELETE)
            {
                QueueContent(events, FileEventKind::Removed, path, isDirectory);
                if (isDirectory)
                {
                    RemoveSubtree(path);
                }
            }
            if (!isDirectory &&
                (event->mask & (IN_MODIFY | IN_CLOSE_WRITE | IN_ATTRIB)))
            {
                QueueContent(events, FileEventKind::Modified, path, false);
            }
            if (event->mask & IN_DELETE_SELF)
            {
                m_directories.erase(event->wd);
            }
        }
    }
}

void LFileWatcher::RootLost(std::vector<FileEvent>& events)
{
    auto expected = FileWatcherState::Active;
    if (m_state.compare_exchange_strong(
            expected,
            FileWatcherState::RootLost,
            std::memory_order_acq_rel))
    {
        events.push_back({FileEventKind::RootLost, m_root, {}, true});
    }
}

}
