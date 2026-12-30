#include <Winux/Contracts/IInput.h>

#include <algorithm>
#include <string>
#include <utility>

namespace Winux::Contracts {

namespace {

template <typename TValue>
bool IsTracked(const std::vector<std::variant<MouseButton, Key>>& heldInputs, TValue value)
{
    return std::find(
               heldInputs.begin(),
               heldInputs.end(),
               std::variant<MouseButton, Key>{value}) != heldInputs.end();
}

void AppendFailure(std::string& message, const std::string& detail)
{
    if (!message.empty())
    {
        message += "; ";
    }
    message += detail;
}

}

bool IInput::IsHeld(const MouseButton button) const
{
    return IsTracked(heldInputs, button);
}

bool IInput::IsHeld(const Key key) const
{
    return IsTracked(heldInputs, key);
}

bool IInput::IsReleasePending() const noexcept
{
    return releaseAllRequests.load(std::memory_order_acquire) != 0;
}

Core::Result<void> IInput::MoveMouse(const ScreenPoint position)
{
    std::lock_guard lock(sequenceMutex);
    if (IsReleasePending())
    {
        return Core::Result<void>::Failure("Input is being released.");
    }
    return MoveMouseImpl(position);
}

Core::Result<void> IInput::MoveMouseBy(
    const std::int32_t x,
    const std::int32_t y,
    const MotionMode mode)
{
    std::lock_guard lock(sequenceMutex);
    if (IsReleasePending())
    {
        return Core::Result<void>::Failure("Input is being released.");
    }
    return MoveMouseByImpl(x, y, mode);
}

Core::Result<void> IInput::ScrollMouse(
    const std::int32_t vertical,
    const std::int32_t horizontal)
{
    std::lock_guard lock(sequenceMutex);
    if (IsReleasePending())
    {
        return Core::Result<void>::Failure("Input is being released.");
    }
    return ScrollMouseImpl(vertical, horizontal);
}

Core::Result<void> IInput::PressButtonLocked(const MouseButton button)
{
    if (IsHeld(button))
    {
        return Core::Result<void>::Failure("Mouse button is already held by Winux.");
    }

    heldInputs.emplace_back(button);
    const auto result = SendButton(button, true);
    if (result.Failed())
    {
        heldInputs.pop_back();
        return result;
    }
    return Core::Result<void>::Success();
}

Core::Result<void> IInput::ReleaseButtonLocked(const MouseButton button)
{
    const auto held = std::find(
        heldInputs.begin(),
        heldInputs.end(),
        std::variant<MouseButton, Key>{button});
    if (held == heldInputs.end())
    {
        return Core::Result<void>::Failure("Mouse button is not held by Winux.");
    }

    const auto result = SendButton(button, false);
    if (result.Succeeded())
    {
        heldInputs.erase(held);
    }
    return result;
}

Core::Result<void> IInput::PressButton(const MouseButton button)
{
    std::lock_guard lock(sequenceMutex);
    if (IsReleasePending())
    {
        return Core::Result<void>::Failure("Input is being released.");
    }
    return PressButtonLocked(button);
}

Core::Result<void> IInput::ReleaseButton(const MouseButton button)
{
    std::lock_guard lock(sequenceMutex);
    if (IsReleasePending())
    {
        return Core::Result<void>::Failure("Input is being released.");
    }
    return ReleaseButtonLocked(button);
}

Core::Result<void> IInput::ClickButton(
    const MouseButton button,
    const std::chrono::milliseconds hold)
{
    if (hold.count() < 0)
    {
        return Core::Result<void>::Failure("Mouse button hold duration cannot be negative.");
    }

    std::lock_guard sequenceLock(sequenceMutex);
    if (IsReleasePending())
    {
        return Core::Result<void>::Failure("Input is being released.");
    }

    std::uint64_t cancellationGeneration;
    {
        std::lock_guard waitLock(holdWaitMutex);
        cancellationGeneration = holdCancellationGeneration;
    }

    const auto pressed = PressButtonLocked(button);
    if (pressed.Failed())
    {
        return pressed;
    }

    bool interrupted = false;
    {
        std::unique_lock waitLock(holdWaitMutex);
        interrupted = holdCondition.wait_for(
            waitLock,
            hold,
            [this, cancellationGeneration]
            {
                return holdCancellationGeneration != cancellationGeneration ||
                    IsReleasePending();
            });
    }

    const auto released = ReleaseButtonLocked(button);
    if (released.Failed())
    {
        return released;
    }
    if (interrupted || IsReleasePending())
    {
        return Core::Result<void>::Failure("Mouse button click was interrupted by ReleaseAll.");
    }
    return Core::Result<void>::Success();
}

Core::Result<void> IInput::PressKeyLocked(const Key key)
{
    if (IsHeld(key))
    {
        return Core::Result<void>::Failure("Key is already held by Winux.");
    }

    heldInputs.emplace_back(key);
    const auto result = SendKey(key, true);
    if (result.Failed())
    {
        heldInputs.pop_back();
        return result;
    }
    return Core::Result<void>::Success();
}

Core::Result<void> IInput::ReleaseKeyLocked(const Key key)
{
    const auto held = std::find(
        heldInputs.begin(),
        heldInputs.end(),
        std::variant<MouseButton, Key>{key});
    if (held == heldInputs.end())
    {
        return Core::Result<void>::Failure("Key is not held by Winux.");
    }

    const auto result = SendKey(key, false);
    if (result.Succeeded())
    {
        heldInputs.erase(held);
    }
    return result;
}

Core::Result<void> IInput::PressKey(const Key key)
{
    std::lock_guard lock(sequenceMutex);
    if (IsReleasePending())
    {
        return Core::Result<void>::Failure("Input is being released.");
    }
    return PressKeyLocked(key);
}

Core::Result<void> IInput::ReleaseKey(const Key key)
{
    std::lock_guard lock(sequenceMutex);
    if (IsReleasePending())
    {
        return Core::Result<void>::Failure("Input is being released.");
    }
    return ReleaseKeyLocked(key);
}

Core::Result<void> IInput::ClickKey(const Key key, const std::chrono::milliseconds hold)
{
    if (hold.count() < 0)
    {
        return Core::Result<void>::Failure("Key hold duration cannot be negative.");
    }

    std::lock_guard sequenceLock(sequenceMutex);
    if (IsReleasePending())
    {
        return Core::Result<void>::Failure("Input is being released.");
    }

    std::uint64_t cancellationGeneration;
    {
        std::lock_guard waitLock(holdWaitMutex);
        cancellationGeneration = holdCancellationGeneration;
    }

    const auto pressed = PressKeyLocked(key);
    if (pressed.Failed())
    {
        return pressed;
    }

    bool interrupted = false;
    {
        std::unique_lock waitLock(holdWaitMutex);
        interrupted = holdCondition.wait_for(
            waitLock,
            hold,
            [this, cancellationGeneration]
            {
                return holdCancellationGeneration != cancellationGeneration ||
                    IsReleasePending();
            });
    }

    const auto released = ReleaseKeyLocked(key);
    if (released.Failed())
    {
        return released;
    }
    if (interrupted || IsReleasePending())
    {
        return Core::Result<void>::Failure("Key click was interrupted by ReleaseAll.");
    }
    return Core::Result<void>::Success();
}

Core::Result<void> IInput::SendShortcut(const std::span<const Key> keys)
{
    if (keys.empty())
    {
        return Core::Result<void>::Failure("Shortcut must contain at least one key.");
    }

    std::lock_guard sequenceLock(sequenceMutex);
    if (IsReleasePending())
    {
        return Core::Result<void>::Failure("Input is being released.");
    }

    std::vector<Key> pressedKeys;
    pressedKeys.reserve(keys.size());
    for (const Key key : keys)
    {
        const auto pressed = PressKeyLocked(key);
        if (pressed.Failed())
        {
            std::string message = "Unable to press shortcut key: " + pressed.Message();
            for (auto pressedKey = pressedKeys.rbegin(); pressedKey != pressedKeys.rend();
                 ++pressedKey)
            {
                const auto released = ReleaseKeyLocked(*pressedKey);
                if (released.Failed())
                {
                    AppendFailure(message, "Unable to release shortcut key: " + released.Message());
                }
            }
            return Core::Result<void>::Failure(std::move(message));
        }
        pressedKeys.push_back(key);
    }

    std::string message;
    for (auto key = pressedKeys.rbegin(); key != pressedKeys.rend(); ++key)
    {
        const auto released = ReleaseKeyLocked(*key);
        if (released.Failed())
        {
            AppendFailure(message, "Unable to release shortcut key: " + released.Message());
        }
    }
    if (!message.empty())
    {
        return Core::Result<void>::Failure(std::move(message));
    }
    return Core::Result<void>::Success();
}

Core::Result<void> IInput::ReleaseAll()
{
    std::unique_lock sequenceLock(sequenceMutex, std::defer_lock);
    releaseAllRequests.fetch_add(1, std::memory_order_acq_rel);
    struct RequestGuard
    {
        std::atomic_size_t& requests;
        ~RequestGuard()
        {
            requests.fetch_sub(1, std::memory_order_acq_rel);
        }
    } requestGuard{releaseAllRequests};

    {
        std::lock_guard waitLock(holdWaitMutex);
        ++holdCancellationGeneration;
    }
    holdCondition.notify_all();
    sequenceLock.lock();

    std::string message;
    for (std::size_t index = heldInputs.size(); index > 0;)
    {
        --index;
        Core::Result<void> released = std::holds_alternative<Key>(heldInputs[index])
            ? SendKey(std::get<Key>(heldInputs[index]), false)
            : SendButton(std::get<MouseButton>(heldInputs[index]), false);
        if (released.Failed())
        {
            AppendFailure(message, "Unable to release held input: " + released.Message());
        }
        else
        {
            heldInputs.erase(heldInputs.begin() + static_cast<std::ptrdiff_t>(index));
        }
    }

    if (!message.empty())
    {
        return Core::Result<void>::Failure(std::move(message));
    }
    return Core::Result<void>::Success();
}

}
