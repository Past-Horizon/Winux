#include <Winux/Platform/Linux/Linux.h>

#include <X11/XKBlib.h>
#include <X11/Xlib.h>
#include <X11/extensions/XInput2.h>
#include <X11/extensions/XTest.h>

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdlib>
#include <limits>
#include <string>
#include <string_view>

#undef Success

namespace Winux::Platform::Linux {

namespace {

using KeyCodes = std::array<
    std::uint8_t,
    static_cast<std::size_t>(Contracts::Key::Slash) + 1>;

std::string_view XkbNameForKey(const Contracts::Key key)
{
    using Contracts::Key;
    switch (key)
    {
    case Key::A: return "AC01";
    case Key::B: return "AB05";
    case Key::C: return "AB03";
    case Key::D: return "AC03";
    case Key::E: return "AD03";
    case Key::F: return "AC04";
    case Key::G: return "AC05";
    case Key::H: return "AC06";
    case Key::I: return "AD08";
    case Key::J: return "AC07";
    case Key::K: return "AC08";
    case Key::L: return "AC09";
    case Key::M: return "AB07";
    case Key::N: return "AB06";
    case Key::O: return "AD09";
    case Key::P: return "AD10";
    case Key::Q: return "AD01";
    case Key::R: return "AD04";
    case Key::S: return "AC02";
    case Key::T: return "AD05";
    case Key::U: return "AD07";
    case Key::V: return "AB04";
    case Key::W: return "AD02";
    case Key::X: return "AB02";
    case Key::Y: return "AD06";
    case Key::Z: return "AB01";
    case Key::Digit0: return "AE10";
    case Key::Digit1: return "AE01";
    case Key::Digit2: return "AE02";
    case Key::Digit3: return "AE03";
    case Key::Digit4: return "AE04";
    case Key::Digit5: return "AE05";
    case Key::Digit6: return "AE06";
    case Key::Digit7: return "AE07";
    case Key::Digit8: return "AE08";
    case Key::Digit9: return "AE09";
    case Key::F1: return "FK01";
    case Key::F2: return "FK02";
    case Key::F3: return "FK03";
    case Key::F4: return "FK04";
    case Key::F5: return "FK05";
    case Key::F6: return "FK06";
    case Key::F7: return "FK07";
    case Key::F8: return "FK08";
    case Key::F9: return "FK09";
    case Key::F10: return "FK10";
    case Key::F11: return "FK11";
    case Key::F12: return "FK12";
    case Key::Enter: return "RTRN";
    case Key::Escape: return "ESC";
    case Key::Backspace: return "BKSP";
    case Key::Tab: return "TAB";
    case Key::Space: return "SPCE";
    case Key::CapsLock: return "CAPS";
    case Key::Left: return "LEFT";
    case Key::Right: return "RGHT";
    case Key::Up: return "UP";
    case Key::Down: return "DOWN";
    case Key::Insert: return "INS";
    case Key::Delete: return "DELE";
    case Key::Home: return "HOME";
    case Key::End: return "END";
    case Key::PageUp: return "PGUP";
    case Key::PageDown: return "PGDN";
    case Key::LeftShift: return "LFSH";
    case Key::RightShift: return "RTSH";
    case Key::LeftControl: return "LCTL";
    case Key::RightControl: return "RCTL";
    case Key::LeftAlt: return "LALT";
    case Key::RightAlt: return "RALT";
    case Key::LeftSuper: return "LWIN";
    case Key::RightSuper: return "RWIN";
    case Key::Minus: return "AE11";
    case Key::Equals: return "AE12";
    case Key::LeftBracket: return "AD11";
    case Key::RightBracket: return "AD12";
    case Key::Backslash: return "BKSL";
    case Key::Semicolon: return "AC10";
    case Key::Apostrophe: return "AC11";
    case Key::Grave: return "TLDE";
    case Key::Comma: return "AB08";
    case Key::Period: return "AB09";
    case Key::Slash: return "AB10";
    }
    return {};
}

bool ReadKeyboardKeyCodes(Display* display, KeyCodes& keyCodes)
{
    XkbDescPtr keyboard = XkbGetMap(display, XkbAllMapComponentsMask, XkbUseCoreKbd);
    if (keyboard == nullptr)
    {
        return false;
    }

    if (XkbGetNames(display, XkbKeyNamesMask, keyboard) != 0 ||
        keyboard->names == nullptr ||
        keyboard->names->keys == nullptr)
    {
        XkbFreeKeyboard(keyboard, XkbAllComponentsMask, True);
        return false;
    }

    for (std::size_t index = 0; index < keyCodes.size(); ++index)
    {
        const std::string_view wantedName =
            XkbNameForKey(static_cast<Contracts::Key>(index));
        if (wantedName.empty())
        {
            XkbFreeKeyboard(keyboard, XkbAllComponentsMask, True);
            return false;
        }

        for (unsigned int code = keyboard->min_key_code;
             code <= keyboard->max_key_code;
             ++code)
        {
            const auto* const name = keyboard->names->keys[code].name;
            if (std::string_view(name, XkbKeyNameLength) == wantedName)
            {
                keyCodes[index] = static_cast<std::uint8_t>(code);
                break;
            }
        }
    }

    XkbFreeKeyboard(keyboard, XkbAllComponentsMask, True);
    return true;
}

bool FlushEvent(Display* display, const Bool accepted)
{
    XFlush(display);
    return accepted != 0;
}

Core::Result<void> QueryPointer(
    Display* display,
    int& rootX,
    int& rootY,
    unsigned int& state)
{
    Window root = 0;
    Window child = 0;
    int windowX = 0;
    int windowY = 0;
    if (XQueryPointer(
            display,
            DefaultRootWindow(display),
            &root,
            &child,
            &rootX,
            &rootY,
            &windowX,
            &windowY,
            &state) == 0)
    {
        return Core::Result<void>::Failure("Unable to query the X11 pointer position.");
    }
    return Core::Result<void>::Success();
}

}

Core::Result<void> Linux::InitializeInput()
{
    if (inputDisplay_ != nullptr)
    {
        return Core::Result<void>::Success();
    }

    if (!x11ThreadingReady_)
    {
        return Core::Result<void>::Failure(
            "X11 thread support is unavailable for input automation.");
    }

    const char* const waylandDisplay = std::getenv("WAYLAND_DISPLAY");
    if (waylandDisplay != nullptr && waylandDisplay[0] != '\0')
    {
        return Core::Result<void>::Failure(
            "Linux input automation requires an X11 session; Wayland is not supported.");
    }

    Display* const display = XOpenDisplay(nullptr);
    if (display == nullptr)
    {
        return Core::Result<void>::Failure(
            "Unable to open an X11 display for input automation.");
    }

    int eventBase = 0;
    int errorBase = 0;
    int majorVersion = 0;
    int minorVersion = 0;
    if (XTestQueryExtension(
            display,
            &eventBase,
            &errorBase,
            &majorVersion,
            &minorVersion) == 0)
    {
        XCloseDisplay(display);
        return Core::Result<void>::Failure(
            "The X11 server does not provide the XTest extension.");
    }
    if (majorVersion < 2 || (majorVersion == 2 && minorVersion < 2))
    {
        XCloseDisplay(display);
        return Core::Result<void>::Failure(
            "The XTest extension is too old for relative mouse movement.");
    }

    KeyCodes keyCodes{};
    if (!ReadKeyboardKeyCodes(display, keyCodes))
    {
        XCloseDisplay(display);
        return Core::Result<void>::Failure(
            "Unable to read physical key names from the XKB keyboard map.");
    }

    int inputOpcode = 0;
    int inputEvent = 0;
    int inputError = 0;
    int inputMajorVersion = 2;
    int inputMinorVersion = 0;
    bool xInputAvailable = false;
    int masterPointer = -1;
    if (XQueryExtension(
            display,
            "XInputExtension",
            &inputOpcode,
            &inputEvent,
            &inputError) != 0 &&
        XIQueryVersion(display, &inputMajorVersion, &inputMinorVersion) == 0)
    {
        xInputAvailable = true;
        int deviceCount = 0;
        XIDeviceInfo* const devices =
            XIQueryDevice(display, XIAllMasterDevices, &deviceCount);
        if (devices != nullptr)
        {
            for (int index = 0; index < deviceCount; ++index)
            {
                if (devices[index].use == XIMasterPointer)
                {
                    masterPointer = devices[index].deviceid;
                    break;
                }
            }
            XIFreeDeviceInfo(devices);
        }
    }

    inputDisplay_ = display;
    inputKeyCodes_ = keyCodes;
    inputXInputAvailable_ = xInputAvailable;
    inputMasterPointer_ = masterPointer;
    return Core::Result<void>::Success();
}

Core::Result<void> Linux::ShutdownServices()
{
    const auto released = ReleaseAll();
    {
        std::lock_guard lock(inputMutex_);
        if (inputDisplay_ != nullptr)
        {
            XCloseDisplay(inputDisplay_);
            inputDisplay_ = nullptr;
        }
        inputKeyCodes_.fill(0);
        inputXInputAvailable_ = false;
        inputMasterPointer_ = -1;
    }

    return released;
}

Core::Result<Contracts::ScreenPoint> Linux::GetMousePosition()
{
    std::lock_guard lock(inputMutex_);
    if (const auto initialized = InitializeInput(); initialized.Failed())
    {
        return Core::Result<Contracts::ScreenPoint>::Failure(
            initialized.Message());
    }

    int rootX = 0;
    int rootY = 0;
    unsigned int state = 0;
    if (const auto query = QueryPointer(inputDisplay_, rootX, rootY, state); query.Failed())
    {
        return Core::Result<Contracts::ScreenPoint>::Failure(query.Message());
    }
    return Core::Result<Contracts::ScreenPoint>::Success(
        Contracts::ScreenPoint{rootX, rootY});
}

Core::Result<void> Linux::MoveMouseImpl(const Contracts::ScreenPoint position)
{
    std::lock_guard lock(inputMutex_);
    if (const auto initialized = InitializeInput(); initialized.Failed())
    {
        return initialized;
    }
    if (!FlushEvent(
            inputDisplay_,
            XTestFakeMotionEvent(
                inputDisplay_,
                DefaultScreen(inputDisplay_),
                position.X,
                position.Y,
                0)))
    {
        return Core::Result<void>::Failure("Unable to move the X11 pointer.");
    }
    return Core::Result<void>::Success();
}

Core::Result<void> Linux::MoveMouseByImpl(
    const std::int32_t x,
    const std::int32_t y,
    const Contracts::MotionMode mode)
{
    std::lock_guard lock(inputMutex_);
    if (const auto initialized = InitializeInput(); initialized.Failed())
    {
        return initialized;
    }

    if (mode == Contracts::MotionMode::Raw)
    {
        if (!FlushEvent(
                inputDisplay_,
                XTestFakeRelativeMotionEvent(
                    inputDisplay_,
                    x,
                    y,
                    0)))
        {
            return Core::Result<void>::Failure("Unable to move the X11 pointer relatively.");
        }
        return Core::Result<void>::Success();
    }
    if (mode != Contracts::MotionMode::Pixels)
    {
        return Core::Result<void>::Failure("Unsupported mouse motion mode.");
    }

    int rootX = 0;
    int rootY = 0;
    unsigned int state = 0;
    if (const auto query = QueryPointer(inputDisplay_, rootX, rootY, state); query.Failed())
    {
        return query;
    }

    const auto targetX = std::clamp<std::int64_t>(
        static_cast<std::int64_t>(rootX) + x,
        std::numeric_limits<int>::min(),
        std::numeric_limits<int>::max());
    const auto targetY = std::clamp<std::int64_t>(
        static_cast<std::int64_t>(rootY) + y,
        std::numeric_limits<int>::min(),
        std::numeric_limits<int>::max());
    if (!FlushEvent(
            inputDisplay_,
            XTestFakeMotionEvent(
                inputDisplay_,
                DefaultScreen(inputDisplay_),
                static_cast<int>(targetX),
                static_cast<int>(targetY),
                0)))
    {
        return Core::Result<void>::Failure("Unable to move the X11 pointer by pixels.");
    }
    return Core::Result<void>::Success();
}

Core::Result<void> Linux::ScrollMouseImpl(
    const std::int32_t vertical,
    const std::int32_t horizontal)
{
    std::lock_guard lock(inputMutex_);
    if (const auto initialized = InitializeInput(); initialized.Failed())
    {
        return initialized;
    }

    const auto scroll = [this](const std::int32_t notches, const unsigned int button)
    {
        const std::uint64_t count = notches < 0
            ? static_cast<std::uint64_t>(-static_cast<std::int64_t>(notches))
            : static_cast<std::uint64_t>(notches);
        for (std::uint64_t index = 0; index < count; ++index)
        {
            if (!FlushEvent(
                    inputDisplay_,
                    XTestFakeButtonEvent(inputDisplay_, button, True, 0)) ||
                !FlushEvent(
                    inputDisplay_,
                    XTestFakeButtonEvent(inputDisplay_, button, False, 0)))
            {
                return false;
            }
        }
        return true;
    };

    if (vertical != 0 && !scroll(vertical, vertical > 0 ? 4U : 5U))
    {
        return Core::Result<void>::Failure("Unable to send vertical scroll input.");
    }
    if (horizontal != 0 && !scroll(horizontal, horizontal > 0 ? 7U : 6U))
    {
        return Core::Result<void>::Failure("Unable to send horizontal scroll input.");
    }
    return Core::Result<void>::Success();
}

Core::Result<void> Linux::SendButton(
    const Contracts::MouseButton button,
    const bool pressed)
{
    std::lock_guard lock(inputMutex_);
    if (const auto initialized = InitializeInput(); initialized.Failed())
    {
        return initialized;
    }

    unsigned int buttonCode = 0;
    switch (button)
    {
    case Contracts::MouseButton::Left: buttonCode = 1; break;
    case Contracts::MouseButton::Middle: buttonCode = 2; break;
    case Contracts::MouseButton::Right: buttonCode = 3; break;
    case Contracts::MouseButton::Back: buttonCode = 8; break;
    case Contracts::MouseButton::Forward: buttonCode = 9; break;
    default:
        return Core::Result<void>::Failure("Unsupported mouse button.");
    }

    if (!FlushEvent(
            inputDisplay_,
            XTestFakeButtonEvent(inputDisplay_, buttonCode, pressed ? True : False, 0)))
    {
        return Core::Result<void>::Failure("Unable to send the X11 mouse button event.");
    }
    return Core::Result<void>::Success();
}

Core::Result<void> Linux::SendKey(const Contracts::Key key, const bool pressed)
{
    std::lock_guard lock(inputMutex_);
    if (const auto initialized = InitializeInput(); initialized.Failed())
    {
        return initialized;
    }

    const auto keyIndex = static_cast<std::size_t>(key);
    if (keyIndex >= inputKeyCodes_.size() || inputKeyCodes_[keyIndex] == 0)
    {
        return Core::Result<void>::Failure(
            "The physical key is not available in the XKB key map.");
    }
    if (!FlushEvent(
            inputDisplay_,
            XTestFakeKeyEvent(
                inputDisplay_,
                inputKeyCodes_[keyIndex],
                pressed ? True : False,
                0)))
    {
        return Core::Result<void>::Failure("Unable to send the X11 keyboard event.");
    }
    return Core::Result<void>::Success();
}

Core::Result<bool> Linux::IsButtonDown(const Contracts::MouseButton button)
{
    std::lock_guard lock(inputMutex_);
    if (const auto initialized = InitializeInput(); initialized.Failed())
    {
        return Core::Result<bool>::Failure(initialized.Message());
    }

    if (button == Contracts::MouseButton::Back ||
        button == Contracts::MouseButton::Forward)
    {
        if (!inputXInputAvailable_ || inputMasterPointer_ < 0)
        {
            return Core::Result<bool>::Failure(
                "XInput2 is unavailable for querying extended mouse buttons.");
        }

        Window root = 0;
        Window child = 0;
        double rootX = 0;
        double rootY = 0;
        double windowX = 0;
        double windowY = 0;
        XIButtonState buttons{};
        XIModifierState modifiers{};
        XIGroupState group{};
        if (XIQueryPointer(
                inputDisplay_,
                inputMasterPointer_,
                DefaultRootWindow(inputDisplay_),
                &root,
                &child,
                &rootX,
                &rootY,
                &windowX,
                &windowY,
                &buttons,
                &modifiers,
                &group) == 0)
        {
            if (buttons.mask != nullptr)
            {
                XFree(buttons.mask);
            }
            return Core::Result<bool>::Failure(
                "Unable to query the X11 extended mouse button state.");
        }

        const unsigned int buttonCode =
            button == Contracts::MouseButton::Back ? 8U : 9U;
        const bool isDown =
            buttons.mask != nullptr && XIMaskIsSet(buttons.mask, buttonCode) != 0;
        if (buttons.mask != nullptr)
        {
            XFree(buttons.mask);
        }
        return Core::Result<bool>::Success(isDown);
    }

    int rootX = 0;
    int rootY = 0;
    unsigned int state = 0;
    if (const auto query = QueryPointer(inputDisplay_, rootX, rootY, state); query.Failed())
    {
        return Core::Result<bool>::Failure(query.Message());
    }

    switch (button)
    {
    case Contracts::MouseButton::Left:
        return Core::Result<bool>::Success((state & Button1Mask) != 0);
    case Contracts::MouseButton::Middle:
        return Core::Result<bool>::Success((state & Button2Mask) != 0);
    case Contracts::MouseButton::Right:
        return Core::Result<bool>::Success((state & Button3Mask) != 0);
    default:
        return Core::Result<bool>::Failure("Unsupported mouse button.");
    }
}

Core::Result<bool> Linux::IsKeyDown(const Contracts::Key key)
{
    std::lock_guard lock(inputMutex_);
    if (const auto initialized = InitializeInput(); initialized.Failed())
    {
        return Core::Result<bool>::Failure(initialized.Message());
    }

    const auto keyIndex = static_cast<std::size_t>(key);
    if (keyIndex >= inputKeyCodes_.size() || inputKeyCodes_[keyIndex] == 0)
    {
        return Core::Result<bool>::Failure(
            "The physical key is not available in the XKB key map.");
    }

    char keyMap[32]{};
    XQueryKeymap(inputDisplay_, keyMap);
    const unsigned int keyCode = inputKeyCodes_[keyIndex];
    const auto mapIndex = keyCode / 8U;
    const auto bitIndex = keyCode % 8U;
    return Core::Result<bool>::Success(
        (static_cast<unsigned char>(keyMap[mapIndex]) & (1U << bitIndex)) != 0);
}

}
