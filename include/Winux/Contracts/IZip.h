#pragma once

#include <Winux/Core/Results.h>
#include <Winux/Core/Threading/BackgroundExecutor.h>
#include <Winux/Core/Threading/Cancellation.h>
#include <Winux/Core/Threading/Task.h>

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace Winux::Contracts {

enum class ZipCompression
{
    Store,
    Deflate
};

enum class ZipOverwrite
{
    Fail,
    Skip,
    Replace
};

struct ZipEntry
{
    std::string Name;
    std::uint64_t Size = 0;
    std::uint64_t CompressedSize = 0;
    bool IsDirectory = false;
};

struct ZipProgress
{
    double Fraction = 0.0;
};

struct ZipWriteOptions
{
    ZipCompression Compression = ZipCompression::Deflate;
    ZipOverwrite Overwrite = ZipOverwrite::Fail;
    bool IncludeRootDirectory = false;
    Core::Threading::CancellationToken Cancellation;
    std::function<void(const ZipProgress&)> OnProgress;
};

struct ZipExtractOptions
{
    ZipOverwrite Overwrite = ZipOverwrite::Fail;
    std::uint64_t MaxEntries = 100'000;
    std::uint64_t MaxTotalBytes = 8ull << 30;
    Core::Threading::CancellationToken Cancellation;
    std::function<void(const ZipProgress&)> OnProgress;
};

/*
    @summary
    Reads and writes ZIP archives.
*/
class IZip
{
public:
    virtual ~IZip() = default;

    /*
        @summary
        Lists the entries in an archive.
    */
    virtual Core::Result<std::vector<ZipEntry>> List(
        const std::filesystem::path& archive);

    /*
        @summary
        Reads one entry into memory subject to a byte limit.

        @param archive
        Source archive path.

        @param name
        UTF-8 entry name.

        @param maxBytes
        Maximum number of decompressed bytes to return.
    */
    virtual Core::Result<std::vector<std::byte>> ReadEntry(
        const std::filesystem::path& archive,
        std::string_view name,
        std::uint64_t maxBytes = 64ull << 20);

    /*
        @summary
        Compresses files and directories on a background executor.

        @returns
        A task whose value contains the ZIP operation result.
    */
    Core::Threading::Task<Core::Result<void>> CompressAsync(
        std::vector<std::filesystem::path> sources,
        std::filesystem::path archive,
        Core::Threading::BackgroundExecutor& executor,
        ZipWriteOptions options = {});

    /*
        @summary
        Extracts an archive on a background executor after validating its entries.

        @note
        Files completed before a failure or cancellation remain in the destination.

        @returns
        A task whose value contains the ZIP operation result.
    */
    Core::Threading::Task<Core::Result<void>> ExtractAsync(
        std::filesystem::path archive,
        std::filesystem::path destination,
        Core::Threading::BackgroundExecutor& executor,
        ZipExtractOptions options = {});
};

}
