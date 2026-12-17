#pragma once

#include "history.hpp"
#include "jobs.hpp"
#include "parser.hpp"

namespace mini {

using Args = std::vector<std::string>;

class Shell {
public:
    bool init(bool interactive);
    ~Shell();
    int run();
    int runScript(int fd);
    int runText(const std::string& source);
    int runLine(const std::string& line);

private:
    JobControl jobs_;
    History history_;
    std::map<std::string, std::string> aliases_;
    bool interactive_ = false;
    int status_ = 0;
    bool exiting_ = false;

    int execute(Statement& statement);
    void expand(Command& command);
    static const Args builtins_;
    bool isBuiltin(const std::string& name) const;
    int builtin(const Args& args, bool child = false);
    int alias(const Args& args);

    std::string prompt() const;
    void complete(std::string& line, size_t& cursor) const;
    bool readInteractive(std::string& line);
};

int error(const std::string& message, int code = 1);
int systemError(const std::string& what, int code = 1);
std::string currentDirectory();

} // namespace mini
