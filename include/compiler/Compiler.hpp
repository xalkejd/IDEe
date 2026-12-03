#pragma once

#include <optional>
#include <string>
#include <vector>

struct Command
{
    std::string program;
    std::vector<std::string> args;
    std::string workDir;
    bool interactive = true; // true solo per un programma che deve leggere stdin
};

class Compiler
{
public:
    static std::optional<std::vector<Command>> plan(const std::string& filePath,
                                                    bool runAfter = true);
    static bool isWebFile(const std::string& filePath);
};
