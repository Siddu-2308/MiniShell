#pragma once

#include "parser.hpp"

namespace mini {

using Args = std::vector<std::string>;

class Shell {
public:
    int run();
    int runLine(const std::string& line);

private:
    int status_ = 0;
    bool exiting_ = false;

    int execute(Pipeline& pipeline);
    bool isBuiltin(const std::string& name) const;
    int builtin(const Args& args);
};

int error(const std::string& message, int code = 1);
int systemError(const std::string& what, int code = 1);
std::string currentDirectory();

} // namespace mini
