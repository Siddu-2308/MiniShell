#include "shell.hpp"

#include <cerrno>
#include <chrono>
#include <set>
#include <sstream>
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
    if (interactive) history_.load();
    return jobs_.init(interactive);
}

Shell::~Shell() { jobs_.shutdown(); }

void Shell::expand(Command& command) {
    // Alias substitution applies only to the unquoted command position.
    std::set<std::string> visited;
    for (;;) {
        const auto it = aliases_.find(command.words.front());
        if (it == aliases_.end()) break;
        if (!visited.insert(it->first).second || visited.size() > 32)
            throw std::invalid_argument("alias cycle or depth exceeded: " + it->first);
        auto words = aliasWords(it->second);
        words.insert(words.end(), command.words.begin() + 1, command.words.end());
        command.words = std::move(words);
        if (command.words.front() == it->first) break; // e.g. alias ls='ls -F'
    }
    Args expanded;
    for (const auto& word : command.words) {
        auto fields = expandWord(word, status_);
        for (auto& field : fields) expanded.push_back(std::move(field));
    }
    command.words = std::move(expanded);
    for (auto& file : command.redirects) {
        auto paths = expandWord(file.path, status_);
        if (paths.size() != 1) throw std::invalid_argument("ambiguous redirect: " + file.path);
        file.path = std::move(paths[0]);
    }
}

int Shell::runLine(const std::string& line) {
    std::vector<Statement> statements;
    try {
        statements = parse(line);
    } catch (const std::invalid_argument& e) {
        return status_ = error(e.what(), 2);
    }
    for (auto& statement : statements) {
        if (exiting_) break;
        if ((statement.when == When::Success && status_ != 0) ||
            (statement.when == When::Failure && status_ == 0)) continue;
        jobs_.reap();
        try {
            for (auto& command : statement.pipeline) expand(command);
        } catch (const std::invalid_argument& e) {
            status_ = error(e.what(), 2);
            continue;
        }
        using Clock = std::chrono::steady_clock;
        auto start = Clock::now();
        status_ = execute(statement);
        if (statement.timed) {
            auto elapsed = std::chrono::duration<double, std::milli>(Clock::now() - start);
            std::cerr << "elapsed " << elapsed.count() << " ms\n";
        }
    }
    return status_;
}

int Shell::runText(const std::string& source) {
    std::istringstream input(source);
    std::string line;
    while (!exiting_ && std::getline(input, line)) runLine(line);
    return status_;
}

int Shell::runScript(int fd) {
    std::string line;
    while (!exiting_) {
        pollfd fds[] = {{fd, POLLIN, 0}, {jobs_.eventFd(), POLLIN, 0}};
        if (poll(fds, 2, -1) < 0) {
            if (errno == EINTR) continue;
            return systemError("poll");
        }
        if (fds[1].revents) {
            if (jobs_.consumeInterrupt()) return 130;
            jobs_.reap();
        }
        if (!fds[0].revents) continue;
        // Never prefetch shared stdin: an external command can consume it.
        // A separate script descriptor is private and can be buffered.
        char buffer[4096];
        ssize_t count = read(fd, buffer, fd == STDIN_FILENO ? 1 : sizeof buffer);
        if (count < 0) {
            if (errno == EINTR) continue;
            return systemError("read");
        }
        if (!count) return runLine(line);
        for (ssize_t i = 0; i < count && !exiting_; ++i) {
            if (buffer[i] == '\n') {
                runLine(line);
                line.clear();
            } else {
                line += buffer[i];
            }
        }
    }
    return status_;
}

int Shell::run() {
    if (!interactive_) return runScript(STDIN_FILENO);
    while (!exiting_) {
        std::string line;
        if (!readInteractive(line)) break;
        history_.add(line);
        runLine(line);
    }
    return status_;
}

} // namespace mini
