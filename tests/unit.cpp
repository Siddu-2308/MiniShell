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
    assert(parse("  # blank").empty());
    auto cmd = parse("  echo  abc#def   '$?' \"$?\" # comment").at(0).pipeline.at(0);
    assert(cmd.words.size() == 4 && cmd.words[1] == "abc#def");
    assert(expandWord(cmd.words[2], 42).at(0) == "$?");
    assert(expandWord(cmd.words[3], 42).at(0) == "42");
    auto pipe = parse("cat<in|tr a b >out >>log").at(0).pipeline;
    assert(pipe.size() == 2 && pipe[0].redirects[0].kind == Redirect::Input);
    assert(pipe[1].redirects.size() == 2 && pipe[1].redirects[1].kind == Redirect::Append);
    assert(expandWord("a\\|b", 0).at(0) == "a|b");
    auto list = parse("time a && b || c; d & e");
    assert(list.size() == 5 && list.front().timed);
    assert(list[1].when == When::Success && list[2].when == When::Failure);
    assert(list[3].background && list.back().when == When::Always);
    assert(aliasWords("echo 'a b'").size() == 2);
    rejects("a &&");
    rejects("a || ; b");
    rejects("a |");
    rejects("a > | b");
    rejects("| x");
    rejects("echo 'open");
    rejects("echo \\");
    rejects(std::string("a\0b", 3));
    std::cout << "Parser unit tests passed\n";
}
