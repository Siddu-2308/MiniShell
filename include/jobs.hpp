#pragma once

#include "fd.hpp"

#include <map>
#include <string>
#include <termios.h>
#include <vector>

namespace mini {

enum class State { Running, Stopped, Done };

struct Process {
    pid_t pid;
    State state = State::Running;
    int code = 0;
};

struct Job {
    int id = 0;
    pid_t group = 0;
    std::string label;
    std::vector<Process> processes;
    termios modes{};
    bool savedModes = false;
    State reported = State::Running;

    bool record(pid_t pid, int status);
    State state() const;
    int result() const;
    void continued();
};

class JobControl {
public:
    bool init(bool interactive);
    void shutdown();
    void prepareChild();
    int start(Job job, bool background, Fd& release);
    int builtin(const std::vector<std::string>& args, bool child);

    int eventFd() const { return events_.reader.get(); }
    bool consumeInterrupt();
    void reap();
    std::string notifications();

private:
    std::map<int, Job> jobs_;
    int nextId_ = 1;
    bool interactive_ = false;
    Pipe events_;
    Fd terminal_;
    pid_t shellGroup_ = 0;
    termios shellModes_{};

    void dispatch(pid_t pid, int status);
    void waitFor(Job& job);
    int foreground(Job job, Fd* release);
    int remember(Job job);
    int sendSignal(const std::vector<std::string>& args);
    Job* lookup(const std::string& spec);
};

} // namespace mini
