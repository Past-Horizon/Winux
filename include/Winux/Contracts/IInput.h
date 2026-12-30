#pragma once

#include <Winux/Core/Results.h>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <span>
#include <variant>
#include <vector>

namespace Winux::Contracts {

enum class MouseButton
{
    Left,
    Right,
    Middle,
    Back,
    Forward
};

enum class MotionMode
{
    Raw,
    Pixels
};

enum class Key
{
    A, B, C, D, E, F, G, H, I, J, K, L, M,
    N, O, P, Q, R, S, T, U, V, W, X, Y, Z,
    Digit0, Digit1, Digit2, Digit3, Digit4,
    Digit5, Digit6, Digit7, Digit8, Digit9,
    F1, F2, F3, F4, F5, F6, F7, F8, F9, F10, F11, F12,
    Enter, Escape, Backspace, Tab, Space, CapsLock,
    Left, Right, Up, Down,
    Insert, Delete, Home, End, PageUp, PageDown,
    LeftShift, RightShift, LeftControl, RightControl,
    LeftAlt, RightAlt, LeftSuper, RightSuper,
    Minus, Equals, LeftBracket, RightBracket, Backslash,
    Semicolon, Apostrophe, Grave, Comma, Period, Slash
};

struct ScreenPoint
{
    std::int32_t X;
    std::int32_t Y;
};

/*
    @summary
    Sends and queries mouse and keyboard input.

    Keys identify physical positions on a US keyboard layout.
*/
class IInput
{
public:
    virtual ~IInput() = default;

    virtual Core::Result<ScreenPoint> GetMousePosition() = 0;
    Core::Result<void> MoveMouse(ScreenPoint position);
    Core::Result<void> MoveMouseBy(
        std::int32_t x,
        std::int32_t y,
        MotionMode mode = MotionMode::Raw);
    Core::Result<void> ScrollMouse(std::int32_t vertical, std::int32_t horizontal = 0);

    Core::Result<void> PressButton(MouseButton button);
    Core::Result<void> ReleaseButton(MouseButton button);
    Core::Result<void> ClickButton(
        MouseButton button,
        std::chrono::milliseconds hold = std::chrono::milliseconds{ 50 });

    Core::Result<void> PressKey(Key key);
    Core::Result<void> ReleaseKey(Key key);
    Core::Result<void> ClickKey(
        Key key,
        std::chrono::milliseconds hold = std::chrono::milliseconds{ 50 });
    Core::Result<void> SendShortcut(std::span<const Key> keys);

    virtual Core::Result<bool> IsButtonDown(MouseButton button) = 0;
    virtual Core::Result<bool> IsKeyDown(Key key) = 0;
    Core::Result<void> ReleaseAll();

protected:
    virtual Core::Result<void> MoveMouseImpl(ScreenPoint position) = 0;
    virtual Core::Result<void> MoveMouseByImpl(
        std::int32_t x,
        std::int32_t y,
        MotionMode mode) = 0;
    virtual Core::Result<void> ScrollMouseImpl(
        std::int32_t vertical,
        std::int32_t horizontal) = 0;
    virtual Core::Result<void> SendButton(MouseButton button, bool pressed) = 0;
    virtual Core::Result<void> SendKey(Key key, bool pressed) = 0;

private:
    using HeldInput = std::variant<MouseButton, Key>;

    Core::Result<void> PressButtonLocked(MouseButton button);
    Core::Result<void> ReleaseButtonLocked(MouseButton button);
    Core::Result<void> PressKeyLocked(Key key);
    Core::Result<void> ReleaseKeyLocked(Key key);
    bool IsHeld(MouseButton button) const;
    bool IsHeld(Key key) const;
    bool IsReleasePending() const noexcept;

    std::mutex sequenceMutex;
    std::vector<HeldInput> heldInputs;
    std::mutex holdWaitMutex;
    std::condition_variable holdCondition;
    std::uint64_t holdCancellationGeneration = 0;
    std::atomic_size_t releaseAllRequests = 0;
};

}
