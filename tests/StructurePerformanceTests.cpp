#include "editor/Structure.hpp"

#include <chrono>
#include <iostream>
#include <stdexcept>
#include <string>

int main()
{
    constexpr int functionCount = 2000;
    std::string source;
    source.reserve(functionCount * 48u);
    for (int i = 0; i < functionCount; ++i) {
        source += "int function_" + std::to_string(i) + "(int value) {\n";
        source += "    return value + " + std::to_string(i) + ";\n";
        source += "}\n\n";
    }

    const auto start = std::chrono::steady_clock::now();
    const auto result = Structure::analyze(source, Structure::Family::CBraces);
    const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now() - start).count();

    if (result.symbols.size() != static_cast<std::size_t>(functionCount))
        throw std::runtime_error("Il parser non ha individuato tutte le 2.000 funzioni");

    std::cout << "Structure parser: " << result.symbols.size()
              << " funzioni in " << elapsed << " ms\n";
    return 0;
}
