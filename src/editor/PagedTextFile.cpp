#include "editor/PagedTextFile.hpp"

#include <algorithm>
#include <array>
#include <cstring>
#include <string_view>
#include <limits>
#include <utility>

namespace {

int utf8SequenceLength(unsigned char lead)
{
    if (lead >= 0xC2 && lead <= 0xDF) return 2;
    if (lead >= 0xE0 && lead <= 0xEF) return 3;
    if (lead >= 0xF0 && lead <= 0xF4) return 4;
    return 0;
}

bool isIncompleteUtf8Tail(const std::string& text, std::size_t offset)
{
    if (offset >= text.size()) return false;
    const int expected = utf8SequenceLength(static_cast<unsigned char>(text[offset]));
    const std::size_t remaining = text.size() - offset;
    if (expected == 0 || remaining >= static_cast<std::size_t>(expected)) return false;
    for (std::size_t i = offset + 1; i < text.size(); ++i) {
        if ((static_cast<unsigned char>(text[i]) & 0xC0u) != 0x80u) return false;
    }
    return true;
}

bool validateChunk(std::string& pending, const char* data, std::size_t length, GError** error)
{
    pending.append(data, length);
    const gchar* invalidAt = nullptr;
    if (g_utf8_validate(pending.data(), static_cast<gssize>(pending.size()), &invalidAt)) {
        pending.clear();
        return true;
    }

    const std::size_t offset = static_cast<std::size_t>(invalidAt - pending.data());
    if (isIncompleteUtf8Tail(pending, offset)) {
        pending.erase(0, offset);
        return true;
    }

    g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA,
                        "The file is not valid UTF-8 text");
    return false;
}

} // namespace

PagedTextFile::~PagedTextFile()
{
    close();
}

void PagedTextFile::close()
{
    cache_.clear();
    cachedBytes_ = 0;
    std::visit([](auto& offsets) { offsets.clear(); }, sparseOffsets_);
    sparseOffsets_.emplace<std::vector<std::uint32_t>>();
    g_clear_object(&stream_);
    g_clear_object(&file_);
    path_.clear();
    fileSize_ = 0;
    lineCount_ = 0;
    etag_.clear();
    modifiedTime_ = 0;
    modifiedUsec_ = 0;
}

bool PagedTextFile::open(const std::string& path, GError** error)
{
    close();
    file_ = g_file_new_for_path(path.c_str());
    if (!file_) {
        g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_INVALID_ARGUMENT,
                            "Could not create file handle");
        return false;
    }

    GFileInfo* info = g_file_query_info(
        file_, G_FILE_ATTRIBUTE_STANDARD_SIZE "," G_FILE_ATTRIBUTE_ETAG_VALUE ","
        G_FILE_ATTRIBUTE_TIME_MODIFIED "," G_FILE_ATTRIBUTE_TIME_MODIFIED_USEC,
        G_FILE_QUERY_INFO_NONE, nullptr, error);
    if (!info) {
        close();
        return false;
    }
    fileSize_ = static_cast<std::uint64_t>(g_file_info_get_size(info));
    if (const char* etag = g_file_info_get_etag(info)) etag_ = etag;
    modifiedTime_ = g_file_info_get_attribute_uint64(info, G_FILE_ATTRIBUTE_TIME_MODIFIED);
    modifiedUsec_ = g_file_info_get_attribute_uint32(info, G_FILE_ATTRIBUTE_TIME_MODIFIED_USEC);
    g_object_unref(info);

    stream_ = g_file_read(file_, nullptr, error);
    if (!stream_) {
        close();
        return false;
    }
    if (!G_IS_SEEKABLE(stream_) || !g_seekable_can_seek(G_SEEKABLE(stream_))) {
        g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_NOT_SUPPORTED,
                            "The file source does not support random access");
        close();
        return false;
    }

    if (!buildSparseIndex(error)) {
        close();
        return false;
    }
    path_ = path;
    return true;
}

