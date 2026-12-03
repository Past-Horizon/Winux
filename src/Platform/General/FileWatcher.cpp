#include <Winux/Platform/General/FileWatcher.h>

#include <algorithm>
#include <utility>

namespace Winux::Platform::General::FileWatcher {

bool IsRequested(
    const Contracts::FileEventKinds kinds,
    const Contracts::FileEventKind kind) noexcept
{
    const auto mask = static_cast<unsigned>(kinds);
    const auto bit = 1u << static_cast<unsigned>(kind);
    return (mask & bit) != 0;
}

void AppendContent(
    std::vector<Contracts::FileEvent>& events,
    const Contracts::FileEventKinds kinds,
    const Contracts::FileEventKind kind,
    const std::filesystem::path& path,
    const std::optional<bool> isDirectory)
{
    if (IsRequested(kinds, kind))
    {
        events.push_back({kind, path, {}, isDirectory});
    }
}

void AppendRename(
    std::vector<Contracts::FileEvent>& events,
    const Contracts::FileEventKinds kinds,
    const std::filesystem::path& oldPath,
    const std::filesystem::path& newPath,
    const std::optional<bool> isDirectory)
{
    if (IsRequested(kinds, Contracts::FileEventKind::Renamed))
    {
        events.push_back({
            Contracts::FileEventKind::Renamed, newPath, oldPath, isDirectory
        });
        return;
    }

    AppendContent(events, kinds, Contracts::FileEventKind::Removed, oldPath, isDirectory);
    AppendContent(events, kinds, Contracts::FileEventKind::Created, newPath, isDirectory);
}

void Coalesce(std::vector<Contracts::FileEvent>& events)
{
    auto output = events.begin();
    for (auto current = events.begin(); current != events.end(); ++current)
    {
        if (output != events.begin())
        {
            const auto& previous = *(output - 1);
            if (previous.Kind == current->Kind && previous.Path == current->Path &&
                previous.OldPath == current->OldPath)
            {
                continue;
            }
        }
        if (output != current)
        {
            *output = std::move(*current);
        }
        ++output;
    }
    events.erase(output, events.end());
}

}
