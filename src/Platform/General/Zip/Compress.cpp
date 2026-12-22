#include <Winux/Contracts/IZip.h>
#include <Winux/Utils/Logger.h>

#include <mz.h>
#include <mz_strm.h>
#include <mz_zip.h>
#include <mz_zip_rw.h>

#include <algorithm>
#include <atomic>
#include <memory>
#include <set>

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

static void DeleteWriter(void* handle)
{
    mz_zip_writer_delete(&handle);
}

static std::string TempName()
{
    static std::atomic<std::uint64_t> sequence{0};
    return std::to_string(sequence.fetch_add(1));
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

struct Progress
{
    const Core::Threading::CancellationToken* cancellation;
    std::uint64_t total = 0;
    std::uint64_t completed = 0;
    std::uint64_t current = 0;
    std::string name;
};

static int32_t ReportProgress(void*, void* context, mz_zip_file* file, int64_t position)
{
    auto& progress = *static_cast<Progress*>(context);
    if (file && file->filename && progress.name != file->filename)
    {
        progress.completed += progress.current;
        progress.current = 0;
        progress.name = file->filename;
    }
    progress.current = position > 0 ? static_cast<std::uint64_t>(position) : 0;
    return progress.cancellation->IsCancellationRequested() ? MZ_INTERNAL_ERROR : MZ_OK;
}

Core::Threading::Task<Core::Result<void>> IZip::CompressAsync(
    std::vector<std::filesystem::path> sources,
    std::filesystem::path archivePath,
    Core::Threading::BackgroundExecutor& executor,
    ZipWriteOptions options)
{
    return executor.SubmitTask(
        [sources = std::move(sources),
         archivePath = std::move(archivePath),
         options = std::move(options)]() mutable -> Core::Result<void>
        {
            if (sources.empty() || options.Overwrite == ZipOverwrite::Skip)
            {
                return Core::Result<void>::Failure("Invalid ZIP compression request.");
            }
            if (options.Cancellation.IsCancellationRequested())
            {
                return Core::Result<void>::Failure("ZIP compression canceled.");
            }

            std::error_code error;
            const auto output = std::filesystem::absolute(archivePath, error).lexically_normal();
            if (error)
            {
                return Core::Result<void>::Failure("Unable to resolve archive path: " + error.message());
            }
            if (std::filesystem::exists(output, error) && options.Overwrite == ZipOverwrite::Fail)
            {
                return Core::Result<void>::Failure("Archive already exists: " + output.string());
            }
            if (error)
            {
                return Core::Result<void>::Failure("Unable to inspect archive path: " + error.message());
            }

            struct Entry
            {
                std::filesystem::path path;
                std::string name;
                std::uint64_t size;
            };
            std::vector<Entry> entries;
            const auto add = [&](const std::filesystem::path& path,
                                 const std::filesystem::path& relative,
                                 bool directory) -> Core::Result<void>
            {
                const auto absolute = std::filesystem::absolute(path, error).lexically_normal();
                if (error)
                {
                    return Core::Result<void>::Failure("Unable to resolve ZIP source: " + error.message());
                }
                if (absolute == output)
                {
                    return Core::Result<void>::Success();
                }

                auto name = Utf8(relative);
                if (directory)
                {
                    name.push_back('/');
                }
                if (name.empty())
                {
                    return Core::Result<void>::Failure("ZIP entry name cannot be empty.");
                }
                const auto size = directory ? 0 : std::filesystem::file_size(path, error);
                if (error)
                {
                    return Core::Result<void>::Failure("Unable to read source file size: " + error.message());
                }
                entries.push_back({path, std::move(name), size});
                return Core::Result<void>::Success();
            };

            for (const auto& source : sources)
            {
                const auto state = std::filesystem::symlink_status(source, error);
                if (error)
                {
                    return Core::Result<void>::Failure("Unable to inspect ZIP source: " + error.message());
                }
                if (std::filesystem::is_symlink(state))
                {
                    Logger::Log(Logger::Level::Warn, "Skipping ZIP source symlink: ", source.string());
                    continue;
                }
                if (std::filesystem::is_regular_file(state))
                {
                    auto result = add(source, source.filename(), false);
                    if (result.Failed())
                    {
                        return result;
                    }
                    continue;
                }
                if (!std::filesystem::is_directory(state))
                {
                    return Core::Result<void>::Failure("ZIP source is not a regular file or directory.");
                }
                if (options.IncludeRootDirectory)
                {
                    auto result = add(source, source.filename(), true);
                    if (result.Failed())
                    {
                        return result;
                    }
                }

                std::filesystem::recursive_directory_iterator it(source, error), end;
                if (error)
                {
                    return Core::Result<void>::Failure("Unable to enumerate ZIP source: " + error.message());
                }
                while (it != end)
                {
                    const auto path = it->path();
                    const auto item = it->symlink_status(error);
                    if (error)
                    {
                        return Core::Result<void>::Failure("Unable to inspect ZIP source: " + error.message());
                    }
                    if (std::filesystem::is_symlink(item))
                    {
                        Logger::Log(Logger::Level::Warn, "Skipping ZIP source symlink: ", path.string());
                        it.disable_recursion_pending();
                    }
                    else
                    {
                        const bool directory = std::filesystem::is_directory(item);
                        if (!directory && !std::filesystem::is_regular_file(item))
                        {
                            return Core::Result<void>::Failure("ZIP source contains a special file.");
                        }
                        auto relative = path.lexically_relative(source);
                        if (options.IncludeRootDirectory)
                        {
                            relative = source.filename() / relative;
                        }
                        auto result = add(path, relative, directory);
                        if (result.Failed())
                        {
                            return result;
                        }
                    }
                    it.increment(error);
                    if (error)
                    {
                        return Core::Result<void>::Failure("Unable to enumerate ZIP source: " + error.message());
                    }
                }
            }

            std::sort(entries.begin(), entries.end(),
                [](const Entry& left, const Entry& right) { return left.name < right.name; });
            Progress progress{&options.Cancellation};
            std::set<std::string> names;
            for (const auto& entry : entries)
            {
                const auto key = entry.name.back() == '/'
                    ? entry.name.substr(0, entry.name.size() - 1)
                    : entry.name;
                if (!names.insert(key).second)
                {
                    return Core::Result<void>::Failure("Duplicate ZIP entry: " + key);
                }
                if (entry.size > UINT64_MAX - progress.total)
                {
                    return Core::Result<void>::Failure("ZIP source is too large.");
                }
                progress.total += entry.size;
            }

            auto temporary = output;
            temporary += ".winux-compress-" + TempName();
            RemovePath cleanup{temporary};
            std::unique_ptr<void, decltype(&DeleteWriter)> writer(mz_zip_writer_create(), &DeleteWriter);
            if (!writer)
            {
                return Core::Result<void>::Failure("Unable to create ZIP writer.");
            }
            auto status = mz_zip_writer_open_file(writer.get(), Utf8(temporary).c_str(), 0, 0);
            if (status != MZ_OK)
            {
                return Core::Result<void>::Failure(ZipError("Unable to create ZIP archive", status));
            }

            mz_zip_writer_set_compress_method(writer.get(), options.Compression == ZipCompression::Store
                ? MZ_COMPRESS_METHOD_STORE
                : MZ_COMPRESS_METHOD_DEFLATE);
            mz_zip_writer_set_compress_level(writer.get(), MZ_COMPRESS_LEVEL_NORMAL);
            mz_zip_writer_set_follow_links(writer.get(), 0);
            mz_zip_writer_set_store_links(writer.get(), 0);
            mz_zip_writer_set_progress_cb(writer.get(), &progress, &ReportProgress);
            for (const auto& entry : entries)
            {
                if (options.Cancellation.IsCancellationRequested())
                {
                    return Core::Result<void>::Failure("ZIP compression canceled.");
                }
                status = mz_zip_writer_add_file(
                    writer.get(), Utf8(entry.path).c_str(), entry.name.c_str());
                if (status != MZ_OK)
                {
                    return Core::Result<void>::Failure(ZipError("Unable to add ZIP entry", status));
                }
                progress.completed += entry.size;
                progress.current = 0;
                progress.name.clear();
                if (options.OnProgress)
                {
                    options.OnProgress({progress.total
                        ? std::min(1.0, double(progress.completed) / progress.total)
                        : 1.0});
                }
            }
            if (options.Cancellation.IsCancellationRequested())
            {
                return Core::Result<void>::Failure("ZIP compression canceled.");
            }
            status = mz_zip_writer_close(writer.get());
            if (status != MZ_OK)
            {
                return Core::Result<void>::Failure(ZipError("Unable to finish ZIP archive", status));
            }

            auto result = Commit(temporary, output, options.Overwrite == ZipOverwrite::Replace);
            if (result.Succeeded())
            {
                cleanup.path.clear();
            }
            return result;
        });
}

}
