#pragma once

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

// Editable file-backed text document for very large UTF-8 files.
// The document is represented by a piece-table rope: original bytes remain in
// the source file, inserted/deleted payloads are appended to a private add file,
// and undo records live in a separate journal. No full-document string exists.
class VirtualTextDocument
{
public:
    static constexpr std::uint64_t kPageLines = 512;
    static constexpr std::size_t kPageBytes = 512u * 1024u;
    static constexpr std::size_t kMaxEditableWindowBytes = 1024u * 1024u;
    static constexpr std::size_t kIoChunkBytes = 64u * 1024u;
    static constexpr std::size_t kPieceBytes = 256u * 1024u;
    static constexpr std::size_t kCoalesceBytes = 64u * 1024u;

    struct Page
    {
        std::uint64_t firstLine = 0;
        std::uint64_t lineCount = 0;
        std::uint64_t byteStart = 0;
        std::string text;
        // Byte offset of each visible line relative to Page::text.
        std::vector<std::uint32_t> lineByteStarts;
        bool truncated = false;
        bool startsMidLine = false;
        bool continuesLine = false;
    };

    VirtualTextDocument();
    ~VirtualTextDocument();

    VirtualTextDocument(const VirtualTextDocument&) = delete;
    VirtualTextDocument& operator=(const VirtualTextDocument&) = delete;

    bool open(const std::string& path, std::string& error);
    bool readPage(std::uint64_t firstLine, Page& page, std::string& error) const;
    // Loads a bounded byte window. Used to edit single lines larger than one page.
    bool readWindow(std::uint64_t byteOffset, Page& page, std::string& error) const;
    bool readRange(std::uint64_t byteOffset, std::uint64_t byteLength,
                   std::string& output, std::string& error) const;

    bool replace(std::uint64_t byteOffset, std::uint64_t byteLength,
                 std::string_view inserted, std::string& error);
    bool undo(std::string& error);
    bool redo(std::string& error);
    bool canUndo() const;
    bool canRedo() const;
    void beginUserAction();
    void endUserAction();

    bool findNext(std::string_view needle, std::uint64_t startByte,
                  bool caseSensitive, bool wholeWord, bool backwards,
                  std::uint64_t& foundByte, std::string& error) const;
    int replaceAll(std::string_view needle, std::string_view replacement,
                   bool caseSensitive, bool wholeWord, std::string& error);

    // saveTo atomically writes the logical document and rebases its piece table
    // to the new file, clearing the undo history. writeSnapshot does not rebase.
    bool saveTo(const std::string& path, std::string& error);
    bool writeSnapshot(const std::string& path, std::string& error) const;

    std::uint64_t byteSize() const;
    std::uint64_t lineCount() const;
    std::uint64_t lineForByteOffset(std::uint64_t byteOffset) const;
    std::uint64_t byteOffsetForLine(std::uint64_t line) const;
    std::size_t estimatedMemoryBytes() const;
    bool modified() const { return currentVersion_ != savedVersion_; }
    void markDirty() { if (!modified()) ++currentVersion_; }
    void markClean() { savedVersion_ = currentVersion_; }
    const std::string& path() const { return sourcePath_; }

private:
    enum class Source : std::uint8_t { Original, Add };

    struct Node
    {
        // Pointer-first layout avoids padding between the byte-sized source tag
        // and 64-bit offsets on common 64-bit ABIs.
        std::unique_ptr<Node> left;
        std::unique_ptr<Node> right;
        std::uint64_t offset = 0;
        std::uint64_t length = 0;
        std::uint64_t pieceNewlines = 0;
        std::uint64_t subtreeBytes = 0;
        std::uint64_t subtreeNewlines = 0;
        std::uint32_t priority = 0;
        Source source = Source::Original;
    };

    struct JournalRecord
    {
        std::uint64_t position = 0;
        std::uint64_t beforeOffset = 0;
        std::uint64_t beforeLength = 0;
        std::uint64_t afterOffset = 0;
        std::uint64_t afterLength = 0;
        std::uint64_t beforeVersion = 0;
        std::uint64_t afterVersion = 0;
        std::uint8_t flags = 0; // bit 0 marks the end of one Undo group
    };

    struct FileStamp
    {
        std::uint64_t size = 0;
        std::int64_t modifiedTicks = 0;
    };

    using NodePtr = std::unique_ptr<Node>;

    bool createWorkspace(std::string& error);
    bool resetFromFile(const std::string& path, std::string& error);
    bool buildInitialRope(std::string& error);
    bool sourceUnchanged(std::string& error) const;
    bool captureStamp(FileStamp& stamp, std::string& error) const;

