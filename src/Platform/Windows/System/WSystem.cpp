#include <Winux/Platform/Windows/Win32.h>
#include <Winux/Utils/Strings.h>

#include <windows.h>

#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <deque>
#include <functional>
#include <future>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace Winux::Platform::Windows {

namespace {

constexpr std::uint64_t clipboard_metadata_magic = 0x57494E5558434C50;
constexpr wchar_t clipboard_metadata_format_name[] =
    L"application/x-winux-clipboard-size-v1";

struct ClipboardMetadata
{
    std::uint64_t Magic;
    UINT Format;
    std::uint64_t Size;
};

bool IsValidMimeType(const std::string_view mime_type)
{
    return !mime_type.empty() &&
        mime_type.find('\0') == std::string_view::npos;
}

class ClipboardGuard
{
public:
    explicit ClipboardGuard(const bool opened) : opened_(opened) {}
    ~ClipboardGuard()
    {
        if (opened_)
        {
            ::CloseClipboard();
        }
    }

    ClipboardGuard(const ClipboardGuard&) = delete;
    ClipboardGuard& operator=(const ClipboardGuard&) = delete;

private:
    bool opened_;
};

HGLOBAL CreateClipboardMemory(const void* data, const std::size_t size)
{
    const HGLOBAL memory = ::GlobalAlloc(GMEM_MOVEABLE, std::max<std::size_t>(size, 1));
    if (memory == nullptr)
    {
        return nullptr;
    }

    void* const destination = ::GlobalLock(memory);
    if (destination == nullptr)
    {
        ::GlobalFree(memory);
        return nullptr;
    }

    if (size > 0)
    {
        std::memcpy(destination, data, size);
    }
    ::GlobalUnlock(memory);
    return memory;
}

}

Win32::Win32()
{
    auto task = Core::Threading::BackgroundExecutor::StartLongRunning(
        [this](Core::Threading::CancellationToken token) { Run(token); });
    if (task.Failed())
    {
        std::lock_guard lock(startup_mutex_);
        startup_error_ = task.Message();
        startup_complete_ = true;
        startup_condition_.notify_all();
        return;
    }

    worker_ = std::move(task).Value();
    std::unique_lock lock(startup_mutex_);
    startup_condition_.wait(lock, [this] { return startup_complete_; });
}

Win32::~Win32()
{
    worker_.RequestCancellation();
    if (thread_id_ != 0)
    {
        ::PostThreadMessageW(thread_id_, WM_NULL, 0, 0);
    }
    worker_.Wait();
}

Core::Result<std::vector<std::byte>> Win32::GetClipboardData(const std::string_view mime_type)
{
    if (const auto error = GetStartupError(); !error.empty())
    {
        return Core::Result<std::vector<std::byte>>::Failure(error);
    }

    auto promise = std::make_shared<std::promise<Core::Result<std::vector<std::byte>>>>();
    auto result = promise->get_future();
    Enqueue([this, promise, mime = std::string(mime_type)]
            { promise->set_value(ReadOnOwnerThread(mime)); });
    if (result.wait_for(std::chrono::seconds(10)) != std::future_status::ready)
    {
        return Core::Result<std::vector<std::byte>>::Failure(
            "Timed out while reading clipboard data.");
    }
    return result.get();
}

Core::Result<void> Win32::SetClipboardData(const std::string_view mime_type,
                                           const std::span<const std::byte> data)
{
    if (const auto error = GetStartupError(); !error.empty())
    {
        return Core::Result<void>::Failure(error);
    }

    auto promise = std::make_shared<std::promise<Core::Result<void>>>();
    auto result = promise->get_future();
    std::vector<std::byte> payload(data.begin(), data.end());
    Enqueue([this, promise, mime = std::string(mime_type), payload = std::move(payload)]() mutable
            { promise->set_value(WriteOnOwnerThread(mime, payload)); });
    if (result.wait_for(std::chrono::seconds(10)) != std::future_status::ready)
    {
        return Core::Result<void>::Failure("Timed out while setting clipboard data.");
    }
    return result.get();
}

LRESULT CALLBACK Win32::WindowProcedure(const HWND window, const UINT message, const WPARAM wparam,
                                        const LPARAM lparam)
{
    return ::DefWindowProcW(window, message, wparam, lparam);
}

std::string Win32::GetStartupError() const
{
    std::lock_guard lock(startup_mutex_);
    return startup_error_;
}

void Win32::Enqueue(std::function<void()> task)
{
    {
        std::lock_guard lock(queue_mutex_);
        tasks_.push_back(std::move(task));
    }
    ::PostThreadMessageW(thread_id_, WM_NULL, 0, 0);
}

