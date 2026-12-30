#include <Winux/Winux.h>
#include "TestPlatform.h"

#include <gtest/gtest.h>

#include <array>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <future>
#include <mutex>
#include <optional>
#include <vector>

namespace {

using Winux::Contracts::IInput;
using Winux::Contracts::Key;
using Winux::Contracts::MouseButton;
using Winux::Contracts::MotionMode;
using Winux::Contracts::ScreenPoint;

struct InputEvent
{
    bool isKey;
    int value;
    bool pressed;
};

class RecordingInput final : public IInput
{
public:
    Winux::Core::Result<ScreenPoint> GetMousePosition() override
    {
        return Winux::Core::Result<ScreenPoint>::Success(position_);
    }

    Winux::Core::Result<bool> IsButtonDown(const MouseButton button) override
    {
        std::lock_guard lock(eventsMutex_);
        return Winux::Core::Result<bool>::Success(
            IsDown(false, static_cast<int>(button)));
    }

    Winux::Core::Result<bool> IsKeyDown(const Key key) override
    {
        std::lock_guard lock(eventsMutex_);
        return Winux::Core::Result<bool>::Success(
            IsDown(true, static_cast<int>(key)));
    }

    void PauseNextKeySend()
    {
        std::lock_guard lock(gateMutex_);
        pauseNextKeySend_ = true;
        allowKeySend_ = false;
        keySendBlocked_ = false;
    }

    bool WaitForBlockedKeySend(const std::chrono::milliseconds timeout)
    {
        std::unique_lock lock(gateMutex_);
        return gateCondition_.wait_for(lock, timeout, [this] { return keySendBlocked_; });
    }

    void AllowBlockedKeySend()
    {
        {
            std::lock_guard lock(gateMutex_);
            allowKeySend_ = true;
        }
        gateCondition_.notify_all();
    }

    void FailKeySendAfter(const std::size_t successfulSends)
    {
        std::lock_guard lock(gateMutex_);
        keySendsBeforeFailure_ = successfulSends;
    }

    bool WaitForEventCount(
        const std::size_t count,
        const std::chrono::milliseconds timeout)
    {
        std::unique_lock lock(eventsMutex_);
        return eventsCondition_.wait_for(
            lock,
            timeout,
            [this, count] { return events_.size() >= count; });
    }

    std::vector<InputEvent> Events() const
    {
        std::lock_guard lock(eventsMutex_);
        return events_;
    }

protected:
    Winux::Core::Result<void> MoveMouseImpl(const ScreenPoint position) override
    {
        position_ = position;
        return Winux::Core::Result<void>::Success();
    }

    Winux::Core::Result<void> MoveMouseByImpl(
        const std::int32_t x,
        const std::int32_t y,
        const MotionMode) override
    {
        position_.X += x;
        position_.Y += y;
        return Winux::Core::Result<void>::Success();
    }

    Winux::Core::Result<void> ScrollMouseImpl(
        const std::int32_t,
        const std::int32_t) override
    {
        return Winux::Core::Result<void>::Success();
    }

    Winux::Core::Result<void> SendButton(
        const MouseButton button,
        const bool pressed) override
    {
        Record(false, static_cast<int>(button), pressed);
        return Winux::Core::Result<void>::Success();
    }

    Winux::Core::Result<void> SendKey(const Key key, const bool pressed) override
    {
        if (pressed)
        {
            std::unique_lock lock(gateMutex_);
            if (pauseNextKeySend_)
            {
                pauseNextKeySend_ = false;
                keySendBlocked_ = true;
                gateCondition_.notify_all();
                gateCondition_.wait(lock, [this] { return allowKeySend_; });
            }
            if (keySendsBeforeFailure_)
            {
                if (*keySendsBeforeFailure_ == 0)
                {
                    keySendsBeforeFailure_.reset();
                    return Winux::Core::Result<void>::Failure("Injected key send failure.");
                }
                --*keySendsBeforeFailure_;
            }
        }
        Record(true, static_cast<int>(key), pressed);
        return Winux::Core::Result<void>::Success();
    }

private:
    bool IsDown(const bool isKey, const int value) const
    {
        for (auto event = events_.rbegin(); event != events_.rend(); ++event)
        {
            if (event->isKey == isKey && event->value == value)
            {
                return event->pressed;
            }
        }
        return false;
    }

    void Record(const bool isKey, const int value, const bool pressed)
    {
        {
            std::lock_guard lock(eventsMutex_);
            events_.push_back({isKey, value, pressed});
        }
        eventsCondition_.notify_all();
    }