bool PagedTextFile::sourceUnchanged(GError** error) const
{
    if (!file_) return false;
    GFileInfo* info = g_file_query_info(
        file_, G_FILE_ATTRIBUTE_STANDARD_SIZE "," G_FILE_ATTRIBUTE_ETAG_VALUE ","
        G_FILE_ATTRIBUTE_TIME_MODIFIED "," G_FILE_ATTRIBUTE_TIME_MODIFIED_USEC,
        G_FILE_QUERY_INFO_NONE, nullptr, error);
    if (!info) return false;

    const std::uint64_t size = static_cast<std::uint64_t>(g_file_info_get_size(info));
    const char* etag = g_file_info_get_etag(info);
    const std::uint64_t modified = g_file_info_get_attribute_uint64(
        info, G_FILE_ATTRIBUTE_TIME_MODIFIED);
    const std::uint32_t usec = g_file_info_get_attribute_uint32(
        info, G_FILE_ATTRIBUTE_TIME_MODIFIED_USEC);
    const bool unchanged = size == fileSize_ &&
        ((!etag_.empty() && etag && etag_ == etag) ||
         (etag_.empty() && (!etag || !*etag) &&
          modified == modifiedTime_ && usec == modifiedUsec_));
    g_object_unref(info);

    if (!unchanged) {
        g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_WRONG_ETAG,
                            "The file changed while it was open in virtual mode");
    }
    return unchanged;
}

bool PagedTextFile::buildSparseIndex(GError** error)
{
    if (!stream_) return false;
    if (!g_seekable_seek(G_SEEKABLE(stream_), 0, G_SEEK_SET, nullptr, error)) return false;

    const bool offsetsFit32 = fileSize_ <= std::numeric_limits<std::uint32_t>::max();
    if (offsetsFit32) {
        sparseOffsets_.emplace<std::vector<std::uint32_t>>();
        std::get<std::vector<std::uint32_t>>(sparseOffsets_).push_back(0);
    } else {
        sparseOffsets_.emplace<std::vector<std::uint64_t>>();
        std::get<std::vector<std::uint64_t>>(sparseOffsets_).push_back(0);
    }

    std::array<char, 64u * 1024u> buffer{};
    std::string pendingUtf8;
    pendingUtf8.reserve(4);
    std::uint64_t bytesRead = 0;
    std::uint64_t newlineCount = 0;

    while (true) {
        const gssize count = g_input_stream_read(
            G_INPUT_STREAM(stream_), buffer.data(), buffer.size(), nullptr, error);
        if (count < 0) return false;
        if (count == 0) break;

        const std::size_t length = static_cast<std::size_t>(count);
        if (!validateChunk(pendingUtf8, buffer.data(), length, error)) return false;

        const char* cursor = buffer.data();
        const char* end = cursor + length;
        while (cursor < end) {
            const char* newline = static_cast<const char*>(
                std::memchr(cursor, '\n', static_cast<std::size_t>(end - cursor)));
            if (!newline) break;
            ++newlineCount;
            if ((newlineCount % kIndexStride) == 0) {
                const auto byteIndex = static_cast<std::uint64_t>(newline - buffer.data());
                const std::uint64_t lineOffset = bytesRead + byteIndex + 1u;
                if (offsetsFit32)
                    std::get<std::vector<std::uint32_t>>(sparseOffsets_).push_back(
                        static_cast<std::uint32_t>(lineOffset));
                else
                    std::get<std::vector<std::uint64_t>>(sparseOffsets_).push_back(lineOffset);
            }
            cursor = newline + 1;
        }
        bytesRead += static_cast<std::uint64_t>(length);
    }

    if (!pendingUtf8.empty()) {
        g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA,
                            "The file ends with an incomplete UTF-8 sequence");
        return false;
    }

    lineCount_ = newlineCount + 1u; // an empty file still has one logical line
    if (bytesRead != fileSize_) {
        // Files changing while being indexed are unsafe to page by stale offsets.
        g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_FAILED,
                            "The file changed while the virtual index was being built");
        return false;
    }
    if (!sourceUnchanged(error)) return false;
    return g_seekable_seek(G_SEEKABLE(stream_), 0, G_SEEK_SET, nullptr, error);
}

