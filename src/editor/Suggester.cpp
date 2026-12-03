#include "editor/Suggester.hpp"

#include <algorithm>
#include <cctype>
#include <unordered_map>

namespace {

bool isIdent(char c)
{
    const auto u = static_cast<unsigned char>(c);
    return std::isalnum(u) || c == '_' || u >= 0x80;
}

std::string extensionOf(const std::string& path)
{
    const auto dot = path.find_last_of('.');
    const auto sep = path.find_last_of("/\\");
    if (dot == std::string::npos || (sep != std::string::npos && dot < sep))
        return {};
    std::string e = path.substr(dot + 1);
    std::transform(e.begin(), e.end(), e.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return e;
}

const std::vector<std::string> kCpp = {
    "alignas", "auto", "bool", "break", "case", "catch", "char", "class", "const",
    "constexpr", "continue", "default", "delete", "do", "double", "else", "enum",
    "explicit", "extern", "false", "float", "for", "friend", "if", "inline", "int",
    "long", "namespace", "new", "noexcept", "nullptr", "operator", "private",
    "protected", "public", "return", "short", "signed", "sizeof", "static",
    "static_cast", "struct", "switch", "template", "this", "throw", "true", "try",
    "typedef", "typename", "union", "unsigned", "using", "virtual", "void",
    "volatile", "while", "size_t", "printf", "scanf", "malloc", "free",
    "std::string", "std::vector", "std::cout", "std::cin", "std::endl",
    "#include", "#define", "#pragma", "#ifdef", "#ifndef", "#endif"};

const std::vector<std::string> kPython = {
    "and", "as", "assert", "async", "await", "break", "class", "continue", "def",
    "del", "elif", "else", "except", "False", "finally", "for", "from", "global",
    "if", "import", "in", "is", "lambda", "None", "nonlocal", "not", "or", "pass",
    "raise", "return", "True", "try", "while", "with", "yield", "print", "range",
    "len", "self", "__init__", "__name__"};

const std::vector<std::string> kJava = {
    "abstract", "boolean", "break", "byte", "case", "catch", "char", "class",
    "continue", "default", "double", "else", "enum", "extends", "final", "finally",
    "float", "for", "if", "implements", "import", "instanceof", "int", "interface",
    "long", "new", "null", "package", "private", "protected", "public", "return",
    "short", "static", "super", "switch", "this", "throw", "throws", "try", "void",
    "while", "String", "System", "Integer", "ArrayList", "HashMap"};

const std::vector<std::string> kWeb = {
    "function", "const", "let", "var", "return", "document", "window", "console",
    "class", "div", "span", "script", "style", "body", "href", "src", "width",
    "height", "background", "color", "display", "margin", "padding", "border"};

} // namespace

Suggester::Suggester()
{
    setLanguageFromPath("untitled.cpp");
}

void Suggester::setLanguageFromPath(const std::string& path)
{
    const std::string ext = extensionOf(path);
    snippets_.clear();

    if (ext == "py") {
        keywords_ = kPython;
        snippets_ = {{"for", " i in range("}, {"def", " main():"}, {"while", " True:"}};
    } else if (ext == "java") {
        keywords_ = kJava;
        snippets_ = {{"sout", "System.out.println("},
                     {"psvm", "public static void main(String[] args) {"},
                     {"for", " (int i = 0; i < n; i++) {"}};
    } else if (ext == "html" || ext == "htm" || ext == "js" || ext == "css") {
        keywords_ = kWeb;
    } else {
        keywords_ = kCpp; // C, C++ e predefinito
        snippets_ = {{"for", " (int i = 0; i < n; ++i) {"},
                     {"while", " ("},
                     {"if", " ("}};
    }
}

std::optional<std::string> Suggester::suggest(const std::string& text, size_t offset) const
{
    if (offset > text.size())
        return std::nullopt;

    // Se subito dopo il cursore c'è una parola, non suggeriamo nulla
    if (offset < text.size() && isIdent(text[offset]))
        return std::nullopt;

    size_t start = offset;
    while (start > 0 && isIdent(text[start - 1]))
        --start;
    if (start > 0 && text[start - 1] == '#')
        --start; // direttive del preprocessore

    const std::string prefix = text.substr(start, offset - start);
    if (prefix.size() < 2 || std::isdigit(static_cast<unsigned char>(prefix[0])))
        return std::nullopt;

    for (const auto& s : snippets_)
        if (s.trigger == prefix)
            return s.body;

    std::unordered_map<std::string, int> score;

    // Parole del documento (finestra limitata per non rallentare sui file enormi)
    const size_t from = offset > 200000 ? offset - 200000 : 0;
    const size_t to   = std::min(text.size(), offset + 200000);
    size_t i = from;
    while (i < to) {
        if (!isIdent(text[i])) {
            ++i;
            continue;
        }
        size_t j = i;
        while (j < to && isIdent(text[j]))
            ++j;

        if (j != offset && !std::isdigit(static_cast<unsigned char>(text[i]))) {
            const size_t wi = (i > 0 && text[i - 1] == '#') ? i - 1 : i;
            const std::string w = text.substr(wi, j - wi);
            if (w.size() > prefix.size() && w.compare(0, prefix.size(), prefix) == 0)
                score[w] += 2;
        }
        i = j;
    }

    for (const auto& k : keywords_)
        if (k.size() > prefix.size() && k.compare(0, prefix.size(), prefix) == 0)
            score[k] += 1;

    if (score.empty())
        return std::nullopt;

    const std::string* best = nullptr;
    int bestScore = -1;
    for (const auto& [word, sc] : score) {
        if (sc > bestScore ||
            (sc == bestScore && (word.size() < best->size() ||
                                 (word.size() == best->size() && word < *best)))) {
            best = &word;
            bestScore = sc;
        }
    }
    return best->substr(prefix.size());
}
