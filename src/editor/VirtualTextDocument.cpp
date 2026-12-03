#include "editor/VirtualTextDocument.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cctype>
#include <cerrno>
#include <cstring>
#include <cstdlib>
#include <filesystem>
#include <limits>
#include <system_error>
#include <utility>

#ifdef _WIN32
#  ifndef NOMINMAX
#    define NOMINMAX
#  endif
#  include <windows.h>
#  include <process.h>
#  include <io.h>
#else
#  include <unistd.h>
#endif

namespace {

std::filesystem::path pathFromUtf8(const std::string& value)
{
#if defined(__cpp_lib_char8_t)
    return std::filesystem::path(std::u8string(
        reinterpret_cast<const char8_t*>(value.data()), value.size()));
#else
    return std::filesystem::path(value);
#endif
}

std::string pathUtf8(const std::filesystem::path& path)
{
#if defined(__cpp_lib_char8_t)
    const auto value = path.u8string();
    return std::string(reinterpret_cast<const char*>(value.data()), value.size());
#else
    return path.u8string();
#endif
}

std::string filesystemError(const char* operation, const std::string& path)
{
    return std::string(operation) + " '" + path + "': " + std::strerror(errno);
}

std::string uniqueSuffix()
{
    static std::uint64_t sequence = 0;
#ifdef _WIN32
    const auto pid = static_cast<unsigned long long>(_getpid());
#else
    const auto pid = static_cast<unsigned long long>(getpid());
#endif
    const auto ticks = static_cast<unsigned long long>(
        std::chrono::steady_clock::now().time_since_epoch().count());
    return std::to_string(pid) + "-" + std::to_string(ticks) + "-" +
           std::to_string(++sequence);
}

bool wordByte(unsigned char c)
{
    return c >= 0x80u || std::isalnum(c) != 0 || c == '_';
}

unsigned char folded(unsigned char c, bool caseSensitive)
{
    return caseSensitive ? c : static_cast<unsigned char>(std::tolower(c));
}

} // namespace

VirtualTextDocument::VirtualTextDocument() = default;

VirtualTextDocument::~VirtualTextDocument()
{
    if (originalRead_) std::fclose(originalRead_);
    if (addRead_) std::fclose(addRead_);
    if (addWrite_) std::fclose(addWrite_);
    if (journal_) std::fclose(journal_);
    root_.reset();
    if (!workspacePath_.empty()) {
        std::error_code ec;
        std::filesystem::remove_all(pathFromUtf8(workspacePath_), ec);
    }
}

std::FILE* VirtualTextDocument::openUtf8(const std::string& path,
                                         const wchar_t* modeWide,
                                         const char* modeNarrow)
{
#ifdef _WIN32
    (void)modeNarrow;
    const std::wstring widePath = pathFromUtf8(path).wstring();
    return _wfopen(widePath.c_str(), modeWide);
#else
    (void)modeWide;
    return std::fopen(path.c_str(), modeNarrow);
#endif
}

bool VirtualTextDocument::seek64(std::FILE* file, std::uint64_t offset)
{
    if (!file || offset > static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max()))
        return false;
#ifdef _WIN32
    return _fseeki64(file, static_cast<__int64>(offset), SEEK_SET) == 0;
#else
    return fseeko(file, static_cast<off_t>(offset), SEEK_SET) == 0;
#endif
}

bool VirtualTextDocument::tell64(std::FILE* file, std::uint64_t& offset)
{
    if (!file) return false;
#ifdef _WIN32
    const __int64 value = _ftelli64(file);
#else
    const off_t value = ftello(file);
#endif
    if (value < 0) return false;
    offset = static_cast<std::uint64_t>(value);
    return true;
}

bool VirtualTextDocument::fileSize(std::FILE* file, std::uint64_t& size)
{
    if (!file) return false;
    std::uint64_t current = 0;
    if (!tell64(file, current)) return false;
#ifdef _WIN32
    if (_fseeki64(file, 0, SEEK_END) != 0) return false;
#else
    if (fseeko(file, 0, SEEK_END) != 0) return false;
#endif
    if (!tell64(file, size) || !seek64(file, current)) return false;
    return true;
}

