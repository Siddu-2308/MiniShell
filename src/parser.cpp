#include "parser.hpp"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <stdexcept>
#include <string_view>
#include <glob.h>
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

static std::vector<std::string> lex(const std::string& line) {
    if (line.find('\0') != std::string::npos) throw std::invalid_argument("NUL in input");
    std::vector<std::string> tokens;
    const std::string operators = "|<>&;";
    size_t i = 0;
    while (i < line.size()) {
        if (std::isspace(static_cast<unsigned char>(line[i]))) {
            ++i;
            continue;
        }
        if (line[i] == '#') break;
        const size_t start = i;
        if (operators.find(line[i]) != std::string::npos) {
            char op = line[i++];
            if (i < line.size() && line[i] == op && (op == '>' || op == '|' || op == '&')) ++i;
            tokens.push_back(line.substr(start, i - start));
            continue;
        }
        char quote = 0;
        while (i < line.size()) {
            char c = line[i];
            if (!quote && std::isspace(static_cast<unsigned char>(c))) break;
            if (!quote && operators.find(c) != std::string::npos) break;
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
        tokens.push_back(line.substr(start, i - start));
    }
    return tokens;
}

std::vector<std::string> aliasWords(const std::string& value) {
    auto words = lex(value);
    if (words.empty()) throw std::invalid_argument("empty alias");
    for (const auto& word : words)
        if (word.find_first_of("|<>&;") == 0)
            throw std::invalid_argument("aliases accept words only");
    return words;
}

std::vector<Statement> parse(const std::string& line) {
    auto tokens = lex(line);
    std::vector<Statement> statements;
    When when = When::Always;
    size_t i = 0;
    while (i < tokens.size()) {
        Statement statement;
        statement.when = when;
        statement.pipeline.emplace_back();
        if (tokens[i] == "time") {
            statement.timed = true;
            ++i;
        }
        while (i < tokens.size()) {
            const auto& token = tokens[i];
            if (token == ";" || token == "&" || token == "&&" || token == "||") break;
            ++i;
            auto& command = statement.pipeline.back();
            if (!statement.label.empty()) statement.label += " ";
            statement.label += token;
            if (token == "|") {
                if (command.words.empty()) throw std::invalid_argument("empty pipeline stage");
                statement.pipeline.emplace_back();
            } else if (token == "<" || token == ">" || token == ">>") {
                if (i == tokens.size() || tokens[i].find_first_of("|<>&;") == 0)
                    throw std::invalid_argument("missing redirection target");
                auto kind = token == "<" ? Redirect::Input :
                            token == ">" ? Redirect::Output : Redirect::Append;
                command.redirects.push_back({kind, tokens[i]});
                statement.label += " " + tokens[i++];
            } else {
                command.words.push_back(token);
            }
        }
        if (statement.pipeline.back().words.empty())
            throw std::invalid_argument("missing command");
        if (i < tokens.size()) {
            const auto& op = tokens[i++];
            statement.background = op == "&";
            if (statement.background && (when != When::Always || statement.timed))
                throw std::invalid_argument("only standalone pipelines can run in background");
            when = op == "&&" ? When::Success : op == "||" ? When::Failure : When::Always;
            if (when != When::Always && i == tokens.size())
                throw std::invalid_argument("missing command after " + op);
        }
        statements.push_back(std::move(statement));
    }
    return statements;
}

std::vector<std::string> expandWord(const std::string& raw, int status) {
    // Build two spellings. The value is used for literal or unmatched words.
    // The pattern protects quoted metacharacters even in a mixed word like "*"*.
    std::string value, pattern;
    bool wildcard = false;
    auto append = [&](char c, bool literal) {
        value += c;
        if (c == '\\' || (literal && std::string_view("*?[]!-^").find(c) != std::string_view::npos))
            pattern += '\\';
        if (!literal && (c == '*' || c == '?' || c == '[')) wildcard = true;
        pattern += c;
    };
    char quote = 0;
    size_t i = 0;
    if (raw == "~" || raw.compare(0, 2, "~/") == 0) {
        if (const char* home = std::getenv("HOME")) {
            while (*home) append(*home++, true);
            ++i;
        }
    }
    while (i < raw.size()) {
        char c = raw[i++];
        if (c == quote) {
            quote = 0;
        } else if (!quote && (c == '\'' || c == '"')) {
            quote = c;
        } else if (c == '\\' && quote != '\'') {
            if (i == raw.size()) throw std::invalid_argument("trailing escape");
            if (quote && raw[i] != '$' && raw[i] != '"' && raw[i] != '\\' && raw[i] != '\x60')
                append('\\', true);
            append(raw[i++], true);
        } else if (c == '$' && quote != '\'') {
            for (char ch : parameter(raw, i, status)) append(ch, quote != 0);
        } else {
            append(c, quote != 0);
        }
    }
    if (!wildcard) return {value};
    struct Matches {
        glob_t data{};
        ~Matches() { globfree(&data); }
    } matches;
    int rc = glob(pattern.c_str(), 0, nullptr, &matches.data);
    if (rc == GLOB_NOMATCH) return {value};
    if (rc != 0) throw std::invalid_argument("cannot expand pattern: " + value);
    return {matches.data.gl_pathv, matches.data.gl_pathv + matches.data.gl_pathc};
}

} // namespace mini
