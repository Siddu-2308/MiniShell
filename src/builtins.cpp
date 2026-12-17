#include "shell.hpp"

#include <algorithm>
#include <charconv>
#include <cstdlib>
#include <iostream>
#include <unistd.h>

namespace mini {

const Args Shell::builtins_ = {
    "alias", "bg", "cd", "echo", "exit", "export", "fg", "help", "history",
    "jobs", "kill", "prompt", "pwd", "unalias", "unset", "wait"
};

bool Shell::isBuiltin(const std::string& name) const {
    return std::find(builtins_.begin(), builtins_.end(), name) != builtins_.end();
}

int Shell::alias(const Args& args) {
    if (args[0] == "unalias") {
        if (args.size() != 2) return error("usage: unalias NAME", 2);
        return aliases_.erase(args[1]) ? 0 : error("unalias: no such alias");
    }
    if (args.size() == 1) {
        for (const auto& item : aliases_) std::cout << item.first << "=" << item.second << '\n';
        return 0;
    }
    if (args.size() != 2) return error("usage: alias NAME='command [arguments]'", 2);
    auto eq = args[1].find('=');
    std::string key = args[1].substr(0, eq);
    if (eq == std::string::npos) {
        auto it = aliases_.find(key);
        if (it == aliases_.end()) return error("alias: no such alias");
        std::cout << key << "=" << it->second << '\n';
        return 0;
    }
    if (!validName(key) || key == "time") return error("alias: invalid name", 2);
    std::string value = args[1].substr(eq + 1);
    try {
        aliasWords(value);
    } catch (const std::invalid_argument& e) {
        return error(e.what(), 2);
    }
    aliases_[key] = std::move(value);
    return 0;
}

int Shell::builtin(const Args& args, bool child) {
    const auto& name = args[0];
    if (name == "jobs" || name == "fg" || name == "bg" || name == "kill" || name == "wait")
        return jobs_.builtin(args, child);
    if (name == "alias" || name == "unalias") return alias(args);
    if (name == "history") {
        size_t index = 1;
        for (const auto& line : history_.lines()) std::cout << index++ << "  " << line << '\n';
        return 0;
    }
    if (name == "prompt") {
        if (args.size() != 2) return error("usage: prompt 'format' or prompt --reset", 2);
        int rc = args[1] == "--reset" ? unsetenv("MINISHELL_PROMPT") :
                 setenv("MINISHELL_PROMPT", args[1].c_str(), 1);
        return rc == 0 ? 0 : systemError("prompt");
    }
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
        std::cout << "MiniShell  |  built-ins\n  ";
        for (const auto& item : builtins_) std::cout << item << ' ';
        std::cout << "\n  cmd | cmd   <in >out >>log   cmd &   jobs   fg %1   bg %1   kill %1\n"
                     "  a && b || c   a ; b   time cmd   echo $?   prompt '%d $ '   Tab   Up/Down\n";
    }
    return 0;
}

} // namespace mini
