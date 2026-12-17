#include "shell.hpp"

#include <iostream>

int main(int argc, char** argv) {
    mini::Shell shell;
    if (argc == 1) return shell.run();
    if (argc == 3 && std::string(argv[1]) == "-c") return shell.runLine(argv[2]);
    std::cerr << "usage: minishell [-c command]\n";
    return 2;
}
