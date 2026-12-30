#include <Winux/Platform/Windows/Win32.h>

#include <algorithm>
#include <cstdint>
#include <limits>
#include <string>

namespace Winux::Platform::Windows {

namespace {

struct KeyScan
{
    WORD code;
    bool extended;
};

bool GetKeyScan(const Contracts::Key key, KeyScan& keyScan)
{
    using Contracts::Key;
    switch (key)
    {
    case Key::A: keyScan = {0x1e, false}; return true;
    case Key::B: keyScan = {0x30, false}; return true;
    case Key::C: keyScan = {0x2e, false}; return true;
    case Key::D: keyScan = {0x20, false}; return true;
    case Key::E: keyScan = {0x12, false}; return true;
    case Key::F: keyScan = {0x21, false}; return true;
    case Key::G: keyScan = {0x22, false}; return true;
    case Key::H: keyScan = {0x23, false}; return true;
    case Key::I: keyScan = {0x17, false}; return true;
    case Key::J: keyScan = {0x24, false}; return true;
    case Key::K: keyScan = {0x25, false}; return true;
    case Key::L: keyScan = {0x26, false}; return true;
    case Key::M: keyScan = {0x32, false}; return true;
    case Key::N: keyScan = {0x31, false}; return true;
    case Key::O: keyScan = {0x18, false}; return true;
    case Key::P: keyScan = {0x19, false}; return true;
    case Key::Q: keyScan = {0x10, false}; return true;
    case Key::R: keyScan = {0x13, false}; return true;
    case Key::S: keyScan = {0x1f, false}; return true;
    case Key::T: keyScan = {0x14, false}; return true;
    case Key::U: keyScan = {0x16, false}; return true;
    case Key::V: keyScan = {0x2f, false}; return true;
    case Key::W: keyScan = {0x11, false}; return true;
    case Key::X: keyScan = {0x2d, false}; return true;
    case Key::Y: keyScan = {0x15, false}; return true;
    case Key::Z: keyScan = {0x2c, false}; return true;
    case Key::Digit0: keyScan = {0x0b, false}; return true;
    case Key::Digit1: keyScan = {0x02, false}; return true;
    case Key::Digit2: keyScan = {0x03, false}; return true;
    case Key::Digit3: keyScan = {0x04, false}; return true;
    case Key::Digit4: keyScan = {0x05, false}; return true;
    case Key::Digit5: keyScan = {0x06, false}; return true;
    case Key::Digit6: keyScan = {0x07, false}; return true;
    case Key::Digit7: keyScan = {0x08, false}; return true;
    case Key::Digit8: keyScan = {0x09, false}; return true;
    case Key::Digit9: keyScan = {0x0a, false}; return true;
    case Key::F1: keyScan = {0x3b, false}; return true;
    case Key::F2: keyScan = {0x3c, false}; return true;
    case Key::F3: keyScan = {0x3d, false}; return true;
    case Key::F4: keyScan = {0x3e, false}; return true;
    case Key::F5: keyScan = {0x3f, false}; return true;
    case Key::F6: keyScan = {0x40, false}; return true;
    case Key::F7: keyScan = {0x41, false}; return true;
    case Key::F8: keyScan = {0x42, false}; return true;
    case Key::F9: keyScan = {0x43, false}; return true;
    case Key::F10: keyScan = {0x44, false}; return true;
    case Key::F11: keyScan = {0x57, false}; return true;
    case Key::F12: keyScan = {0x58, false}; return true;
    case Key::Enter: keyScan = {0x1c, false}; return true;
    case Key::Escape: keyScan = {0x01, false}; return true;
    case Key::Backspace: keyScan = {0x0e, false}; return true;
    case Key::Tab: keyScan = {0x0f, false}; return true;
    case Key::Space: keyScan = {0x39, false}; return true;
    case Key::CapsLock: keyScan = {0x3a, false}; return true;
    case Key::Left: keyScan = {0x4b, true}; return true;
    case Key::Right: keyScan = {0x4d, true}; return true;
    case Key::Up: keyScan = {0x48, true}; return true;
    case Key::Down: keyScan = {0x50, true}; return true;
    case Key::Insert: keyScan = {0x52, true}; return true;
    case Key::Delete: keyScan = {0x53, true}; return true;
    case Key::Home: keyScan = {0x47, true}; return true;
    case Key::End: keyScan = {0x4f, true}; return true;
    case Key::PageUp: keyScan = {0x49, true}; return true;
    case Key::PageDown: keyScan = {0x51, true}; return true;
    case Key::LeftShift: keyScan = {0x2a, false}; return true;
    case Key::RightShift: keyScan = {0x36, false}; return true;
    case Key::LeftControl: keyScan = {0x1d, false}; return true;
    case Key::RightControl: keyScan = {0x1d, true}; return true;
    case Key::LeftAlt: keyScan = {0x38, false}; return true;
    case Key::RightAlt: keyScan = {0x38, true}; return true;
    case Key::LeftSuper: keyScan = {0x5b, true}; return true;
    case Key::RightSuper: keyScan = {0x5c, true}; return true;
    case Key::Minus: keyScan = {0x0c, false}; return true;
    case Key::Equals: keyScan = {0x0d, false}; return true;
    case Key::LeftBracket: keyScan = {0x1a, false}; return true;
    case Key::RightBracket: keyScan = {0x1b, false}; return true;
    case Key::Backslash: keyScan = {0x2b, false}; return true;
    case Key::Semicolon: keyScan = {0x27, false}; return true;
    case Key::Apostrophe: keyScan = {0x28, false}; return true;
    case Key::Grave: keyScan = {0x29, false}; return true;
    case Key::Comma: keyScan = {0x33, false}; return true;
    case Key::Period: keyScan = {0x34, false}; return true;
    case Key::Slash: keyScan = {0x35, false}; return true;
    }
    return false;
}

std::string WindowsError(const std::string& operation, const DWORD error)
{
    return operation + " (Windows error " + std::to_string(error) + ").";
}

class DpiAwarenessContext
{
public:
    bool Enter()
    {
        previous_ = ::SetThreadDpiAwarenessContext(
            DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
        if (previous_ == nullptr)
        {
            previous_ = ::SetThreadDpiAwarenessContext(
                DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE);
        }
        return previous_ != nullptr;
    }

    bool Restore()
    {
        if (previous_ == nullptr)
        {
            return true;
        }
        if (::SetThreadDpiAwarenessContext(previous_) == nullptr)
        {
            return false;
        }
        previous_ = nullptr;
        return true;
    }

    ~DpiAwarenessContext()
    {
        if (previous_ != nullptr)
        {
            ::SetThreadDpiAwarenessContext(previous_);
        }
    }

    DpiAwarenessContext() = default;
    DpiAwarenessContext(const DpiAwarenessContext&) = delete;
    DpiAwarenessContext& operator=(const DpiAwarenessContext&) = delete;

private:
    DPI_AWARENESS_CONTEXT previous_ = nullptr;
};

Core::Result<void> SendMouseInput(const DWORD flags, const DWORD mouseData = 0)
{
    INPUT input{};
    input.type = INPUT_MOUSE;
    input.mi.dwFlags = flags;
    input.mi.mouseData = mouseData;
    if (::SendInput(1, &input, sizeof(INPUT)) != 1)
    {
        return Core::Result<void>::Failure(
            WindowsError("Unable to send mouse input", ::GetLastError()));
    }
    return Core::Result<void>::Success();
}

}

Core::Result<Contracts::ScreenPoint> Win32::GetMousePosition()
{
    DpiAwarenessContext dpiContext;
    if (!dpiContext.Enter())
    {
        return Core::Result<Contracts::ScreenPoint>::Failure(
            WindowsError("Unable to set per-monitor DPI awareness", ::GetLastError()));
    }

    POINT position{};
    const bool succeeded = ::GetCursorPos(&position) != 0;
    const DWORD error = succeeded ? ERROR_SUCCESS : ::GetLastError();
    const bool restored = dpiContext.Restore();
    if (!restored)
    {
        return Core::Result<Contracts::ScreenPoint>::Failure(
            WindowsError("Unable to restore the thread DPI awareness context", ::GetLastError()));
    }
    if (!succeeded)
    {
        return Core::Result<Contracts::ScreenPoint>::Failure(
            WindowsError("Unable to query the cursor position", error));
    }
    return Core::Result<Contracts::ScreenPoint>::Success(
        Contracts::ScreenPoint{position.x, position.y});
}

Core::Result<void> Win32::MoveMouseImpl(const Contracts::ScreenPoint position)
{
    DpiAwarenessContext dpiContext;
    if (!dpiContext.Enter())
    {
        return Core::Result<void>::Failure(
            WindowsError("Unable to set per-monitor DPI awareness", ::GetLastError()));
    }

    const bool succeeded = ::SetCursorPos(position.X, position.Y) != 0;
    const DWORD error = succeeded ? ERROR_SUCCESS : ::GetLastError();
    const bool restored = dpiContext.Restore();
    if (!restored)
    {
        return Core::Result<void>::Failure(
            WindowsError("Unable to restore the thread DPI awareness context", ::GetLastError()));
    }
    if (!succeeded)
    {
        return Core::Result<void>::Failure(
            WindowsError("Unable to move the cursor", error));
    }
    return Core::Result<void>::Success();
}

Core::Result<void> Win32::MoveMouseByImpl(
    const std::int32_t x,
    const std::int32_t y,
    const Contracts::MotionMode mode)
{
    if (mode == Contracts::MotionMode::Raw)
    {
        INPUT input{};
        input.type = INPUT_MOUSE;
        input.mi.dx = x;
        input.mi.dy = y;
        input.mi.dwFlags = MOUSEEVENTF_MOVE;
        if (::SendInput(1, &input, sizeof(INPUT)) != 1)
        {
            return Core::Result<void>::Failure(
                WindowsError("Unable to move the mouse relatively", ::GetLastError()));
        }
        return Core::Result<void>::Success();
    }
    if (mode != Contracts::MotionMode::Pixels)
    {
        return Core::Result<void>::Failure("Unsupported mouse motion mode.");
    }

    DpiAwarenessContext dpiContext;
    if (!dpiContext.Enter())
    {
        return Core::Result<void>::Failure(
            WindowsError("Unable to set per-monitor DPI awareness", ::GetLastError()));
    }

    POINT position{};
    bool succeeded = ::GetCursorPos(&position) != 0;
    DWORD error = succeeded ? ERROR_SUCCESS : ::GetLastError();
    if (succeeded)
    {
        const std::int64_t targetX = static_cast<std::int64_t>(position.x) + x;
        const std::int64_t targetY = static_cast<std::int64_t>(position.y) + y;
        if (targetX < (std::numeric_limits<LONG>::min)() ||
            targetX > (std::numeric_limits<LONG>::max)() ||
            targetY < (std::numeric_limits<LONG>::min)() ||
            targetY > (std::numeric_limits<LONG>::max)())
        {
            succeeded = false;
            error = ERROR_INVALID_PARAMETER;
        }
        else
        {
            succeeded = ::SetCursorPos(
                static_cast<int>(targetX),
                static_cast<int>(targetY)) != 0;
            error = succeeded ? ERROR_SUCCESS : ::GetLastError();
        }
    }

    const bool restored = dpiContext.Restore();
    if (!restored)
    {
        return Core::Result<void>::Failure(
            WindowsError("Unable to restore the thread DPI awareness context", ::GetLastError()));
    }
    if (!succeeded)
    {
        return Core::Result<void>::Failure(
            WindowsError("Unable to move the mouse by pixels", error));
    }
    return Core::Result<void>::Success();
}

Core::Result<void> Win32::ScrollMouseImpl(
    const std::int32_t vertical,
    const std::int32_t horizontal)
{
    const auto sendWheel = [](const std::int32_t notches, const DWORD flag)
    {
        const std::int64_t delta =
            static_cast<std::int64_t>(notches) * WHEEL_DELTA;
        if (delta < (std::numeric_limits<LONG>::min)() ||
            delta > (std::numeric_limits<LONG>::max)())
        {
            return Core::Result<void>::Failure("Mouse scroll amount is too large.");
        }
        return SendMouseInput(
            flag,
            static_cast<DWORD>(static_cast<LONG>(delta)));
    };

    if (vertical != 0)
    {
        const auto result = sendWheel(vertical, MOUSEEVENTF_WHEEL);
        if (result.Failed())
        {
            return result;
        }
    }
    if (horizontal != 0)
    {
        const auto result = sendWheel(horizontal, MOUSEEVENTF_HWHEEL);
        if (result.Failed())
        {
            return result;
        }
    }
    return Core::Result<void>::Success();
}

Core::Result<void> Win32::SendButton(
    const Contracts::MouseButton button,
    const bool pressed)
{
    DWORD flags = 0;
    DWORD mouseData = 0;
    switch (button)
    {
    case Contracts::MouseButton::Left:
        flags = pressed ? MOUSEEVENTF_LEFTDOWN : MOUSEEVENTF_LEFTUP;
        break;
    case Contracts::MouseButton::Right:
        flags = pressed ? MOUSEEVENTF_RIGHTDOWN : MOUSEEVENTF_RIGHTUP;
        break;
    case Contracts::MouseButton::Middle:
        flags = pressed ? MOUSEEVENTF_MIDDLEDOWN : MOUSEEVENTF_MIDDLEUP;
        break;
    case Contracts::MouseButton::Back:
    case Contracts::MouseButton::Forward:
        flags = pressed ? MOUSEEVENTF_XDOWN : MOUSEEVENTF_XUP;
        mouseData = button == Contracts::MouseButton::Back ? XBUTTON1 : XBUTTON2;
        break;
    default:
        return Core::Result<void>::Failure("Unsupported mouse button.");
    }
    return SendMouseInput(flags, mouseData);
}

Core::Result<void> Win32::SendKey(const Contracts::Key key, const bool pressed)
{
    KeyScan keyScan{};
    if (!GetKeyScan(key, keyScan))
    {
        return Core::Result<void>::Failure("Unsupported physical key.");
    }

    INPUT input{};
    input.type = INPUT_KEYBOARD;
    input.ki.wVk = 0;
    input.ki.wScan = keyScan.code;
    input.ki.dwFlags = KEYEVENTF_SCANCODE |
        (keyScan.extended ? KEYEVENTF_EXTENDEDKEY : 0) |
        (pressed ? 0 : KEYEVENTF_KEYUP);
    if (::SendInput(1, &input, sizeof(INPUT)) != 1)
    {
        return Core::Result<void>::Failure(
            WindowsError("Unable to send keyboard input", ::GetLastError()));
    }
    return Core::Result<void>::Success();
}

Core::Result<bool> Win32::IsButtonDown(const Contracts::MouseButton button)
{
    int virtualKey = 0;
    switch (button)
    {
    case Contracts::MouseButton::Left: virtualKey = VK_LBUTTON; break;
    case Contracts::MouseButton::Right: virtualKey = VK_RBUTTON; break;
    case Contracts::MouseButton::Middle: virtualKey = VK_MBUTTON; break;
    case Contracts::MouseButton::Back: virtualKey = VK_XBUTTON1; break;
    case Contracts::MouseButton::Forward: virtualKey = VK_XBUTTON2; break;
    default:
        return Core::Result<bool>::Failure("Unsupported mouse button.");
    }

    return Core::Result<bool>::Success(
        (::GetAsyncKeyState(virtualKey) & static_cast<SHORT>(0x8000)) != 0);
}

Core::Result<bool> Win32::IsKeyDown(const Contracts::Key key)
{
    KeyScan keyScan{};
    if (!GetKeyScan(key, keyScan))
    {
        return Core::Result<bool>::Failure("Unsupported physical key.");
    }

    const UINT scanCode = keyScan.code | (keyScan.extended ? 0xe000U : 0U);
    const HKL keyboardLayout = ::GetKeyboardLayout(0);
    const UINT virtualKey = ::MapVirtualKeyExW(
        scanCode,
        MAPVK_VSC_TO_VK_EX,
        keyboardLayout);
    if (virtualKey == 0)
    {
        return Core::Result<bool>::Failure(
            "Unable to map the physical key in the active keyboard layout.");
    }
    return Core::Result<bool>::Success(
        (::GetAsyncKeyState(static_cast<int>(virtualKey)) &
         static_cast<SHORT>(0x8000)) != 0);
}

}
