#include <Winux/Winux.h>
#include "TestPlatform.h"

#include <gtest/gtest.h>

#include <array>
#include <cstddef>
#include <future>
#include <string_view>
#include <vector>

#ifdef _WIN32

#include <cstring>

namespace {

class ClipboardOpenGuard
{
public:
    ClipboardOpenGuard() : opened_(::OpenClipboard(nullptr) != FALSE) {}

    ~ClipboardOpenGuard()
    {
        if (opened_)
        {
            ::CloseClipboard();
        }
    }

    bool IsOpen() const noexcept
    {
        return opened_;
    }

private:
    bool opened_;
};

}
#endif

TEST(ClipboardTests, RejectsInvalidMimeTypes)
{
    auto& system = Winux::Testing::Get<Winux::System>();
    constexpr std::string_view mime_with_null("image/png\0invalid", 17);
    constexpr std::string_view invalid_utf8("\xFF", 1);

    const auto get_empty = system.GetClipboardData({});
    const auto set_empty = system.SetClipboardData({}, {});
    const auto get_with_null = system.GetClipboardData(mime_with_null);
    const auto set_with_null = system.SetClipboardData(mime_with_null, {});
    const auto get_invalid_utf8 = system.GetClipboardData(invalid_utf8);
    const auto set_invalid_utf8 = system.SetClipboardData(invalid_utf8, {});

    EXPECT_TRUE(get_empty.Failed());
    EXPECT_TRUE(set_empty.Failed());
    EXPECT_TRUE(get_with_null.Failed());
    EXPECT_TRUE(set_with_null.Failed());
    EXPECT_TRUE(get_invalid_utf8.Failed());
    EXPECT_TRUE(set_invalid_utf8.Failed());
}

TEST(ClipboardTests, RoundTripsBinaryData)
{
    auto& system = Winux::Testing::Get<Winux::System>();
    constexpr std::string_view mime_type = "application/x-winux-test-bytes";
    const std::array payload{
        std::byte{0x00},
        std::byte{0x57},
        std::byte{0x58},
        std::byte{0xFF}
    };

    const auto written = system.SetClipboardData(mime_type, payload);
    ASSERT_TRUE(written.Succeeded()) << written.Message();

    const auto read = system.GetClipboardData(mime_type);
    ASSERT_TRUE(read.Succeeded()) << read.Message();
    EXPECT_EQ(read.Value(), std::vector<std::byte>(payload.begin(), payload.end()));

    const auto unavailable = system.GetClipboardData("application/x-winux-unavailable");
    EXPECT_TRUE(unavailable.Failed());
}

TEST(ClipboardTests, RoundTripsLargePayload)
{
    auto& system = Winux::Testing::Get<Winux::System>();
    constexpr std::string_view mime_type = "application/x-winux-test-large-bytes";
    std::vector<std::byte> payload(256 * 1024 + 37);
    for (std::size_t index = 0; index < payload.size(); ++index)
    {
        payload[index] = static_cast<std::byte>(index % 251);
    }

    const auto written = system.SetClipboardData(mime_type, payload);
    ASSERT_TRUE(written.Succeeded()) << written.Message();

    const auto read = system.GetClipboardData(mime_type);
    ASSERT_TRUE(read.Succeeded()) << read.Message();
    EXPECT_EQ(read.Value(), payload);
}

TEST(ClipboardTests, RoundTripsEmptyPayload)
{
    auto& system = Winux::Testing::Get<Winux::System>();
    constexpr std::string_view mime_type = "application/x-winux-test-empty";

    const auto written = system.SetClipboardData(mime_type, {});
    ASSERT_TRUE(written.Succeeded()) << written.Message();

    const auto read = system.GetClipboardData(mime_type);
    ASSERT_TRUE(read.Succeeded()) << read.Message();
    EXPECT_TRUE(read.Value().empty());
}

