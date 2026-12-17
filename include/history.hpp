#pragma once

#include <deque>
#include <string>

namespace mini {

class History {
    std::deque<std::string> lines_;
    std::string path_;
    void remember(const std::string& line);

public:
    void load();
    void add(const std::string& line);
    const auto& lines() const { return lines_; }
};

} // namespace mini
