#include "shell.hpp"

#include <cerrno>
#include <iostream>
#include <sys/wait.h>
#include <unistd.h>

namespace mini {

int Shell::execute(Args args) {
    if (isBuiltin(args[0])) {
        int result = builtin(args);
        std::cout.flush();
        return result;
    }

    std::vector<char*> argv;
    for (auto& arg : args) argv.push_back(arg.data());
    argv.push_back(nullptr);
    pid_t pid = fork();
    if (pid < 0) return systemError("fork");
    if (pid == 0) {
        execvp(argv[0], argv.data());
        // A successful exec never returns. Avoid flushing copied parent buffers.
        _exit(systemError(args[0], errno == ENOENT ? 127 : 126));
    }
    int state;
    while (waitpid(pid, &state, 0) < 0)
        if (errno != EINTR) return systemError("waitpid");
    return WIFEXITED(state) ? WEXITSTATUS(state) : 128 + WTERMSIG(state);
}

} // namespace mini