TEST(ClipboardTests, ReplacingClipboardDataRemovesPreviousMimeType)
{
    auto& system = Winux::Testing::Get<Winux::System>();
    constexpr std::string_view previous_mime = "application/x-winux-test-previous";
    constexpr std::string_view current_mime = "application/x-winux-test-current";
    const std::array previous_payload{std::byte{0x11}, std::byte{0x22}};
    const std::array current_payload{std::byte{0x33}, std::byte{0x44}, std::byte{0x55}};

    const auto previous_written = system.SetClipboardData(previous_mime, previous_payload);
    ASSERT_TRUE(previous_written.Succeeded()) << previous_written.Message();

    const auto current_written = system.SetClipboardData(current_mime, current_payload);
    ASSERT_TRUE(current_written.Succeeded()) << current_written.Message();

    const auto previous_read = system.GetClipboardData(previous_mime);
    EXPECT_TRUE(previous_read.Failed());

    const auto current_read = system.GetClipboardData(current_mime);
    ASSERT_TRUE(current_read.Succeeded()) << current_read.Message();
    EXPECT_EQ(current_read.Value(),
              std::vector<std::byte>(current_payload.begin(), current_payload.end()));
}

TEST(ClipboardTests, SupportsConcurrentReads)
{
    auto& system = Winux::Testing::Get<Winux::System>();
    constexpr std::string_view mime_type = "application/x-winux-test-concurrent";
    const std::array payload{
        std::byte{0x00},
        std::byte{0x7F},
        std::byte{0x80},
        std::byte{0xFF}
    };

    const auto written = system.SetClipboardData(mime_type, payload);
    ASSERT_TRUE(written.Succeeded()) << written.Message();

    using ReadResult = decltype(system.GetClipboardData(mime_type));
    std::vector<std::future<ReadResult>> reads;
    for (std::size_t index = 0; index < 8; ++index)
    {
        reads.push_back(std::async(std::launch::async, [&system, mime_type]
                                   { return system.GetClipboardData(mime_type); }));
    }

    for (auto& read_task : reads)
    {
        const auto read = read_task.get();
        ASSERT_TRUE(read.Succeeded()) << read.Message();
        EXPECT_EQ(read.Value(), std::vector<std::byte>(payload.begin(), payload.end()));
    }
}

#ifdef _WIN32
TEST(ClipboardTests, RejectsReservedMetadataMimeType)
{
    auto& system = Winux::Testing::Get<Winux::System>();
    constexpr std::string_view mime_type = "application/x-winux-clipboard-size-v1";
    constexpr std::array payload{std::byte{0x01}};

    const auto read = system.GetClipboardData(mime_type);
    EXPECT_TRUE(read.Failed());

    const auto written = system.SetClipboardData(mime_type, payload);
    EXPECT_TRUE(written.Failed());
}

TEST(ClipboardTests, PublishesMimeTypeAsNativeClipboardFormat)
{
    auto& system = Winux::Testing::Get<Winux::System>();
    constexpr std::string_view mime_type = "application/x-winux-native-test";
    constexpr std::wstring_view native_mime_type = L"application/x-winux-native-test";
    const std::array payload{
        std::byte{0x00},
        std::byte{0xA5},
        std::byte{0x5A},
        std::byte{0xFF},
        std::byte{0x19}
    };

    const auto written = system.SetClipboardData(mime_type, payload);
    ASSERT_TRUE(written.Succeeded()) << written.Message();

    const UINT native_format = ::RegisterClipboardFormatW(native_mime_type.data());
    ASSERT_NE(native_format, 0u);

    ClipboardOpenGuard clipboard;
    ASSERT_TRUE(clipboard.IsOpen()) << ::GetLastError();

    bool format_is_published = false;
    for (UINT format = ::EnumClipboardFormats(0); format != 0;
         format = ::EnumClipboardFormats(format))
    {
        if (format == native_format)
        {
            format_is_published = true;
            break;
        }
    }
    ASSERT_TRUE(format_is_published);

    const HANDLE native_data = ::GetClipboardData(native_format);
    ASSERT_NE(native_data, nullptr);
    ASSERT_GE(::GlobalSize(native_data), payload.size());

    const void* const bytes = ::GlobalLock(native_data);
    ASSERT_NE(bytes, nullptr) << ::GetLastError();
    EXPECT_EQ(std::memcmp(bytes, payload.data(), payload.size()), 0);
    ::GlobalUnlock(native_data);
}
#endif
