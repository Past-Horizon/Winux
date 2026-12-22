#include <Winux/Core/Threading/BackgroundExecutor.h>
#include <Winux/Utils/Logger.h>

#include <condition_variable>
#include <deque>
#include <mutex>
#include <system_error>
#include <thread>
#include <utility>
#include <vector>

namespace Winux::Core::Threading {

struct BackgroundTask::State
{
    CancellationSource cancellation;
    std::thread worker;
    std::mutex joinMutex;
    std::mutex exceptionMutex;
    std::exception_ptr exception;
    std::atomic<bool> completed{false};
};

BackgroundTask::BackgroundTask(std::shared_ptr<State> state) noexcept
    : m_state(std::move(state))
{
}

BackgroundTask::~BackgroundTask()
{
    Release();
}

BackgroundTask::BackgroundTask(BackgroundTask&& other) noexcept
    : m_state(std::move(other.m_state))
{
}

BackgroundTask& BackgroundTask::operator=(BackgroundTask&& other) noexcept
{
    if (this != &other)
    {
        Release();
        m_state = std::move(other.m_state);
    }
    return *this;
}

void BackgroundTask::RequestCancellation() noexcept
{
    if (m_state)
    {
        m_state->cancellation.RequestCancellation();
    }
}

void BackgroundTask::Wait()
{
    const auto state = m_state;
    if (!state)
    {
        return;
    }

    std::lock_guard<std::mutex> lock(state->joinMutex);
    if (state->worker.joinable() &&
        state->worker.get_id() != std::this_thread::get_id())
    {
        state->worker.join();
    }
}

bool BackgroundTask::IsCurrentThread() const noexcept
{
    const auto state = m_state;
    if (!state)
    {
        return false;
    }

    std::lock_guard<std::mutex> lock(state->joinMutex);
    return state->worker.joinable() &&
        state->worker.get_id() == std::this_thread::get_id();
}

bool BackgroundTask::IsCompleted() const noexcept
{
    return !m_state || m_state->completed.load(std::memory_order_acquire);
}

std::exception_ptr BackgroundTask::Exception() const noexcept
{
    const auto state = m_state;
    if (!state)
    {
        return {};
    }

    std::lock_guard<std::mutex> lock(state->exceptionMutex);
    return state->exception;
}

void BackgroundTask::Release() noexcept
{
    auto state = std::move(m_state);
    if (!state)
    {
        return;
    }

    state->cancellation.RequestCancellation();
    std::lock_guard<std::mutex> lock(state->joinMutex);
    if (!state->worker.joinable())
    {
        return;
    }

    if (state->worker.get_id() == std::this_thread::get_id())
    {
        state->worker.detach();
        return;
    }

    try
    {
        state->worker.join();
    }
    catch (const std::system_error& error)
    {
        Logger::Log(Logger::Level::Error,
            "Unable to join long-running task worker: ", error.what());
        state->worker.detach();
    }
}

struct BackgroundExecutor::State
{
    struct WorkItem
    {
        std::function<void()> task;
        std::function<void()> onCancel;
    };

    std::deque<WorkItem> tasks;
    std::vector<std::thread> workers;
    mutable std::mutex mutex;
    std::condition_variable condition;
    bool stopping = false;
    bool cancelPending = true;
};

BackgroundExecutor::BackgroundExecutor(std::size_t workerCount)
    : m_state(std::make_unique<State>())
{
    if (workerCount == 0) {
        workerCount = std::thread::hardware_concurrency();
        if (workerCount == 0) {
            workerCount = 1;
        }
    }

    m_state->workers.reserve(workerCount);
    for (std::size_t index = 0; index < workerCount; ++index) {
        m_state->workers.emplace_back([state = m_state.get()] {
            while (true) {
                std::function<void()> task;
                {
                    std::unique_lock<std::mutex> lock(state->mutex);
                    state->condition.wait(lock, [state] {
                        return state->stopping || !state->tasks.empty();
                    });

                    if (state->tasks.empty()) {
                        if (state->stopping) {
                            return;
                        }
                        continue;
                    }

                    task = std::move(state->tasks.front().task);
                    state->tasks.pop_front();
                }

                try {
                    task();
                } catch (...) {
                }
            }
        });
    }
}

Core::Result<BackgroundTask> BackgroundExecutor::StartLongRunning(
    std::function<void(CancellationToken)> task)
{
    if (!task)
    {
        return Core::Result<BackgroundTask>::Failure(
            "Long-running task cannot be empty");
    }

    auto state = std::make_shared<BackgroundTask::State>();
    try
    {
        state->worker = std::thread([state, task = std::move(task)]() mutable {
            try
            {
                task(state->cancellation.GetToken());
            }
            catch (...)
            {
                std::lock_guard<std::mutex> lock(state->exceptionMutex);
                state->exception = std::current_exception();
            }
            state->completed.store(true, std::memory_order_release);
        });
    }
    catch (const std::exception& error)
    {
        return Core::Result<BackgroundTask>::Failure(
            std::string("Unable to start long-running task: ") + error.what());
    }

    return Core::Result<BackgroundTask>::Success(BackgroundTask(std::move(state)));
}

BackgroundExecutor::~BackgroundExecutor()
{
    Stop();
}

bool BackgroundExecutor::Post(std::function<void()> task)
{
    return Post(std::move(task), {});
}

bool BackgroundExecutor::Post(
    std::function<void()> task,
    std::function<void()> onCancel)
{
    if (!task) {
        return false;
    }

    {
        std::lock_guard<std::mutex> lock(m_state->mutex);
        if (m_state->stopping) {
            return false;
        }
        m_state->tasks.push_back({std::move(task), std::move(onCancel)});
    }
    m_state->condition.notify_one();
    return true;
}

bool BackgroundExecutor::Post(
    CancellationToken token,
    std::function<void(CancellationToken)> task)
{
    if (!task) {
        return false;
    }

    return Post([token, task = std::move(task)]() mutable {
        if (!token.IsCancellationRequested()) {
            task(token);
        }
    });
}

void BackgroundExecutor::Stop(ShutdownMode mode) noexcept
{
    std::deque<State::WorkItem> canceledTasks;
    {
        std::lock_guard<std::mutex> lock(m_state->mutex);
        if (!m_state->stopping) {
            m_state->stopping = true;
            m_state->cancelPending = mode == ShutdownMode::CancelPending;
            if (m_state->cancelPending) {
                canceledTasks.swap(m_state->tasks);
            }
        }
    }

    for (auto& task : canceledTasks) {
        if (!task.onCancel) {
            continue;
        }
        try {
            task.onCancel();
        } catch (const std::exception& error) {
            Logger::Log(Logger::Level::Error,
                "Unable to complete a canceled background task: ", error.what());
        } catch (...) {
            Logger::Log(Logger::Level::Error,
                "Unable to complete a canceled background task");
        }
    }

    m_state->condition.notify_all();
    const auto currentThread = std::this_thread::get_id();
    for (auto& worker : m_state->workers) {
        if (worker.joinable() && worker.get_id() != currentThread) {
            worker.join();
        }
    }
}

bool BackgroundExecutor::IsStopped() const noexcept
{
    std::lock_guard<std::mutex> lock(m_state->mutex);
    return m_state->stopping;
}

std::size_t BackgroundExecutor::GetWorkerCount() const noexcept
{
    return m_state->workers.size();
}

}
