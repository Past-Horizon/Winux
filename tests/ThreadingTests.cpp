#include <Winux/Winux.h>

#include <gtest/gtest.h>

#include <atomic>
#include <barrier>
#include <chrono>
#include <future>
#include <mutex>
#include <stdexcept>
#include <thread>
#include <vector>

using namespace Winux::Core::Threading;

TEST(ThreadingTests, RegistersAndClearsThreadAffinity)
{
    ThreadAffinity::RegisterMainThread();
    EXPECT_EQ(ThreadAffinity::GetCurrentThreadKind(), ThreadKind::Main);
    EXPECT_TRUE(ThreadAffinity::IsMainThreadRegistered());
    EXPECT_FALSE(ThreadAffinity::IsRenderThread());
    ThreadAffinity::ClearMainThread();
    EXPECT_FALSE(ThreadAffinity::IsMainThreadRegistered());
    EXPECT_EQ(ThreadAffinity::GetCurrentThreadKind(), ThreadKind::Unknown);
}

TEST(ThreadingTests, RenderAffinityIsLocalToRegisteredWorker)
{
    std::atomic<bool> workerIsRenderThread{false};
    std::thread worker([&workerIsRenderThread] {
        ThreadAffinity::RegisterRenderThread();
        workerIsRenderThread = ThreadAffinity::IsRenderThread();
        ThreadAffinity::ClearRenderThread();
    });
    worker.join();

    EXPECT_TRUE(workerIsRenderThread.load());
    EXPECT_FALSE(ThreadAffinity::IsRenderThread());
}

TEST(ThreadingTests, MainExecutorDrainsTasksOnOwnerInFifoOrder)
{
    MainThreadExecutor executor;
    std::vector<int> order;
    ASSERT_TRUE(executor.Post([&order] { order.push_back(1); }));
    ASSERT_TRUE(executor.Post([&order] { order.push_back(2); }));

    EXPECT_EQ(executor.Drain(std::chrono::milliseconds(100)), 2u);
    ASSERT_EQ(order.size(), 2u);
    EXPECT_EQ(order[0], 1);
    EXPECT_EQ(order[1], 2);

    ASSERT_TRUE(executor.Post([&order] { order.push_back(3); }));
    std::size_t drainedOnWorker = 1;
    std::thread worker([&executor, &drainedOnWorker] {
        drainedOnWorker = executor.Drain(std::chrono::milliseconds(100));
    });
    worker.join();
    EXPECT_EQ(drainedOnWorker, 0u);
    EXPECT_EQ(executor.Drain(std::chrono::milliseconds(100)), 1u);
    EXPECT_EQ(order.back(), 3);
}

TEST(ThreadingTests, MainExecutorRejectsPostsAfterStop)
{
    MainThreadExecutor executor;
    executor.Stop();

    EXPECT_TRUE(executor.IsStopped());
    EXPECT_FALSE(executor.Post([] {}));
    EXPECT_EQ(executor.Drain(std::chrono::milliseconds(10)), 0u);
}

TEST(ThreadingTests, MainExecutorPropagatesTaskExceptions)
{
    MainThreadExecutor executor;
    ASSERT_TRUE(executor.Post([] { throw std::runtime_error("task failure"); }));
    EXPECT_THROW(executor.Drain(std::chrono::milliseconds(100)), std::runtime_error);
}

TEST(ThreadingTests, CancellationIsIdempotentAndVisibleToTokens)
{
    CancellationSource source;
    const auto token = source.GetToken();
    EXPECT_FALSE(token.IsCancellationRequested());
    EXPECT_TRUE(source.RequestCancellation());
    EXPECT_FALSE(source.RequestCancellation());
    EXPECT_TRUE(token.IsCancellationRequested());
}

TEST(ThreadingTests, CancelledPostIsSkipped)
{
    BackgroundExecutor executor(1);
    CancellationSource source;
    std::atomic<bool> ran{false};
    source.RequestCancellation();

    ASSERT_TRUE(executor.Post(source.GetToken(), [&ran](CancellationToken) {
        ran = true;
    }));
    executor.Stop(ShutdownMode::DrainPending);
    EXPECT_FALSE(ran.load());
}

