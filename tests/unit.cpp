#include "parser.hpp"

#include <cassert>
#include <iostream>
#include <stdexcept>

using namespace mini;

static void rejects(const std::string& line) {
    try {
        parse(line);
        assert(false && "expected syntax error");
    } catch (const std::invalid_argument&) {}
}

int main() {
    assert(validName("_abc123") && !validName("9abc") && !validName("x-y"));
    assert(parse("  # blank").words.empty());
    auto cmd = parse("  echo  abc#def   '$?' \"$?\" # comment");
    assert(cmd.words.size() == 4 && cmd.words[1] == "abc#def");
    assert(expandWord(cmd.words[2], 42) == "$?");
    assert(expandWord(cmd.words[3], 42) == "42");
    rejects("echo 'open");
    rejects("echo \\");
    rejects(std::string("a\0b", 3));
    std::cout << "Parser unit tests passed\n";
}
