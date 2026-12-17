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

enum class When { Always, Success, Failure };

struct Statement {
    Pipeline pipeline;
    When when = When::Always;
    bool timed = false;
    bool background = false;
    std::string label;
};

std::vector<Statement> parse(const std::string& line);
std::vector<std::string> expandWord(const std::string& raw, int status);
std::vector<std::string> aliasWords(const std::string& value);
bool validName(const std::string& name);

} // namespace mini
