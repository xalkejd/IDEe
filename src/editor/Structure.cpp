#include "editor/Structure.hpp"

#include <algorithm>
#include <cctype>
#include <cstring>
#include <iterator>
#include <array>
#include <string_view>

namespace Structure {

namespace {

bool isIdent(char c) { return std::isalnum(static_cast<unsigned char>(c)) || c == '_' || c == '$' || (c & 0x80); }

bool oneOf(std::string_view s, std::initializer_list<const char*> l)
{
    for (const char* x : l) if (s == x) return true;
    return false;
}

// Testo "significativo" (senza commenti/stringhe) che precede una '{', con la riga di ogni carattere
struct Header
{
    struct LineRun { std::uint32_t offset; std::uint32_t line; };
    std::string text;
    // Un indice per cambio di riga, non un int per ogni carattere.
    // Le dichiarazioni multilinea occupano quindi memoria proporzionale
    // alle righe, anziche' ai caratteri dell'intestazione.
    std::vector<LineRun> lines;

    void clear() { text.clear(); lines.clear(); }
    void add(char c, int line)
    {
        if (lines.empty() || lines.back().line != static_cast<std::uint32_t>(line))
            lines.push_back({static_cast<std::uint32_t>(text.size()), static_cast<std::uint32_t>(line)});
        text.push_back(c);
    }
    int lineAt(std::size_t offset) const
    {
        if (lines.empty()) return 0;
        const auto it = std::upper_bound(lines.begin(), lines.end(), offset,
            [](std::size_t pos, const LineRun& run) { return pos < run.offset; });
        return static_cast<int>((it == lines.begin() ? lines.front() : *std::prev(it)).line);
    }
};

enum class Ctx : std::uint8_t { Block, Type, Namespace };

struct Open
{
    Ctx  ctx;
    int  symbol;       // indice in symbols o -1
    int  markerLine;
    bool allman;
    int  braceOff;     // offset del '{'
    int  braceLine;
};

struct Classified
{
    Ctx         ctx = Ctx::Block;
    SymbolKind kind = SymbolKind::None;
    std::string name;
    int         nameLine = -1;
};

SymbolKind kindForToken(std::string_view token)
{
    if (token == "class" || token == "record") return SymbolKind::Class;
    if (token == "struct") return SymbolKind::Struct;
    if (token == "enum") return SymbolKind::Enum;
    if (token == "union") return SymbolKind::Union;
    if (token == "interface") return SymbolKind::Interface;
    if (token == "namespace") return SymbolKind::Namespace;
    return SymbolKind::None;
}

bool isTypeContainer(SymbolKind kind)
{
    return kind == SymbolKind::Class || kind == SymbolKind::Struct ||
           kind == SymbolKind::Interface || kind == SymbolKind::Union;
}

std::string_view wordViewAt(std::string_view s, size_t& i)
{
    while (i < s.size() && !isIdent(s[i])) ++i;
    const size_t b = i;
    while (i < s.size() && isIdent(s[i])) ++i;
    return s.substr(b, i - b);
}

std::string wordAt(const std::string& s, size_t& i)
{
    return std::string(wordViewAt(s, i));
}

std::string_view trimHorizontal(std::string_view text)
{
    const size_t first = text.find_first_not_of(" \t\r");
    if (first == std::string_view::npos) return {};
    const size_t last = text.find_last_not_of(" \t\r");
    return text.substr(first, last - first + 1u);
}

bool hasWord(const std::string& s, const char* w, size_t* where = nullptr)
{
    const size_t n = std::strlen(w);
    for (size_t p = s.find(w); p != std::string::npos; p = s.find(w, p + 1)) {
        const bool l = p == 0 || !isIdent(s[p - 1]);
        const bool r = p + n >= s.size() || !isIdent(s[p + n]);
        if (l && r) { if (where) *where = p; return true; }
    }
    return false;
}

Classified classify(const Header& h)
{
    Classified c;
    const std::string& t = h.text;
    if (t.find_first_not_of(" \t\r\n") == std::string::npos) return c;

    const bool paren = t.find('(') != std::string::npos;
    size_t kw = 0;

    if (!paren && hasWord(t, "namespace", &kw)) {
        size_t i = kw + 9;
        c.ctx = Ctx::Namespace; c.kind = SymbolKind::Namespace;
        std::string n = wordAt(t, i);
        c.name = n.empty() ? "(anonimo)" : n;
        c.nameLine = h.lineAt(i > 0 ? i - 1 : 0);
        return c;
    }
    if (!paren && hasWord(t, "extern")) { c.ctx = Ctx::Namespace; return c; }

    if (!paren && t.find('=') == std::string::npos) {
        for (const char* k : {"class", "struct", "enum", "union", "interface", "record"}) {
            if (hasWord(t, k, &kw)) {
                size_t i = kw + std::strlen(k);
                std::string n = wordAt(t, i);
                while (oneOf(n, {"class", "struct", "final", "alignas"})) n = wordAt(t, i);
                if (n.empty()) return c;
                c.ctx = Ctx::Type; c.kind = kindForToken(k); c.name = n;
                c.nameLine = h.lineAt(i - 1);
                return c;
            }
        }
        return c;
    }

    // funzione: primo '(' preceduto da un identificatore (non annotazione @X, non parola chiave)
    for (size_t p = t.find('('); p != std::string::npos; p = t.find('(', p + 1)) {
        size_t e = p;
        while (e > 0 && (t[e - 1] == ' ' || t[e - 1] == '\t' || t[e - 1] == '\n' || t[e - 1] == '\r')) --e;
        if (e == 0) return c;
        // operator== ecc.
        size_t b = e;
        if (!isIdent(t[e - 1])) {
            size_t q = e;
            while (q > 0 && std::strchr("=!<>+-*/%&|^~[]", t[q - 1])) --q;
            size_t w = q;
            while (w > 0 && t[w - 1] == ' ') --w;
            if (q < e && w >= 8 && t.compare(w - 8, 8, "operator") == 0) {
                b = w - 8;
                c.name = "operator" + t.substr(q, e - q);
            } else return c;   // lambda "](" o simili
        } else {
            while (b > 0 && (isIdent(t[b - 1]) || t[b - 1] == ':' || t[b - 1] == '~')) --b;
            c.name = t.substr(b, e - b);
            if (b > 0 && t[b - 1] == '@') { c.name.clear(); continue; }
        }
        std::string_view last(c.name);
        const size_t cc = last.rfind("::");
        if (cc != std::string_view::npos) last = last.substr(cc + 2);
        if (oneOf(last, {"if", "for", "while", "switch", "catch", "else", "do", "sizeof", "return",
                         "decltype", "static_assert", "constexpr", "synchronized", "try"}))
            return c;
        // '=' prima del nome (es. "auto f = ...(") -> non è una funzione
        if (t.substr(0, b).find('=') != std::string::npos && c.name.compare(0, 8, "operator") != 0) return c;
        if (c.name.empty()) return c;
        c.ctx = Ctx::Block; c.kind = SymbolKind::Function;
        c.nameLine = h.lineAt(e - 1);
        return c;
    }
    return c;
}

Result analyzeBraces(const std::string& s, bool preproc)
{
    Result r;
    std::vector<int> lineStart{0}, lineEnd;   // offset in caratteri
    std::vector<Open> stack;
    Header header;
    std::vector<Fold> folds;
    int line = 0, off = 0, paren = 0;
    bool lineHasCode = false;                 // c'è codice prima della '{' su questa riga
    const size_t n = s.size();

    auto newline = [&] { lineEnd.push_back(off); ++line; lineStart.push_back(off + 1); lineHasCode = false; };
    auto step = [&](size_t& i) {              // consuma un byte aggiornando offset
        if ((static_cast<unsigned char>(s[i]) & 0xC0) != 0x80) ++off;
        ++i;
    };

    size_t i = 0;
    while (i < n) {
        const char c = s[i];
        if (c == '\n') { newline(); ++i; ++off; if (false) {} continue; }
        if (c == ' ' || c == '\t' || c == '\r') { header.add(' ', line); step(i); continue; }

        // commenti
        if (c == '/' && i + 1 < n && s[i + 1] == '/') {
            while (i < n && s[i] != '\n') step(i);
            continue;
        }
        if (c == '/' && i + 1 < n && s[i + 1] == '*') {
            step(i); step(i);
            while (i < n && !(s[i] == '*' && i + 1 < n && s[i + 1] == '/')) {
                if (s[i] == '\n') { newline(); ++i; ++off; } else step(i);
            }
            if (i < n) { step(i); step(i); }
            continue;
        }
        // preprocessore (solo C/C++) all'inizio di riga
        if (preproc && c == '#' && !lineHasCode) {
            while (i < n) {
                if (s[i] == '\\' && i + 1 < n && s[i + 1] == '\n') { step(i); newline(); ++i; ++off; continue; }
                if (s[i] == '\n') break;
                step(i);
            }
            header.clear();
            continue;
        }
        // stringhe e caratteri
        if (c == '"' || c == '`' || (c == '\'' && !(i > 0 && isIdent(s[i - 1])))) {
            // raw string C++: R"delim( ... )delim"
            if (c == '"' && i > 0 && s[i - 1] == 'R' && preproc) {
                size_t j = i + 1; std::string d;
                while (j < n && s[j] != '(' && s[j] != '\n' && d.size() < 16) d.push_back(s[j++]);
                if (j < n && s[j] == '(') {
                    const std::string endTok = ")" + d + "\"";
                    size_t e = s.find(endTok, j);
                    size_t stop = e == std::string::npos ? n : e + endTok.size();
                    while (i < stop) { if (s[i] == '\n') { newline(); ++i; ++off; } else step(i); }
                    header.add('"', line); header.add('"', line); lineHasCode = true;
                    continue;
                }
            }
            const char q = c;
            step(i);
            while (i < n && s[i] != q) {
                if (s[i] == '\\' && i + 1 < n) { step(i); if (s[i] == '\n') { newline(); ++i; ++off; continue; } }
                if (s[i] == '\n') { if (q != '`') break; newline(); ++i; ++off; continue; }
                step(i);
            }
            if (i < n && s[i] == q) step(i);
            header.add('"', line); header.add('"', line); lineHasCode = true;
            continue;
        }

        lineHasCode = lineHasCode || false;
        if (c == '(') ++paren;
        else if (c == ')') { if (paren > 0) --paren; }

        if (c == '{' && paren == 0) {
            Classified cl = classify(header);
            // contesto: funzioni/tipi si registrano solo fuori dai corpi di funzione
            bool outer = true;
            int parent = -1;
            for (const auto& o : stack) {
                if (o.ctx == Ctx::Block) { outer = false; break; }
            }
            for (auto it = stack.rbegin(); it != stack.rend(); ++it)
                if (it->symbol >= 0) { parent = it->symbol; break; }

            Open o{};
            o.ctx = Ctx::Block; o.symbol = -1; o.braceOff = off; o.braceLine = line;
            if (cl.kind != SymbolKind::None && outer) {
                Symbol sym;
                sym.name = cl.name; sym.kind = cl.kind;
                sym.line = (cl.nameLine >= 0 ? cl.nameLine : line) + 1;
                sym.parent = parent;
                if (cl.kind == SymbolKind::Function && parent >= 0 &&
                    isTypeContainer(r.symbols[static_cast<size_t>(parent)].kind))
                    sym.kind = SymbolKind::Method;
                r.symbols.push_back(sym);
                o.symbol = static_cast<int>(r.symbols.size()) - 1;
                o.ctx = cl.ctx;
            } else if (cl.ctx != Ctx::Block && outer) {
                o.ctx = cl.ctx;          // extern "C" {
            }
            // freccia: sulla riga della '{', oppure su quella dell'intestazione se '{' è da sola (Allman)
            bool alone = true;
            if (!header.lines.empty() && header.lines.back().line == static_cast<std::uint32_t>(line)) {
                const std::size_t currentLineStart = header.lines.back().offset;
                for (std::size_t k = currentLineStart; k < header.text.size(); ++k) {
                    if (header.text[k] != ' ') { alone = false; break; }
                }
            }
            int marker = line;
            if (alone) {
                std::size_t k = header.text.size();
                while (k > 0 && header.text[k - 1] == ' ') --k;
                if (k > 0) { marker = header.lineAt(k - 1); o.allman = marker < line; }
            }
            o.markerLine = marker;
            stack.push_back(o);
            header.clear();
            ++i; ++off;
            continue;
        }
        if (c == '}' && paren == 0 && !stack.empty()) {
            Open o = stack.back(); stack.pop_back();
            if (line > o.markerLine) {
                Fold f;
                f.startLine = o.markerLine; f.endLine = line;
                // dopo la '}' c'è solo spazio, ';' ',' o un commento? Allora si nascondono righe intere
                size_t j = i + 1;
                while (j < n && (s[j] == ' ' || s[j] == '\t' || s[j] == '\r' || s[j] == ';' || s[j] == ',')) ++j;
                const bool tail = j >= n || s[j] == '\n' || (s[j] == '/' && j + 1 < n && s[j + 1] == '/');
                if (tail) { f.hideFrom = -2; f.hideTo = -2; }
                else if (o.allman) { f.hideFrom = -1; f.hideTo = off + 1; }   // da fine riga intestazione a dopo '}'
                else { f.hideFrom = o.braceOff + 1; f.hideTo = off; }
                folds.push_back(f);
            }
            header.clear();
            ++i; ++off;
            continue;
        }
        if (c == ';' && paren == 0) { header.clear(); step(i); continue; }
        if (c == ':' && paren == 0 && !(i + 1 < n && s[i + 1] == ':') && !(i > 0 && s[i - 1] == ':')) {
            std::string t = header.text;
            while (!t.empty() && t.back() == ' ') t.pop_back();
            size_t b = t.size();
            while (b > 0 && isIdent(t[b - 1])) --b;
            if (oneOf(std::string_view(t).substr(b), {"public", "private", "protected", "signals", "slots", "default"})) {
                header.clear(); step(i); continue;
            }
        }
        header.add(c, line);
        lineHasCode = true;
        step(i);
    }
    lineEnd.push_back(off);

    // sistema hideFrom degli stili Allman e scegli una freccia per riga (la più esterna)
    std::sort(folds.begin(), folds.end(), [](const Fold& a, const Fold& b) {
        return a.startLine != b.startLine ? a.startLine < b.startLine : a.endLine > b.endLine;
    });
    for (auto& f : folds) {
        if (f.hideFrom == -2) {
            const size_t nxt = static_cast<size_t>(f.endLine) + 1;
            if (nxt < lineStart.size()) {
                f.hideFrom = lineStart[static_cast<size_t>(f.startLine) + 1];
                f.hideTo   = lineStart[nxt];
            } else {                                   // ultima riga senza a-capo finale
                f.hideFrom = lineEnd[static_cast<size_t>(f.startLine)];
                f.hideTo   = lineEnd[static_cast<size_t>(f.endLine)];
            }
        } else if (f.hideFrom < 0) f.hideFrom = lineEnd[static_cast<size_t>(f.startLine)];
        if (!r.folds.empty() && r.folds.back().startLine == f.startLine) continue;
        r.folds.push_back(f);
    }
    return r;
}

Result analyzePython(const std::string& s)
{
    Result r;
    std::vector<std::string_view> lines;
    std::vector<int> lineStart, lineEnd;
    {
        int off = 0;
        size_t b = 0;
        for (size_t i = 0; i <= s.size(); ++i) {
            if (i == s.size() || s[i] == '\n') {
                const std::string_view ln(s.data() + b, i - b);
                int chars = 0;
                for (unsigned char ch : ln) if ((ch & 0xC0) != 0x80) ++chars;
                lineStart.push_back(off);
                lineEnd.push_back(off + chars - (!ln.empty() && ln.back() == '\r' ? 1 : 0));
                lines.push_back(ln);
                off += chars + 1;
                b = i + 1;
            }
        }
    }

    const int N = static_cast<int>(lines.size());
    struct CodeRange { std::uint32_t start; std::uint32_t length; };
    std::vector<int> indent(static_cast<size_t>(N), -1);
    std::vector<CodeRange> codeRanges;
    codeRanges.reserve(lines.size());
    std::string codeText;
    codeText.reserve(s.size());

    bool inTriple = false;
    char tq = 0;
    for (int k = 0; k < N; ++k) {
        const std::string_view ln = lines[static_cast<size_t>(k)];
        const std::size_t codeStart = codeText.size();
        const bool wasIn = inTriple;
        char q = 0;
        for (size_t i = 0; i < ln.size(); ++i) {
            const char c = ln[i];
            if (inTriple) {
                if (c == tq && i + 3 <= ln.size() && ln[i + 1] == tq && ln[i + 2] == tq) {
                    inTriple = false;
                    i += 2;
                }
                continue;
            }
            if (q) {
                if (c == '\\') ++i;
                else if (c == q) q = 0;
                continue;
            }
            if (c == '#') break;
            if ((c == '"' || c == '\'') && i + 3 <= ln.size() &&
                ln[i + 1] == c && ln[i + 2] == c) {
                inTriple = true;
                tq = c;
                i += 2;
                continue;
            }
            if (c == '"' || c == '\'') {
                q = c;
                codeText.push_back('"');
                continue;
            }
            codeText.push_back(c);
        }
        const std::size_t codeLength = codeText.size() - codeStart;
        codeRanges.push_back({static_cast<std::uint32_t>(codeStart),
                              static_cast<std::uint32_t>(codeLength)});
        if (wasIn) continue;

        const size_t f = ln.find_first_not_of(" \t\r");
        const std::string_view out(codeText.data() + codeStart, codeLength);
        if (f == std::string::npos || out.find_first_not_of(" \t\r") == std::string_view::npos)
            continue;
        int ind = 0;
        for (size_t i = 0; i < f; ++i) ind += ln[i] == '\t' ? 8 - ind % 8 : 1;
        indent[static_cast<size_t>(k)] = ind;
    }

    auto codeLine = [&](int index) -> std::string_view {
        const CodeRange range = codeRanges[static_cast<size_t>(index)];
        return std::string_view(codeText).substr(range.start, range.length);
    };

    struct Scope { int indent; int symbol; };
    std::vector<Scope> scopes;
    for (int k = 0; k < N; ++k) {
        const int ind = indent[static_cast<size_t>(k)];
        if (ind < 0) continue;
        const std::string_view t = trimHorizontal(codeLine(k));
        size_t p = 0;
        std::string_view first = wordViewAt(t, p);
        if (first == "async") first = wordViewAt(t, p);
        const bool isDef = first == "def", isClass = first == "class";
        const bool block = isDef || isClass ||
            oneOf(first, {"if", "elif", "else", "for", "while", "try", "except", "finally", "with", "match", "case"});
        if (!block) continue;

        // Intestazione (anche su più righe se le parentesi non sono chiuse).
        int last = k, depth = 0;
        std::string full(t);
        auto bal = [&](std::string_view x) {
            for (char c : x) {
                if (c == '(' || c == '[' || c == '{') ++depth;
                else if (c == ')' || c == ']' || c == '}') --depth;
            }
        };
        bal(t);
        while (depth > 0 && last + 1 < N) {
            ++last;
            const std::string_view x = trimHorizontal(codeLine(last));
            full.push_back(' ');
            full.append(x);
            bal(x);
        }
        if (full.empty() || full.back() != ':') continue;

        if (isDef || isClass) {
            while (!scopes.empty() && scopes.back().indent >= ind) scopes.pop_back();
            Symbol sym;
            size_t q2 = p;
            sym.name = std::string(wordViewAt(full, q2));
            sym.line = k + 1;
            sym.parent = scopes.empty() ? -1 : scopes.back().symbol;
            sym.kind = isClass ? SymbolKind::Class
                       : (sym.parent >= 0 && r.symbols[static_cast<size_t>(sym.parent)].kind == SymbolKind::Class
                              ? SymbolKind::Method : SymbolKind::Function);
            r.symbols.push_back(sym);
            scopes.push_back({ind, static_cast<int>(r.symbols.size()) - 1});
        }

        // Fine del blocco: ultima riga con rientro maggiore.
        int end = -1;
        for (int j = last + 1; j < N; ++j) {
            const int ij = indent[static_cast<size_t>(j)];
            if (ij < 0) continue;
            if (ij <= ind) break;
            end = j;
        }
        if (end > k) {
            Fold f;
            f.startLine = k;
            f.endLine = end;
            if (end + 1 < N) {
                f.hideFrom = lineStart[static_cast<size_t>(last) + 1];
                f.hideTo = lineStart[static_cast<size_t>(end) + 1];
            } else {
                f.hideFrom = lineEnd[static_cast<size_t>(last)];
                f.hideTo = lineEnd[static_cast<size_t>(end)];
            }
            if (r.folds.empty() || r.folds.back().startLine != k) r.folds.push_back(f);
        }
    }
    return r;
}

} // namespace

Family familyForLanguage(const char* id)
{
    if (!id) return Family::None;
    const std::string_view language{id};
    if (language.substr(0, 6) == "python") return Family::Python;

    static constexpr std::array<std::string_view, 8> cLanguages = {
        "c", "cpp", "chdr", "cpphdr", "objc", "cuda", "opencl", "glsl"};
    static constexpr std::array<std::string_view, 16> braceLanguages = {
        "java", "js", "javascript", "typescript", "css", "scss", "c-sharp", "go", "rust",
        "php", "kotlin", "json", "swift", "dart", "scala", "vala"};
    if (std::find(cLanguages.begin(), cLanguages.end(), language) != cLanguages.end())
        return Family::CBraces;
    if (std::find(braceLanguages.begin(), braceLanguages.end(), language) != braceLanguages.end())
        return Family::Braces;
    return Family::None;
}

Result analyze(const std::string& text, Family family)
{
    switch (family) {
    case Family::CBraces: return analyzeBraces(text, true);
    case Family::Braces:  return analyzeBraces(text, false);
    case Family::Python:  return analyzePython(text);
    default:              return {};
    }
}

} // namespace Structure
