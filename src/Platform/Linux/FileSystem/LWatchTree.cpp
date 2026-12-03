#include <Winux/Platform/Linux/FileSystem/LFileWatcher.h>
#include <algorithm>
#include <filesystem>
#include <string>
#include <sys/inotify.h>
#include <vector>
#include <Winux/Platform/General/FileWatcher.h>

namespace {

constexpr std::size_t MaximumSyntheticEvents = 10000;

bool IsWithin(
    const std::filesystem::path& path,
    const std::filesystem::path& parent)
{
    auto pathPart = path.begin();
    auto parentPart = parent.begin();
    for (; parentPart != parent.end(); ++parentPart, ++pathPart)
    {
        if (pathPart == path.end() || *pathPart != *parentPart)
        {
            return false;
        }
    }
    return true;
}

}

namespace Winux::Platform::Linux::FileSystem {

bool LFileWatcher::Initialize()
{
    if (!AddWatch(m_root))
    {
        return false;
    }
    m_rootWatch = FindWatch(m_root);
    if (m_options.Recursive)
    {
        AddTree(m_root, false, nullptr);
    }
    return true;
}

bool LFileWatcher::HasCompleteCoverage() const
{
    std::lock_guard<std::mutex> lock(m_coverageMutex);
    return m_coverage.Complete;
}

std::string LFileWatcher::CoverageFailureMessage() const
{
    std::lock_guard<std::mutex> lock(m_coverageMutex);
    std::string message = "Unable to establish complete recursive watch coverage";
    const std::size_t limit = std::min<std::size_t>(m_coverage.Skipped.size(), 4);
    for (std::size_t index = 0; index < limit; ++index)
    {
        message += "; " + m_coverage.Skipped[index].Path.string() + ": " +
            m_coverage.Skipped[index].Reason;
    }
    return message;
}

int LFileWatcher::FindWatch(const std::filesystem::path& path) const
{
    for (const auto& [descriptor, watchedPath] : m_directories)
    {
        if (watchedPath == path)
        {
            return descriptor;
        }
    }
    return -1;
}

bool LFileWatcher::AddWatch(const std::filesystem::path& path)
{
    std::uint32_t mask =
        IN_DELETE_SELF | IN_MOVE_SELF | IN_IGNORED | IN_ONLYDIR | IN_DONT_FOLLOW;
    const bool watchNames = m_options.Recursive ||
        General::FileWatcher::IsRequested(m_options.Kinds, FileEventKind::Created) ||
        General::FileWatcher::IsRequested(m_options.Kinds, FileEventKind::Removed) ||
        General::FileWatcher::IsRequested(m_options.Kinds, FileEventKind::Renamed);
    if (watchNames)
    {
        mask |= IN_CREATE | IN_DELETE | IN_MOVED_FROM | IN_MOVED_TO;
    }
    if (General::FileWatcher::IsRequested(
            m_options.Kinds, FileEventKind::Modified))
    {
        mask |= IN_MODIFY | IN_CLOSE_WRITE | IN_ATTRIB;
    }
    const int descriptor = inotify_add_watch(m_descriptor, path.c_str(), mask);
    if (descriptor == -1)
    {
        return false;
    }
    m_directories[descriptor] = path;
    return true;
}

void LFileWatcher::AddSkipped(const std::filesystem::path& path, const std::string& reason)
{
    std::lock_guard<std::mutex> lock(m_coverageMutex);
    m_coverage.Complete = false;
    m_coverage.Skipped.push_back({path, reason});
}

void LFileWatcher::AddTree(
    const std::filesystem::path& directory,
    const bool synthesize,
    std::vector<FileEvent>* events)
{
    if (!AddWatch(directory))
    {
        const int error = errno;
        AddSkipped(directory, ErrnoMessage("inotify_add_watch", error));
        if (synthesize && events)
        {
            events->push_back({FileEventKind::Overflow, {}, {}, std::nullopt});
        }
        return;
    }

    std::error_code error;
    std::filesystem::directory_iterator iterator(directory, error);
    if (error)
    {
        AddSkipped(directory, error.message());
        if (synthesize && events)
        {
            events->push_back({FileEventKind::Overflow, {}, {}, std::nullopt});
        }
        return;
    }

    for (const auto& entry : iterator)
    {
        if (synthesize && events &&
            events->size() > MaximumSyntheticEvents)
        {
            return;
        }
        const auto path = entry.path();
        std::error_code statusError;
        const auto status = entry.symlink_status(statusError);
        if (statusError)
        {
            AddSkipped(path, statusError.message());
            if (synthesize && events &&
                (events->empty() ||
                 events->back().Kind != FileEventKind::Overflow))
            {
                events->push_back({
                    FileEventKind::Overflow, {}, {}, std::nullopt
                });
            }
            continue;
        }
        const bool isDirectory = std::filesystem::is_directory(status);
        if (synthesize && events)
        {
            if (events->size() >= MaximumSyntheticEvents)
            {
                if (events->empty() ||
                    events->back().Kind != FileEventKind::Overflow)
                {
                    events->push_back({
                        FileEventKind::Overflow, {}, {}, std::nullopt
                    });
                }
                return;
            }
            events->push_back({
                FileEventKind::Created, path, {}, isDirectory
            });
        }
        if (m_options.Recursive && isDirectory)
        {
            AddTree(path, synthesize, events);
        }
    }
}

void LFileWatcher::RemoveSubtree(const std::filesystem::path& directory)
{
    for (auto iterator = m_directories.begin(); iterator != m_directories.end();)
    {
        if (IsWithin(iterator->second, directory))
        {
            inotify_rm_watch(m_descriptor, iterator->first);
            iterator = m_directories.erase(iterator);
        }
        else
        {
            ++iterator;
        }
    }
}

void LFileWatcher::RenameSubtree(
    const std::filesystem::path& oldPath,
    const std::filesystem::path& newPath)
{
    for (auto& [descriptor, path] : m_directories)
    {
        (void)descriptor;
        if (IsWithin(path, oldPath))
        {
            path = (newPath / path.lexically_relative(oldPath)).lexically_normal();
        }
    }
}

void LFileWatcher::RebuildWatches(std::vector<FileEvent>& events)
{
    AddTree(m_root, false, nullptr);
    for (auto iterator = m_directories.begin(); iterator != m_directories.end();)
    {
        std::error_code error;
        if (!IsWithin(iterator->second, m_root) ||
            !std::filesystem::is_directory(iterator->second, error) ||
            error)
        {
            inotify_rm_watch(m_descriptor, iterator->first);
            iterator = m_directories.erase(iterator);
        }
        else
        {
            ++iterator;
        }
    }
    events.push_back({FileEventKind::Overflow, {}, {}, std::nullopt});
}

}
