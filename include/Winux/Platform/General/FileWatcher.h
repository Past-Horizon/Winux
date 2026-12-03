#pragma once

#include <Winux/Contracts/IFileWatcher.h>

#include <optional>
#include <vector>

namespace Winux::Platform::General::FileWatcher {

bool IsRequested(
    Contracts::FileEventKinds kinds,
    Contracts::FileEventKind kind) noexcept;

void AppendContent(
    std::vector<Contracts::FileEvent>& events,
    Contracts::FileEventKinds kinds,
    Contracts::FileEventKind kind,
    const std::filesystem::path& path,
    std::optional<bool> isDirectory = std::nullopt);

void AppendRename(
    std::vector<Contracts::FileEvent>& events,
    Contracts::FileEventKinds kinds,
    const std::filesystem::path& oldPath,
    const std::filesystem::path& newPath,
    std::optional<bool> isDirectory = std::nullopt);

void Coalesce(std::vector<Contracts::FileEvent>& events);

}