    static std::FILE* openUtf8(const std::string& path, const wchar_t* modeWide,
                               const char* modeNarrow);
    static bool seek64(std::FILE* file, std::uint64_t offset);
    static bool tell64(std::FILE* file, std::uint64_t& offset);
    static bool fileSize(std::FILE* file, std::uint64_t& size);
    static bool atomicReplace(const std::string& temporary, const std::string& destination,
                              std::string& error);
    static bool validUtf8(const char* data, std::size_t length);
    static std::uint64_t countNewlines(const char* data, std::size_t length);

    std::uint64_t nodeBytes(const NodePtr& node) const;
    std::uint64_t nodeBytes(const Node* node) const;
    std::uint64_t nodeNewlines(const NodePtr& node) const;
    std::uint64_t nodeNewlines(const Node* node) const;
    void update(Node& node);
    NodePtr makeNode(Source source, std::uint64_t offset, std::uint64_t length,
                     std::uint64_t newlines);
    NodePtr merge(NodePtr left, NodePtr right);
    NodePtr mergeRaw(NodePtr left, NodePtr right);
    static const Node* rightmost(const Node* node);
    static const Node* leftmost(const Node* node);
    NodePtr popRightmost(NodePtr root, NodePtr& extracted);
    NodePtr popLeftmost(NodePtr root, NodePtr& extracted);
    bool split(NodePtr root, std::uint64_t bytePosition,
               NodePtr& left, NodePtr& right, std::string& error);
    bool buildTreeFromSource(Source source, std::uint64_t offset,
                             std::uint64_t length, NodePtr& output,
                             std::string& error);

    std::FILE* sourceFile(Source source) const;
    bool readSource(Source source, std::uint64_t offset,
                    char* destination, std::size_t length) const;
    bool writeAdd(const char* data, std::size_t length, std::uint64_t& offset,
                  std::string& error);
    bool appendRangeToAdd(std::uint64_t byteOffset, std::uint64_t byteLength,
                          std::uint64_t& addOffset, std::string& error);
    bool writeRangeToFile(const Node* node, std::uint64_t rangeStart,
                          std::uint64_t rangeLength, std::FILE* output,
                          std::string& error) const;
    bool appendRangeToBuffer(const Node* node, std::uint64_t rangeStart,
                             std::uint64_t rangeLength, std::string& output,
                             std::string& error) const;
    std::uint64_t countNewlinesBefore(const Node* node, std::uint64_t bytePosition,
                                      std::string& error) const;
    bool findNewline(const Node* node, std::uint64_t ordinal,
                     std::uint64_t baseOffset, std::uint64_t& found,
                     std::string& error) const;
    bool readByte(std::uint64_t byteOffset, char& value, std::string& error) const;

    bool applyRecord(const JournalRecord& record, bool reverse, std::string& error);
    bool replaceWithAddPiece(std::uint64_t position, std::uint64_t eraseLength,
                             std::uint64_t addOffset, std::uint64_t addLength,
                             std::string& error);
    bool appendJournal(const JournalRecord& record, std::uint64_t& recordIndex,
                       std::string& error);
    bool readJournal(std::uint64_t recordIndex, JournalRecord& record,
                     std::string& error) const;
    bool writeJournal(std::uint64_t recordIndex, const JournalRecord& record,
                      std::string& error);
    bool truncateJournal(std::uint64_t recordCount, std::string& error);
    bool saveLogicalFile(const std::string& path, std::string& error) const;
    void clearHistory();
    void finalizeUndoGroup();
    void beginUndoGroup();
    void endUndoGroup();

    std::string sourcePath_;
    std::string workspacePath_;
    std::string addPath_;
    std::string journalPath_;
    std::FILE* originalRead_ = nullptr;
    std::FILE* addRead_ = nullptr;
    std::FILE* addWrite_ = nullptr;
    std::FILE* journal_ = nullptr;
    mutable bool addWriteDirty_ = false;
    FileStamp sourceStamp_{};
    NodePtr root_;
    std::uint64_t addEnd_ = 0;
    std::uint64_t currentVersion_ = 0;
    std::uint64_t savedVersion_ = 0;
    std::uint64_t nextVersion_ = 1;
    // The journal itself is also the Undo index. This avoids one in-RAM offset
    // per keystroke; only two 64-bit cursors are retained.
    std::uint64_t journalRecordCount_ = 0;
    std::uint64_t journalCursor_ = 0;
    std::uint64_t compoundStart_ = 0;
    bool compoundGroup_ = false;
    std::uint32_t userActionDepth_ = 0;
    std::uint32_t randomState_ = 0x9E3779B9u;
};