TEST(ThreadingTests, BackgroundExecutorRunsAndReportsTaskResults)
{
    BackgroundExecutor executor(1);
    EXPECT_EQ(executor.GetWorkerCount(), 1u);
    EXPECT_EQ(executor.Submit([] { return 42; }).get(), 42);

    auto failure = executor.Submit([]() -> int {
        throw std::runtime_error("worker failure");
    });
    EXPECT_THROW(failure.get(), std::runtime_error);
}

TEST(ThreadingTests, BackgroundExecutorContinuesAfterWorkerException)
{
    BackgroundExecutor executor(1);
    std::promise<void> completion;
    auto completed = completion.get_future();

    ASSERT_TRUE(executor.Post([] { throw std::runtime_error("worker failure"); }));
    ASSERT_TRUE(executor.Post([&completion] { completion.set_value(); }));
    EXPECT_EQ(completed.wait_for(std::chrono::seconds(1)), std::future_status::ready);
    executor.Stop(ShutdownMode::DrainPending);
}

TEST(ThreadingTests, BackgroundExecutorRejectsWorkAfterStop)
{
    BackgroundExecutor executor(1);
    executor.Stop();

    EXPECT_TRUE(executor.IsStopped());
    EXPECT_FALSE(executor.Post([] {}));
    auto result = executor.Submit([] { return 42; });
    EXPECT_THROW(result.get(), std::runtime_error);
}

TEST(ThreadingTests, CancelPendingCompletesQueuedTasksWithFailure)
{
    BackgroundExecutor executor(1);
    std::promise<void> workerStarted;
    std::promise<void> releaseWorker;
    auto workerRelease = releaseWorker.get_future().share();

    ASSERT_TRUE(executor.Post([&workerStarted, workerRelease] {
        workerStarted.set_value();
        workerRelease.wait();
    }));
    workerStarted.get_future().wait();

    auto pending = executor.SubmitTask([] { return 42; });
    std::thread stopper([&executor] {
        executor.Stop(ShutdownMode::CancelPending);
    });

    while (!executor.IsStopped()) {
        std::this_thread::yield();
    }
    releaseWorker.set_value();
    stopper.join();

    const auto result = pending.Get();
    EXPECT_TRUE(result.Failed());
    EXPECT_EQ(result.Message(),
        "BackgroundExecutor canceled pending task");
}

TEST(ThreadingTests, LongRunningTaskStopsAndJoinsOnCancellation)
{
    std::promise<void> started;
    auto startedFuture = started.get_future();
    std::atomic<bool> observedCancellation{false};
    auto taskResult = BackgroundExecutor::StartLongRunning(
        [&started, &observedCancellation](CancellationToken token) {
            started.set_value();
            while (!token.IsCancellationRequested())
            {
                std::this_thread::yield();
            }
            observedCancellation = true;
        });
    ASSERT_TRUE(taskResult.Succeeded()) << taskResult.Message();
    auto task = std::move(taskResult).Value();

    ASSERT_EQ(startedFuture.wait_for(std::chrono::seconds(1)),
        std::future_status::ready);
    task.RequestCancellation();
    task.Wait();

    EXPECT_TRUE(task.IsCompleted());
    EXPECT_TRUE(observedCancellation.load());
    EXPECT_FALSE(task.IsCurrentThread());
}

TEST(ThreadingTests, LongRunningTaskRetainsThrownException)
{
    auto taskResult = BackgroundExecutor::StartLongRunning(
        [](CancellationToken) {
            throw std::runtime_error("long-running failure");
        });
    ASSERT_TRUE(taskResult.Succeeded()) << taskResult.Message();
    auto task = std::move(taskResult).Value();
    task.Wait();

    EXPECT_NE(task.Exception(), nullptr);
}

TEST(ThreadingTests, BackgroundExecutorDrainsConcurrentProducerWork)
{
    constexpr int producerCount = 4;
    constexpr int tasksPerProducer = 32;
    BackgroundExecutor executor(2);
    std::barrier start(producerCount);
    std::atomic<int> accepted{0};
    std::atomic<int> completed{0};
    std::vector<std::thread> producers;

    for (int index = 0; index < producerCount; ++index) {
        producers.emplace_back([&] {
            start.arrive_and_wait();
            for (int task = 0; task < tasksPerProducer; ++task) {
                accepted += executor.Post([&completed] { ++completed; });
            }
        });
    }
    for (auto& producer : producers) {
        producer.join();
    }
    executor.Stop(ShutdownMode::DrainPending);

    EXPECT_EQ(accepted.load(), producerCount * tasksPerProducer);
    EXPECT_EQ(completed.load(), producerCount * tasksPerProducer);
}

