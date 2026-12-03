#include <Winux/Contracts/IFileSystem.h>
#include <Winux/Core/Threading/BackgroundExecutor.h>
#include <Winux/Utils/Logger.h>

#include <atomic>
#include <exception>
#include <memory>
#include <span>
#include <utility>

namespace Winux::Contracts {

namespace {

struct DispatchState
{
    std::unique_ptr<IPolledFileWatcher> Watcher;
    IFileSystem::FileEventHandler Handler;
    std::atomic<bool> StopRequested{false};
    std::atomic<bool> DispatchFailed{false};
};

class PushFileWatcher final : public IFileWatcher
{
public:
    PushFileWatcher(
        std::shared_ptr<DispatchState> state,
        Core::Threading::BackgroundTask task)
        : m_state(std::move(state)),
          m_task(std::move(task))
    {
    }

    ~PushFileWatcher() override
    {
        Stop();
    }

    void Stop() override
    {
        m_state->StopRequested.store(true, std::memory_order_release);
        m_state->Watcher->Stop();
        m_task.RequestCancellation();
        if (!m_task.IsCurrentThread())
        {
            m_task.Wait();
        }
    }

    FileWatcherState State() const noexcept override
    {
        if (m_state->DispatchFailed.load(std::memory_order_acquire))
        {
            return FileWatcherState::Failed;
        }
        return m_state->Watcher->State();
    }

    bool IsActive() const noexcept override
    {
        return State() == FileWatcherState::Active;
    }

    const std::filesystem::path& Root() const noexcept override
    {
        return m_state->Watcher->Root();
    }

    WatchCoverage Coverage() const override
    {
        return m_state->Watcher->Coverage();
    }

private:
    std::shared_ptr<DispatchState> m_state;
    Core::Threading::BackgroundTask m_task;
};

void Dispatch(const std::shared_ptr<DispatchState>& state,
    const Core::Threading::CancellationToken token)
{
    while (!token.IsCancellationRequested() &&
           !state->StopRequested.load(std::memory_order_acquire) &&
           state->Watcher->IsActive())
    {
        auto result = state->Watcher->Wait(std::chrono::milliseconds::max());
        if (result.Failed())
        {
            Logger::Log(Logger::Level::Error, "File watcher dispatch failed: ",
                result.Message());
            return;
        }
        if (token.IsCancellationRequested() ||
            state->StopRequested.load(std::memory_order_acquire))
        {
            return;
        }
        if (result.Value().empty())
        {
            continue;
        }
        try
        {
            state->Handler(std::span<const FileEvent>(result.Value()));
        }
        catch (const std::exception& error)
        {
            Logger::Log(Logger::Level::Warn, "File watcher handler threw: ", error.what());
        }
        catch (...)
        {
            Logger::Log(Logger::Level::Warn,
                "File watcher handler threw a non-standard exception");
        }
    }
}

}

Core::Result<std::unique_ptr<IFileWatcher>> IFileSystem::Watch(
    const std::filesystem::path& root,
    WatchOptions options,
    FileEventHandler handler)
{
    if (!handler)
    {
        return Core::Result<std::unique_ptr<IFileWatcher>>::Failure(
            "File watcher handler cannot be empty");
    }

    auto polledResult = Watch(root, options);
    if (polledResult.Failed())
    {
        return Core::Result<std::unique_ptr<IFileWatcher>>::Failure(
            polledResult.Message());
    }

    auto state = std::make_shared<DispatchState>();
    state->Watcher = std::move(polledResult).Value();
    state->Handler = std::move(handler);
    auto taskResult = Core::Threading::BackgroundExecutor::StartLongRunning(
        [state](Core::Threading::CancellationToken token) {
            try
            {
                Dispatch(state, token);
            }
            catch (const std::exception& error)
            {
                state->DispatchFailed.store(true, std::memory_order_release);
                state->Watcher->Stop();
                Logger::Log(Logger::Level::Error,
                    "File watcher dispatcher failed: ", error.what());
            }
            catch (...)
            {
                state->DispatchFailed.store(true, std::memory_order_release);
                state->Watcher->Stop();
                Logger::Log(Logger::Level::Error,
                    "File watcher dispatcher failed with a non-standard exception");
            }
        });
    if (taskResult.Failed())
    {
        state->Watcher->Stop();
        return Core::Result<std::unique_ptr<IFileWatcher>>::Failure(
            taskResult.Message());
    }

    return Core::Result<std::unique_ptr<IFileWatcher>>::Success(
        std::make_unique<PushFileWatcher>(
            std::move(state), std::move(taskResult).Value()));
}

}
