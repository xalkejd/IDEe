#include "editor/VirtualTextDocument.hpp"

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <random>
#include <stdexcept>
#include <string>
#include <string_view>

namespace fs = std::filesystem;

namespace {

void require(bool condition, std::string_view message)
{
    if (!condition) throw std::runtime_error(std::string(message));
}

std::string toUtf8(const fs::path& path)
{
#if defined(__cpp_lib_char8_t)
    const auto value = path.u8string();
    return {reinterpret_cast<const char*>(value.data()), value.size()};
#else
    return path.u8string();
#endif
}

void writeFile(const fs::path& path, std::string_view content)
{
    std::ofstream file(path, std::ios::binary | std::ios::trunc);
    require(static_cast<bool>(file), "cannot create test file");
    file.write(content.data(), static_cast<std::streamsize>(content.size()));
    require(static_cast<bool>(file), "cannot write test file");
}

std::string readFile(const fs::path& path)
{
    std::ifstream file(path, std::ios::binary);
    require(static_cast<bool>(file), "cannot read test output");
    return {std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
}

std::string readDocument(VirtualTextDocument& document)
{
    std::string result;
    std::string error;
    require(document.readRange(0, document.byteSize(), result, error), error);
    return result;
}

void testEditUndoRedoAndBranch(const fs::path& input)
{
    writeFile(input, "abc");
    VirtualTextDocument document;
    std::string error;
    require(document.open(toUtf8(input), error), error);
    require(document.replace(1, 1, "B", error), error);
    require(readDocument(document) == "aBc", "single edit failed");
    require(document.replace(2, 1, "C", error), error);
    require(readDocument(document) == "aBC", "second edit failed");
    require(document.undo(error), error);
    require(readDocument(document) == "aBc", "undo failed");
    require(document.canRedo(), "redo should be available after undo");
    require(document.replace(0, 0, "!", error), error);
    require(!document.canRedo(), "new edit must discard redo branch");
    require(readDocument(document) == "!aBc", "branch edit failed");
    require(document.undo(error), error);
    require(readDocument(document) == "aBc", "undo after branch failed");
    require(document.redo(error), error);
    require(readDocument(document) == "!aBc", "redo after branch failed");

    const std::string before = readDocument(document);
    document.beginUserAction();
    require(document.replace(0, 0, "X", error), error);
    require(document.replace(1, 0, "Y", error), error);
    document.endUserAction();
    require(readDocument(document) == "XY" + before, "compound edit failed");
    require(document.undo(error), error);
    require(readDocument(document) == before, "compound undo failed");
    require(document.redo(error), error);
    require(readDocument(document) == "XY" + before, "compound redo failed");
}

void testSearchAndReplaceAll(const fs::path& input)
{
    writeFile(input, "cat cat scatter Cat\n");
    VirtualTextDocument document;
    std::string error;
    require(document.open(toUtf8(input), error), error);
    std::uint64_t position = 0;
    require(document.findNext("cat", 0, true, true, false, position, error) && position == 0,
            "forward whole-word search failed");
    require(document.findNext("cat", 1, true, true, false, position, error) && position == 4,
            "second forward whole-word search failed");
    require(document.findNext("cat", 10, true, false, true, position, error) && position == 9,
            "backward search failed");
    const int count = document.replaceAll("cat", "dog", true, true, error);
    require(error.empty(), error);
    require(count == 2, "whole-word replace-all count is wrong");
    require(readDocument(document) == "dog dog scatter Cat\n", "replace-all result is wrong");
    require(document.undo(error), error);
    require(readDocument(document) == "cat cat scatter Cat\n", "replace-all undo failed");
    require(document.redo(error), error);
    require(readDocument(document) == "dog dog scatter Cat\n", "replace-all redo failed");

    writeFile(input, "scat catapult cat!\n");
    require(document.open(toUtf8(input), error), error);
    require(document.replaceAll("cat", "X", true, true, error) == 1,
            "whole-word boundaries are wrong");
    require(readDocument(document) == "scat catapult X!\n", "whole-word replacement changed a partial word");

    std::string crossing(70000, 'a');
    crossing.replace(65534, 4, "NEED");
    writeFile(input, crossing);
    require(document.open(toUtf8(input), error), error);
    require(document.replaceAll("NEED", "ok", true, false, error) == 1,
            "streaming search failed across the 64 KiB boundary");
    require(error.empty(), error);
    const std::string replaced = readDocument(document);
    require(replaced.size() == crossing.size() - 2u && replaced.substr(65534, 2) == "ok",
            "chunk-boundary replacement output is incorrect");
}

void testWindowsAndUtf8Boundary(const fs::path& input)
{
    std::string data(VirtualTextDocument::kPageBytes * 2u + 16u, 'a');
    const std::string emoji = "\xF0\x9F\x98\x80";
    const std::size_t emojiAt = VirtualTextDocument::kPageBytes - 1u;
    data.replace(emojiAt, emoji.size(), emoji);
    writeFile(input, data);

    VirtualTextDocument document;
    std::string error;
    require(document.open(toUtf8(input), error), error);
    require(!document.replace(emojiAt + 1u, 0, "x", error),
            "edit inside a UTF-8 continuation sequence must be rejected");
    error.clear();
    VirtualTextDocument::Page page;
    require(document.readWindow(0, page, error), error);
    require(page.text.size() == emojiAt, "UTF-8 suffix was not trimmed at page boundary");
    require(document.readWindow(page.byteStart + page.text.size(), page, error), error);
    require(page.text.substr(0, emoji.size()) == emoji, "UTF-8 character was split across windows");
    require(!page.truncated, "long-line window should remain editable");

    const auto editAt = page.byteStart + 10u;
    require(document.replace(editAt, 1, "Z", error), error);
    std::string byte;
    require(document.readRange(editAt, 1, byte, error) && byte == "Z", "window edit failed");
    require(document.undo(error), error);
    require(document.readRange(editAt, 1, byte, error) && byte == "a", "window undo failed");
    require(document.redo(error), error);
    require(document.readRange(editAt, 1, byte, error) && byte == "Z", "window redo failed");
}

void testRandomizedEditsAndSave(const fs::path& input, const fs::path& output)
{
    std::string model(20000, 'a');
    for (std::size_t i = 0; i < model.size(); i += 101) model[i] = '\n';
    writeFile(input, model);
    VirtualTextDocument document;
    std::string error;
    require(document.open(toUtf8(input), error), error);

    std::mt19937 random(0x1DEEu);
    for (int step = 0; step < 500; ++step) {
        const std::size_t at = model.empty() ? 0u : random() % (model.size() + 1u);
        const std::size_t erase = model.empty() ? 0u :
            std::min<std::size_t>(random() % 5u, model.size() - at);
        const std::string insertion = random() % 4u == 0u ? "\n" : "q";
        require(document.replace(at, erase, insertion, error), error);
        model.replace(at, erase, insertion);
        require(readDocument(document) == model, "randomized edit diverged from reference string");
    }

    require(document.saveTo(toUtf8(output), error), error);
    require(!document.modified(), "document should be clean after save");
    require(readFile(output) == model, "streaming atomic save wrote incorrect contents");
}

void testExternalChangeProtection(const fs::path& input)
{
    writeFile(input, "initial");
    VirtualTextDocument document;
    std::string error;
    require(document.open(toUtf8(input), error), error);
    require(document.replace(0, 0, "!", error), error);
    writeFile(input, "external modification with a different size");
    require(!document.saveTo(toUtf8(input), error), "external modification must block overwrite");
}

} // namespace

int main()
{
    try {
        const auto token = std::chrono::steady_clock::now().time_since_epoch().count();
        const fs::path root = fs::temp_directory_path() /
            fs::path("idee-virtual-document-tests-" + std::to_string(token));
        fs::create_directories(root);
        const fs::path input = root / "input.txt";
        const fs::path output = root / "output.txt";

        testEditUndoRedoAndBranch(input);
        testSearchAndReplaceAll(input);
        testWindowsAndUtf8Boundary(input);
        testRandomizedEditsAndSave(input, output);
        testExternalChangeProtection(input);

        fs::remove_all(root);
        std::cout << "All VirtualTextDocument tests passed.\n";
        return 0;
    } catch (const std::exception& exception) {
        std::cerr << "VirtualTextDocument test failure: " << exception.what() << '\n';
        return 1;
    }
}
