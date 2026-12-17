#include "shell.hpp"

#include <charconv>
#include <cstdlib>
#include <iostream>
#include <unistd.h>

namespace mini {

bool Shell::isBuiltin(const std::string& name) const {
    return name == "cd" || name == "pwd" || name == "exit" || name == "echo" ||
           name == "jobs" || name == "fg" || name == "bg" || name == "kill" ||
           name == "wait" || name == "help" || name == "export" || name == "unset";
}

int Shell::builtin(const Args& args, bool child) {
    const auto& name = args[0];
    if (name == "jobs" || name == "fg" || name == "bg" || name == "kill" || name == "wait")
        return jobs_.builtin(args, child);
    if (name == "exit") {
        if (args.size() > 2) return error("exit: too many arguments", 2);
        int code = status_;
        if (args.size() == 2) {
            const auto& s = args[1];
            auto end = s.data() + s.size();
            auto result = std::from_chars(s.data(), end, code);
            if (result.ec != std::errc{} || result.ptr != end)
                return error("exit: expected integer", 2);
        }
        exiting_ = true;
        return static_cast<unsigned char>(code);
    }
    if (name == "pwd") {
        auto path = currentDirectory();
        if (path.empty()) return systemError("pwd");
        std::cout << path << '\n';
    } else if (name == "cd") {
        if (args.size() > 2) return error("cd: too many arguments", 2);
        bool previous = args.size() > 1 && args[1] == "-";
        const char* path = args.size() == 1 ? std::getenv("HOME") :
                           previous ? std::getenv("OLDPWD") : args[1].c_str();
        if (!path) return error(previous ? "OLDPWD is unset" : "HOME is unset");
        auto old = currentDirectory();
        if (chdir(path) < 0) return systemError("cd: " + std::string(path));
        auto now = currentDirectory();
        if (now.empty()) return systemError("cd: getcwd");
        if (setenv("OLDPWD", old.c_str(), 1) || setenv("PWD", now.c_str(), 1))
            return systemError("cd: setenv");
        if (previous) std::cout << now << '\n';
    } else if (name == "echo") {
        size_t first = args.size() > 1 && args[1] == "-n" ? 2 : 1;
        for (size_t i = first; i < args.size(); ++i) {
            if (i > first) std::cout << ' ';
            std::cout << args[i];
        }
        if (first == 1) std::cout << '\n';
    } else if (name == "export" || name == "unset") {
        if (args.size() < 2) return error(name + ": missing argument", 2);
        for (size_t i = 1; i < args.size(); ++i) {
            auto eq = args[i].find('=');
            auto key = args[i].substr(0, eq);
            if (!validName(key) || (eq == std::string::npos) != (name == "unset"))
                return error(name + ": invalid argument: " + args[i], 2);
            int result = name == "unset" ? unsetenv(key.c_str()) :
                         setenv(key.c_str(), args[i].c_str() + eq + 1, 1);
            if (result < 0) return systemError(name);
        }
    } else {
        std::cout << "MiniShell built-ins: cd pwd exit echo help export unset jobs fg bg kill wait\n";
    }
    return 0;
}

} // namespace mini
