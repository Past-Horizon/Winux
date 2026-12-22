#pragma once

#include <Winux/Core/Threading/Cancellation.h>
#include <Winux/Core/Threading/MainThreadExecutor.h>
#include <Winux/Core/Threading/Task.h>

#include <cstddef>
#include <exception>
#include <future>
#include <functional>
#include <memory>
#include <stdexcept>
#include <type_traits>
#include <utility>

namespace Winux::Core::Threading {

class BackgroundTask
{
public:
    /*
        @summary
        Owns and controls one executor-managed long-running operation.

        @note
        Destroying the handle requests cancellation and waits for completion;
        destruction on the worker thread detaches it as it exits.
    */
    BackgroundTask() noexcept = default;
    ~BackgroundTask();

    BackgroundTask(const BackgroundTask&) = delete;
    BackgroundTask& operator=(const BackgroundTask&) = delete;
    BackgroundTask(BackgroundTask&& other) noexcept;
    BackgroundTask& operator=(BackgroundTask&& other) noexcept;

    /*
        @summary
        Requests cooperative cancellation of the operation.
    */
    void RequestCancellation() noexcept;

    /*
        @summary
        Waits for the operation to finish unless called from that operation.
    */
    void Wait();

    /*
        @summary
        Checks whether the caller is the operation's worker thread.
    */
    bool IsCurrentThread() const noexcept;

    /*
        @summary
        Checks whether the operation has completed.
    */
    bool IsCompleted() const noexcept;

    /*
        @summary
        Returns an exception thrown by the operation, if any.
    */
    std::exception_ptr Exception() const noexcept;

private:
    struct State;
    explicit BackgroundTask(std::shared_ptr<State> state) noexcept;
    void Release() noexcept;

    std::shared_ptr<State> m_state;
    friend class BackgroundExecutor;
};

class BackgroundExecutor
{
public:
    explicit BackgroundExecutor(std::size_t workerCount = 0);
    ~BackgroundExecutor();

    BackgroundExecutor(const BackgroundExecutor&) = delete;
    BackgroundExecutor& operator=(const BackgroundExecutor&) = delete;

    /*
        @summary
        Starts a long-running operation on a dedicated worker thread.

        @param task
        Operation receiving a cooperative cancellation token.

        @returns
        A handle that requests cancellation and joins its dedicated worker.
    */
    static ::Winux::Core::Result<BackgroundTask> StartLongRunning(
        std::function<void(CancellationToken)> task);

    bool Post(std::function<void()> task);
    bool Post(CancellationToken token, std::function<void(CancellationToken)> task);

    template <typename Function>
    auto SubmitTask(Function&& function)
        -> Task<std::invoke_result_t<Function>>
    {
        using Result = std::invoke_result_t<Function>;
        auto state = std::make_shared<typename Task<Result>::State>();
        Task<Result> task(state);
        if (!Post([task, function = std::forward<Function>(function)]() mutable {
                try {
                    if constexpr (std::is_void_v<Result>) {
                        function();
                        task.SetResult();
                    } else {
                        task.SetResult(function());
                    }
                } catch (...) {
                    task.SetException(std::current_exception());
                }
            }, [task] {
                task.SetException(std::make_exception_ptr(
                    std::runtime_error("BackgroundExecutor canceled pending task")));
            })) {
            task.SetException(std::make_exception_ptr(
                std::runtime_error("BackgroundExecutor is stopped")));
        }
        return task;
    }

    template <typename Function>
    auto Submit(Function&& function)
        -> std::future<std::invoke_result_t<Function>>
    {
        using Result = std::invoke_result_t<Function>;
        auto task = std::make_shared<std::packaged_task<Result()>>(
            std::forward<Function>(function));
        auto result = task->get_future();
        if (!Post([task] { (*task)(); })) {
            std::promise<Result> rejected;
            rejected.set_exception(std::make_exception_ptr(
                std::runtime_error("BackgroundExecutor is stopped")));
            return rejected.get_future();
        }
        return result;
    }

    template <typename Function>
    auto Submit(CancellationToken token, Function&& function)
        -> std::future<std::invoke_result_t<Function, CancellationToken>>
    {
        using Result = std::invoke_result_t<Function, CancellationToken>;
        auto task = std::make_shared<std::packaged_task<Result()>>(
            [token, function = std::forward<Function>(function)]() mutable {
                return function(token);
            });
        auto result = task->get_future();
        if (!Post([task] { (*task)(); })) {
            std::promise<Result> rejected;
            rejected.set_exception(std::make_exception_ptr(
                std::runtime_error("BackgroundExecutor is stopped")));
            return rejected.get_future();
        }
        return result;
    }

    void Stop(ShutdownMode mode = ShutdownMode::CancelPending) noexcept;
    bool IsStopped() const noexcept;
    std::size_t GetWorkerCount() const noexcept;

private:
    bool Post(std::function<void()> task, std::function<void()> onCancel);

    struct State;
    std::unique_ptr<State> m_state;
};

}