TEST(ThreadingTests, TaskReturnsResultAndCompletionState)
{
    BackgroundExecutor executor(1);
    auto task = executor.SubmitTask([] { return 42; });

    const auto result = task.Get();
    ASSERT_TRUE(result.Succeeded()) << result.Message();
    EXPECT_EQ(result.Value(), 42);
    EXPECT_TRUE(task.IsCompleted());
}

TEST(ThreadingTests, VoidTaskPropagatesExceptions)
{
    BackgroundExecutor executor(1);
    auto task = executor.SubmitTask([] {
        throw std::runtime_error("void task failure");
    });

    const auto result = task.Get();
    EXPECT_TRUE(result.Failed());
    EXPECT_NE(result.Message().find("void task failure"), std::string::npos);
    EXPECT_TRUE(task.IsCompleted());
}

TEST(ThreadingTests, EmptyTaskReportsFailureThroughResult)
{
    Task<int> task;
    const auto waitResult = task.Wait();
    const auto getResult = task.Get();

    EXPECT_TRUE(waitResult.Failed());
    EXPECT_EQ(waitResult.Message(), "Task is empty");
    EXPECT_TRUE(getResult.Failed());
    EXPECT_EQ(getResult.Message(), "Task is empty");
}

TEST(ThreadingTests, EmptyVoidTaskReportsFailureThroughResult)
{
    Task<void> task;
    const auto waitResult = task.Wait();
    const auto getResult = task.Get();

    EXPECT_TRUE(waitResult.Failed());
    EXPECT_EQ(waitResult.Message(), "Task is empty");
    EXPECT_TRUE(getResult.Failed());
    EXPECT_EQ(getResult.Message(), "Task is empty");
}

TEST(ThreadingTests, TaskContinuationRunsOnMainExecutor)
{
    BackgroundExecutor background(1);
    MainThreadExecutor main;
    std::atomic<int> value{0};
    auto task = background.SubmitTask([] { return 42; });

    ASSERT_TRUE(task.Then(main, [&value](int result) { value = result; }));
    const auto result = task.Get();
    ASSERT_TRUE(result.Succeeded()) << result.Message();
    EXPECT_EQ(result.Value(), 42);
    EXPECT_EQ(value.load(), 0);
    EXPECT_EQ(main.Drain(std::chrono::milliseconds(100)), 1u);
    EXPECT_EQ(value.load(), 42);
}

TEST(ThreadingTests, VoidTaskContinuationRunsOnMainExecutor)
{
    BackgroundExecutor background(1);
    MainThreadExecutor main;
    std::atomic<bool> continued{false};
    auto task = background.SubmitTask([] {});

    ASSERT_TRUE(task.Then(main, [&continued] { continued = true; }));
    EXPECT_TRUE(task.Get().Succeeded());
    EXPECT_FALSE(continued.load());
    EXPECT_EQ(main.Drain(std::chrono::milliseconds(100)), 1u);
    EXPECT_TRUE(continued.load());
}

TEST(ThreadingTests, RejectedTaskCompletesWithException)
{
    BackgroundExecutor executor(1);
    executor.Stop();
    auto task = executor.SubmitTask([] { return 42; });

    EXPECT_TRUE(task.IsCompleted());
    EXPECT_TRUE(task.Get().Failed());
}

TEST(ThreadingTests, StoppedMainExecutorDropsContinuation)
{
    BackgroundExecutor background(1);
    MainThreadExecutor main;
    std::atomic<bool> continued{false};
    auto task = background.SubmitTask([] { return 7; });

    main.Stop();
    ASSERT_TRUE(task.Then(main, [&continued](int) { continued = true; }));
    const auto result = task.Get();
    ASSERT_TRUE(result.Succeeded()) << result.Message();
    EXPECT_EQ(result.Value(), 7);
    EXPECT_FALSE(continued.load());
}
