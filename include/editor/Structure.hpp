#pragma once

#include <cstdint>
#include <string>
#include <vector>

// Analisi della struttura di un sorgente: elenco funzioni/classi (per il pannello
// "Struttura") e blocchi comprimibili (per le frecce > nella barra dei numeri).
// Gli enum hanno un byte fisso: non serve una std::string per memorizzare un tipo noto.
namespace Structure {

enum class Family : std::uint8_t { None, Braces, CBraces, Python };
enum class SymbolKind : std::uint8_t {
    None, Class, Struct, Enum, Union, Interface, Namespace, Function, Method
};

struct Symbol
{
    std::string name;
    SymbolKind  kind = SymbolKind::None;
    std::int32_t line = 1;    // 1-based, riga dove compare il nome
    std::int32_t parent = -1; // indice del contenitore, -1 = livello alto
};

struct Fold
{
    std::int32_t startLine = 0; // 0-based: riga dove sta la freccia
    std::int32_t endLine   = 0; // 0-based: ultima riga del blocco
    std::int32_t hideFrom  = 0; // offset (in caratteri) da cui il testo viene nascosto
    std::int32_t hideTo    = 0; // offset (escluso) fino a cui viene nascosto
};

struct Result
{
    std::vector<Symbol> symbols;
    std::vector<Fold> folds; // una per riga di partenza, ordinate per riga
};

Family familyForLanguage(const char* languageId);
Result analyze(const std::string& text, Family family);

} // namespace Structure
