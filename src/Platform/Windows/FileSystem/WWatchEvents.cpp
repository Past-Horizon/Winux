#include <Winux/Platform/Windows/FileSystem/WFileWatcher.h>
#include <chrono>
#include <cstddef>
#include <string>
#include <vector>
#include <Winux/Platform/General/FileWatcher.h>
#include <windows.h>

namespace Winux::Platform::Windows::FileSystem {

void WFileWatcher::QueueContent(
    std::vector<FileEvent>& events,
    const FileEventKind kind,
    const std::filesystem::path& path)
{
    General::FileWatcher::AppendContent(events, m_options.Kinds, kind, path);
}

void WFileWatcher::FlushRename(std::vector<FileEvent>& events)
{
    if (m_pendingRename &&
        std::chrono::steady_clock::now() - m_pendingRename->Time >=
            m_options.RenamePairWindow)
    {
        QueueContent(events, FileEventKind::Removed, m_pendingRename->Path);
        m_pendingRename.reset();
    }
}

void WFileWatcher::ParseEvents(const std::vector<std::byte>& buffer, std::vector<FileEvent>& events)
{
    std::size_t offset = 0;
    while (offset + offsetof(FILE_NOTIFY_INFORMATION, FileName) <= buffer.size())
    {
        const auto* entry = reinterpret_cast<const FILE_NOTIFY_INFORMATION*>(
            buffer.data() + offset);
        const std::size_t headerSize = offsetof(FILE_NOTIFY_INFORMATION, FileName);
        if (entry->FileNameLength % sizeof(wchar_t) != 0 ||
            entry->FileNameLength > buffer.size() - offset - headerSize)
        {
            return;
        }
        const std::wstring name(
            entry->FileName,
            entry->FileNameLength / sizeof(wchar_t));
        const std::filesystem::path path = m_root / name;
        switch (entry->Action)
        {
        case FILE_ACTION_ADDED:
            if (m_pendingRename)
            {
                QueueContent(events, FileEventKind::Removed, m_pendingRename->Path);
                m_pendingRename.reset();
            }
            QueueContent(events, FileEventKind::Created, path);
            break;
        case FILE_ACTION_REMOVED:
            if (m_pendingRename)
            {
                QueueContent(events, FileEventKind::Removed, m_pendingRename->Path);
                m_pendingRename.reset();
            }
            QueueContent(events, FileEventKind::Removed, path);
            break;
        case FILE_ACTION_MODIFIED:
            if (m_pendingRename)
            {
                QueueContent(events, FileEventKind::Removed, m_pendingRename->Path);
                m_pendingRename.reset();
            }
            if (!IsDirectory(path))
            {
                QueueContent(events, FileEventKind::Modified, path);
            }
            break;
        case FILE_ACTION_RENAMED_OLD_NAME:
            if (m_pendingRename)
            {
                QueueContent(events, FileEventKind::Removed, m_pendingRename->Path);
            }
            m_pendingRename = PendingRename{path, std::chrono::steady_clock::now()};
            break;
        case FILE_ACTION_RENAMED_NEW_NAME:
            if (!m_pendingRename)
            {
                QueueContent(events, FileEventKind::Created, path);
            }
            else
            {
                const auto oldPath = m_pendingRename->Path;
                m_pendingRename.reset();
                General::FileWatcher::AppendRename(
                    events, m_options.Kinds, oldPath, path);
            }
            break;
        default:
            break;
        }

        if (entry->NextEntryOffset == 0)
        {
            return;
        }
        if (entry->NextEntryOffset > buffer.size() - offset ||
            entry->NextEntryOffset < headerSize ||
            entry->NextEntryOffset % alignof(DWORD) != 0)
        {
            return;
        }
        offset += entry->NextEntryOffset;
    }
}

void WFileWatcher::AddOverflow(std::vector<FileEvent>& events)
{
    if (events.empty() || events.back().Kind != FileEventKind::Overflow)
    {
        events.push_back({FileEventKind::Overflow, {}, {}, std::nullopt});
    }
}

bool WFileWatcher::IsDirectory(const std::filesystem::path& path)
{
    const DWORD attributes = GetFileAttributesW(path.c_str());
    return attributes != INVALID_FILE_ATTRIBUTES &&
        (attributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
}

void WFileWatcher::ParseParentEvents(
    const std::vector<std::byte>& buffer,
    std::vector<FileEvent>& events)
{
    const std::wstring rootName = m_root.filename().wstring();
    std::size_t offset = 0;
    const std::size_t headerSize = offsetof(FILE_NOTIFY_INFORMATION, FileName);
    while (offset + headerSize <= buffer.size())
    {
        const auto* entry = reinterpret_cast<const FILE_NOTIFY_INFORMATION*>(
            buffer.data() + offset);
        if (entry->FileNameLength % sizeof(wchar_t) != 0 ||
            entry->FileNameLength > buffer.size() - offset - headerSize)
        {
            return;
        }
        const std::wstring name(
            entry->FileName, entry->FileNameLength / sizeof(wchar_t));
        if ((entry->Action == FILE_ACTION_REMOVED ||
             entry->Action == FILE_ACTION_RENAMED_OLD_NAME) &&
            CompareStringOrdinal(
                name.c_str(), -1, rootName.c_str(), -1, TRUE) == CSTR_EQUAL)
        {
            ReportRootLost(events);
            return;
        }
        if (entry->NextEntryOffset == 0)
        {
            return;
        }
        if (entry->NextEntryOffset < headerSize ||
            entry->NextEntryOffset > buffer.size() - offset ||
            entry->NextEntryOffset % alignof(DWORD) != 0)
        {
            return;
        }
        offset += entry->NextEntryOffset;
    }
}

void WFileWatcher::ReportRootLost(std::vector<FileEvent>& events)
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
