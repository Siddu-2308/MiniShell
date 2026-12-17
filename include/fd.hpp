#pragma once

#include <fcntl.h>
#include <unistd.h>
#include <utility>

namespace mini {

// Unique ownership. On Linux, retrying a failed close can close a reused fd.
class Fd {
    int fd_;
public:
    explicit Fd(int fd = -1) : fd_(fd) {}
    ~Fd() { reset(); }
    Fd(const Fd&) = delete;
    Fd& operator=(const Fd&) = delete;
    Fd(Fd&& other) noexcept : fd_(std::exchange(other.fd_, -1)) {}
    Fd& operator=(Fd&& other) noexcept {
        if (this != &other) reset(std::exchange(other.fd_, -1));
        return *this;
    }
    int get() const { return fd_; }
    void reset(int next = -1) {
        if (fd_ >= 0) close(fd_);
        fd_ = next;
    }
};

struct Pipe {
    Fd reader;
    Fd writer;

    bool create(int flags = 0) {
        int ends[2];
        if (pipe2(ends, O_CLOEXEC | flags) < 0) return false;
        reader.reset(ends[0]);
        writer.reset(ends[1]);
        return true;
    }
};

} // namespace mini
