#include "history.hpp"
#include "fd.hpp"
#include "shell.hpp"

#include <cerrno>
#include <cstdlib>
#include <fstream>

namespace mini {

void History::remember(const std::string& line) {
    if (line.empty() || line.front() == ' ' || line.find('\0') != std::string::npos) return;
    if (!lines_.empty() && lines_.back() == line) return;
    if (lines_.size() == 1000) lines_.pop_front();
    lines_.push_back(line);
}

void History::load() {
    if (const char* path = std::getenv("MINISHELL_HISTORY")) path_ = path;
    else if (const char* home = std::getenv("HOME")) path_ = std::string(home) + "/.minishell_history";
    if (path_.empty()) return;
    if (path_[0] != '/') path_ = currentDirectory() + "/" + path_;
    std::ifstream input(path_);
    std::string line;
    while (std::getline(input, line)) remember(line);
}

void History::add(const std::string& line) {
    if (line.empty() || line.front() == ' ' || (!lines_.empty() && line == lines_.back())) return;
    remember(line);
    if (path_.empty()) return;

    // Append each command in one write when possible so simultaneous sessions
    // don't overwrite each other's history on exit.
    Fd fd(open(path_.c_str(), O_WRONLY | O_APPEND | O_CREAT | O_CLOEXEC | O_NOFOLLOW, 0600));
    if (fd.get() < 0) {
        systemError("history: " + path_);
        path_.clear();
        return;
    }
    std::string record = line + '\n';
    size_t pos = 0;
    while (pos < record.size()) {
        ssize_t n = write(fd.get(), record.data() + pos, record.size() - pos);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) {
            systemError("history: " + path_);
            path_.clear();
            return;
        }
        pos += static_cast<size_t>(n);
    }
}

} // namespace mini
