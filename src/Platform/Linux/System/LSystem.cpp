#include <Winux/Platform/Linux/Linux.h>
#include <Winux/Utils/Logger.h>
#include <Winux/Utils/Strings.h>

#include <X11/Xatom.h>
#include <X11/Xlib.h>

#undef Success

#include <algorithm>
#include <array>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <condition_variable>
#include <cstring>
#include <deque>
#include <functional>
#include <future>
#include <iterator>
#include <limits>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <poll.h>
#include <pwd.h>
#include <string>
#include <string_view>
#include <thread>
#include <sys/types.h>
#include <unistd.h>
#include <utility>
#include <vector>

namespace Winux::Platform::Linux {

Linux::Linux()
{
    if (XInitThreads() == 0)
    {
        std::lock_guard lock(startup_mutex_);
        startup_error_ = "Unable to initialize X11 thread support.";
        startup_complete_ = true;
        return;
    }
    x11ThreadingReady_ = true;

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

Linux::~Linux()
{
    const auto inputShutdown = ShutdownServices();
    if (inputShutdown.Failed())
    {
        Logger::Log(Logger::Level::Error, inputShutdown.Message());
    }
    worker_.RequestCancellation();
    worker_.Wait();
}

Linux::GetResult Linux::GetClipboardData(const std::string_view mime_type)
{
    if (const auto validation = ValidateMimeType(mime_type); validation.Failed())
    {
        return GetResult::Failure(validation.Message());
    }
    if (const auto error = GetStartupError(); !error.empty())
    {
        return GetResult::Failure(error);
    }

    std::lock_guard api_lock(api_mutex_);
    auto promise = std::make_shared<std::promise<GetResult>>();
    auto result = promise->get_future();
    Enqueue(
        [this, promise, mime = std::string(mime_type)]
        {
            if (pending_get_)
            {
                promise->set_value(GetResult::Failure("A clipboard read is already in progress."));
                return;
            }
            if (XGetSelectionOwner(display_, clipboard_selection_) == None)
            {
                promise->set_value(
                    GetResult::Failure("The X11 clipboard has no current selection owner."));
                return;
            }

            const Atom target = XInternAtom(display_, mime.c_str(), False);
            if (target == None)
            {
                promise->set_value(
                    GetResult::Failure("Unable to register the clipboard MIME type."));
                return;
            }

            XDeleteProperty(display_, window_, result_property_);
            pending_get_.emplace(
                PendingGet{target,
                           result_property_,
                           true,
                           false,
                           {},
                           promise,
                           std::chrono::steady_clock::now() + std::chrono::seconds(5)});
            XConvertSelection(display_, clipboard_selection_, targets_atom_, result_property_,
                              window_, CurrentTime);
            XFlush(display_);
        });

    if (result.wait_for(std::chrono::seconds(6)) != std::future_status::ready)
    {
        return GetResult::Failure("Timed out while reading clipboard data.");
    }
    return result.get();
}

Core::Result<void> Linux::SetClipboardData(const std::string_view mime_type,
                                           const std::span<const std::byte> data)
{
    if (const auto validation = ValidateMimeType(mime_type); validation.Failed())
    {
        return validation;
    }
    if (const auto error = GetStartupError(); !error.empty())
    {
        return Core::Result<void>::Failure(error);
    }
    if (data.size() > std::numeric_limits<std::uint32_t>::max())
    {
        return Core::Result<void>::Failure("X11 clipboard payloads must be smaller than 4 GiB.");
    }

    std::lock_guard api_lock(api_mutex_);
    auto promise = std::make_shared<std::promise<Core::Result<void>>>();
    auto result = promise->get_future();
    std::vector<std::byte> payload(data.begin(), data.end());
    Enqueue(
        [this, promise, mime = std::string(mime_type), payload = std::move(payload)]() mutable
        {
            const Atom type = XInternAtom(display_, mime.c_str(), False);
            if (type == None)
            {
                promise->set_value(
                    Core::Result<void>::Failure("Unable to register the clipboard MIME type."));
                return;
            }

            clipboard_type_ = type;
            clipboard_data_ = std::move(payload);
            XSetSelectionOwner(display_, clipboard_selection_, window_, CurrentTime);
            XFlush(display_);
            if (XGetSelectionOwner(display_, clipboard_selection_) != window_)
            {
                clipboard_type_ = None;
                clipboard_data_.clear();
                promise->set_value(Core::Result<void>::Failure(
                    "Unable to take ownership of the X11 clipboard selection."));
                return;
            }

            promise->set_value(Core::Result<void>::Success());
        });

    if (result.wait_for(std::chrono::seconds(3)) != std::future_status::ready)
    {
        return Core::Result<void>::Failure("Timed out while setting clipboard data.");
    }
    return result.get();
}

Core::Result<void> Linux::ValidateMimeType(const std::string_view mime_type)
{
    if (mime_type.empty() || mime_type.find('\0') != std::string_view::npos)
    {
        return Core::Result<void>::Failure(
            "Clipboard MIME type must be non-empty and contain no null bytes.");
    }

    return String::ValidateUtf8(mime_type);
}

std::string Linux::GetStartupError() const
{
    std::lock_guard lock(startup_mutex_);
    return startup_error_;
}

void Linux::Enqueue(std::function<void()> task)
{
    {
        std::lock_guard lock(queue_mutex_);
        tasks_.push_back(std::move(task));
    }
}

void Linux::Run(Core::Threading::CancellationToken token)
{
    display_ = XOpenDisplay(nullptr);
    if (display_ == nullptr)
    {
        startup_error_ = "Unable to open an X11 display for clipboard access; "
                         "Wayland is not supported.";
    }
    else
    {
        const int screen = DefaultScreen(display_);
        window_ = XCreateSimpleWindow(display_, RootWindow(display_, screen), 0, 0, 1, 1, 0,
                                      BlackPixel(display_, screen), BlackPixel(display_, screen));
        if (window_ == 0)
        {
            startup_error_ = "Unable to create the X11 clipboard window.";
        }
        else
        {
            XSelectInput(display_, window_, PropertyChangeMask);
            clipboard_selection_ = XInternAtom(display_, "CLIPBOARD", False);
            targets_atom_ = XInternAtom(display_, "TARGETS", False);
            incr_atom_ = XInternAtom(display_, "INCR", False);
            result_property_ = XInternAtom(display_, "_WINUX_CLIPBOARD_RESULT", False);
            if (clipboard_selection_ == None || targets_atom_ == None || incr_atom_ == None ||
                result_property_ == None)
            {
                startup_error_ = "Unable to initialize X11 clipboard atoms.";
            }
        }
    }

    {
        std::lock_guard lock(startup_mutex_);
        startup_complete_ = true;
    }
    startup_condition_.notify_all();

    if (!startup_error_.empty())
    {
        if (display_ != nullptr)
        {
            if (window_ != 0)
            {
                XDestroyWindow(display_, window_);
            }
            XCloseDisplay(display_);
            display_ = nullptr;
        }
        return;
    }

    while (!token.IsCancellationRequested())
    {
        RunTasks();
        while (XPending(display_) > 0)
        {
            XEvent event{};
            XNextEvent(display_, &event);
            HandleEvent(event);
        }
        ExpirePendingGet();

        pollfd descriptor{};
        descriptor.fd = ConnectionNumber(display_);
        descriptor.events = POLLIN;
        const int poll_result = ::poll(&descriptor, 1, 20);
        if (poll_result < 0 && errno != EINTR)
        {
            std::lock_guard lock(startup_mutex_);
            startup_error_ = "The X11 connection failed while servicing clipboard requests.";
            break;
        }
        if (poll_result > 0 && (descriptor.revents & (POLLERR | POLLHUP | POLLNVAL)) != 0)
        {
            std::lock_guard lock(startup_mutex_);
            startup_error_ = "The X11 connection closed while servicing clipboard requests.";
            break;
        }
    }

    if (pending_get_)
    {
        pending_get_->promise->set_value(
            GetResult::Failure("The X11 clipboard service is shutting down."));
        pending_get_.reset();
    }
    XDestroyWindow(display_, window_);
    XCloseDisplay(display_);
}

void Linux::RunTasks()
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

void Linux::HandleEvent(const XEvent& event)
{
    switch (event.type)
    {
    case SelectionRequest:
        HandleSelectionRequest(event);
        break;
    case SelectionNotify:
        HandleSelectionNotify(event);
        break;
    case PropertyNotify:
        HandlePropertyNotify(event);
        break;
    default:
        break;
    }
}

void Linux::HandleSelectionRequest(const XEvent& event)
{
    const auto& request = event.xselectionrequest;
    XSelectionEvent response{};
    response.type = SelectionNotify;
    response.display = display_;
    response.requestor = request.requestor;
    response.selection = request.selection;
    response.target = request.target;
    response.time = request.time;
    response.property = None;

    if (request.selection != clipboard_selection_ || clipboard_type_ == None)
    {
        SendSelectionResponse(
            response.requestor, response.selection, response.target, response.time, response.property);
        return;
    }

    const Atom property = request.property == None ? request.target : request.property;
    if (request.target == targets_atom_)
    {
        const unsigned long supported_targets[] = {static_cast<unsigned long>(targets_atom_),
                                                   static_cast<unsigned long>(clipboard_type_)};
        XChangeProperty(display_, request.requestor, property, XA_ATOM, 32, PropModeReplace,
                        reinterpret_cast<const unsigned char*>(supported_targets),
                        static_cast<int>(std::size(supported_targets)));
        response.property = property;
    }
    else if (request.target == clipboard_type_)
    {
        SendPayload(request.requestor, property, request.target);
        response.property = property;
    }

    SendSelectionResponse(
        response.requestor, response.selection, response.target, response.time, response.property);
}

void Linux::SendSelectionResponse(
    const unsigned long requestor,
    const unsigned long selection,
    const unsigned long target,
    const unsigned long time,
    const unsigned long property)
{
    XSelectionEvent response{};
    response.type = SelectionNotify;
    response.display = display_;
    response.requestor = requestor;
    response.selection = selection;
    response.target = target;
    response.time = time;
    response.property = property;

    XEvent event{};
    event.xselection = response;
    XSendEvent(display_, response.requestor, False, 0, &event);
    XFlush(display_);
}

void Linux::SendPayload(const Window requestor, const Atom property, const Atom type)
{
    constexpr std::size_t direct_transfer_limit = 64 * 1024;
    if (clipboard_data_.size() <= direct_transfer_limit &&
        clipboard_data_.size() <= static_cast<std::size_t>(std::numeric_limits<int>::max()))
    {
        XChangeProperty(display_, requestor, property, type, 8, PropModeReplace,
                        reinterpret_cast<const unsigned char*>(clipboard_data_.data()),
                        static_cast<int>(clipboard_data_.size()));
        return;
    }

    const unsigned long payload_size = static_cast<unsigned long>(clipboard_data_.size());
    XSelectInput(display_, requestor, PropertyChangeMask);
    XChangeProperty(display_, requestor, property, incr_atom_, 32, PropModeReplace,
                    reinterpret_cast<const unsigned char*>(&payload_size), 1);
    transfers_.insert_or_assign(TransferKey{requestor, property},
                                Transfer{type, clipboard_data_, 0});
}

void Linux::HandleSelectionNotify(const XEvent& event)
{
    const auto& selection = event.xselection;
    if (!pending_get_ || selection.selection != clipboard_selection_ ||
        selection.target !=
            (pending_get_->checking_targets ? targets_atom_ : pending_get_->target))
    {
        return;
    }
    if (selection.property == None)
    {
        FinishGet(
            GetResult::Failure(pending_get_->checking_targets
                                   ? "Unable to enumerate the clipboard's X11 MIME types."
                                   : "The clipboard does not contain the requested MIME type."));
        return;
    }

    Atom actual_type = None;
    int actual_format = 0;
    unsigned long item_count = 0;
    unsigned long bytes_after = 0;
    unsigned char* property_data = nullptr;
    const int status =
        XGetWindowProperty(display_, window_, selection.property, 0, 16384, False, AnyPropertyType,
                           &actual_type, &actual_format, &item_count, &bytes_after, &property_data);
    if (status != 0)
    {
        if (property_data != nullptr)
        {
            XFree(property_data);
        }
        FinishGet(GetResult::Failure("Unable to read the X11 clipboard selection."));
        return;
    }

    if (pending_get_->checking_targets)
    {
        if (actual_type != XA_ATOM || actual_format != 32 || bytes_after != 0 ||
            property_data == nullptr)
        {
            if (property_data != nullptr)
            {
                XFree(property_data);
            }
            FinishGet(GetResult::Failure("The clipboard returned an invalid X11 MIME type list."));
            return;
        }

        const auto* const targets = reinterpret_cast<const unsigned long*>(property_data);
        const bool target_available =
            std::find(targets, targets + item_count,
                      static_cast<unsigned long>(pending_get_->target)) != targets + item_count;
        XFree(property_data);
        if (!target_available)
        {
            FinishGet(
                GetResult::Failure("The clipboard does not contain the requested MIME type."));
            return;
        }

        pending_get_->checking_targets = false;
        pending_get_->deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
        XDeleteProperty(display_, window_, selection.property);
        XConvertSelection(display_, clipboard_selection_, pending_get_->target,
                          pending_get_->property, window_, CurrentTime);
        XFlush(display_);
        return;
    }

    if (property_data != nullptr)
    {
        XFree(property_data);
    }
    if (actual_type == incr_atom_)
    {
        pending_get_->incremental = true;
        pending_get_->deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
        XDeleteProperty(display_, window_, selection.property);
        XFlush(display_);
        return;
    }

    auto data = ReadProperty(selection.property, pending_get_->target, true);
    if (data.Failed())
    {
        FinishGet(GetResult::Failure(data.Message()));
        return;
    }
    FinishGet(GetResult::Success(std::move(data).Value()));
}

Core::Result<std::vector<std::byte>>
Linux::ReadProperty(const Atom property, const Atom expected_type, const bool delete_property)
{
    std::vector<std::byte> data;
    long offset = 0;
    for (;;)
    {
        Atom actual_type = None;
        int actual_format = 0;
        unsigned long item_count = 0;
        unsigned long bytes_after = 0;
        unsigned char* property_data = nullptr;
        const int status =
            XGetWindowProperty(display_, window_, property, offset, 16384,
                               delete_property ? True : False, AnyPropertyType, &actual_type,
                               &actual_format, &item_count, &bytes_after, &property_data);
        if (status != 0)
        {
            if (property_data != nullptr)
            {
                XFree(property_data);
            }
            return Core::Result<std::vector<std::byte>>::Failure(
                "Unable to read the X11 clipboard payload.");
        }

        if (actual_type != expected_type || actual_format != 8)
        {
            if (property_data != nullptr)
            {
                XFree(property_data);
            }
            return Core::Result<std::vector<std::byte>>::Failure(
                "The clipboard returned an unexpected MIME representation.");
        }

        const std::size_t chunk_size = static_cast<std::size_t>(item_count);
        if (chunk_size > 0 && property_data != nullptr)
        {
            const auto* bytes = reinterpret_cast<const std::byte*>(property_data);
            data.insert(data.end(), bytes, bytes + chunk_size);
        }
        if (property_data != nullptr)
        {
            XFree(property_data);
        }

        if (bytes_after == 0)
        {
            return Core::Result<std::vector<std::byte>>::Success(std::move(data));
        }
        if (chunk_size == 0)
        {
            return Core::Result<std::vector<std::byte>>::Failure(
                "The X11 clipboard returned an incomplete payload.");
        }

        offset += static_cast<long>((chunk_size + 3) / 4);
    }
}

void Linux::HandlePropertyNotify(const XEvent& event)
{
    const auto& property = event.xproperty;
    if (property.state == PropertyDelete)
    {
        const auto transfer = transfers_.find({property.window, property.atom});
        if (transfer != transfers_.end())
        {
            constexpr std::size_t transfer_chunk_size = 64 * 1024;
            auto& active_transfer = transfer->second;
            const std::size_t remaining = active_transfer.data.size() - active_transfer.offset;
            const std::size_t chunk_size = std::min(remaining, transfer_chunk_size);
            const bool final_chunk = remaining == 0;
            const auto* bytes = final_chunk
                                    ? nullptr
                                    : reinterpret_cast<const unsigned char*>(
                                          active_transfer.data.data() + active_transfer.offset);
            XChangeProperty(display_, property.window, property.atom, active_transfer.type, 8,
                            PropModeReplace, bytes, static_cast<int>(final_chunk ? 0 : chunk_size));
            active_transfer.offset += chunk_size;
            if (final_chunk)
            {
                transfers_.erase(transfer);
            }
            XFlush(display_);
        }
    }

    if (property.window != window_ || property.atom != result_property_ ||
        property.state != PropertyNewValue || !pending_get_ || !pending_get_->incremental)
    {
        return;
    }

    auto chunk = ReadProperty(result_property_, pending_get_->target, true);
    if (chunk.Failed())
    {
        FinishGet(GetResult::Failure(chunk.Message()));
        return;
    }

    auto bytes = std::move(chunk).Value();
    if (bytes.empty())
    {
        FinishGet(GetResult::Success(std::move(pending_get_->data)));
        return;
    }

    auto& collected = pending_get_->data;
    collected.insert(collected.end(), bytes.begin(), bytes.end());
    pending_get_->deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
}

void Linux::ExpirePendingGet()
{
    if (pending_get_ && std::chrono::steady_clock::now() >= pending_get_->deadline)
    {
        FinishGet(GetResult::Failure("Timed out while receiving X11 clipboard data."));
    }
}

void Linux::FinishGet(GetResult result)
{
    if (pending_get_)
    {
        pending_get_->promise->set_value(std::move(result));
        pending_get_.reset();
    }
}

Contracts::ISystem& Linux::GetSystem()
{
    return *this;
}

Core::Result<std::wstring> Linux::GetUsername()
{
    errno = 0;
    if (const auto* user = getpwuid(geteuid()); user && user->pw_name && user->pw_name[0] != '\0')
    {
        return Core::Result<std::wstring>::Success(String::Utf8ToWide(user->pw_name));
    }

    return Core::Result<std::wstring>::Failure(
        "Unable to determine the current username (error " + std::to_string(errno) + ")");
}

Core::Result<std::wstring> Linux::GetHostName()
{
    std::array<char, 256> hostname{};
    errno = 0;
    if (gethostname(hostname.data(), hostname.size()) == 0 && hostname[0] != '\0' &&
        hostname.back() == '\0')
    {
        return Core::Result<std::wstring>::Success(String::Utf8ToWide(hostname.data()));
    }

    return Core::Result<std::wstring>::Failure(
        "Unable to determine the host name (error " + std::to_string(errno) + ")");
}

}
