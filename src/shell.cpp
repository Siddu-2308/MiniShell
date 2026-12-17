#include "shell.hpp"

#include <cerrno>
#include <cstring>
#include <iostream>
#include <stdexcept>
#include <poll.h>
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

bool Shell::init(bool interactive) {
    interactive_ = interactive;
    auto cwd = currentDirectory();
    if (!cwd.empty()) setenv("PWD", cwd.c_str(), 1);
    return jobs_.init(interactive);
}

Shell::~Shell() { jobs_.shutdown(); }

int Shell::runLine(const std::string& line) {
    try {
        auto statements = parse(line);
        for (auto& statement : statements) {
            if (exiting_) break;
            jobs_.reap();
            for (auto& command : statement.pipeline) {
                for (auto& word : command.words) word = expandWord(word, status_);
                for (auto& file : command.redirects) file.path = expandWord(file.path, status_);
            }
            status_ = execute(statement);
        }
    } catch (const std::invalid_argument& e) {
        status_ = error(e.what(), 2);
    }
    return status_;
}

int Shell::run() {
    while (!exiting_) {
        auto prompt = interactive_ ? "mini " + currentDirectory() + " $ " : "";
        if (interactive_) std::cerr << prompt;
        std::string line;
        for (;;) {
            pollfd fds[] = {{STDIN_FILENO, POLLIN, 0}, {jobs_.eventFd(), POLLIN, 0}};
            if (poll(fds, 2, -1) < 0) {
                if (errno == EINTR) continue;
                return systemError("poll");
            }
            if (fds[1].revents) {
                bool interrupt = jobs_.consumeInterrupt();
                jobs_.reap();
                auto notes = interactive_ ? jobs_.notifications() : "";
                if (interrupt) {
                    status_ = 130;
                    line.clear();
                }
                if (interactive_ && (interrupt || !notes.empty()))
                    std::cerr << '\n' << notes << prompt;
            }
            if (!fds[0].revents) continue;
            char c;
            // Read exactly one line so the next program can consume stdin.
            ssize_t count = read(STDIN_FILENO, &c, 1);
            if (count < 0) {
                if (errno == EINTR) continue;
                return systemError("read");
            }
            if (!count) return runLine(line);
            if (c == '\n') break;
            line += c;
        }
        runLine(line);
    }
    return status_;
}

} // namespace mini
