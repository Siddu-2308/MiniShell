#include "shell.hpp"

#include <cerrno>
#include <cstring>
#include <iostream>
#include <stdexcept>
#include <unistd.h>

namespace mini {

int error(const std::string& message, int code) {
    std::cerr << "minishell: " << message << '\n';
    return code;
}

int systemError(const std::string& what, int code) {
    int saved = errno;
    return error(what + ": " + std::strerror(saved), code);
}

std::string currentDirectory() {
    std::vector<char> buffer(256);
    while (!getcwd(buffer.data(), buffer.size())) {
        if (errno != ERANGE) return {};
        buffer.resize(buffer.size() * 2);
    }
    return buffer.data();
}

int Shell::runLine(const std::string& line) {
    try {
        auto command = parse(line);
        Args args;
        for (const auto& word : command.words) args.push_back(expandWord(word, status_));
        if (!args.empty()) status_ = execute(std::move(args));
    } catch (const std::invalid_argument& e) {
        status_ = error(e.what(), 2);
    }
    return status_;
}

int Shell::run() {
    bool interactive = isatty(STDIN_FILENO);
    while (!exiting_) {
        if (interactive) std::cout << "mini " << currentDirectory() << " $ " << std::flush;
        std::string line;
        char c;
        // Reading exactly one line leaves following input available to children.
        ssize_t count;
        while ((count = read(STDIN_FILENO, &c, 1)) != 0) {
            if (count < 0) {
                if (errno == EINTR) continue;
                return systemError("read");
            }
            if (c == '\n') break;
            line += c;
        }
        runLine(line);
        if (!count) break;
    }
    return status_;
}

} // namespace mini