void Win32::Run(Core::Threading::CancellationToken token)
{
    thread_id_ = ::GetCurrentThreadId();
    MSG message{};
    ::PeekMessageW(&message, nullptr, 0, 0, PM_NOREMOVE);

    constexpr wchar_t window_class_name[] = L"WinuxClipboardOwnerWindow";
    WNDCLASSEXW window_class{};
    window_class.cbSize = sizeof(window_class);
    window_class.lpfnWndProc = WindowProcedure;
    window_class.hInstance = ::GetModuleHandleW(nullptr);
    window_class.lpszClassName = window_class_name;
    if (::RegisterClassExW(&window_class) == 0 && ::GetLastError() != ERROR_CLASS_ALREADY_EXISTS)
    {
        startup_error_ = "Unable to register the clipboard owner window class.";
    }
    else
    {
        window_ = ::CreateWindowExW(0, window_class_name, L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr,
                                    window_class.hInstance, nullptr);
        if (window_ == nullptr)
        {
            startup_error_ = "Unable to create the clipboard owner window.";
        }
    }

    {
        std::lock_guard lock(startup_mutex_);
        startup_complete_ = true;
    }
    startup_condition_.notify_all();
    if (!startup_error_.empty())
    {
        return;
    }

    bool quit_requested = false;
    while (!token.IsCancellationRequested() && !quit_requested)
    {
        RunTasks();
        const DWORD wait_result = ::MsgWaitForMultipleObjects(0, nullptr, FALSE, 50, QS_ALLINPUT);
        if (wait_result == WAIT_FAILED)
        {
            std::lock_guard lock(startup_mutex_);
            startup_error_ = "The clipboard owner message loop failed.";
            break;
        }

        while (::PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE))
        {
            if (message.message == WM_QUIT)
            {
                quit_requested = true;
                break;
            }
            ::TranslateMessage(&message);
            ::DispatchMessageW(&message);
        }
    }

    if (window_ != nullptr)
    {
        ::DestroyWindow(window_);
        window_ = nullptr;
    }
}

void Win32::RunTasks()
{
    std::deque<std::function<void()>> tasks;
    {
        std::lock_guard lock(queue_mutex_);
        tasks.swap(tasks_);
    }
    for (auto& task : tasks)
    {
        task();
    }
}

Core::Result<std::vector<std::byte>> Win32::ReadOnOwnerThread(const std::string_view mime_type)
{
    if (!IsValidMimeType(mime_type))
    {
        return Core::Result<std::vector<std::byte>>::Failure(
            "Clipboard MIME type must be non-empty and contain no null bytes.");
    }

    const auto wide_mime_type = String::FromUtf8(mime_type);
    if (wide_mime_type.Failed())
    {
        return Core::Result<std::vector<std::byte>>::Failure(
            "Clipboard MIME type must be valid UTF-8.");
    }

    const UINT format = ::RegisterClipboardFormatW(wide_mime_type.Value().c_str());
    if (format == 0)
    {
        return Core::Result<std::vector<std::byte>>::Failure(
            "Unable to register clipboard MIME type (error " + std::to_string(::GetLastError()) +
            ")");
    }
    if (format == ::RegisterClipboardFormatW(clipboard_metadata_format_name))
    {
        return Core::Result<std::vector<std::byte>>::Failure(
            "The requested MIME type is reserved for Winux clipboard metadata.");
    }

    if (!::OpenClipboard(window_))
    {
        return Core::Result<std::vector<std::byte>>::Failure(
            "Unable to open the clipboard (error " + std::to_string(::GetLastError()) + ")");
    }
    const ClipboardGuard clipboard_guard(true);

    const HANDLE clipboard_memory = ::GetClipboardData(format);
    if (clipboard_memory == nullptr)
    {
        return Core::Result<std::vector<std::byte>>::Failure(
            "The clipboard does not contain the requested MIME type.");
    }

    const SIZE_T allocated_size = ::GlobalSize(clipboard_memory);
    const void* const source = ::GlobalLock(clipboard_memory);
    if (source == nullptr)
    {
        return Core::Result<std::vector<std::byte>>::Failure(
            "Unable to lock clipboard data (error " + std::to_string(::GetLastError()) + ")");
    }

    std::size_t payload_size = allocated_size;
    const UINT metadata_format = ::RegisterClipboardFormatW(clipboard_metadata_format_name);
    if (metadata_format == 0)
    {
        ::GlobalUnlock(clipboard_memory);
        return Core::Result<std::vector<std::byte>>::Failure(
            "Unable to register clipboard metadata (error " + std::to_string(::GetLastError()) +
            ")");
    }

    if (const HANDLE metadata_memory = ::GetClipboardData(metadata_format))
    {
        const SIZE_T metadata_size = ::GlobalSize(metadata_memory);
        const auto* const metadata =
            static_cast<const ClipboardMetadata*>(::GlobalLock(metadata_memory));
        if (metadata == nullptr)
        {
            ::GlobalUnlock(clipboard_memory);
            return Core::Result<std::vector<std::byte>>::Failure(
                "Unable to lock clipboard metadata (error " + std::to_string(::GetLastError()) +
                ")");
        }

        if (metadata_size >= sizeof(ClipboardMetadata) &&
            metadata->Magic == clipboard_metadata_magic && metadata->Format == format)
        {
            if (metadata->Size > allocated_size)
            {
                ::GlobalUnlock(metadata_memory);
                ::GlobalUnlock(clipboard_memory);
                return Core::Result<std::vector<std::byte>>::Failure(
                    "Clipboard metadata contains an invalid payload size.");
            }
            payload_size = static_cast<std::size_t>(metadata->Size);
        }
        ::GlobalUnlock(metadata_memory);
    }

    std::vector<std::byte> data(payload_size);
    if (payload_size > 0)
    {
        std::memcpy(data.data(), source, payload_size);
    }
    ::GlobalUnlock(clipboard_memory);
    return Core::Result<std::vector<std::byte>>::Success(std::move(data));
}

