#pragma once

#include <string>
#include <vector>

namespace mini {

enum class Redirect { Input, Output, Append };

struct Redirection {
    Redirect kind;
    std::string path;
};

// Keep the original spelling until execution. A later command can observe
// environment changes and the exit status of an earlier command.
struct Command {
    std::vector<std::string> words;
    std::vector<Redirection> redirects;
};

using Pipeline = std::vector<Command>;

struct Statement {
    Pipeline pipeline;
    bool background = false;
    std::string label;
};

std::vector<Statement> parse(const std::string& line);
std::string expandWord(const std::string& raw, int status);
bool validName(const std::string& name);

} // namespace mini
