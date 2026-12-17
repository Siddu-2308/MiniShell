#pragma once

#include <string>
#include <vector>

namespace mini {

// Keep the original spelling until execution. A later command can observe
// environment changes and the exit status of an earlier command.
struct Command {
    std::vector<std::string> words;
};

Command parse(const std::string& line);
std::string expandWord(const std::string& raw, int status);
bool validName(const std::string& name);

} // namespace mini