Core::Result<void> Win32::WriteOnOwnerThread(const std::string_view mime_type,
                                             const std::span<const std::byte> data)
{
    if (!IsValidMimeType(mime_type))
    {
        return Core::Result<void>::Failure(
            "Clipboard MIME type must be non-empty and contain no null bytes.");
    }

    const auto wide_mime_type = String::FromUtf8(mime_type);
    if (wide_mime_type.Failed())
    {
        return Core::Result<void>::Failure("Clipboard MIME type must be valid UTF-8.");
    }

    const UINT format = ::RegisterClipboardFormatW(wide_mime_type.Value().c_str());
    if (format == 0)
    {
        return Core::Result<void>::Failure("Unable to register clipboard MIME type (error " +
                                           std::to_string(::GetLastError()) + ")");
    }
    const UINT metadata_format = ::RegisterClipboardFormatW(clipboard_metadata_format_name);
    if (metadata_format == 0 || metadata_format == format)
    {
        return Core::Result<void>::Failure(
            "Unable to register a distinct clipboard metadata format (error " +
            std::to_string(::GetLastError()) + ")");
    }

    const HGLOBAL payload_memory = CreateClipboardMemory(data.data(), data.size());
    if (payload_memory == nullptr)
    {
        return Core::Result<void>::Failure("Unable to allocate clipboard data (error " +
                                           std::to_string(::GetLastError()) + ")");
    }

    const ClipboardMetadata metadata{clipboard_metadata_magic, format,
                                     static_cast<std::uint64_t>(data.size())};
    const HGLOBAL metadata_memory = CreateClipboardMemory(&metadata, sizeof(metadata));
    if (metadata_memory == nullptr)
    {
        ::GlobalFree(payload_memory);
        return Core::Result<void>::Failure("Unable to allocate clipboard metadata (error " +
                                           std::to_string(::GetLastError()) + ")");
    }

    if (!::OpenClipboard(window_))
    {
        ::GlobalFree(payload_memory);
        ::GlobalFree(metadata_memory);
        return Core::Result<void>::Failure("Unable to open the clipboard (error " +
                                           std::to_string(::GetLastError()) + ")");
    }
    const ClipboardGuard clipboard_guard(true);

    if (!::EmptyClipboard())
    {
        ::GlobalFree(payload_memory);
        ::GlobalFree(metadata_memory);
        return Core::Result<void>::Failure("Unable to clear the clipboard (error " +
                                           std::to_string(::GetLastError()) + ")");
    }

    if (::SetClipboardData(format, payload_memory) == nullptr)
    {
        const DWORD error = ::GetLastError();
        ::GlobalFree(payload_memory);
        ::GlobalFree(metadata_memory);
        return Core::Result<void>::Failure("Unable to set clipboard data (error " +
                                           std::to_string(error) + ")");
    }

    if (::SetClipboardData(metadata_format, metadata_memory) == nullptr)
    {
        const DWORD error = ::GetLastError();
        ::GlobalFree(metadata_memory);
        ::EmptyClipboard();
        return Core::Result<void>::Failure("Unable to set clipboard metadata (error " +
                                           std::to_string(error) + ")");
    }

    return Core::Result<void>::Success();
}

Contracts::ISystem& Win32::GetSystem()
{
    return *this;
}

Core::Result<std::wstring> Win32::GetUsername()
{
    DWORD size = 256;
    std::wstring username(size, L'\0');

    for (;;)
    {
        if (GetUserNameW(username.data(), &size))
        {
            username.resize(size > 0 ? size - 1 : 0);
            return Core::Result<std::wstring>::Success(std::move(username));
        }

        if (GetLastError() != ERROR_INSUFFICIENT_BUFFER)
        {
            return Core::Result<std::wstring>::Failure(
                "Unable to determine the current username (error " + std::to_string(GetLastError()) + ")");
        }

        username.resize(size);
    }
}

Core::Result<std::wstring> Win32::GetHostName()
{
    std::wstring hostname(MAX_COMPUTERNAME_LENGTH + 1, L'\0');
    DWORD size = static_cast<DWORD>(hostname.size());

    if (!GetComputerNameW(hostname.data(), &size))
    {
        return Core::Result<std::wstring>::Failure(
            "Unable to determine the host name (error " + std::to_string(GetLastError()) + ")");
    }

    hostname.resize(size);
    return Core::Result<std::wstring>::Success(std::move(hostname));
}

}