bool PagedTextFile::Reader::readLine(std::string& output, std::size_t maxBytes,
                                     bool& endedByNewline, bool& reachedEof,
                                     bool& truncated, GError** error)
{
    endedByNewline = false;
    reachedEof = false;
    truncated = false;
    output.clear();

    while (true) {
        if (position >= available) {
            if (eof) {
                reachedEof = true;
                return true;
            }
            const gssize count = g_input_stream_read(
                stream, buffer.data(), buffer.size(), nullptr, error);
            if (count < 0) {
                failed = true;
                return false;
            }
            if (count == 0) {
                eof = true;
                reachedEof = true;
                return true;
            }
            position = 0;
            available = static_cast<std::size_t>(count);
        }

        const char* const segmentStart = buffer.data() + position;
        const std::size_t remaining = available - position;
        const char* newline = static_cast<const char*>(std::memchr(segmentStart, '\n', remaining));
        const std::size_t segmentLength = newline
            ? static_cast<std::size_t>(newline - segmentStart) : remaining;
        const std::size_t outputRoom = output.size() < maxBytes ? maxBytes - output.size() : 0u;
        const std::size_t copyLength = std::min(segmentLength, outputRoom);
        if (copyLength > 0) output.append(segmentStart, copyLength);
        if (copyLength < segmentLength) truncated = true;

        position += segmentLength;
        if (newline) {
            ++position; // consume LF
            endedByNewline = true;
            return true;
        }
        // Tutto il blocco corrente appartiene alla stessa riga: continua a
        // leggerla, ma conserva soltanto i byte che rientrano nel limite.
    }
}

