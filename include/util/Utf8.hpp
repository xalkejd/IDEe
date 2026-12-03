#pragma once

#include <filesystem>
#include <string>

// Conversioni sicure tra std::filesystem::path e stringhe UTF-8
// (su Windows path::string() userebbe la codepage locale).
namespace util {

inline std::string toUtf8(const std::filesystem::path& p)
{
    const auto s = p.u8string();
    return std::string(s.begin(), s.end());
}

inline std::filesystem::path fromUtf8(const std::string& s)
{
    return std::filesystem::path(std::u8string(s.begin(), s.end()));
}

} // namespace util
