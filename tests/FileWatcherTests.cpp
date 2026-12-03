#include <Winux/Winux.h>
#include <Winux/Platform/General/FileWatcher.h>
#include "TestPlatform.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <filesystem>
#include <future>
#include <memory>
#include <mutex>
#include <span>
#include <stdexcept>
#include <string>
#include <thread>
#include <utility>

namespace {

class FileWatcherTests : public ::testing::Test
{
protected:
    void SetUp() override
    {
        Winux::Testing::InitializePlatformOnce();
        file_system = &Winux::Get<Winux::FileSystem>();
        const auto temp = file_system->Temp();
        ASSERT_TRUE(temp.Succeeded()) << temp.Message();
        root = temp.Value() /
            ("winux-watcher-" +
                std::to_string(std::chrono::steady_clock::now()
                    .time_since_epoch().count()));
        std::filesystem::create_directories(root);
    }

    void TearDown() override
    {
        std::error_code error;
        std::filesystem::remove_all(root, error);
    }

    Winux::FileSystem* file_system = nullptr;
    std::filesystem::path root;
};

template <typename Predicate>
bool CollectUntil(
    Winux::PolledFileWatcher& watcher,
    Predicate&& predicate,
    const std::chrono::milliseconds timeout)
{
    const auto deadline = std::chrono::steady_clock::now() + timeout;
    do
    {
        const auto now = std::chrono::steady_clock::now();
        const auto remaining = now >= deadline
            ? std::chrono::milliseconds::zero()
            : std::chrono::duration_cast<std::chrono::milliseconds>(deadline - now);
        const auto result = watcher.Wait(remaining);
        if (result.Failed())
        {
            return false;
        }
        if (std::find_if(result.Value().begin(), result.Value().end(), predicate) !=
            result.Value().end())
        {
            return true;
        }
    } while (std::chrono::steady_clock::now() < deadline);
    return false;
}

TEST_F(FileWatcherTests, RejectsInvalidWatchRootsAndKinds)
{
    const auto missing = file_system->Watch(root / "missing");
    EXPECT_TRUE(missing.Failed());

    Winux::WatchOptions options;
    options.Kinds = Winux::FileEventKinds::None;
    const auto invalidKinds = file_system->Watch(root, options);
    EXPECT_TRUE(invalidKinds.Failed());
}

TEST_F(FileWatcherTests, PolledWatcherReportsCreatedAndModifiedFiles)
{
    auto result = file_system->Watch(root);
    ASSERT_TRUE(result.Succeeded()) << result.Message();
    auto watcher = std::move(result).Value();

    const auto file = root / "created.txt";
    ASSERT_TRUE(file_system->WriteFile(file, "first").Succeeded());
    EXPECT_TRUE(CollectUntil(*watcher, [&file](const Winux::FileEvent& event) {
        return event.Kind == Winux::FileEventKind::Created && event.Path == file;
    }, std::chrono::seconds(2)));

    ASSERT_TRUE(file_system->WriteFile(file, "updated").Succeeded());
    EXPECT_TRUE(CollectUntil(*watcher, [&file](const Winux::FileEvent& event) {
        return event.Kind == Winux::FileEventKind::Modified && event.Path == file;
    }, std::chrono::seconds(2)));
}

TEST_F(FileWatcherTests, RecursiveWatcherObservesNewNestedFiles)
{
    Winux::WatchOptions options;
    options.Recursive = true;
    auto result = file_system->Watch(root, options);
    ASSERT_TRUE(result.Succeeded()) << result.Message();
    auto watcher = std::move(result).Value();

    const auto nested = root / "nested";
    std::filesystem::create_directories(nested);
    const auto file = nested / "inside.txt";
    ASSERT_TRUE(file_system->WriteFile(file, "data").Succeeded());

    EXPECT_TRUE(CollectUntil(*watcher, [&file](const Winux::FileEvent& event) {
        return event.Kind == Winux::FileEventKind::Created && event.Path == file;
    }, std::chrono::seconds(3)));
}

TEST_F(FileWatcherTests, ReportsPairedRenamePaths)
{
    const auto oldPath = root / "before.txt";
    const auto newPath = root / "after.txt";
    ASSERT_TRUE(file_system->WriteFile(oldPath, "data").Succeeded());

    auto result = file_system->Watch(root);
    ASSERT_TRUE(result.Succeeded()) << result.Message();
    auto watcher = std::move(result).Value();
    ASSERT_TRUE(file_system->MoveFile(oldPath, newPath).Succeeded());

    EXPECT_TRUE(CollectUntil(*watcher, [&oldPath, &newPath](
        const Winux::FileEvent& event) {
        return event.Kind == Winux::FileEventKind::Renamed &&
            event.OldPath == oldPath && event.Path == newPath;
    }, std::chrono::seconds(2)));
}

TEST_F(FileWatcherTests, StopWakesPolledWait)
{
    auto result = file_system->Watch(root);
    ASSERT_TRUE(result.Succeeded()) << result.Message();
    auto watcher = std::move(result).Value();

    auto wait = std::async(std::launch::async, [&watcher] {
        return watcher->Wait(std::chrono::seconds(5));
    });
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
    watcher->Stop();

    EXPECT_EQ(wait.wait_for(std::chrono::seconds(1)), std::future_status::ready);
    const auto afterStop = watcher->Wait(std::chrono::milliseconds(0));
    ASSERT_TRUE(afterStop.Succeeded()) << afterStop.Message();
    EXPECT_TRUE(afterStop.Value().empty());
}

TEST_F(FileWatcherTests, ReportsRootLoss)
{
    auto result = file_system->Watch(root);
    ASSERT_TRUE(result.Succeeded()) << result.Message();
    auto watcher = std::move(result).Value();

    std::error_code error;
    const auto movedRoot = root.parent_path() / (root.filename().string() + "-moved");
    std::filesystem::rename(root, movedRoot, error);
    ASSERT_FALSE(error) << error.message();
    ASSERT_FALSE(std::filesystem::exists(root));
    EXPECT_TRUE(CollectUntil(*watcher, [](const Winux::FileEvent& event) {
        return event.Kind == Winux::FileEventKind::RootLost;
    }, std::chrono::seconds(2)));
    EXPECT_EQ(watcher->State(), Winux::FileWatcherState::RootLost);
    std::filesystem::remove_all(movedRoot, error);
}

TEST_F(FileWatcherTests, PushWatcherDispatchesAndStopsSynchronously)
{
    std::promise<void> delivered;
    auto deliveredFuture = delivered.get_future();
    std::atomic<bool> signalled{false};
    const auto file = root / "pushed.txt";

    auto result = file_system->Watch(
        root,
        {},
        [&delivered, &signalled, &file](std::span<const Winux::FileEvent> events) {
            for (const auto& event : events)
            {
                if (event.Kind == Winux::FileEventKind::Created && event.Path == file &&
                    !signalled.exchange(true))
                {
                    delivered.set_value();
                }
            }
        });
    ASSERT_TRUE(result.Succeeded()) << result.Message();
    auto watcher = std::move(result).Value();

    ASSERT_TRUE(file_system->WriteFile(file, "data").Succeeded());
    EXPECT_EQ(deliveredFuture.wait_for(std::chrono::seconds(2)),
        std::future_status::ready);
    watcher->Stop();
    EXPECT_EQ(watcher->State(), Winux::FileWatcherState::Stopped);
}

TEST_F(FileWatcherTests, PushHandlerCanStopItsOwnWatcher)
{
    const auto file = root / "self-stop.txt";
    std::promise<void> stopped;
    auto stoppedFuture = stopped.get_future();
    std::atomic<bool> stopCalled{false};
    std::atomic<Winux::FileWatcher*> watcherPointer{nullptr};
    std::unique_ptr<Winux::FileWatcher> watcher;

    auto result = file_system->Watch(
        root,
        {},
        [&watcherPointer, &stopped, &stopCalled, &file](
            std::span<const Winux::FileEvent> events) {
            for (const auto& event : events)
            {
                if (event.Path == file && !stopCalled.exchange(true))
                {
                    watcherPointer.load(std::memory_order_acquire)->Stop();
                    stopped.set_value();
                    return;
                }
            }
        });
    ASSERT_TRUE(result.Succeeded()) << result.Message();
    watcher = std::move(result).Value();
    watcherPointer.store(watcher.get(), std::memory_order_release);

    ASSERT_TRUE(file_system->WriteFile(file, "data").Succeeded());
    EXPECT_EQ(stoppedFuture.wait_for(std::chrono::seconds(2)),
        std::future_status::ready);
    EXPECT_EQ(watcher->State(), Winux::FileWatcherState::Stopped);
}

TEST_F(FileWatcherTests, PushHandlerCanDestroyItsOwnWatcher)
{
    const auto file = root / "self-destroy.txt";
    std::promise<void> destroyed;
    auto destroyedFuture = destroyed.get_future();
    std::atomic<bool> destroyCalled{false};
    std::mutex watcherMutex;
    std::unique_ptr<Winux::FileWatcher> watcher;

    auto result = file_system->Watch(
        root,
        {},
        [&watcher, &watcherMutex, &destroyed, &destroyCalled, &file](
            std::span<const Winux::FileEvent> events) {
            for (const auto& event : events)
            {
                if (event.Path == file && !destroyCalled.exchange(true))
                {
                    std::lock_guard<std::mutex> lock(watcherMutex);
                    watcher.reset();
                    destroyed.set_value();
                    return;
                }
            }
        });
    ASSERT_TRUE(result.Succeeded()) << result.Message();
    {
        std::lock_guard<std::mutex> lock(watcherMutex);
        watcher = std::move(result).Value();
    }

    ASSERT_TRUE(file_system->WriteFile(file, "data").Succeeded());
    EXPECT_EQ(destroyedFuture.wait_for(std::chrono::seconds(2)),
        std::future_status::ready);
    {
        std::lock_guard<std::mutex> lock(watcherMutex);
        EXPECT_EQ(watcher, nullptr);
    }
}

TEST_F(FileWatcherTests, ThrowingPushHandlerDoesNotStopDispatch)
{
    std::promise<void> firstCall;
    auto firstCallFuture = firstCall.get_future();
    std::promise<void> secondCall;
    auto secondCallFuture = secondCall.get_future();
    std::atomic<unsigned> calls{0};
    const auto firstFile = root / "throw-first.txt";
    const auto secondFile = root / "continue.txt";

    auto result = file_system->Watch(
        root,
        {},
        [&firstCall, &secondCall, &calls](
            std::span<const Winux::FileEvent>) {
            const auto call = ++calls;
            if (call == 1)
            {
                firstCall.set_value();
                throw std::runtime_error("expected handler failure");
            }
            secondCall.set_value();
        });
    ASSERT_TRUE(result.Succeeded()) << result.Message();
    auto watcher = std::move(result).Value();

    ASSERT_TRUE(file_system->WriteFile(firstFile, "data").Succeeded());
    ASSERT_EQ(firstCallFuture.wait_for(std::chrono::seconds(2)),
        std::future_status::ready);
    ASSERT_TRUE(file_system->WriteFile(secondFile, "data").Succeeded());
    EXPECT_EQ(secondCallFuture.wait_for(std::chrono::seconds(2)),
        std::future_status::ready);
}

TEST(FileWatcherPortableTests, RenameFilteringAndAdjacentCoalescingAreConsistent)
{
    using namespace Winux;
    std::vector<FileEvent> events;
    const std::filesystem::path oldPath = "/root/old.txt";
    const std::filesystem::path newPath = "/root/new.txt";

    Winux::Platform::General::FileWatcher::AppendRename(
        events,
        FileEventKinds::Created | FileEventKinds::Removed,
        oldPath,
        newPath);
    ASSERT_EQ(events.size(), 2u);
    EXPECT_EQ(events[0].Kind, FileEventKind::Removed);
    EXPECT_EQ(events[0].Path, oldPath);
    EXPECT_EQ(events[1].Kind, FileEventKind::Created);
    EXPECT_EQ(events[1].Path, newPath);

    events.push_back(events.back());
    Winux::Platform::General::FileWatcher::Coalesce(events);
    EXPECT_EQ(events.size(), 2u);

    events.clear();
    Winux::Platform::General::FileWatcher::AppendRename(
        events, FileEventKinds::Renamed, oldPath, newPath, false);
    ASSERT_EQ(events.size(), 1u);
    EXPECT_EQ(events.front().Kind, FileEventKind::Renamed);
    EXPECT_EQ(events.front().Path, newPath);
    EXPECT_EQ(events.front().OldPath, oldPath);
}

}