bool PagedTextFile::readPage(std::uint64_t firstLine, Page& page, GError** error)
{
    if (!stream_ || firstLine >= lineCount_) return false;

    const std::uint64_t checkpoint = (firstLine / kIndexStride) * kIndexStride;
    const std::size_t index = static_cast<std::size_t>(checkpoint / kIndexStride);
    const std::size_t offsetCount = std::visit(
        [](const auto& offsets) { return offsets.size(); }, sparseOffsets_);
    if (index >= offsetCount) return false;
    const std::uint64_t offset = std::visit(
        [index](const auto& offsets) { return static_cast<std::uint64_t>(offsets[index]); },
        sparseOffsets_);

    if (!g_seekable_seek(G_SEEKABLE(stream_), static_cast<goffset>(offset),
                         G_SEEK_SET, nullptr, error)) return false;

    Reader reader;
    reader.stream = G_INPUT_STREAM(stream_);
    std::uint64_t currentLine = checkpoint;
    std::string discardedLine;
    while (currentLine < firstLine) {
        bool ended = false, eof = false, truncated = false;
        if (!reader.readLine(discardedLine, 0, ended, eof, truncated, error)) return false;
        if (reader.failed || (eof && !ended)) {
            g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_FAILED,
                                "The file ended before the requested indexed line");
            return false;
        }
        if (ended) ++currentLine;
    }

    page = {};
    page.firstLine = firstLine;
    page.text.reserve(std::min<std::size_t>(kMaxPageBytes, 64u * 1024u));
    const std::uint64_t wantedLines = std::min<std::uint64_t>(
        kPageLines, lineCount_ - firstLine);

    // Reserve room for a short placeholder on every omitted line. This keeps
    // page boundaries fixed even if a single source line is several megabytes.
    constexpr std::size_t kPlaceholderReserve = static_cast<std::size_t>(kPageLines) * 16u;
    constexpr std::size_t kContentLimit = kMaxPageBytes - kPlaceholderReserve;
    constexpr std::string_view kOmitted = "[line omitted]";

    std::string lineText;
    lineText.reserve(4096u);
    for (std::uint64_t row = 0; row < wantedLines; ++row) {
        if (row > 0) page.text.push_back('\n');
        const std::size_t remaining = page.text.size() < kContentLimit
            ? kContentLimit - page.text.size() : 0u;
        const bool omitWholeLine = remaining == 0;
        bool endedByNewline = false;
        bool reachedEof = false;
        bool lineTruncated = false;
        if (!reader.readLine(lineText, omitWholeLine ? 0u : remaining,
                             endedByNewline, reachedEof, lineTruncated, error))
            return false;
        if (reader.failed || (error && *error)) return false;
        // GTK usa newline LF; rimuove il CR che precede LF nei file Windows.
        if (endedByNewline && !lineText.empty() && lineText.back() == '\r')
            lineText.pop_back();

        if (lineTruncated) page.truncatedLine = true;
        if (lineTruncated && !lineText.empty()) {
            const gchar* invalidAt = nullptr;
            if (!g_utf8_validate(lineText.data(), static_cast<gssize>(lineText.size()), &invalidAt)) {
                const std::size_t invalidOffset = static_cast<std::size_t>(invalidAt - lineText.data());
                if (isIncompleteUtf8Tail(lineText, invalidOffset)) lineText.resize(invalidOffset);
                else {
                    g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA,
                                        "The requested page is not valid UTF-8 text");
                    return false;
                }
            }
        }

        if (omitWholeLine || (lineText.empty() && lineTruncated)) {
            page.text.append(kOmitted.data(), kOmitted.size());
        } else {
            page.text.append(lineText);
            if (lineTruncated) page.text += " ...";
        }

        ++page.lineCount;
        if (reachedEof && !endedByNewline && row + 1u < wantedLines) break;
    }

    const gchar* invalidAt = nullptr;
    if (!g_utf8_validate(page.text.data(), static_cast<gssize>(page.text.size()), &invalidAt)) {
        g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA,
                            "The requested page is not valid UTF-8 text");
        return false;
    }
    // Se il file cambia durante la lettura, non consegnare una pagina mista.
    if (!sourceUnchanged(error)) return false;
    return page.lineCount > 0;
}

void PagedTextFile::clearPageCache()
{
    cache_.clear();
    cachedBytes_ = 0;
}

const PagedTextFile::Page* PagedTextFile::pageForLine(std::uint64_t line, GError** error)
{
    if (lineCount_ == 0) return nullptr;
    line = std::min(line, lineCount_ - 1u);
    line = (line / kPageLines) * kPageLines;

    // Controlla la versione del file prima di usare anche una pagina in cache.
    if (!sourceUnchanged(error)) return nullptr;

    for (auto it = cache_.begin(); it != cache_.end(); ++it) {
        if (it->firstLine != line) continue;
        cache_.splice(cache_.begin(), cache_, it);
        return &cache_.front();
    }

    Page page;
    if (!readPage(line, page, error)) return nullptr;
    cachedBytes_ += page.text.size();
    cache_.push_front(std::move(page));

    while (cache_.size() > kMaxCachedPages ||
           (cachedBytes_ > (kMaxPageBytes * kMaxCachedPages) && cache_.size() > 1)) {
        cachedBytes_ -= cache_.back().text.size();
        cache_.pop_back();
    }
    return &cache_.front();
}

bool PagedTextFile::copyTo(const std::string& destination, GError** error) const
{
    if (!file_) {
        g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_CLOSED,
                            "No virtual file is open");
        return false;
    }
    if (!sourceUnchanged(error)) return false;
    GFile* target = g_file_new_for_path(destination.c_str());
    const gboolean ok = g_file_copy(file_, target, G_FILE_COPY_OVERWRITE,
                                    nullptr, nullptr, nullptr, error);
    g_object_unref(target);
    return ok;
}