    ScreenPoint position_{};
    mutable std::mutex eventsMutex_;
    std::condition_variable eventsCondition_;
    std::vector<InputEvent> events_;
    std::mutex gateMutex_;
    std::condition_variable gateCondition_;
    bool pauseNextKeySend_ = false;
    bool keySendBlocked_ = false;
    bool allowKeySend_ = false;
    std::optional<std::size_t> keySendsBeforeFailure_;
};

TEST(InputSharedTests, SendsShortcutKeysInOrderAndReleasesInReverse)
{
    RecordingInput input;
    const std::array shortcut{Key::LeftControl, Key::W, Key::Enter};

    const auto result = input.SendShortcut(shortcut);

    ASSERT_TRUE(result.Succeeded()) << result.Message();
    const auto events = input.Events();
    ASSERT_EQ(events.size(), 6U);
    EXPECT_EQ(events[0].value, static_cast<int>(Key::LeftControl));
    EXPECT_TRUE(events[0].isKey);
    EXPECT_TRUE(events[0].pressed);
    EXPECT_EQ(events[1].value, static_cast<int>(Key::W));
    EXPECT_TRUE(events[1].pressed);
    EXPECT_EQ(events[2].value, static_cast<int>(Key::Enter));
    EXPECT_TRUE(events[2].pressed);
    EXPECT_EQ(events[3].value, static_cast<int>(Key::Enter));
    EXPECT_FALSE(events[3].pressed);
    EXPECT_EQ(events[4].value, static_cast<int>(Key::W));
    EXPECT_FALSE(events[4].pressed);
    EXPECT_EQ(events[5].value, static_cast<int>(Key::LeftControl));
    EXPECT_FALSE(events[5].pressed);
}

TEST(InputSharedTests, RejectsInvalidOrAlreadyHeldInput)
{
    RecordingInput input;
    const std::array<Key, 0> emptyShortcut{};

    EXPECT_TRUE(input.SendShortcut(emptyShortcut).Failed());
    EXPECT_TRUE(input.ClickKey(Key::A, std::chrono::milliseconds{-1}).Failed());
    EXPECT_TRUE(input.ClickButton(MouseButton::Left, std::chrono::milliseconds{-1}).Failed());
    ASSERT_TRUE(input.PressKey(Key::A).Succeeded());
    EXPECT_TRUE(input.ClickKey(Key::A, std::chrono::milliseconds{0}).Failed());
    EXPECT_TRUE(input.PressKey(Key::A).Failed());
    EXPECT_TRUE(input.ReleaseKey(Key::A).Succeeded());
    EXPECT_TRUE(input.ReleaseKey(Key::A).Failed());
    ASSERT_TRUE(input.PressButton(MouseButton::Left).Succeeded());
    EXPECT_TRUE(input.ClickButton(MouseButton::Left, std::chrono::milliseconds{0}).Failed());
    EXPECT_TRUE(input.ReleaseButton(MouseButton::Left).Succeeded());
}

TEST(InputSharedTests, ReleasesEarlierShortcutKeysWhenAPressFails)
{
    RecordingInput input;
    input.FailKeySendAfter(1);
    const std::array shortcut{Key::LeftControl, Key::W};

    const auto result = input.SendShortcut(shortcut);

    EXPECT_TRUE(result.Failed());
    const auto events = input.Events();
    ASSERT_EQ(events.size(), 2U);
    EXPECT_EQ(events[0].value, static_cast<int>(Key::LeftControl));
    EXPECT_TRUE(events[0].pressed);
    EXPECT_EQ(events[1].value, static_cast<int>(Key::LeftControl));
    EXPECT_FALSE(events[1].pressed);
}

TEST(InputSharedTests, ReleaseAllInterruptsAnActiveClick)
{
    RecordingInput input;
    auto click = std::async(std::launch::async, [&input]
    {
        return input.ClickKey(Key::W, std::chrono::seconds{30});
    });
    ASSERT_TRUE(input.WaitForEventCount(1, std::chrono::seconds{1}));
    auto stateQuery = std::async(std::launch::async, [&input]
    {
        return input.IsKeyDown(Key::W);
    });
    ASSERT_EQ(stateQuery.wait_for(std::chrono::milliseconds{100}), std::future_status::ready);
    const auto state = stateQuery.get();
    ASSERT_TRUE(state.Succeeded()) << state.Message();
    EXPECT_TRUE(state.Value());

    const auto start = std::chrono::steady_clock::now();
    const auto released = input.ReleaseAll();
    const auto elapsed = std::chrono::steady_clock::now() - start;

    ASSERT_TRUE(released.Succeeded()) << released.Message();
    EXPECT_LT(elapsed, std::chrono::seconds{1});
    ASSERT_EQ(click.wait_for(std::chrono::seconds{1}), std::future_status::ready);
    EXPECT_TRUE(click.get().Failed());

    const auto events = input.Events();
    ASSERT_EQ(events.size(), 2U);
    EXPECT_TRUE(events[0].pressed);
    EXPECT_FALSE(events[1].pressed);
}

TEST(InputSharedTests, SerializesKeyboardAndMouseActions)
{
    RecordingInput input;
    input.PauseNextKeySend();
    const std::array shortcut{Key::LeftControl, Key::W};
    auto keyboardAction = std::async(std::launch::async, [&input, &shortcut]
    {
        return input.SendShortcut(shortcut);
    });
    ASSERT_TRUE(input.WaitForBlockedKeySend(std::chrono::seconds{1}));

    auto mouseAction = std::async(std::launch::async, [&input]
    {
        return input.PressButton(MouseButton::Left);
    });
    EXPECT_EQ(mouseAction.wait_for(std::chrono::milliseconds{25}), std::future_status::timeout);

    input.AllowBlockedKeySend();
    ASSERT_TRUE(keyboardAction.get().Succeeded());
    ASSERT_TRUE(mouseAction.get().Succeeded());

    const auto events = input.Events();
    ASSERT_EQ(events.size(), 5U);
    EXPECT_TRUE(events[0].isKey);
    EXPECT_TRUE(events[3].isKey);
    EXPECT_FALSE(events[4].isKey);
    EXPECT_TRUE(events[4].pressed);
}

#ifndef _WIN32
TEST(InputLinuxTests, MovesPointerAndReportsSynthesizedState)
{
    Winux::Testing::InitializePlatformOnce();
    auto& input = Winux::Get<Winux::Input>();

    ASSERT_TRUE(input.MoveMouse({10, 20}).Succeeded());
    const auto position = input.GetMousePosition();
    ASSERT_TRUE(position.Succeeded()) << position.Message();
    EXPECT_EQ(position.Value().X, 10);
    EXPECT_EQ(position.Value().Y, 20);

    ASSERT_TRUE(input.MoveMouseBy(5, 3, MotionMode::Pixels).Succeeded());
    const auto movedPosition = input.GetMousePosition();
    ASSERT_TRUE(movedPosition.Succeeded()) << movedPosition.Message();
    EXPECT_EQ(movedPosition.Value().X, 15);
    EXPECT_EQ(movedPosition.Value().Y, 23);

    ASSERT_TRUE(input.PressButton(MouseButton::Left).Succeeded());
    const auto leftDown = input.IsButtonDown(MouseButton::Left);
    ASSERT_TRUE(leftDown.Succeeded()) << leftDown.Message();
    EXPECT_TRUE(leftDown.Value());
    ASSERT_TRUE(input.ReleaseButton(MouseButton::Left).Succeeded());
    const auto leftUp = input.IsButtonDown(MouseButton::Left);
    ASSERT_TRUE(leftUp.Succeeded()) << leftUp.Message();
    EXPECT_FALSE(leftUp.Value());

    ASSERT_TRUE(input.PressButton(MouseButton::Back).Succeeded());
    const auto backDown = input.IsButtonDown(MouseButton::Back);
    ASSERT_TRUE(backDown.Succeeded()) << backDown.Message();
    EXPECT_TRUE(backDown.Value());
    ASSERT_TRUE(input.ReleaseButton(MouseButton::Back).Succeeded());

    ASSERT_TRUE(input.PressKey(Key::A).Succeeded());
    const auto keyDown = input.IsKeyDown(Key::A);
    ASSERT_TRUE(keyDown.Succeeded()) << keyDown.Message();
    EXPECT_TRUE(keyDown.Value());
    ASSERT_TRUE(input.ReleaseKey(Key::A).Succeeded());
    const auto keyUp = input.IsKeyDown(Key::A);
    ASSERT_TRUE(keyUp.Succeeded()) << keyUp.Message();
    EXPECT_FALSE(keyUp.Value());

    EXPECT_TRUE(input.ScrollMouse(1, -1).Succeeded());
    EXPECT_TRUE(input.ReleaseAll().Succeeded());
}
#endif

}
