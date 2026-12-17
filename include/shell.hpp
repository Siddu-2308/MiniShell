#pragma once

#include "parser.hpp"
#include "jobs.hpp"

namespace mini {

using Args = std::vector<std::string>;

class Shell {
public:
    bool init(bool interactive);
    ~Shell();
    int run();
    int runLine(const std::string& line);

private:
    JobControl jobs_;
    bool interactive_ = false;
    int status_ = 0;
    bool exiting_ = false;

    int execute(Statement& statement);
    bool isBuiltin(const std::string& name) const;
    int builtin(const Args& args, bool child = false);
};

int error(const std::string& message, int code = 1);
int systemError(const std::string& what, int code = 1);
std::string currentDirectory();

} // namespace mini
