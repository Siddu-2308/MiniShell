#include "jobs.hpp"
#include "shell.hpp"

#include <algorithm>
#include <cerrno>
#include <charconv>
#include <csignal>
#include <iostream>
#include <sys/wait.h>

namespace mini {
namespace {

volatile sig_atomic_t wakeFd = -1;
volatile sig_atomic_t interrupted = 0;
volatile sig_atomic_t foregroundGroup = 0;

// The handler never touches STL containers, allocates, prints or waits. A full
// nonblocking pipe is already readable, so dropping a wake-up byte is safe.
void onSignal(int number) {
    int saved = errno;
    if (number != SIGCHLD && foregroundGroup > 0) {
        kill(-foregroundGroup, number);
    } else if (number == SIGCHLD || number == SIGINT) {
        if (number == SIGINT) interrupted = 1;
        char byte = 1;
        ssize_t ignored = write(wakeFd, &byte, 1);
        (void)ignored;
    }
    errno = saved;
}

bool install(int number, void (*handler)(int), int flags = 0) {
    struct sigaction action{};
    sigemptyset(&action.sa_mask);
    action.sa_handler = handler;
    action.sa_flags = flags;
    return sigaction(number, &action, nullptr) == 0;
}

int positive(const std::string& text) {
    int value = 0;
    auto end = text.data() + text.size();
    auto result = std::from_chars(text.data(), end, value);
    return result.ec == std::errc{} && result.ptr == end && value > 0 ? value : -1;
}

int signalNumber(std::string name) {
    if (name.compare(0, 3, "SIG") == 0) name.erase(0, 3);
    static const std::map<std::string, int> names{
        {"HUP", SIGHUP}, {"INT", SIGINT}, {"QUIT", SIGQUIT}, {"KILL", SIGKILL},
        {"TERM", SIGTERM}, {"CONT", SIGCONT}, {"STOP", SIGSTOP}, {"TSTP", SIGTSTP}
    };
    auto found = names.find(name);
    if (found != names.end()) return found->second;
    int number = positive(name);
    return number < NSIG ? number : -1;
}

std::string describe(const Job& job) {
    const char* state = job.state() == State::Running ? "Running" :
                        job.state() == State::Stopped ? "Stopped" : "Done";
    return "[" + std::to_string(job.id) + "] " + state + "  " +
           std::to_string(job.group) + "  " + job.label + "\n";
}

bool giveTerminal(int fd, pid_t group) {
    while (tcsetpgrp(fd, group) < 0) {
        if (errno == EINTR) continue;
        systemError("tcsetpgrp");
        return false;
    }
    return true;
}

} // namespace

bool Job::record(pid_t pid, int status) {
    for (auto& process : processes) {
        if (process.pid != pid || process.state == State::Done) continue;
        if (WIFSTOPPED(status)) {
            process.state = State::Stopped;
            process.code = 128 + WSTOPSIG(status);
        } else if (WIFCONTINUED(status)) {
            process.state = State::Running;
        } else {
            process.state = State::Done;
            process.code = WIFEXITED(status) ? WEXITSTATUS(status) : 128 + WTERMSIG(status);
        }
        return true;
    }
    return false;
}

State Job::state() const {
    // A pipeline stops only when every live member has stopped.
    State state = State::Done;
    for (const auto& process : processes) {
        if (process.state == State::Running) return State::Running;
        if (process.state == State::Stopped) state = State::Stopped;
    }
    return state;
}

int Job::result() const {
    for (const auto& process : processes)
        if (process.state == State::Stopped) return process.code;
    return processes.back().code;
}

void Job::continued() {
    for (auto& process : processes)
        if (process.state == State::Stopped) process.state = State::Running;
    reported = State::Running;
}

bool JobControl::init(bool interactive) {
    interactive_ = interactive;
    sigset_t handled;
    sigemptyset(&handled);
    for (int sig : {SIGCHLD, SIGINT, SIGTSTP, SIGQUIT, SIGTTIN, SIGTTOU, SIGPIPE})
        sigaddset(&handled, sig);
    if (sigprocmask(SIG_UNBLOCK, &handled, nullptr) < 0) return false;
    if (!events_.create(O_NONBLOCK)) return false;
    wakeFd = events_.writer.get();
    shellGroup_ = getpgrp();
    pid_t owner = isatty(STDIN_FILENO) ? tcgetpgrp(STDIN_FILENO) : -1;
    if (owner >= 0 && (interactive || owner == shellGroup_)) {
        // A nested interactive shell must first be brought into the foreground
        // by its parent. Taking the terminal early steals the parent's prompt.
        if (interactive) {
            if (!install(SIGTTIN, SIG_DFL)) return false;
            while (owner != shellGroup_) {
                if (kill(-shellGroup_, SIGTTIN) < 0) return false;
                owner = tcgetpgrp(STDIN_FILENO);
                if (owner < 0) return false;
            }
        }
        if (!install(SIGTTOU, SIG_IGN) || !install(SIGTTIN, SIG_IGN)) return false;
        if (interactive && shellGroup_ != getpid()) {
            if (setpgid(0, 0) < 0) return false;
            shellGroup_ = getpgrp();
        }
        // Keep terminal operations independent of "fg <file" and other redirects.
        terminal_.reset(fcntl(STDIN_FILENO, F_DUPFD_CLOEXEC, 3));
        if (terminal_.get() < 0 || !giveTerminal(terminal_.get(), shellGroup_) ||
            tcgetattr(terminal_.get(), &shellModes_) < 0) return false;
    }
    return install(SIGCHLD, onSignal, SA_RESTART) && install(SIGINT, onSignal) &&
           install(SIGTSTP, onSignal) && install(SIGQUIT, onSignal) && install(SIGPIPE, SIG_IGN);
}

void JobControl::prepareChild() {
    for (int sig : {SIGINT, SIGQUIT, SIGTSTP, SIGCHLD, SIGTTIN, SIGTTOU, SIGPIPE})
        install(sig, SIG_DFL);
    events_.reader.reset();
    events_.writer.reset();
    terminal_.reset();
}

void JobControl::shutdown() {
    reap();
    for (const auto& item : jobs_) {
        const auto& job = item.second;
        if (job.state() == State::Done) continue;
        if (interactive_ || job.state() == State::Stopped) {
            kill(-job.group, SIGHUP);
            kill(-job.group, SIGCONT);
        }
    }
    wakeFd = -1;
}

bool JobControl::consumeInterrupt() {
    char buffer[256];
    while (read(events_.reader.get(), buffer, sizeof buffer) > 0) {}
    sigset_t mask, old;
    sigemptyset(&mask);
    sigaddset(&mask, SIGINT);
    sigprocmask(SIG_BLOCK, &mask, &old);
    bool result = interrupted;
    interrupted = 0;
    sigprocmask(SIG_SETMASK, &old, nullptr);
    return result;
}

void JobControl::dispatch(pid_t pid, int status) {
    for (auto& item : jobs_)
        if (item.second.record(pid, status)) break;
}

void JobControl::reap() {
    for (;;) {
        int status;
        pid_t pid = waitpid(-1, &status, WNOHANG | WUNTRACED | WCONTINUED);
        if (pid > 0) dispatch(pid, status);
        else if (pid == 0 || errno != EINTR) break;
    }
}

std::string JobControl::notifications() {
    std::string text;
    for (auto it = jobs_.begin(); it != jobs_.end();) {
        auto& job = it->second;
        if (job.reported != job.state()) text += describe(job);
        job.reported = job.state();
        if (job.reported == State::Done) it = jobs_.erase(it);
        else ++it;
    }
    return text;
}

void JobControl::waitFor(Job& job) {
    // A single waiter also collects background events while the user is
    // running a long foreground command. No signal handler can steal a status.
    while (job.state() == State::Running) {
        int status;
        pid_t pid = waitpid(-1, &status, WUNTRACED | WCONTINUED);
        if (pid < 0) {
            if (errno == EINTR) {
                if (!foregroundGroup && interrupted) return;
                continue;
            }
            systemError("waitpid");
            break;
        }
        if (!job.record(pid, status)) dispatch(pid, status);
    }
}

int JobControl::remember(Job job) {
    if (!job.id) job.id = nextId_++;
    int id = job.id;
    job.reported = job.state();
    jobs_.emplace(id, std::move(job));
    // Retain recent completed jobs for "wait %n" in scripts, with a bound.
    if (jobs_.size() > 128) {
        auto old = std::find_if(jobs_.begin(), jobs_.end(), [](const auto& pair) {
            return pair.second.state() == State::Done;
        });
        if (old != jobs_.end()) jobs_.erase(old);
    }
    return id;
}

int JobControl::foreground(Job job, Fd* release) {
    int tty = terminal_.get();
    foregroundGroup = job.group;
    bool ready = tty < 0 || giveTerminal(tty, job.group);
    if (ready && tty >= 0 && job.savedModes)
        tcsetattr(tty, TCSADRAIN, &job.modes);
    if (release) {
        if (!ready) kill(-job.group, SIGKILL);
        release->reset();  // all pipeline stages can now access the terminal
    } else if (ready) {
        if (kill(-job.group, SIGCONT) == 0) job.continued();
        else if (errno != ESRCH) systemError("fg");
    }
    if (ready || release) waitFor(job);
    foregroundGroup = 0;
    if (tty >= 0) {
        giveTerminal(tty, shellGroup_);
        if (job.state() == State::Stopped)
            job.savedModes = tcgetattr(tty, &job.modes) == 0;
        if (tcsetattr(tty, TCSADRAIN, &shellModes_) < 0) systemError("tcsetattr");
    }
    int result = ready ? job.result() : 1;
    if (interactive_ && (result == 128 + SIGINT || job.state() == State::Stopped))
        std::cerr << '\n';
    if (job.state() != State::Done) {
        int id = remember(std::move(job));
        std::cerr << describe(jobs_.at(id));
    }
    return result;
}

int JobControl::start(Job job, bool background, Fd& release) {
    if (!background) return foreground(std::move(job), &release);
    int id = remember(std::move(job));
    if (interactive_) std::cerr << "[" << id << "] " << jobs_.at(id).group << '\n';
    release.reset();
    return 0;
}

Job* JobControl::lookup(const std::string& spec) {
    if (spec.empty()) {
        for (auto it = jobs_.rbegin(); it != jobs_.rend(); ++it)
            if (it->second.state() != State::Done) return &it->second;
        return nullptr;
    }
    int id = positive(spec[0] == '%' ? spec.substr(1) : spec);
    auto it = jobs_.find(id);
    return it == jobs_.end() ? nullptr : &it->second;
}

int JobControl::sendSignal(const std::vector<std::string>& args) {
    if (args.size() < 2 || args.size() > 3 || (args.size() == 3 && args[1][0] != '-'))
        return error("usage: kill [-SIGNAL] %job|pid", 2);
    int sig = args.size() == 3 ? signalNumber(args[1].substr(1)) : SIGTERM;
    if (sig < 0) return error("kill: invalid signal", 2);
    const auto& target = args.back();
    if (target[0] == '%') {
        Job* job = lookup(target);
        if (!job || job->state() == State::Done) return error("kill: no such job");
        if (kill(-job->group, sig) < 0) return systemError("kill");
        // A stopped process cannot act on a pending TERM until resumed.
        // Mark it active so an immediate wait collects the final status.
        if (sig == SIGCONT || sig == SIGKILL) job->continued();
        if (sig == SIGTERM && job->state() == State::Stopped &&
            kill(-job->group, SIGCONT) == 0) job->continued();
    } else {
        int pid = positive(target);
        if (pid < 0) return error("kill: expected positive PID", 2);
        if (kill(pid, sig) < 0) return systemError("kill");
    }
    return 0;
}

int JobControl::builtin(const std::vector<std::string>& args, bool child) {
    const auto& name = args[0];
    if (name == "jobs") {
        for (const auto& item : jobs_) std::cout << describe(item.second);
        return 0;
    }
    if (name == "kill") return sendSignal(args);
    if (child) return error(name + ": requires the parent shell");
    if (args.size() > 2) return error(name + ": expected at most one job", 2);
    if (name == "wait" && args.size() == 1) {
        for (auto it = jobs_.begin(); it != jobs_.end();) {
            waitFor(it->second);
            if (interrupted) return 130;
            if (it->second.state() == State::Done) it = jobs_.erase(it);
            else ++it;
        }
        return 0;
    }
    Job* job = lookup(args.size() == 1 ? "" : args[1]);
    if (!job || (name != "wait" && job->state() == State::Done))
        return error(name + ": no such job");
    int id = job->id;
    if (name == "bg") {
        if (kill(-job->group, SIGCONT) < 0) return systemError("bg");
        job->continued();
        std::cout << describe(*job);
        return 0;
    }
    if (name == "wait") {
        waitFor(*job);
        if (interrupted) return 130;
        int result = job->result();
        if (job->state() == State::Done) jobs_.erase(id);
        return result;
    }
    Job active = std::move(*job);
    jobs_.erase(id);
    return foreground(std::move(active), nullptr);
}

} // namespace mini
