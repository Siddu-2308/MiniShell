#include "shell.hpp"

#include <iostream>
#include <fcntl.h>
#include <unistd.h>

int main(int argc, char** argv) {
    // Keep private pipes and files out of the standard descriptor slots.
    for (int fd = 0; fd < 3; ++fd)
        if (fcntl(fd, F_GETFD) < 0 && open("/dev/null", O_RDWR) != fd) return 1;
    mini::Shell shell;
    if (!shell.init(argc == 1 && isatty(STDIN_FILENO)))
        return mini::systemError("initializing job control");
    if (argc == 1) return shell.run();
    if (argc == 3 && std::string(argv[1]) == "-c") return shell.runLine(argv[2]);
    std::cerr << "usage: minishell [-c command]\n";
    return 2;
}
