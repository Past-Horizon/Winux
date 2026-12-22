#include <Winux/Winux.h>
#include "TestPlatform.h"

#include <gtest/gtest.h>

#include <atomic>
#include <filesystem>
#include <fstream>
#include <string>

namespace {

class ZipTests : public ::testing::Test
{
protected:
    void SetUp() override
    {
        static std::atomic<unsigned> sequence{0};
        directory = std::filesystem::temp_directory_path() /
            ("winux-zip-tests-" + std::to_string(sequence.fetch_add(1)));
        std::filesystem::create_directories(directory / "source/folder");
        std::filesystem::create_directories(directory / "source/empty");
        std::ofstream(directory / "source/folder/sample.txt") << "zip test contents";
        zip = &Winux::Testing::Get<Winux::Zip>();
    }

    void TearDown() override
    {
        std::error_code error;
        std::filesystem::remove_all(directory, error);
    }

    void CreateArchive()
    {
        Winux::Core::Threading::BackgroundExecutor executor(1);
        const auto taskResult = zip->CompressAsync(
            {directory / "source"},
            directory / "sample.zip",
            executor).Get();
        ASSERT_TRUE(taskResult.Succeeded()) << taskResult.Message();
        ASSERT_TRUE(taskResult.Value().Succeeded()) << taskResult.Value().Message();
    }

    std::filesystem::path directory;
    Winux::Zip* zip = nullptr;
};

TEST_F(ZipTests, ListsFilesAndDirectories)
{
    CreateArchive();

    const auto result = zip->List(directory / "sample.zip");
    ASSERT_TRUE(result.Succeeded()) << result.Message();
    ASSERT_EQ(result.Value().size(), 3u);
    EXPECT_EQ(result.Value()[0].Name, "empty/");
    EXPECT_TRUE(result.Value()[0].IsDirectory);
    EXPECT_EQ(result.Value()[1].Name, "folder/");
    EXPECT_TRUE(result.Value()[1].IsDirectory);
    EXPECT_EQ(result.Value()[2].Name, "folder/sample.txt");
    EXPECT_EQ(result.Value()[2].Size, 17u);
    EXPECT_FALSE(result.Value()[2].IsDirectory);
}

TEST_F(ZipTests, ReadsEntryAndEnforcesByteLimit)
{
    CreateArchive();

    const auto result = zip->ReadEntry(directory / "sample.zip", "folder/sample.txt");
    ASSERT_TRUE(result.Succeeded()) << result.Message();
    const std::string contents(
        reinterpret_cast<const char*>(result.Value().data()), result.Value().size());
    EXPECT_EQ(contents, "zip test contents");

    const auto tooLarge = zip->ReadEntry(
        directory / "sample.zip", "folder/sample.txt", 4);
    EXPECT_TRUE(tooLarge.Failed());
}

TEST_F(ZipTests, CompressionReportsFailuresAsWinuxResults)
{
    Winux::Core::Threading::BackgroundExecutor executor(1);
    const auto taskResult = zip->CompressAsync(
        {directory / "missing"},
        directory / "missing.zip",
        executor).Get();

    ASSERT_TRUE(taskResult.Succeeded()) << taskResult.Message();
    EXPECT_TRUE(taskResult.Value().Failed());
}

TEST_F(ZipTests, ExtractsArchiveAndPreservesEmptyDirectories)
{
    CreateArchive();
    Winux::Core::Threading::BackgroundExecutor executor(1);
    const auto taskResult = zip->ExtractAsync(
        directory / "sample.zip",
        directory / "extracted",
        executor).Get();

    ASSERT_TRUE(taskResult.Succeeded()) << taskResult.Message();
    ASSERT_TRUE(taskResult.Value().Succeeded()) << taskResult.Value().Message();
    EXPECT_EQ(
        std::filesystem::file_size(directory / "extracted/folder/sample.txt"),
        17u);
    EXPECT_TRUE(std::filesystem::is_directory(directory / "extracted/empty"));
}

TEST_F(ZipTests, ExtractionEnforcesActualByteLimitWithoutCommittingPartialFile)
{
    CreateArchive();
    Winux::Core::Threading::BackgroundExecutor executor(1);
    Winux::ZipExtractOptions options;
    options.MaxTotalBytes = 4;
    const auto taskResult = zip->ExtractAsync(
        directory / "sample.zip",
        directory / "limited",
        executor,
        std::move(options)).Get();

    ASSERT_TRUE(taskResult.Succeeded()) << taskResult.Message();
    EXPECT_TRUE(taskResult.Value().Failed());
    EXPECT_FALSE(std::filesystem::exists(directory / "limited/folder/sample.txt"));

    for (const auto& entry : std::filesystem::directory_iterator(directory / "limited"))
    {
        EXPECT_FALSE(entry.path().filename().string().starts_with(".winux-extract-"));
    }
}

}