bool VirtualTextDocument::atomicReplace(const std::string& temporary,
                                        const std::string& destination,
                                        std::string& error)
{
#ifdef _WIN32
    const std::wstring from = pathFromUtf8(temporary).wstring();
    const std::wstring to = pathFromUtf8(destination).wstring();
    if (!MoveFileExW(from.c_str(), to.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        error = "Unable to atomically replace '" + destination + "' (Windows error " +
                std::to_string(GetLastError()) + ")";
        return false;
    }
#else
    if (std::rename(temporary.c_str(), destination.c_str()) != 0) {
        error = filesystemError("Unable to replace", destination);
        return false;
    }
#endif
    return true;
}

bool VirtualTextDocument::validUtf8(const char* data, std::size_t length)
{
    std::size_t i = 0;
    while (i < length) {
        const unsigned char c = static_cast<unsigned char>(data[i]);
        if (c <= 0x7Fu) { ++i; continue; }
        std::size_t count = 0;
        std::uint32_t code = 0;
        if (c >= 0xC2u && c <= 0xDFu) { count = 2; code = c & 0x1Fu; }
        else if (c >= 0xE0u && c <= 0xEFu) { count = 3; code = c & 0x0Fu; }
        else if (c >= 0xF0u && c <= 0xF4u) { count = 4; code = c & 0x07u; }
        else return false;
        if (i + count > length) return false;
        for (std::size_t j = 1; j < count; ++j) {
            const unsigned char tail = static_cast<unsigned char>(data[i + j]);
            if ((tail & 0xC0u) != 0x80u) return false;
            code = (code << 6u) | (tail & 0x3Fu);
        }
        if ((count == 3 && code < 0x800u) || (count == 4 && code < 0x10000u) ||
            (code >= 0xD800u && code <= 0xDFFFu) || code > 0x10FFFFu)
            return false;
        i += count;
    }
    return true;
}

std::uint64_t VirtualTextDocument::countNewlines(const char* data, std::size_t length)
{
    std::uint64_t result = 0;
    for (std::size_t i = 0; i < length; ++i)
        if (data[i] == '\n') ++result;
    return result;
}

bool VirtualTextDocument::createWorkspace(std::string& error)
{
    // Prefer a per-user cache directory over /tmp. On Linux /tmp may be a
    // tmpfs (RAM-backed), which defeats the purpose of a disk-backed editor.
    std::vector<std::filesystem::path> bases;
#ifdef _WIN32
    if (const char* local = std::getenv("LOCALAPPDATA"); local && *local)
        bases.push_back(pathFromUtf8(local) / "IDEe" / "VirtualDocuments");
#elif defined(__APPLE__)
    if (const char* home = std::getenv("HOME"); home && *home)
        bases.push_back(pathFromUtf8(home) / "Library" / "Caches" / "IDEe" / "VirtualDocuments");
#else
    if (const char* cache = std::getenv("XDG_CACHE_HOME"); cache && *cache)
        bases.push_back(pathFromUtf8(cache) / "idee" / "virtual-documents");
    else if (const char* home = std::getenv("HOME"); home && *home)
        bases.push_back(pathFromUtf8(home) / ".cache" / "idee" / "virtual-documents");
#endif
    std::error_code tempError;
    const auto temp = std::filesystem::temp_directory_path(tempError);
    if (!tempError) bases.push_back(temp);

    for (const auto& base : bases) {
        std::error_code ec;
        std::filesystem::create_directories(base, ec);
        if (ec) continue;
        // Do not change permissions of shared bases such as /tmp; only the
        // private per-document directory below is restricted to the owner.
        for (int attempt = 0; attempt < 32; ++attempt) {
            const auto candidate = base / ("session-" + uniqueSuffix());
            ec.clear();
            if (!std::filesystem::create_directory(candidate, ec)) {
                if (ec == std::errc::file_exists) continue;
                break;
            }
            std::filesystem::permissions(candidate,
                std::filesystem::perms::owner_all,
                std::filesystem::perm_options::replace, ec);
            workspacePath_ = pathUtf8(candidate);
            addPath_ = pathUtf8(candidate / "add.dat");
            journalPath_ = pathUtf8(candidate / "undo.log");
            addWrite_ = openUtf8(addPath_, L"w+b", "w+b");
            addRead_ = openUtf8(addPath_, L"rb", "rb");
            journal_ = openUtf8(journalPath_, L"w+b", "w+b");
            if (addWrite_ && addRead_ && journal_) return true;
            error = "Unable to create the private virtual-document workspace";
            if (addWrite_) { std::fclose(addWrite_); addWrite_ = nullptr; }
            if (addRead_) { std::fclose(addRead_); addRead_ = nullptr; }
            if (journal_) { std::fclose(journal_); journal_ = nullptr; }
            std::filesystem::remove_all(candidate, ec);
            workspacePath_.clear();
        }
    }
    error = "Unable to allocate a private disk-backed virtual-document workspace";
    return false;
}

bool VirtualTextDocument::captureStamp(FileStamp& stamp, std::string& error) const
{
    std::error_code ec;
    const auto path = pathFromUtf8(sourcePath_);
    stamp.size = std::filesystem::file_size(path, ec);
    if (ec) { error = "Unable to read file size: " + ec.message(); return false; }
    const auto time = std::filesystem::last_write_time(path, ec);
    if (ec) { error = "Unable to read file timestamp: " + ec.message(); return false; }
    stamp.modifiedTicks = static_cast<std::int64_t>(time.time_since_epoch().count());
    return true;
}

bool VirtualTextDocument::sourceUnchanged(std::string& error) const
{
    FileStamp now;
    if (!captureStamp(now, error)) return false;
    if (now.size != sourceStamp_.size || now.modifiedTicks != sourceStamp_.modifiedTicks) {
        error = "The source file changed outside IDEe. Reload or save under another name to avoid overwriting external edits.";
        return false;
    }
    return true;
}

bool VirtualTextDocument::open(const std::string& path, std::string& error)
{
    if (originalRead_) { std::fclose(originalRead_); originalRead_ = nullptr; }
    if (addRead_) { std::fclose(addRead_); addRead_ = nullptr; }
    if (addWrite_) { std::fclose(addWrite_); addWrite_ = nullptr; }
    if (journal_) { std::fclose(journal_); journal_ = nullptr; }
    root_.reset();
    if (!workspacePath_.empty()) {
        std::error_code ec;
        std::filesystem::remove_all(pathFromUtf8(workspacePath_), ec);
        workspacePath_.clear();
    }
    sourcePath_ = path;
    addPath_.clear();
    journalPath_.clear();
    addEnd_ = 0;
    addWriteDirty_ = false;
    currentVersion_ = savedVersion_ = 0;
    nextVersion_ = 1;
    userActionDepth_ = 0;
    clearHistory();
    if (!createWorkspace(error)) return false;
    originalRead_ = openUtf8(path, L"rb", "rb");
    if (!originalRead_) { error = filesystemError("Unable to open", path); return false; }
    if (!captureStamp(sourceStamp_, error)) return false;
    if (!buildInitialRope(error)) return false;
    if (!sourceUnchanged(error)) return false;
    return true;
}

bool VirtualTextDocument::resetFromFile(const std::string& path, std::string& error)
{
    if (originalRead_) { std::fclose(originalRead_); originalRead_ = nullptr; }
    if (addRead_) { std::fclose(addRead_); addRead_ = nullptr; }
    if (addWrite_) { std::fclose(addWrite_); addWrite_ = nullptr; }
    if (journal_) { std::fclose(journal_); journal_ = nullptr; }
    root_.reset();
    sourcePath_ = path;
    addEnd_ = 0;
    currentVersion_ = savedVersion_ = 0;
    nextVersion_ = 1;
    userActionDepth_ = 0;
    clearHistory();
    addWrite_ = openUtf8(addPath_, L"w+b", "w+b");
    addRead_ = openUtf8(addPath_, L"rb", "rb");
    addWriteDirty_ = false;
    journal_ = openUtf8(journalPath_, L"w+b", "w+b");
    originalRead_ = openUtf8(path, L"rb", "rb");
    if (!addWrite_ || !addRead_ || !journal_ || !originalRead_) {
        error = filesystemError("Unable to reopen after save", path);
        return false;
    }
    if (!captureStamp(sourceStamp_, error)) return false;
    return buildInitialRope(error);
}

std::uint64_t VirtualTextDocument::nodeBytes(const NodePtr& node) const
{
    return nodeBytes(node.get());
}

std::uint64_t VirtualTextDocument::nodeBytes(const Node* node) const
{
    return node ? node->subtreeBytes : 0u;
}

std::uint64_t VirtualTextDocument::nodeNewlines(const NodePtr& node) const
{
    return nodeNewlines(node.get());
}

std::uint64_t VirtualTextDocument::nodeNewlines(const Node* node) const
{
    return node ? node->subtreeNewlines : 0u;
}

void VirtualTextDocument::update(Node& node)
{
    node.subtreeBytes = nodeBytes(node.left) + node.length + nodeBytes(node.right);
    node.subtreeNewlines = nodeNewlines(node.left) + node.pieceNewlines + nodeNewlines(node.right);
}

VirtualTextDocument::NodePtr VirtualTextDocument::makeNode(
    Source source, std::uint64_t offset, std::uint64_t length, std::uint64_t newlines)
{
    if (length == 0) return {};
    auto node = std::make_unique<Node>();
    node->source = source;
    node->offset = offset;
    node->length = length;
    node->pieceNewlines = newlines;
    randomState_ ^= randomState_ << 13u;
    randomState_ ^= randomState_ >> 17u;
    randomState_ ^= randomState_ << 5u;
    node->priority = randomState_;
    update(*node);
    return node;
}

const VirtualTextDocument::Node* VirtualTextDocument::rightmost(const Node* node)
{
    while (node && node->right) node = node->right.get();
    return node;
}

const VirtualTextDocument::Node* VirtualTextDocument::leftmost(const Node* node)
{
    while (node && node->left) node = node->left.get();
    return node;
}

VirtualTextDocument::NodePtr VirtualTextDocument::popRightmost(NodePtr root, NodePtr& extracted)
{
    if (!root) return {};
    if (!root->right) {
        extracted = std::move(root);
        NodePtr remainder = std::move(extracted->left);
        extracted->left.reset();
        update(*extracted);
        return remainder;
    }
    root->right = popRightmost(std::move(root->right), extracted);
    update(*root);
    return root;
}

VirtualTextDocument::NodePtr VirtualTextDocument::popLeftmost(NodePtr root, NodePtr& extracted)
{
    if (!root) return {};
    if (!root->left) {
        extracted = std::move(root);
        NodePtr remainder = std::move(extracted->right);
        extracted->right.reset();
        update(*extracted);
        return remainder;
    }
    root->left = popLeftmost(std::move(root->left), extracted);
    update(*root);
    return root;
}

VirtualTextDocument::NodePtr VirtualTextDocument::mergeRaw(NodePtr left, NodePtr right)
{
    if (!left) return right;
    if (!right) return left;
    if (left->priority <= right->priority) {
        left->right = mergeRaw(std::move(left->right), std::move(right));
        update(*left);
        return left;
    }
    right->left = mergeRaw(std::move(left), std::move(right->left));
    update(*right);
    return right;
}

VirtualTextDocument::NodePtr VirtualTextDocument::merge(NodePtr left, NodePtr right)
{
    if (!left) return right;
    if (!right) return left;

    const Node* a = rightmost(left.get());
    const Node* b = leftmost(right.get());
    const bool contiguousAdd = a && b && a->source == Source::Add && b->source == Source::Add &&
        a->offset + a->length == b->offset && a->length + b->length <= kCoalesceBytes;
    if (!contiguousAdd) return mergeRaw(std::move(left), std::move(right));

    NodePtr leftPiece, rightPiece;
    left = popRightmost(std::move(left), leftPiece);
    right = popLeftmost(std::move(right), rightPiece);
    NodePtr combined = makeNode(Source::Add, leftPiece->offset,
        leftPiece->length + rightPiece->length,
        leftPiece->pieceNewlines + rightPiece->pieceNewlines);
    return mergeRaw(mergeRaw(std::move(left), std::move(combined)), std::move(right));
}

std::FILE* VirtualTextDocument::sourceFile(Source source) const
{
    return source == Source::Original ? originalRead_ : addRead_;
}

bool VirtualTextDocument::readSource(Source source, std::uint64_t offset,
                                     char* destination, std::size_t length) const
{
    std::FILE* file = sourceFile(source);
    if (!file) return false;
    if (source == Source::Add && addWriteDirty_) {
        if (!addWrite_ || std::fflush(addWrite_) != 0) return false;
        addWriteDirty_ = false;
    }
    if (!seek64(file, offset)) return false;
    return std::fread(destination, 1, length, file) == length;
}

bool VirtualTextDocument::buildInitialRope(std::string& error)
{
    if (!originalRead_) { error = "No source file is open"; return false; }
    std::uint64_t size = 0;
    if (!fileSize(originalRead_, size)) { error = "Unable to determine source size"; return false; }
    root_.reset();
    std::array<char, kPieceBytes> block{};
    std::uint64_t offset = 0;
    while (offset < size) {
        const std::size_t wanted = static_cast<std::size_t>(
            std::min<std::uint64_t>(block.size(), size - offset));
        if (!readSource(Source::Original, offset, block.data(), wanted)) {
            error = "Unable to read source file while building the piece table";
            return false;
        }
        // Piece boundaries may split UTF-8 sequences, but reads concatenate
        // adjacent pieces before displaying a page. Validate the entire source
        // at page boundaries instead of allocating a copy of the full file.
        root_ = merge(std::move(root_), makeNode(
            Source::Original, offset, wanted, countNewlines(block.data(), wanted)));
        offset += wanted;
    }
    return true;
}

bool VirtualTextDocument::writeAdd(const char* data, std::size_t length,
                                   std::uint64_t& offset, std::string& error)
{
    offset = addEnd_;
    if (length == 0) return true;
    if (!addWrite_ || !seek64(addWrite_, addEnd_) ||
        std::fwrite(data, 1, length, addWrite_) != length) {
        error = "Unable to append text to the virtual document's data store";
        return false;
    }
    addEnd_ += static_cast<std::uint64_t>(length);
    addWriteDirty_ = true;
    return true;
}

bool VirtualTextDocument::appendRangeToBuffer(const Node* node,
                                               std::uint64_t rangeStart,
                                               std::uint64_t rangeLength,
                                               std::string& output,
                                               std::string& error) const
{
    if (!node || rangeLength == 0) return true;
    const std::uint64_t leftBytes = nodeBytes(node->left);
    std::uint64_t cursor = rangeStart;
    std::uint64_t remaining = rangeLength;

    if (cursor < leftBytes) {
        const std::uint64_t take = std::min(remaining, leftBytes - cursor);
        if (!appendRangeToBuffer(node->left.get(), cursor, take, output, error)) return false;
        remaining -= take;
        cursor = 0;
    } else {
        cursor -= leftBytes;
    }

    if (remaining > 0 && cursor < node->length) {
        const std::uint64_t take = std::min(remaining, node->length - cursor);
        const std::size_t oldSize = output.size();
        if (take > static_cast<std::uint64_t>(std::numeric_limits<std::size_t>::max() - oldSize)) {
            error = "Requested text range is too large for this process";
            return false;
        }
        output.resize(oldSize + static_cast<std::size_t>(take));
        if (!readSource(node->source, node->offset + cursor,
                        output.data() + oldSize, static_cast<std::size_t>(take))) {
            output.resize(oldSize);
            error = "Unable to read a piece of the virtual document";
            return false;
        }
        remaining -= take;
        cursor = 0;
    } else if (remaining > 0) {
        cursor -= node->length;
    }

    if (remaining > 0)
        return appendRangeToBuffer(node->right.get(), cursor, remaining, output, error);
    return true;
}

bool VirtualTextDocument::writeRangeToFile(const Node* node,
                                            std::uint64_t rangeStart,
                                            std::uint64_t rangeLength,
                                            std::FILE* output,
                                            std::string& error) const
{
    if (!node || rangeLength == 0) return true;
    const std::uint64_t leftBytes = nodeBytes(node->left);
    std::uint64_t cursor = rangeStart;
    std::uint64_t remaining = rangeLength;

    if (cursor < leftBytes) {
        const std::uint64_t take = std::min(remaining, leftBytes - cursor);
        if (!writeRangeToFile(node->left.get(), cursor, take, output, error)) return false;
        remaining -= take;
        cursor = 0;
    } else {
        cursor -= leftBytes;
    }

    if (remaining > 0 && cursor < node->length) {
        const std::uint64_t take = std::min(remaining, node->length - cursor);
        std::array<char, 8192> buffer{};
        std::uint64_t done = 0;
        while (done < take) {
            const std::size_t amount = static_cast<std::size_t>(
                std::min<std::uint64_t>(buffer.size(), take - done));
            if (!readSource(node->source, node->offset + cursor + done,
                            buffer.data(), amount) ||
                std::fwrite(buffer.data(), 1, amount, output) != amount) {
                error = "Unable to stream the virtual document to the destination";
                return false;
            }
            done += amount;
        }
        remaining -= take;
        cursor = 0;
    } else if (remaining > 0) {
        cursor -= node->length;
    }

    if (remaining > 0)
        return writeRangeToFile(node->right.get(), cursor, remaining, output, error);
    return true;
}

bool VirtualTextDocument::readRange(std::uint64_t byteOffset,
                                    std::uint64_t byteLength,
                                    std::string& output,
                                    std::string& error) const
{
    const std::uint64_t total = nodeBytes(root_);
    if (byteOffset > total || byteLength > total - byteOffset) {
        error = "Requested text range is outside the document";
        return false;
    }
    if (byteLength > static_cast<std::uint64_t>(std::numeric_limits<std::size_t>::max())) {
        error = "Requested text range is too large for this process";
        return false;
    }
    output.clear();
    output.reserve(static_cast<std::size_t>(byteLength));
    return appendRangeToBuffer(root_.get(), byteOffset, byteLength, output, error);
}

std::uint64_t VirtualTextDocument::countNewlinesBefore(
    const Node* node, std::uint64_t bytePosition, std::string& error) const
{
    if (!node || bytePosition == 0) return 0;
    bytePosition = std::min(bytePosition, node->subtreeBytes);
    const std::uint64_t leftBytes = nodeBytes(node->left);
    if (bytePosition <= leftBytes)
        return countNewlinesBefore(node->left.get(), bytePosition, error);

    std::uint64_t result = nodeNewlines(node->left);
    bytePosition -= leftBytes;
    const std::uint64_t inPiece = std::min(bytePosition, node->length);
    if (inPiece > 0) {
        std::array<char, 8192> buffer{};
        std::uint64_t done = 0;
        while (done < inPiece) {
            const std::size_t amount = static_cast<std::size_t>(
                std::min<std::uint64_t>(buffer.size(), inPiece - done));
            if (!readSource(node->source, node->offset + done, buffer.data(), amount)) {
                error = "Unable to inspect line endings in the virtual document";
                return result;
            }
            result += countNewlines(buffer.data(), amount);
            done += amount;
        }
    }
    if (bytePosition <= node->length) return result;
    return result + countNewlinesBefore(node->right.get(), bytePosition - node->length, error);
}

bool VirtualTextDocument::findNewline(const Node* node, std::uint64_t ordinal,
                                      std::uint64_t baseOffset,
                                      std::uint64_t& found,
                                      std::string& error) const
{
    if (!node || ordinal >= nodeNewlines(node)) return false;
    const std::uint64_t leftLines = nodeNewlines(node->left);
    const std::uint64_t leftBytes = nodeBytes(node->left);
    if (ordinal < leftLines)
        return findNewline(node->left.get(), ordinal, baseOffset, found, error);

    ordinal -= leftLines;
    if (ordinal < node->pieceNewlines) {
        std::array<char, 8192> buffer{};
        std::uint64_t consumed = 0;
        std::uint64_t seen = 0;
        while (consumed < node->length) {
            const std::size_t amount = static_cast<std::size_t>(
                std::min<std::uint64_t>(buffer.size(), node->length - consumed));
            if (!readSource(node->source, node->offset + consumed, buffer.data(), amount)) {
                error = "Unable to locate a line in the virtual document";
                return false;
            }
            for (std::size_t i = 0; i < amount; ++i) {
                if (buffer[i] == '\n') {
                    if (seen == ordinal) {
                        found = baseOffset + leftBytes + consumed + i;
                        return true;
                    }
                    ++seen;
                }
            }
            consumed += amount;
        }
        return false;
    }
    return findNewline(node->right.get(), ordinal - node->pieceNewlines,
                       baseOffset + leftBytes + node->length, found, error);
}

std::uint64_t VirtualTextDocument::byteOffsetForLine(std::uint64_t line) const
{
    const std::uint64_t totalLines = lineCount();
    if (line == 0) return 0;
    if (line >= totalLines) return byteSize();
    std::uint64_t found = 0;
    std::string ignored;
    if (!findNewline(root_.get(), line - 1u, 0, found, ignored)) return byteSize();
    return found + 1u;
}

std::uint64_t VirtualTextDocument::lineForByteOffset(std::uint64_t byteOffset) const
{
    std::string ignored;
    return countNewlinesBefore(root_.get(), std::min(byteOffset, byteSize()), ignored);
}

bool VirtualTextDocument::readPage(std::uint64_t firstLine, Page& page,
                                   std::string& error) const
{
    const std::uint64_t totalLines = lineCount();
    if (totalLines == 0) { error = "The virtual document has no lines"; return false; }
    firstLine = std::min(firstLine, totalLines - 1u);
    const std::uint64_t endLine = std::min(totalLines, firstLine + kPageLines);
    const std::uint64_t startByte = byteOffsetForLine(firstLine);
    const std::uint64_t endByte = byteOffsetForLine(endLine);
    const std::uint64_t wanted = endByte >= startByte ? endByte - startByte : 0;

    // A single enormous line must remain editable. In that case the page is a
    // byte window in the middle of the line, not a read-only truncated line.
    if (wanted > kPageBytes) return readWindow(startByte, page, error);

    page = {};
    if (wanted > 0 && !readRange(startByte, wanted, page.text, error)) return false;
    if (!validUtf8(page.text.data(), page.text.size())) {
        error = "The requested page contains invalid UTF-8 data";
        return false;
    }

    page.firstLine = firstLine;
    page.byteStart = startByte;
    page.lineByteStarts.clear();
    page.lineByteStarts.push_back(0);
    for (std::size_t i = 0; i < page.text.size(); ++i) {
        if (page.text[i] == '\n' && i + 1u <= std::numeric_limits<std::uint32_t>::max())
            page.lineByteStarts.push_back(static_cast<std::uint32_t>(i + 1u));
    }
    page.lineCount = std::max<std::uint64_t>(1u, page.lineByteStarts.size());
    if (page.text.size() == wanted && endLine > firstLine)
        page.lineCount = std::min<std::uint64_t>(endLine - firstLine, page.lineCount);
    page.truncated = false;
    page.startsMidLine = false;
    page.continuesLine = false;
    return true;
}

bool VirtualTextDocument::readWindow(std::uint64_t byteOffset, Page& page,
                                     std::string& error) const
{
    const std::uint64_t total = byteSize();
    byteOffset = std::min(byteOffset, total);

    // If a caller gives an offset inside a UTF-8 continuation sequence, move
    // to the beginning of that code point (at most three bytes backwards).
    for (unsigned back = 0; byteOffset > 0 && back < 3; ++back) {
        char c = 0;
        if (!readByte(byteOffset, c, error)) return false;
        if ((static_cast<unsigned char>(c) & 0xC0u) != 0x80u) break;
        --byteOffset;
    }

    const std::uint64_t amount = std::min<std::uint64_t>(kPageBytes, total - byteOffset);
    page = {};
    page.byteStart = byteOffset;
    if (amount && !readRange(byteOffset, amount, page.text, error)) return false;

    // A byte window may end halfway through a UTF-8 character. Drop only the
    // incomplete suffix; malformed sequences elsewhere remain hard errors.
    if (!validUtf8(page.text.data(), page.text.size())) {
        std::size_t prefix = page.text.size();
        while (prefix > 0 &&
               (static_cast<unsigned char>(page.text[prefix - 1]) & 0xC0u) == 0x80u)
            --prefix;
        if (prefix == page.text.size()) {
            if (prefix > 0) {
                const unsigned char lead = static_cast<unsigned char>(page.text[prefix - 1]);
                const std::size_t expected = lead >= 0xF0u ? 4u : (lead >= 0xE0u ? 3u : 2u);
                if (expected > 1u) prefix -= 1u;
            }
        } else if (prefix > 0) {
            const unsigned char lead = static_cast<unsigned char>(page.text[prefix - 1]);
            const std::size_t expected = lead >= 0xF0u ? 4u : (lead >= 0xE0u ? 3u : 2u);
            if (page.text.size() - (prefix - 1u) < expected) prefix -= 1u;
        }
        page.text.resize(prefix);
        if (!validUtf8(page.text.data(), page.text.size())) {
            error = "The requested window contains invalid UTF-8 data";
            return false;
        }
    }

    page.firstLine = lineForByteOffset(byteOffset);
    page.lineByteStarts.push_back(0);
    for (std::size_t i = 0; i < page.text.size(); ++i) {
        if (page.text[i] == '\n' && i + 1u <= std::numeric_limits<std::uint32_t>::max())
            page.lineByteStarts.push_back(static_cast<std::uint32_t>(i + 1u));
    }
    page.lineCount = std::max<std::uint64_t>(1u, page.lineByteStarts.size());
    if (byteOffset > 0) {
        char previous = 0;
        if (!readByte(byteOffset - 1u, previous, error)) return false;
        page.startsMidLine = previous != '\n';
    }
    const std::uint64_t nextOffset = byteOffset + page.text.size();
    if (nextOffset < total && !page.text.empty())
        page.continuesLine = page.text.back() != '\n';
    page.truncated = false;
    return true;
}

bool VirtualTextDocument::appendRangeToAdd(std::uint64_t byteOffset,
                                           std::uint64_t byteLength,
                                           std::uint64_t& addOffset,
                                           std::string& error)
{
    addOffset = addEnd_;
    if (byteLength == 0) return true;
    if (addWriteDirty_) {
        if (!addWrite_ || std::fflush(addWrite_) != 0) {
            error = "Unable to flush inserted text before preserving an edit";
            return false;
        }
        addWriteDirty_ = false;
    }
    if (!seek64(addWrite_, addEnd_) ||
        !writeRangeToFile(root_.get(), byteOffset, byteLength, addWrite_, error)) return false;
    addEnd_ += byteLength;
    addWriteDirty_ = true;
    return true;
}

bool VirtualTextDocument::buildTreeFromSource(Source source, std::uint64_t offset,
                                               std::uint64_t length, NodePtr& output,
                                               std::string& error)
{
    std::array<char, kPieceBytes> buffer{};
    std::uint64_t consumed = 0;
    while (consumed < length) {
        const std::size_t amount = static_cast<std::size_t>(
            std::min<std::uint64_t>(buffer.size(), length - consumed));
        if (!readSource(source, offset + consumed, buffer.data(), amount)) {
            error = "Unable to read inserted text from the piece data store";
            return false;
        }
        output = merge(std::move(output), makeNode(
            source, offset + consumed, amount, countNewlines(buffer.data(), amount)));
        consumed += amount;
    }
    return true;
}

bool VirtualTextDocument::split(NodePtr root, std::uint64_t bytePosition,
                                NodePtr& left, NodePtr& right,
                                std::string& error)
{
    if (!root) { left.reset(); right.reset(); return true; }
    bytePosition = std::min(bytePosition, nodeBytes(root));
    const std::uint64_t leftBytes = nodeBytes(root->left);
    const std::uint64_t pieceEnd = leftBytes + root->length;

    if (bytePosition < leftBytes) {
        NodePtr a, b;
        if (!split(std::move(root->left), bytePosition, a, b, error)) return false;
        root->left = std::move(b);
        update(*root);
        left = std::move(a);
        right = std::move(root);
        return true;
    }
    if (bytePosition > pieceEnd) {
        NodePtr a, b;
        if (!split(std::move(root->right), bytePosition - pieceEnd, a, b, error)) return false;
        root->right = std::move(a);
        update(*root);
        left = std::move(root);
        right = std::move(b);
        return true;
    }

    const std::uint64_t local = bytePosition - leftBytes;
    NodePtr oldLeft = std::move(root->left);
    NodePtr oldRight = std::move(root->right);
    if (local == 0) {
        left = std::move(oldLeft);
        root->left.reset();
        root->right = std::move(oldRight);
        update(*root);
        right = std::move(root);
        return true;
    }
    if (local == root->length) {
        root->left = std::move(oldLeft);
        root->right.reset();
        update(*root);
        left = std::move(root);
        right = std::move(oldRight);
        return true;
    }

    const std::uint64_t rightLength = root->length - local;
    auto countSegment = [&](std::uint64_t segmentOffset, std::uint64_t segmentLength,
                            std::uint64_t& newlines) -> bool {
        std::array<char, 8192> scratch{};
        newlines = 0;
        std::uint64_t consumed = 0;
        while (consumed < segmentLength) {
            const std::size_t amount = static_cast<std::size_t>(
                std::min<std::uint64_t>(scratch.size(), segmentLength - consumed));
            if (!readSource(root->source, root->offset + segmentOffset + consumed,
                            scratch.data(), amount)) return false;
            newlines += countNewlines(scratch.data(), amount);
            consumed += amount;
        }
        return true;
    };
    std::uint64_t leftNl = 0, rightNl = 0;
    if (!countSegment(0, local, leftNl) ||
        !countSegment(local, rightLength, rightNl)) {
        error = "Unable to split a virtual rope piece";
        return false;
    }
    NodePtr first = makeNode(root->source, root->offset, local, leftNl);
    NodePtr second = makeNode(root->source, root->offset + local, rightLength, rightNl);
    left = merge(std::move(oldLeft), std::move(first));
    right = merge(std::move(second), std::move(oldRight));
    return true;
}

bool VirtualTextDocument::replaceWithAddPiece(std::uint64_t position,
                                               std::uint64_t eraseLength,
                                               std::uint64_t addOffset,
                                               std::uint64_t addLength,
                                               std::string& error)
{
    if (position > byteSize() || eraseLength > byteSize() - position) {
        error = "Edit range is outside the virtual document";
        return false;
    }
    NodePtr before, tail, discarded, after;
    if (!split(std::move(root_), position, before, tail, error)) return false;
    if (!split(std::move(tail), eraseLength, discarded, after, error)) {
        root_ = merge(std::move(before), std::move(tail));
        return false;
    }
    NodePtr inserted;
    if (addLength && !buildTreeFromSource(Source::Add, addOffset, addLength, inserted, error)) {
        root_ = merge(merge(std::move(before), std::move(discarded)), std::move(after));
        return false;
    }
    root_ = merge(merge(std::move(before), std::move(inserted)), std::move(after));
    return true;
}

bool VirtualTextDocument::appendJournal(const JournalRecord& record,
                                        std::uint64_t& recordIndex,
                                        std::string& error)
{
    if (!journal_ || journalRecordCount_ >
        std::numeric_limits<std::uint64_t>::max() / sizeof(JournalRecord)) {
        error = "Undo journal is unavailable or too large";
        return false;
    }
    recordIndex = journalRecordCount_;
    const std::uint64_t offset = recordIndex * sizeof(JournalRecord);
    if (!seek64(journal_, offset) ||
        std::fwrite(&record, sizeof(record), 1, journal_) != 1) {
        error = "Unable to append an undo record to disk";
        return false;
    }
    return true;
}

bool VirtualTextDocument::readJournal(std::uint64_t recordIndex,
                                      JournalRecord& record,
                                      std::string& error) const
{
    if (!journal_ || recordIndex >= journalRecordCount_ ||
        recordIndex > std::numeric_limits<std::uint64_t>::max() / sizeof(JournalRecord)) {
        error = "Undo journal record is outside the journal";
        return false;
    }
    const std::uint64_t offset = recordIndex * sizeof(JournalRecord);
    if (std::fflush(journal_) != 0 || !seek64(journal_, offset) ||
        std::fread(&record, sizeof(record), 1, journal_) != 1) {
        error = "Unable to read an undo record from disk";
        return false;
    }
    return true;
}

bool VirtualTextDocument::writeJournal(std::uint64_t recordIndex,
                                       const JournalRecord& record,
                                       std::string& error)
{
    if (!journal_ || recordIndex >= journalRecordCount_ ||
        recordIndex > std::numeric_limits<std::uint64_t>::max() / sizeof(JournalRecord)) {
        error = "Undo journal record is outside the journal";
        return false;
    }
    const std::uint64_t offset = recordIndex * sizeof(JournalRecord);
    if (std::fflush(journal_) != 0 || !seek64(journal_, offset) ||
        std::fwrite(&record, sizeof(record), 1, journal_) != 1 ||
        std::fflush(journal_) != 0) {
        error = "Unable to update the Undo journal";
        return false;
    }
    return true;
}

bool VirtualTextDocument::truncateJournal(std::uint64_t recordCount,
                                         std::string& error)
{
    if (!journal_ || recordCount >
        std::numeric_limits<std::uint64_t>::max() / sizeof(JournalRecord)) {
        error = "Undo journal cannot be truncated";
        return false;
    }
    if (std::fflush(journal_) != 0) {
        error = "Unable to flush Undo journal before truncating it";
        return false;
    }
    const std::uint64_t bytes = recordCount * sizeof(JournalRecord);
#ifdef _WIN32
    if (_chsize_s(_fileno(journal_), bytes) != 0) {
#else
    if (ftruncate(fileno(journal_), static_cast<off_t>(bytes)) != 0) {
#endif
        error = "Unable to truncate the Undo journal";
        return false;
    }
    if (!seek64(journal_, bytes)) {
        error = "Unable to seek to the end of the Undo journal";
        return false;
    }
    journalRecordCount_ = recordCount;
    journalCursor_ = std::min(journalCursor_, journalRecordCount_);
    return true;
}

void VirtualTextDocument::clearHistory()
{
    journalRecordCount_ = 0;
    journalCursor_ = 0;
    compoundGroup_ = false;
    compoundStart_ = 0;
}

void VirtualTextDocument::finalizeUndoGroup()
{
    if (journalRecordCount_ <= compoundStart_ || journalRecordCount_ == 0) return;
    JournalRecord last{};
    std::string error;
    if (!readJournal(journalRecordCount_ - 1u, last, error)) return;
    last.flags = static_cast<std::uint8_t>(last.flags | 0x01u);
    if (!writeJournal(journalRecordCount_ - 1u, last, error)) return;
    journalCursor_ = journalRecordCount_;
}

void VirtualTextDocument::beginUndoGroup()
{
    if (compoundGroup_) return;
    if (journalCursor_ < journalRecordCount_) {
        std::string error;
        if (!truncateJournal(journalCursor_, error)) return;
    }
    compoundGroup_ = true;
    compoundStart_ = journalRecordCount_;
}

void VirtualTextDocument::endUndoGroup()
{
    if (!compoundGroup_) return;
    compoundGroup_ = false;
    finalizeUndoGroup();
}

bool VirtualTextDocument::replace(std::uint64_t byteOffset,
                                  std::uint64_t byteLength,
                                  std::string_view inserted,
                                  std::string& error)
{
    error.clear();
    const std::uint64_t totalBytes = byteSize();
    if (byteOffset > totalBytes || byteLength > totalBytes - byteOffset) {
        error = "Edit range is outside the virtual document";
        return false;
    }
    auto isBoundary = [&](std::uint64_t position) -> bool {
        if (position == 0 || position == totalBytes) return true;
        char value = 0;
        if (!readByte(position, value, error)) return false;
        return (static_cast<unsigned char>(value) & 0xC0u) != 0x80u;
    };
    if (!isBoundary(byteOffset) || !isBoundary(byteOffset + byteLength)) {
        if (error.empty()) error = "Edit positions must be UTF-8 character boundaries";
        return false;
    }
    if (!validUtf8(inserted.data(), inserted.size())) {
        error = "Inserted text is not valid UTF-8";
        return false;
    }
    if (byteLength == 0 && inserted.empty()) return true;

    const bool ownGroup = !compoundGroup_;
    if (ownGroup) beginUndoGroup();
    if (!compoundGroup_) {
        error = "Unable to prepare the Undo journal";
        return false;
    }

    std::uint64_t beforeOffset = addEnd_;
    if (!appendRangeToAdd(byteOffset, byteLength, beforeOffset, error)) {
        if (ownGroup) endUndoGroup();
        return false;
    }
    std::uint64_t afterOffset = addEnd_;
    if (!writeAdd(inserted.data(), inserted.size(), afterOffset, error)) {
        if (ownGroup) endUndoGroup();
        return false;
    }

    JournalRecord record{};
    record.position = byteOffset;
    record.beforeOffset = beforeOffset;
    record.beforeLength = byteLength;
    record.afterOffset = afterOffset;
    record.afterLength = inserted.size();
    record.beforeVersion = currentVersion_;
    record.afterVersion = nextVersion_++;
    std::uint64_t recordIndex = 0;
    if (!appendJournal(record, recordIndex, error)) {
        if (ownGroup) endUndoGroup();
        return false;
    }
    if (!replaceWithAddPiece(byteOffset, byteLength, afterOffset, inserted.size(), error)) {
        if (ownGroup) endUndoGroup();
        return false;
    }

    ++journalRecordCount_;
    journalCursor_ = journalRecordCount_;
    currentVersion_ = record.afterVersion;
    if (ownGroup) endUndoGroup();
    return true;
}

bool VirtualTextDocument::applyRecord(const JournalRecord& record,
                                      bool reverse, std::string& error)
{
    const std::uint64_t eraseLength = reverse ? record.afterLength : record.beforeLength;
    const std::uint64_t insertOffset = reverse ? record.beforeOffset : record.afterOffset;
    const std::uint64_t insertLength = reverse ? record.beforeLength : record.afterLength;
    const std::uint64_t targetVersion = reverse ? record.beforeVersion : record.afterVersion;
    if (!replaceWithAddPiece(record.position, eraseLength,
                             insertOffset, insertLength, error)) return false;
    currentVersion_ = targetVersion;
    return true;
}

bool VirtualTextDocument::undo(std::string& error)
{
    error.clear();
    if (!canUndo() || compoundGroup_) return false;
    std::uint64_t first = journalCursor_ - 1u;
    JournalRecord record{};
    while (first > 0) {
        if (!readJournal(first - 1u, record, error)) return false;
        if ((record.flags & 0x01u) != 0u) break;
        --first;
    }
    for (std::uint64_t i = journalCursor_; i > first; --i) {
        if (!readJournal(i - 1u, record, error) || !applyRecord(record, true, error))
            return false;
    }
    journalCursor_ = first;
    return true;
}

bool VirtualTextDocument::redo(std::string& error)
{
    error.clear();
    if (!canRedo() || compoundGroup_) return false;
    std::uint64_t i = journalCursor_;
    JournalRecord record{};
    while (i < journalRecordCount_) {
        if (!readJournal(i, record, error) || !applyRecord(record, false, error))
            return false;
        ++i;
        if ((record.flags & 0x01u) != 0u) {
            journalCursor_ = i;
            return true;
        }
    }
    error = "Undo journal ends with an incomplete group";
    return false;
}

bool VirtualTextDocument::canUndo() const
{
    return journalCursor_ > 0;
}

bool VirtualTextDocument::canRedo() const
{
    return journalCursor_ < journalRecordCount_;
}

void VirtualTextDocument::beginUserAction()
{
    if (userActionDepth_++ == 0u) beginUndoGroup();
}

void VirtualTextDocument::endUserAction()
{
    if (userActionDepth_ == 0u) return;
    if (--userActionDepth_ == 0u) {
        endUndoGroup();
        if (addWrite_ && std::fflush(addWrite_) == 0) addWriteDirty_ = false;
        if (journal_) std::fflush(journal_);
    }
}

bool VirtualTextDocument::readByte(std::uint64_t byteOffset, char& value,
                                   std::string& error) const
{
    std::string one;
    if (!readRange(byteOffset, 1, one, error) || one.empty()) return false;
    value = one[0];
    return true;
}

bool VirtualTextDocument::findNext(std::string_view needle,
                                    std::uint64_t startByte,
                                    bool caseSensitive,
                                    bool wholeWord,
                                    bool backwards,
                                    std::uint64_t& foundByte,
                                    std::string& error) const
{
    error.clear();
    const std::uint64_t total = byteSize();
    if (needle.empty() || needle.size() > total) return false;
    startByte = std::min(startByte, total);

    const auto equalByte = [caseSensitive](unsigned char a, unsigned char b) {
        return folded(a, caseSensitive) == folded(b, caseSensitive);
    };
    auto makePrefix = [&](std::string_view pattern) {
        std::vector<std::size_t> prefix(pattern.size(), 0);
        for (std::size_t i = 1, j = 0; i < pattern.size(); ++i) {
            while (j > 0 && !equalByte(static_cast<unsigned char>(pattern[i]),
                                       static_cast<unsigned char>(pattern[j])))
                j = prefix[j - 1u];
            if (equalByte(static_cast<unsigned char>(pattern[i]),
                          static_cast<unsigned char>(pattern[j]))) ++j;
            prefix[i] = j;
        }
        return prefix;
    };
    auto boundaryMatches = [&](std::uint64_t position) -> bool {
        if (!wholeWord) return true;
        char before = 0, after = 0;
        if (position > 0 && !readByte(position - 1u, before, error)) return false;
        if (position + needle.size() < total &&
            !readByte(position + needle.size(), after, error)) return false;
        if (!error.empty()) return false;
        return (position == 0 || !wordByte(static_cast<unsigned char>(before))) &&
               (position + needle.size() == total ||
                !wordByte(static_cast<unsigned char>(after)));
    };

    if (!backwards) {
        // Resume just far enough before the cursor to preserve a possible
        // pattern prefix crossing the requested start position.
        const std::uint64_t scanStart = startByte >= needle.size() - 1u
            ? startByte - (needle.size() - 1u) : 0u;
        const auto prefix = makePrefix(needle);
        std::uint64_t cursor = scanStart;
        std::size_t matched = 0;
        while (cursor < total) {
            const std::size_t amount = static_cast<std::size_t>(
                std::min<std::uint64_t>(kIoChunkBytes, total - cursor));
            std::string chunk;
            if (!readRange(cursor, amount, chunk, error)) return false;
            for (std::size_t i = 0; i < chunk.size(); ++i) {
                const unsigned char c = static_cast<unsigned char>(chunk[i]);
                while (matched > 0 && !equalByte(c, static_cast<unsigned char>(needle[matched])))
                    matched = prefix[matched - 1u];
                if (equalByte(c, static_cast<unsigned char>(needle[matched]))) ++matched;
                if (matched == needle.size()) {
                    const std::uint64_t position = cursor + i + 1u - needle.size();
                    if (position >= startByte && boundaryMatches(position)) {
                        foundByte = position;
                        return true;
                    }
                    if (!error.empty()) return false;
                    matched = prefix[matched - 1u];
                }
            }
            cursor += amount;
        }
        return false;
    }

    // Reverse KMP lets the previous-result command start at the caret rather
    // than rescanning the entire document from byte zero.
    std::string reversed(needle.rbegin(), needle.rend());
    const auto prefix = makePrefix(reversed);
    const std::uint64_t scanEnd = startByte > total - needle.size()
        ? total : startByte + needle.size();
    std::uint64_t cursor = scanEnd;
    std::size_t matched = 0;
    while (cursor > 0) {
        const std::size_t amount = static_cast<std::size_t>(
            std::min<std::uint64_t>(kIoChunkBytes, cursor));
        const std::uint64_t blockStart = cursor - amount;
        std::string chunk;
        if (!readRange(blockStart, amount, chunk, error)) return false;
        for (std::size_t i = chunk.size(); i-- > 0;) {
            const unsigned char c = static_cast<unsigned char>(chunk[i]);
            while (matched > 0 && !equalByte(c, static_cast<unsigned char>(reversed[matched])))
                matched = prefix[matched - 1u];
            if (equalByte(c, static_cast<unsigned char>(reversed[matched]))) ++matched;
            if (matched == reversed.size()) {
                const std::uint64_t position = blockStart + i;
                if (position <= startByte && boundaryMatches(position)) {
                    foundByte = position;
                    return true;
                }
                if (!error.empty()) return false;
                matched = prefix[matched - 1u];
            }
        }
        cursor = blockStart;
    }
    return false;
}

int VirtualTextDocument::replaceAll(std::string_view needle,
                                    std::string_view replacement,
                                    bool caseSensitive,
                                    bool wholeWord,
                                    std::string& error)
{
    error.clear();
    if (needle.empty() || needle.size() > byteSize()) return 0;
    if (!validUtf8(needle.data(), needle.size()) ||
        !validUtf8(replacement.data(), replacement.size())) {
        error = "Search and replacement text must be valid UTF-8";
        return 0;
    }

    // Stream the transformed document to a temporary file in one pass. This
    // avoids the previous O(file_size * number_of_matches) repeated rescans
    // and never stores all match positions in RAM.
    std::FILE* spool = std::tmpfile();
    if (!spool) { error = "Unable to create the temporary replacement stream"; return 0; }
    const std::uint64_t originalSize = byteSize();

    std::vector<std::size_t> prefix(needle.size(), 0);
    for (std::size_t i = 1, j = 0; i < needle.size(); ++i) {
        while (j > 0 && folded(static_cast<unsigned char>(needle[i]), caseSensitive) !=
                        folded(static_cast<unsigned char>(needle[j]), caseSensitive))
            j = prefix[j - 1u];
        if (folded(static_cast<unsigned char>(needle[i]), caseSensitive) ==
            folded(static_cast<unsigned char>(needle[j]), caseSensitive)) ++j;
        prefix[i] = j;
    }

    std::string outputBuffer;
    outputBuffer.reserve(kIoChunkBytes * 2u);
    std::string pending;
    pending.reserve(needle.size() + 1u);
    std::size_t matched = 0;
    bool previousExists = false;
    unsigned char previousInput = 0;
    bool waitingRightBoundary = false;
    std::uint64_t replacements = 0;

    auto flushOutput = [&]() -> bool {
        if (outputBuffer.empty()) return true;
        const bool ok = std::fwrite(outputBuffer.data(), 1, outputBuffer.size(), spool) == outputBuffer.size();
        if (!ok) error = "Unable to write the temporary replacement stream";
        outputBuffer.clear();
        return ok;
    };
    auto emit = [&](std::string_view bytes) -> bool {
        if (bytes.empty()) return true;
        outputBuffer.append(bytes.data(), bytes.size());
        if (outputBuffer.size() >= kIoChunkBytes) return flushOutput();
        return true;
    };
    auto flushPending = [&](std::size_t amount) -> bool {
        if (amount == 0) return true;
        if (amount > pending.size()) { error = "Invalid streaming search state"; return false; }
        if (!emit(std::string_view(pending.data(), amount))) return false;
        previousInput = static_cast<unsigned char>(pending[amount - 1u]);
        previousExists = true;
        pending.erase(0, amount);
        return true;
    };
    auto processByte = [&](unsigned char c) -> bool {
        if (waitingRightBoundary) {
            if (!wordByte(c)) {
                // The next byte proves the preceding full-word match valid.
                if (!emit(replacement)) return false;
                previousInput = static_cast<unsigned char>(pending.back());
                previousExists = true;
                pending.clear();
                matched = 0;
                waitingRightBoundary = false;
            } else {
                // Right boundary failed: this was only a candidate, not a match.
                if (replacements > 0) --replacements;
                // Retain the longest KMP suffix and release only the bytes
                // which can no longer begin a match.
                matched = prefix[needle.size() - 1u];
                if (!flushPending(pending.size() - matched)) return false;
                waitingRightBoundary = false;
            }
        }

        pending.push_back(static_cast<char>(c));
        while (matched > 0 && folded(c, caseSensitive) !=
                              folded(static_cast<unsigned char>(needle[matched]), caseSensitive))
            matched = prefix[matched - 1u];
        if (folded(c, caseSensitive) == folded(static_cast<unsigned char>(needle[matched]), caseSensitive))
            ++matched;

        if (matched == needle.size()) {
            const bool leftBoundary = !wholeWord || !previousExists || !wordByte(previousInput);
            if (leftBoundary) {
                ++replacements;
                if (wholeWord) {
                    waitingRightBoundary = true;
                } else {
                    if (!emit(replacement)) return false;
                    previousInput = c;
                    previousExists = true;
                    pending.clear();
                    matched = 0;
                }
            } else {
                matched = prefix[needle.size() - 1u];
                if (!flushPending(pending.size() - matched)) return false;
            }
        } else {
            if (!flushPending(pending.size() - matched)) return false;
        }
        return true;
    };

    std::uint64_t cursor = 0;
    while (cursor < originalSize) {
        const std::size_t amount = static_cast<std::size_t>(
            std::min<std::uint64_t>(kIoChunkBytes, originalSize - cursor));
        std::string chunk;
        if (!readRange(cursor, amount, chunk, error)) {
            std::fclose(spool);
            return 0;
        }
        for (unsigned char c : chunk) {
            if (!processByte(c)) {
                std::fclose(spool);
                return 0;
            }
        }
        cursor += amount;
    }

    if (waitingRightBoundary) {
        // End of file is a valid right word boundary.
        if (!emit(replacement)) { std::fclose(spool); return 0; }
        pending.clear();
        waitingRightBoundary = false;
        matched = 0;
    } else if (!flushPending(pending.size())) {
        std::fclose(spool);
        return 0;
    }
    if (!flushOutput() || std::fflush(spool) != 0 || !seek64(spool, 0)) {
        if (error.empty()) error = "Unable to finalize the temporary replacement stream";
        std::fclose(spool);
        return 0;
    }
    if (replacements == 0) { std::fclose(spool); return 0; }

    // Keep a disk-backed copy of the pre-replacement document for one-step
    // Undo, then append the transformed output. Both operations are streamed.
    const bool ownGroup = !compoundGroup_;
    if (ownGroup) beginUndoGroup();
    if (!compoundGroup_) {
        error = "Unable to prepare the Undo journal";
        std::fclose(spool);
        return 0;
    }
    std::uint64_t beforeOffset = addEnd_;
    if (!appendRangeToAdd(0, originalSize, beforeOffset, error)) {
        std::fclose(spool);
        if (ownGroup) endUndoGroup();
        return 0;
    }
    const std::uint64_t afterOffset = addEnd_;
    std::array<char, kIoChunkBytes> transfer{};
    std::uint64_t afterLength = 0;
    if (!addWrite_ || !seek64(addWrite_, addEnd_)) {
        error = "Unable to append the replacement stream to the document store";
        std::fclose(spool);
        if (ownGroup) endUndoGroup();
        return 0;
    }
    while (true) {
        const std::size_t got = std::fread(transfer.data(), 1, transfer.size(), spool);
        if (got && std::fwrite(transfer.data(), 1, got, addWrite_) != got) {
            error = "Unable to store the replacement stream";
            std::fclose(spool);
            if (ownGroup) endUndoGroup();
            return 0;
        }
        afterLength += got;
        if (got < transfer.size()) {
            if (std::ferror(spool)) error = "Unable to read the replacement stream";
            break;
        }
    }
    std::fclose(spool);
    if (!error.empty() || std::fflush(addWrite_) != 0) {
        if (error.empty()) error = "Unable to flush the replacement data";
        if (ownGroup) endUndoGroup();
        return 0;
    }
    addEnd_ += afterLength;
    addWriteDirty_ = false;

    JournalRecord record{};
    record.position = 0;
    record.beforeOffset = beforeOffset;
    record.beforeLength = originalSize;
    record.afterOffset = afterOffset;
    record.afterLength = afterLength;
    record.beforeVersion = currentVersion_;
    record.afterVersion = nextVersion_++;
    std::uint64_t recordIndex = 0;
    if (!appendJournal(record, recordIndex, error) ||
        !replaceWithAddPiece(0, originalSize, afterOffset, afterLength, error)) {
        if (ownGroup) endUndoGroup();
        return 0;
    }

    ++journalRecordCount_;
    journalCursor_ = journalRecordCount_;
    currentVersion_ = record.afterVersion;
    if (ownGroup) endUndoGroup();
    return static_cast<int>(std::min<std::uint64_t>(
        replacements, static_cast<std::uint64_t>(std::numeric_limits<int>::max())));
}

bool VirtualTextDocument::saveLogicalFile(const std::string& path,
                                           std::string& error) const
{
    const std::string temporary = path + ".idee-tmp-" + uniqueSuffix();
    std::FILE* output = openUtf8(temporary, L"w+b", "w+b");
    if (!output) { error = filesystemError("Unable to create save file", temporary); return false; }
    const bool written = writeRangeToFile(root_.get(), 0, byteSize(), output, error);
    const bool flushed = written && std::fflush(output) == 0;
#ifdef _WIN32
    const bool synced = flushed && _commit(_fileno(output)) == 0;
#else
    const bool synced = flushed && fsync(fileno(output)) == 0;
#endif
    std::fclose(output);
    if (!synced) {
        if (error.empty()) error = "Unable to flush the saved document to disk";
        std::error_code ec;
        std::filesystem::remove(pathFromUtf8(temporary), ec);
        return false;
    }
    if (!atomicReplace(temporary, path, error)) {
        std::error_code ec;
        std::filesystem::remove(pathFromUtf8(temporary), ec);
        return false;
    }
    return true;
}

bool VirtualTextDocument::writeSnapshot(const std::string& path,
                                        std::string& error) const
{
    return saveLogicalFile(path, error);
}

bool VirtualTextDocument::saveTo(const std::string& path, std::string& error)
{
    if (path == sourcePath_ && !sourceUnchanged(error)) return false;

    const std::string temporary = path + ".idee-tmp-" + uniqueSuffix();
    std::FILE* output = openUtf8(temporary, L"w+b", "w+b");
    if (!output) { error = filesystemError("Unable to create save file", temporary); return false; }
    const bool written = writeRangeToFile(root_.get(), 0, byteSize(), output, error);
    const bool flushed = written && std::fflush(output) == 0;
#ifdef _WIN32
    const bool synced = flushed && _commit(_fileno(output)) == 0;
#else
    const bool synced = flushed && fsync(fileno(output)) == 0;
#endif
    std::fclose(output);
    if (!synced) {
        if (error.empty()) error = "Unable to flush the saved document to disk";
        std::error_code ec;
        std::filesystem::remove(pathFromUtf8(temporary), ec);
        return false;
    }

    // Close only after the new file is fully written; this permits atomic
    // replacement on Windows, where an open source handle can block rename.
    if (originalRead_) { std::fclose(originalRead_); originalRead_ = nullptr; }
    if (!atomicReplace(temporary, path, error)) {
        originalRead_ = openUtf8(sourcePath_, L"rb", "rb");
        std::error_code ec;
        std::filesystem::remove(pathFromUtf8(temporary), ec);
        return false;
    }
    return resetFromFile(path, error);
}

std::uint64_t VirtualTextDocument::byteSize() const
{
    return nodeBytes(root_);
}

std::uint64_t VirtualTextDocument::lineCount() const
{
    return nodeNewlines(root_) + 1u;
}

std::size_t VirtualTextDocument::estimatedMemoryBytes() const
{
    const auto countBytes = [](const auto& self, const Node* node) -> std::size_t {
        if (!node) return 0;
        return sizeof(Node) + self(self, node->left.get()) + self(self, node->right.get());
    };
    // Includes object storage, node allocations and owned string capacities.
    // Excludes allocator bookkeeping, GTK widgets, file-system cache and RSS.
    return sizeof(*this) + countBytes(countBytes, root_.get()) +
           sourcePath_.capacity() + workspacePath_.capacity() +
           addPath_.capacity() + journalPath_.capacity();
}
