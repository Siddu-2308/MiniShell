#include "shell.hpp"

#include <algorithm>
#include <cerrno>
#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <poll.h>
#include <set>
#include <string_view>

namespace mini {
namespace {

class EditMode {
    termios saved_{};
    bool active_ = false;

public:
    bool enable() {
        if (tcgetattr(STDIN_FILENO, &saved_) < 0) return false;
        auto mode = saved_;
        // Keep ISIG so the terminal driver still generates Ctrl+C and Ctrl+Z.
        mode.c_lflag &= ~(ICANON | ECHO | IEXTEN);
        mode.c_iflag &= ~IXON;
        mode.c_cc[VMIN] = 1;
        mode.c_cc[VTIME] = 0;
        active_ = tcsetattr(STDIN_FILENO, TCSANOW, &mode) == 0;
        return active_;
    }
    ~EditMode() {
        if (active_) {
            while (tcsetattr(STDIN_FILENO, TCSANOW, &saved_) < 0 && errno == EINTR) {}
        }
    }
};

std::string getenvOr(const char* key, const char* fallback = "") {
    const char* value = std::getenv(key);
    return value ? value : fallback;
}

bool control(unsigned char c) { return c < 32 || c == 127; }

std::string printable(std::string value) {
    std::replace_if(value.begin(), value.end(), control, '?');
    return value;
}

std::string escape(const std::string& name) {
    std::string result;
    for (char c : name) {
        if (std::string_view(" \\\"'$|&;<>*?[]#~").find(c) != std::string_view::npos)
            result += '\\';
        result += c;
    }
    return result;
}

} // namespace

std::string Shell::prompt() const {
    std::string directory = currentDirectory();
    if (directory.empty()) directory = "?";
    auto home = getenvOr("HOME");
    if (!home.empty() && (directory == home || directory.compare(0, home.size() + 1, home + "/") == 0))
        directory.replace(0, home.size(), "~");
    bool color = isatty(STDERR_FILENO) && !std::getenv("NO_COLOR") &&
                 getenvOr("TERM", "dumb") != "dumb" && !std::getenv("MINISHELL_PROMPT");
    std::string format = getenvOr("MINISHELL_PROMPT", "mini %d $ ");
    std::string result;
    for (size_t i = 0; i < format.size(); ++i) {
        if (format[i] != '%' || i + 1 == format.size()) {
            result += format[i];
            continue;
        }
        switch (format[++i]) {
        case 'd': result += directory; break;
        case 'u': result += getenvOr("USER", "user"); break;
        case '?': result += std::to_string(status_); break;
        case '%': result += '%'; break;
        default: result += '%'; result += format[i]; break;
        }
    }
    result = printable(result);
    if (!color) return result;
    return (status_ == 0 ? "\033[1;36m" : "\033[1;31m") + result + "\033[0m";
}

void Shell::complete(std::string& line, size_t& cursor) const {
    namespace fs = std::filesystem;
    std::string before = line.substr(0, cursor);
    size_t start = before.find_last_of(" \t|&;<>") + 1;
    std::string word = before.substr(start);
    auto prior = before.substr(0, start).find_last_not_of(" \t");
    bool command = prior == std::string::npos ||
                   std::string_view("|&;").find(before[prior]) != std::string_view::npos;
    size_t slash = word.rfind('/') + 1;
    auto prefix = word.substr(slash);
    std::set<std::string> choices;
    auto matches = [&](const std::string& name) {
        return name.compare(0, prefix.size(), prefix) == 0 &&
               !std::any_of(name.begin(), name.end(), control);
    };
    auto scan = [&](const std::string& dir, bool executables) {
        std::error_code ec;
        fs::directory_iterator it(dir.empty() ? "." : dir, ec), end;
        for (; !ec && it != end; it.increment(ec)) {
            auto name = it->path().filename().string();
            if ((!prefix.size() && name[0] == '.') || !matches(name)) continue;
            std::error_code typeError;
            bool folder = it->is_directory(typeError);
            if (executables && (folder || access(it->path().c_str(), X_OK) != 0)) continue;
            choices.insert(name + (folder ? "/" : ""));
        }
    };
    if (command && !slash) {
        for (const auto& name : builtins_) if (matches(name)) choices.insert(name);
        for (const auto& item : aliases_) if (matches(item.first)) choices.insert(item.first);
        if (matches("time")) choices.insert("time");
        auto path = getenvOr("PATH", "/bin:/usr/bin");
        for (size_t i = 0;;) {
            auto colon = path.find(':', i);
            scan(path.substr(i, colon - i), true);
            if (colon == std::string::npos) break;
            i = colon + 1;
        }
    } else {
        auto dir = word.substr(0, slash);
        if (dir.compare(0, 2, "~/") == 0) dir.replace(0, 1, getenvOr("HOME", "~"));
        scan(dir, false);
    }
    if (choices.empty()) {
        std::cerr << '\a';
        return;
    }
    // The first and last sorted strings bound every common prefix.
    auto first = *choices.begin();
    const auto& last = *choices.rbegin();
    auto common = std::mismatch(first.begin(), first.end(), last.begin(), last.end());
    first.erase(common.first, first.end());
    auto suffix = escape(first.substr(prefix.size()));
    if (choices.size() == 1 && first.back() != '/') suffix += ' ';
    if (suffix.empty() && choices.size() > 1) {
        std::cerr << '\n';
        size_t count = 0;
        for (const auto& choice : choices) {
            if (count++ == 40) { std::cerr << "..."; break; }
            std::cerr << choice << "  ";
        }
        std::cerr << '\n';
    }
    line.insert(cursor, suffix);
    cursor += suffix.size();
}

bool Shell::readInteractive(std::string& line) {
    EditMode mode;
    if (!mode.enable()) {
        status_ = systemError("terminal editor");
        return false;
    }
    auto label = prompt();
    std::cerr << label;
    const auto& entries = history_.lines();
    size_t index = entries.size(), cursor = 0;
    std::string draft;
    int sequence = 0;
    auto redraw = [&] {
        std::cerr << "\r\033[2K" << label << printable(line);
        if (cursor < line.size()) std::cerr << "\033[" << line.size() - cursor << 'D';
    };
    for (;;) {
        pollfd fds[] = {{STDIN_FILENO, POLLIN, 0}, {jobs_.eventFd(), POLLIN, 0}};
        if (poll(fds, 2, -1) < 0) {
            if (errno == EINTR) continue;
            status_ = systemError("poll");
            return false;
        }
        if (fds[1].revents) {
            bool interrupt = jobs_.consumeInterrupt();
            jobs_.reap();
            auto notes = jobs_.notifications();
            if (interrupt) {
                std::cerr << "^C\n" << notes;
                status_ = 130;
                line.clear();
                return true;
            }
            if (!notes.empty()) {
                std::cerr << "\r\033[2K" << notes;
                redraw();
            }
        }
        if (!fds[0].revents) continue;
        char c;
        ssize_t n = read(STDIN_FILENO, &c, 1);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) return false;
        if (sequence == 1 && c == '[') { sequence = 2; continue; }
        if (sequence == 2 && c == '3') { sequence = 3; continue; }
        if (sequence == 2 && (c == 'A' || c == 'B')) {
            if (index == entries.size()) draft = line;
            if (c == 'A' && index > 0) --index;
            if (c == 'B' && index < entries.size()) ++index;
            line = index == entries.size() ? draft : entries[index];
            cursor = line.size();
        } else if (sequence == 2 && c == 'C') {
            if (cursor < line.size()) ++cursor;
        } else if (sequence == 2 && c == 'D') {
            if (cursor > 0) --cursor;
        } else if (c == 1 || (sequence == 2 && c == 'H')) {
            cursor = 0;
        } else if (c == 5 || (sequence == 2 && c == 'F')) {
            cursor = line.size();
        } else if (c == 4 || (sequence == 3 && c == '~')) {
            if (c == 4 && line.empty()) { std::cerr << '\n'; return false; }
            if (cursor < line.size()) line.erase(cursor, 1);
        } else if (c == 27) {
            sequence = 1;
            continue;
        } else if (c == '\n' || c == '\r') {
            std::cerr << '\n';
            return true;
        } else if (c == '\t') {
            complete(line, cursor);
        } else if (c == 127 || c == 8) {
            if (cursor > 0) line.erase(--cursor, 1);
        } else if (c == 21) {
            line.erase(0, cursor);
            cursor = 0;
        } else if (!control(c) && sequence == 0) {
            bool atEnd = cursor == line.size();
            line.insert(cursor++, 1, c);
            if (atEnd) { std::cerr << c; continue; }
        }
        sequence = 0;
        redraw();
    }
}

} // namespace mini
