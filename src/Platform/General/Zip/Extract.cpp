#include <Winux/Contracts/IZip.h>
#include <Winux/Utils/Logger.h>

#include <mz.h>
#include <mz_strm.h>
#include <mz_strm_os.h>
#include <mz_zip.h>
#include <mz_zip_rw.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cctype>
#include <cstring>
#include <memory>
#include <set>
#include <string_view>

namespace Winux::Contracts {

static std::string Utf8(const std::filesystem::path& path)
{
    const auto value = path.generic_u8string();
    return {value.begin(), value.end()};
}

static std::string ZipError(const char* operation, int32_t code)
{
    return std::string(operation) + " (minizip-ng error " + std::to_string(code) + ")";
}

static void DeleteReader(void* handle)
{
    mz_zip_reader_delete(&handle);
}

static void DeleteStream(void* stream)
{
    mz_stream_os_delete(&stream);
}

static std::string TempName()
{
    static std::atomic<std::uint64_t> sequence{0};
    return std::to_string(sequence.fetch_add(1));
}

static Core::Result<std::string> SafeName(const char* raw, bool& directory)
{
    using Result = Core::Result<std::string>;
    if (!raw || !*raw || raw[0] == '/' || std::strchr(raw, '\\'))
    {
        return Result::Failure("ZIP archive contains an unsafe entry path.");
    }

    std::string name(raw);
    directory = name.back() == '/';
    if (directory)
    {
        name.pop_back();
    }
    for (std::size_t start = 0; start < name.size();)
    {
        const auto end = name.find('/', start);
        const auto part = std::string_view(name).substr(
            start,
            (end == std::string::npos ? name.size() : end) - start);
        if (part.empty() || part == "." || part == ".."
            || part.find(':') != std::string_view::npos
            || part.back() == '.' || part.back() == ' ')
        {
            return Result::Failure("ZIP archive contains an unsafe entry path.");
        }

        std::string stem(part);
        const auto dot = stem.find('.');
        if (dot != std::string::npos)
        {
            stem.resize(dot);
        }
        std::transform(stem.begin(), stem.end(), stem.begin(),
            [](unsigned char ch) { return static_cast<char>(std::toupper(ch)); });
        const bool numberedDevice = stem.size() == 4
            && (stem.starts_with("COM") || stem.starts_with("LPT"))
            && stem[3] >= '1' && stem[3] <= '9';
        if (stem == "CON" || stem == "NUL" || stem == "PRN" || stem == "AUX" || numberedDevice)
        {
            return Result::Failure("ZIP archive contains a reserved filename.");
        }
        if (end == std::string::npos)
        {
            break;
        }
        start = end + 1;
    }
    if (name.empty())
    {
        return Result::Failure("ZIP archive contains an unsafe entry path.");
    }
    return Result::Success(std::move(name));
}

static std::string EntryKey(std::string_view name)
{
    std::string key(name);
    std::transform(key.begin(), key.end(), key.begin(),
        [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
    return key;
}

static Core::Result<void> CheckNoLinks(
    const std::filesystem::path& root,
    std::filesystem::path path)
{
    for (;;)
    {
        std::error_code error;
        const auto state = std::filesystem::symlink_status(path, error);
        if (!error && std::filesystem::is_symlink(state))
        {
            return Core::Result<void>::Failure(
                "Refusing to extract through a symbolic link: " + path.string());
        }
        if (error && error != std::errc::no_such_file_or_directory)
        {
            return Core::Result<void>::Failure(
                "Unable to inspect extraction path: " + error.message());
        }
        if (path == root)
        {
            return Core::Result<void>::Success();
        }
        path = path.parent_path();
        if (path.empty() || path == path.root_path())
        {
            return Core::Result<void>::Failure("ZIP entry escaped the extraction directory.");
        }
    }
}

struct RemovePath
{
    std::filesystem::path path;

    ~RemovePath()
    {
        if (path.empty())
        {
            return;
        }
        std::error_code error;
        std::filesystem::remove_all(path, error);
        if (error)
        {
            Logger::Log(Logger::Level::Warn, "Unable to remove temporary ZIP path: ", error.message());
        }
    }
};

static Core::Result<void> Commit(
    const std::filesystem::path& temporary,
    const std::filesystem::path& target,
    bool replace)
{
    std::error_code error;
    const auto state = std::filesystem::symlink_status(target, error);
    const bool exists = !error && std::filesystem::exists(state);
    if (error && error != std::errc::no_such_file_or_directory)
    {
        return Core::Result<void>::Failure("Unable to inspect commit target: " + error.message());
    }
    if (!replace || !exists)
    {
        std::filesystem::rename(temporary, target, error);
        if (error)
        {
            return Core::Result<void>::Failure("Unable to commit file: " + error.message());
        }
        return Core::Result<void>::Success();
    }

    auto backup = target;
    backup += ".winux-backup-" + TempName();
    std::filesystem::rename(target, backup, error);
    if (error)
    {
        return Core::Result<void>::Failure("Unable to preserve replaced file: " + error.message());
    }
    std::filesystem::rename(temporary, target, error);
    if (error)
    {
        const auto message = error.message();
        std::filesystem::rename(backup, target, error);
        if (error)
        {
            return Core::Result<void>::Failure(
                "Unable to commit replacement (" + message + ") or restore original file: " + error.message());
        }
        return Core::Result<void>::Failure("Unable to commit replacement: " + message);
    }
    std::filesystem::remove(backup, error);
    if (error)
    {
        return Core::Result<void>::Failure("Unable to remove replaced file backup: " + error.message());
    }
    return Core::Result<void>::Success();
}

struct EntryWrite
{
    void* stream;
    const Core::Threading::CancellationToken* cancellation;
    std::uint64_t* total;
    std::uint64_t limit;
    std::uint64_t written = 0;
    bool exceeded = false;
    bool canceled = false;
};

static int32_t WriteEntry(void* context, const void* bytes, int32_t length)
{
    auto& output = *static_cast<EntryWrite*>(context);
    if (output.cancellation->IsCancellationRequested())
    {
        output.canceled = true;
        return 0;
    }
    if (length < 0 || output.written > output.limit - *output.total
        || static_cast<std::uint64_t>(length) > output.limit - *output.total - output.written)
    {
        output.exceeded = true;
        return 0;
    }
    const auto result = mz_stream_write(output.stream, bytes, length);
    if (result > 0)
    {
        output.written += static_cast<std::uint64_t>(result);
    }
    return result;
}

Core::Result<std::vector<ZipEntry>> IZip::List(const std::filesystem::path& archive)
{
    using Result = Core::Result<std::vector<ZipEntry>>;
    std::unique_ptr<void, decltype(&DeleteReader)> reader(mz_zip_reader_create(), &DeleteReader);
    if (!reader)
    {
        return Result::Failure("Unable to create ZIP reader.");
    }

    const auto path = Utf8(archive);
    auto status = mz_zip_reader_open_file(reader.get(), path.c_str());
    if (status != MZ_OK)
    {
        return Result::Failure(ZipError("Unable to open ZIP archive", status));
    }

    std::vector<ZipEntry> entries;
    for (status = mz_zip_reader_goto_first_entry(reader.get());
         status == MZ_OK;
         status = mz_zip_reader_goto_next_entry(reader.get()))
    {
        mz_zip_file* file = nullptr;
        if (mz_zip_reader_entry_get_info(reader.get(), &file) != MZ_OK || !file || !file->filename)
        {
            return Result::Failure("Unable to read ZIP entry metadata.");
        }
        if (file->uncompressed_size < 0 || file->compressed_size < 0)
        {
            return Result::Failure("ZIP entry has an invalid size.");
        }

        const auto length = std::char_traits<char>::length(file->filename);
        entries.push_back({
            file->filename,
            static_cast<std::uint64_t>(file->uncompressed_size),
            static_cast<std::uint64_t>(file->compressed_size),
            length && file->filename[length - 1] == '/'});
    }
    if (status != MZ_END_OF_LIST)
    {
        return Result::Failure(ZipError("Unable to list ZIP entries", status));
    }
    return Result::Success(std::move(entries));
}

Core::Result<std::vector<std::byte>> IZip::ReadEntry(
    const std::filesystem::path& archive,
    std::string_view name,
    std::uint64_t maxBytes)
{
    using Result = Core::Result<std::vector<std::byte>>;
    if (name.empty() || name.find('\0') != std::string_view::npos)
    {
        return Result::Failure("A non-empty UTF-8 entry name is required.");
    }

    std::unique_ptr<void, decltype(&DeleteReader)> reader(mz_zip_reader_create(), &DeleteReader);
    if (!reader)
    {
        return Result::Failure("Unable to create ZIP reader.");
    }
    const auto path = Utf8(archive);
    auto status = mz_zip_reader_open_file(reader.get(), path.c_str());
    const std::string entry(name);
    if (status == MZ_OK)
    {
        status = mz_zip_reader_locate_entry(reader.get(), entry.c_str(), 0);
    }
    if (status != MZ_OK)
    {
        return Result::Failure(ZipError("Unable to locate ZIP entry", status));
    }

    mz_zip_file* info = nullptr;
    status = mz_zip_reader_entry_get_info(reader.get(), &info);
    if (status != MZ_OK || !info)
    {
        return Result::Failure("Unable to read ZIP entry metadata.");
    }
    if (info->uncompressed_size < 0)
    {
        return Result::Failure("ZIP entry has an invalid size.");
    }

    status = mz_zip_reader_entry_open(reader.get());
    if (status != MZ_OK)
    {
        return Result::Failure(ZipError("Unable to open ZIP entry", status));
    }
    std::vector<std::byte> bytes;
    std::array<std::byte, 64 * 1024> buffer{};
    for (;;)
    {
        const auto count = mz_zip_reader_entry_read(reader.get(), buffer.data(), buffer.size());
        if (count < 0)
        {
            return Result::Failure(ZipError("Unable to read ZIP entry", count));
        }
        if (count == 0)
        {
            break;
        }
        if (static_cast<std::uint64_t>(count) > maxBytes - bytes.size())
        {
            return Result::Failure("ZIP entry exceeds the requested byte limit.");
        }
        bytes.insert(bytes.end(), buffer.begin(), buffer.begin() + count);
    }

    status = mz_zip_reader_entry_close(reader.get());
    if (status != MZ_OK)
    {
        return Result::Failure(ZipError("ZIP entry verification failed", status));
    }
    return Result::Success(std::move(bytes));
}

Core::Threading::Task<Core::Result<void>> IZip::ExtractAsync(
    std::filesystem::path archivePath,
    std::filesystem::path destination,
    Core::Threading::BackgroundExecutor& executor,
    ZipExtractOptions options)
{
    return executor.SubmitTask(
        [archivePath = std::move(archivePath),
         destination = std::move(destination),
         options = std::move(options)]() mutable -> Core::Result<void>
        {
            std::unique_ptr<void, decltype(&DeleteReader)> reader(
                mz_zip_reader_create(), &DeleteReader);
            if (!reader)
            {
                return Core::Result<void>::Failure("Unable to create ZIP reader.");
            }
            auto status = mz_zip_reader_open_file(reader.get(), Utf8(archivePath).c_str());
            if (status != MZ_OK)
            {
                return Core::Result<void>::Failure(ZipError("Unable to open ZIP archive", status));
            }

            struct Entry
            {
                std::string name;
                std::filesystem::path path;
                std::uint32_t mode;
                bool directory;
            };
            std::vector<Entry> entries;
            std::set<std::string> names;
            std::set<std::string> files;
            std::uint64_t declaredTotal = 0;
            for (status = mz_zip_reader_goto_first_entry(reader.get());
                 status == MZ_OK;
                 status = mz_zip_reader_goto_next_entry(reader.get()))
            {
                mz_zip_file* info = nullptr;
                if (mz_zip_reader_entry_get_info(reader.get(), &info) != MZ_OK || !info)
                {
                    return Core::Result<void>::Failure("Unable to read ZIP entry metadata.");
                }

                bool directory = false;
                auto safe = SafeName(info->filename, directory);
                if (safe.Failed())
                {
                    return Core::Result<void>::Failure(safe.Message());
                }
                auto name = std::move(safe).Value();
                if (std::char_traits<char>::length(info->filename) != info->filename_size)
                {
                    return Core::Result<void>::Failure("ZIP entry name contains a null character.");
                }

                const auto mode = MZ_HOST_SYSTEM(info->version_madeby) == MZ_HOST_SYSTEM_UNIX
                    ? info->external_fa >> 16
                    : 0;
                const auto type = mode & 0170000;
                if (type == 0120000)
                {
                    return Core::Result<void>::Failure("ZIP archive contains a symbolic link.");
                }
                if (type && type != 0100000 && type != 0040000)
                {
                    return Core::Result<void>::Failure("ZIP archive contains a special file.");
                }
                directory |= type == 0040000;

                const auto key = EntryKey(name);
                if (!names.insert(key).second)
                {
                    return Core::Result<void>::Failure("ZIP archive contains duplicate paths.");
                }
                if (!directory)
                {
                    files.insert(key);
                }
                if (entries.size() >= options.MaxEntries || info->uncompressed_size < 0)
                {
                    return Core::Result<void>::Failure("ZIP archive exceeds limits or has invalid sizes.");
                }
                if (!directory && static_cast<std::uint64_t>(info->uncompressed_size)
                    <= UINT64_MAX - declaredTotal)
                {
                    declaredTotal += static_cast<std::uint64_t>(info->uncompressed_size);
                }
                else if (!directory)
                {
                    declaredTotal = UINT64_MAX;
                }

                entries.push_back({
                    name,
                    std::filesystem::path(std::u8string(name.begin(), name.end())),
                    mode,
                    directory});
            }
            if (status != MZ_END_OF_LIST)
            {
                return Core::Result<void>::Failure(ZipError("Unable to validate ZIP archive", status));
            }

            for (const auto& entry : entries)
            {
                const auto key = EntryKey(entry.name);
                auto separator = key.find('/');
                while (separator != std::string::npos)
                {
                    if (files.contains(key.substr(0, separator)))
                    {
                        return Core::Result<void>::Failure(
                            "ZIP file conflicts with a nested entry: " + entry.name);
                    }
                    separator = key.find('/', separator + 1);
                }
            }

            std::error_code error;
            destination = std::filesystem::absolute(destination, error).lexically_normal();
            if (error)
            {
                return Core::Result<void>::Failure("Unable to resolve extraction directory: " + error.message());
            }
            auto checked = CheckNoLinks(destination, destination);
            if (checked.Failed())
            {
                return checked;
            }
            std::filesystem::create_directories(destination, error);
            if (error)
            {
                return Core::Result<void>::Failure("Unable to create extraction directory: " + error.message());
            }

            std::filesystem::path staging;
            for (;;)
            {
                staging = destination / (".winux-extract-" + TempName());
                const auto key = EntryKey(Utf8(staging.filename()));
                const auto collides = std::any_of(entries.begin(), entries.end(), [&](const Entry& entry)
                {
                    const auto name = EntryKey(entry.name);
                    return name == key || name.starts_with(key + "/");
                });
                if (collides)
                {
                    continue;
                }
                if (std::filesystem::create_directory(staging, error))
                {
                    break;
                }
                if (error)
                {
                    return Core::Result<void>::Failure("Unable to create extraction staging directory: " + error.message());
                }
            }
            RemovePath cleanup{staging};
            std::uint64_t actualTotal = 0;

            for (const auto& entry : entries)
            {
                if (options.Cancellation.IsCancellationRequested())
                {
                    return Core::Result<void>::Failure("ZIP extraction canceled.");
                }
                const auto target = destination / entry.path;
                checked = CheckNoLinks(destination, target.parent_path());
                if (checked.Failed())
                {
                    return checked;
                }
                if (entry.directory)
                {
                    checked = CheckNoLinks(destination, target);
                    if (checked.Failed())
                    {
                        return checked;
                    }
                    std::filesystem::create_directories(target, error);
                    if (error)
                    {
                        return Core::Result<void>::Failure("Unable to create extracted directory: " + error.message());
                    }
                    continue;
                }

                std::filesystem::create_directories(target.parent_path(), error);
                if (error)
                {
                    return Core::Result<void>::Failure("Unable to create extraction directory: " + error.message());
                }
                checked = CheckNoLinks(destination, target.parent_path());
                if (checked.Failed())
                {
                    return checked;
                }
                const auto old = std::filesystem::symlink_status(target, error);
                if (!error && std::filesystem::is_symlink(old))
                {
                    return Core::Result<void>::Failure("Refusing to overwrite an extraction symlink.");
                }
                const bool exists = !error && std::filesystem::exists(old);
                if (error && error != std::errc::no_such_file_or_directory)
                {
                    return Core::Result<void>::Failure("Unable to inspect extraction target: " + error.message());
                }
                error.clear();
                if (exists && options.Overwrite == ZipOverwrite::Skip)
                {
                    continue;
                }
                if (exists && (options.Overwrite == ZipOverwrite::Fail || std::filesystem::is_directory(old)))
                {
                    return Core::Result<void>::Failure("Extraction target already exists: " + target.string());
                }

                const auto staged = staging / entry.path;
                std::filesystem::create_directories(staged.parent_path(), error);
                if (error)
                {
                    return Core::Result<void>::Failure("Unable to create staging directory: " + error.message());
                }
                status = mz_zip_reader_locate_entry(reader.get(), entry.name.c_str(), 0);
                if (status != MZ_OK)
                {
                    return Core::Result<void>::Failure(ZipError("Unable to locate ZIP entry", status));
                }

                std::unique_ptr<void, decltype(&DeleteStream)> stream(
                    mz_stream_os_create(), &DeleteStream);
                if (!stream)
                {
                    return Core::Result<void>::Failure("Unable to create extraction stream.");
                }
                status = mz_stream_os_open(stream.get(), Utf8(staged).c_str(), MZ_OPEN_MODE_CREATE);
                if (status != MZ_OK)
                {
                    return Core::Result<void>::Failure(ZipError("Unable to create extracted file", status));
                }
                EntryWrite output{
                    stream.get(),
                    &options.Cancellation,
                    &actualTotal,
                    options.MaxTotalBytes};
                status = mz_zip_reader_entry_save(reader.get(), &output, &WriteEntry);
                const auto closeStatus = mz_stream_close(stream.get());
                if (output.exceeded)
                {
                    return Core::Result<void>::Failure("ZIP archive exceeds the decompressed size limit.");
                }
                if (output.canceled)
                {
                    return Core::Result<void>::Failure("ZIP extraction canceled.");
                }
                if (status != MZ_OK)
                {
                    return Core::Result<void>::Failure(
                        ZipError("Unable to extract or verify ZIP entry", status));
                }
                if (closeStatus != MZ_OK)
                {
                    return Core::Result<void>::Failure(ZipError("Unable to finish extracted file", closeStatus));
                }
                actualTotal += output.written;
                if (options.OnProgress)
                {
                    options.OnProgress({declaredTotal
                        ? std::min(1.0, double(actualTotal) / declaredTotal)
                        : 1.0});
                }

                auto permissions = std::filesystem::perms::owner_read
                    | std::filesystem::perms::owner_write
                    | std::filesystem::perms::group_read
                    | std::filesystem::perms::others_read;
                if (entry.mode & 0100) permissions |= std::filesystem::perms::owner_exec;
                if (entry.mode & 0010) permissions |= std::filesystem::perms::group_exec;
                if (entry.mode & 0001) permissions |= std::filesystem::perms::others_exec;
                std::filesystem::permissions(
                    staged, permissions, std::filesystem::perm_options::replace, error);
                if (error)
                {
                    return Core::Result<void>::Failure(
                        "Unable to preserve executable permissions: " + error.message());
                }

                auto committed = Commit(staged, target, options.Overwrite == ZipOverwrite::Replace);
                if (committed.Failed())
                {
                    return committed;
                }
            }

            if (options.OnProgress)
            {
                options.OnProgress({1.0});
            }
            std::filesystem::remove_all(staging, error);
            if (error)
            {
                return Core::Result<void>::Failure(
                    "Unable to remove extraction staging directory: " + error.message());
            }
            cleanup.path.clear();
            return Core::Result<void>::Success();
        });
}

}
