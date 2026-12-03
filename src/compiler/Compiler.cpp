#include "compiler/Compiler.hpp"
#include "util/Utf8.hpp"

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <system_error>

namespace fs = std::filesystem;

namespace {

std::string lower(std::string s)
{
    std::transform(s.begin(), s.end(), s.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return s;
}

std::string extensionOf(const fs::path& p)
{
    return lower(util::toUtf8(p.extension()));
}

#ifdef _WIN32
constexpr const char* kExeSuffix = ".exe";
constexpr const char* kPython    = "python";
#else
constexpr const char* kExeSuffix = "";
constexpr const char* kPython    = "python3";
#endif

} // namespace

bool Compiler::isWebFile(const std::string& filePath)
{
    const std::string ext = extensionOf(util::fromUtf8(filePath));
    return ext == ".html" || ext == ".htm";
}

std::optional<std::vector<Command>> Compiler::plan(const std::string& filePath, bool runAfter)
{
    std::error_code ec;
    fs::path file = fs::absolute(util::fromUtf8(filePath), ec);
    if (ec) return std::nullopt;

    fs::path dir = file.parent_path();
    if (dir.empty()) dir = ".";

    const std::string ext      = extensionOf(file);
    const std::string stem     = util::toUtf8(file.stem());
    const std::string fileStr  = util::toUtf8(file);
    const std::string dirStr   = util::toUtf8(dir);

    // Gli artefatti di build finiscono in una sottocartella, non accanto ai sorgenti
    const fs::path buildDir = dir / ".idee-build";
    const std::string buildStr = util::toUtf8(buildDir);

    std::vector<Command> steps;

    if (ext == ".c" || ext == ".cpp" || ext == ".cc" || ext == ".cxx") {
        fs::create_directories(buildDir, ec);
        const std::string exe = util::toUtf8(buildDir / (stem + kExeSuffix));
        const bool isC = (ext == ".c");

        if (isC)
            steps.push_back({"gcc", {"-Wall", "-Wextra", fileStr, "-o", exe}, dirStr, false});
        else
            steps.push_back({"g++", {"-std=c++20", "-Wall", "-Wextra", fileStr, "-o", exe}, dirStr, false});

        steps.push_back({exe, {}, dirStr});
    }
    else if (ext == ".py") {
        // -u: output non bufferizzato, altrimenti compare solo a fine programma
        if (runAfter)
            steps.push_back({kPython, {"-u", fileStr}, dirStr});
        else
            steps.push_back({kPython, {"-m", "py_compile", fileStr}, dirStr});
    }
    else if (ext == ".java") {
        fs::create_directories(buildDir, ec);
        steps.push_back({"javac", {"-d", buildStr, fileStr}, dirStr, false});
        steps.push_back({"java", {"-cp", buildStr, stem}, dirStr});
    }
    else {
        return std::nullopt;
    }

    if (!runAfter && steps.size() > 1)
        steps.pop_back(); // solo compilazione: niente passo di esecuzione

    return steps;
}
