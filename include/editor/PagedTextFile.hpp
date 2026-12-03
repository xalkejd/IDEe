#pragma once

#include <gio/gio.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <list>
#include <string>
#include <variant>
#include <vector>

// File-backed, read-only text source for very large documents.
// The index is sparse (one byte offset every 512 lines) and pages are kept
// in a small LRU cache. The full file is never copied into process memory.
class PagedTextFile
{
public:
    struct Page
    {
        std::uint64_t firstLine = 0; // zero-based document line
        std::uint64_t lineCount = 0;
        std::string text;
        bool truncatedLine = false;
    };

    static constexpr std::uint64_t kIndexStride = 512;
    static constexpr std::uint64_t kPageLines = 512;
    static constexpr std::size_t kMaxPageBytes = 512u * 1024u;
    static constexpr std::size_t kMaxCachedPages = 2;

    PagedTextFile() = default;
    ~PagedTextFile();

    PagedTextFile(const PagedTextFile&) = delete;
    PagedTextFile& operator=(const PagedTextFile&) = delete;

    bool open(const std::string& path, GError** error);
    const Page* pageForLine(std::uint64_t line, GError** error);
    bool copyTo(const std::string& destination, GError** error) const;
    void clearPageCache();

    std::uint64_t lineCount() const { return lineCount_; }
    std::uint64_t fileSize() const { return fileSize_; }
    const std::string& path() const { return path_; }

private:
    struct Reader
    {
        GInputStream* stream = nullptr;
        std::size_t position = 0;
        std::size_t available = 0;
        bool eof = false;
        bool failed = false;
        std::array<char, 64u * 1024u> buffer{};

        bool readLine(std::string& output, std::size_t maxBytes,
                      bool& endedByNewline, bool& reachedEof,
                      bool& truncated, GError** error);
    };

    bool buildSparseIndex(GError** error);
    bool sourceUnchanged(GError** error) const;
    bool readPage(std::uint64_t firstLine, Page& page, GError** error);
    void close();

    std::string path_;
    GFile* file_ = nullptr;
    GFileInputStream* stream_ = nullptr;
    std::uint64_t fileSize_ = 0;
    std::uint64_t lineCount_ = 0;
    std::string etag_;
    std::uint64_t modifiedTime_ = 0;
    std::uint32_t modifiedUsec_ = 0;
    // File sotto 4 GiB: offset a 32 bit. File più grandi: offset a 64 bit.
    std::variant<std::vector<std::uint32_t>, std::vector<std::uint64_t>> sparseOffsets_;
    std::list<Page> cache_; // most recently used first
    std::size_t cachedBytes_ = 0;
};
