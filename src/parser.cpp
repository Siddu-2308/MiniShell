#include "parser.hpp"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <stdexcept>
#include <unistd.h>

namespace mini {
namespace {

bool nameStart(unsigned char c) { return std::isalpha(c) || c == '_'; }
bool nameChar(unsigned char c) { return nameStart(c) || std::isdigit(c); }

std::string parameter(const std::string& word, size_t& i, int status) {
    // i points just past the dollar sign.
    if (i == word.size()) return "$";
    if (word[i] == '?') {
        ++i;
        return std::to_string(status);
    }
    if (word[i] == '$') {
        ++i;
        return std::to_string(getpid());
    }
    std::string name;
    if (word[i] == '{') {
        auto end = word.find('}', ++i);
        if (end == std::string::npos) throw std::invalid_argument("missing }");
        name = word.substr(i, end - i);
        if (!validName(name)) throw std::invalid_argument("invalid parameter");
        i = end + 1;
    } else {
        if (!nameStart(word[i])) return "$";
        auto start = i++;
        while (i < word.size() && nameChar(word[i])) ++i;
        name = word.substr(start, i - start);
    }
    const char* value = std::getenv(name.c_str());
    return value ? value : "";
}

} // namespace

bool validName(const std::string& name) {
    return !name.empty() && nameStart(name[0]) &&
           std::all_of(name.begin() + 1, name.end(), nameChar);
}

Command parse(const std::string& line) {
    if (line.find('\0') != std::string::npos) throw std::invalid_argument("NUL in input");
    Command command;
    size_t i = 0;
    while (i < line.size()) {
        if (std::isspace(static_cast<unsigned char>(line[i]))) {
            ++i;
            continue;
        }
        if (line[i] == '#') break;
        const size_t start = i;
        char quote = 0;
        while (i < line.size()) {
            char c = line[i];
            if (!quote && std::isspace(static_cast<unsigned char>(c))) break;
            if (!quote && std::string("|<>&;").find(c) != std::string::npos)
                throw std::invalid_argument("unexpected operator");
            ++i;
            if (c == '\\' && quote != '\'') {
                if (i == line.size()) throw std::invalid_argument("trailing escape");
                ++i;
            } else if (c == quote) {
                quote = 0;
            } else if (!quote && (c == '\'' || c == '"')) {
                quote = c;
            }
        }
        if (quote) throw std::invalid_argument("unclosed quote");
        command.words.push_back(line.substr(start, i - start));
    }
    return command;
}

std::string expandWord(const std::string& raw, int status) {
    std::string value;
    char quote = 0;
    for (size_t i = 0; i < raw.size();) {
        char c = raw[i++];
        if (c == quote) {
            quote = 0;
        } else if (!quote && (c == '\'' || c == '"')) {
            quote = c;
        } else if (c == '\\' && quote != '\'') {
            if (i == raw.size()) throw std::invalid_argument("trailing escape");
            if (quote && raw[i] != '$' && raw[i] != '"' && raw[i] != '\\' && raw[i] != '`')
                value += '\\';
            value += raw[i++];
        } else if (c == '$' && quote != '\'') {
            value += parameter(raw, i, status);
        } else {
            value += c;
        }
    }
    return value;
}

} // namespace mini
