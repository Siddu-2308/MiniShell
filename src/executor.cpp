#include "shell.hpp"
#include "fd.hpp"

#include <cerrno>
#include <csignal>
#include <iostream>
#include <sys/wait.h>

namespace mini {
namespace {

bool duplicate(int source, int target) {
    while (dup2(source, target) < 0) {
        if (errno != EINTR) {
            systemError("dup2");
            return false;
        }
    }
    return true;
}

bool redirect(const Command& command) {
    // Left-to-right order matters: echo x >a >b must also truncate a.
    for (const auto& file : command.redirects) {
        bool input = file.kind == Redirect::Input;
        int flags = input ? O_RDONLY : O_WRONLY | O_CREAT |
                    (file.kind == Redirect::Append ? O_APPEND : O_TRUNC);
        Fd fd(open(file.path.c_str(), flags | O_CLOEXEC, 0666));
        if (fd.get() < 0) {
            systemError(file.path);
            return false;
        }
        if (!duplicate(fd.get(), input ? STDIN_FILENO : STDOUT_FILENO)) return false;
    }
    return true;
}

class SavedStreams {
    Fd input_, output_;
public:
    bool save(const Command& command) {
        for (const auto& file : command.redirects) {
            bool input = file.kind == Redirect::Input;
            Fd& saved = input ? input_ : output_;
            if (saved.get() >= 0) continue;
            saved.reset(fcntl(input ? STDIN_FILENO : STDOUT_FILENO, F_DUPFD_CLOEXEC, 3));
            if (saved.get() < 0) {
                systemError("saving standard stream");
                return false;
            }
        }
        return true;
    }
    ~SavedStreams() {
        if (input_.get() >= 0) duplicate(input_.get(), STDIN_FILENO);
        if (output_.get() >= 0) duplicate(output_.get(), STDOUT_FILENO);
    }
};

int finishOutput(int result) {
    if (!std::cout.flush()) {
        std::cout.clear();
        return error("write failed");
    }
    return result;
}

} // namespace

int Shell::execute(Statement& statement) {
    auto& pipeline = statement.pipeline;
    auto& first = pipeline.front();
    if (!statement.background && pipeline.size() == 1 && isBuiltin(first.words[0])) {
        // cd, exit and export must modify the shell itself. Restore descriptors
        // on every return path, including a failed second redirect.
        SavedStreams saved;
        if (!saved.save(first) || !redirect(first)) return 1;
        return finishOutput(builtin(first.words));
    }

    // The parent owns the last writer. Its close broadcasts EOF to all
    // children after grouping them and (for foreground jobs) handing off the tty.
    Pipe gate;
    if (!gate.create()) return systemError("startup pipe");
    Job job;
    job.label = statement.label;
    job.processes.reserve(pipeline.size());
    Fd previous;
    bool failed = false;
    for (auto& command : pipeline) {
        Pipe next;
        if (&command != &pipeline.back() && !next.create()) {
            systemError("pipe");
            failed = true;
            break;
        }
        // A newly grouped child could get Ctrl+C before it restores default
        // dispositions. Queue terminal signals across that short fork window.
        sigset_t blocked, previousMask;
        sigemptyset(&blocked);
        for (int sig : {SIGINT, SIGTSTP, SIGQUIT}) sigaddset(&blocked, sig);
        if (sigprocmask(SIG_BLOCK, &blocked, &previousMask) < 0) {
            systemError("blocking signals");
            failed = true;
            break;
        }
        pid_t pid = fork();
        int forkError = errno;
        if (pid == 0) jobs_.prepareChild();
        sigprocmask(SIG_SETMASK, &previousMask, nullptr);
        if (pid < 0) {
            errno = forkError;
            systemError("fork");
            failed = true;
            break;
        }
        if (pid == 0) {
            if (setpgid(0, job.group) < 0) _exit(systemError("setpgid"));
            gate.writer.reset();
            char unused;
            while (read(gate.reader.get(), &unused, 1) < 0)
                if (errno != EINTR) _exit(systemError("startup pipe"));
            gate.reader.reset();
            if (statement.background && !interactive_ && &command == &first) {
                Fd null(open("/dev/null", O_RDONLY));
                if (null.get() < 0 || !duplicate(null.get(), STDIN_FILENO)) _exit(1);
            }
            if (previous.get() >= 0 && !duplicate(previous.get(), STDIN_FILENO)) _exit(1);
            if (next.writer.get() >= 0 && !duplicate(next.writer.get(), STDOUT_FILENO)) _exit(1);
            previous.reset();
            next.reader.reset();
            next.writer.reset();
            // Explicit redirection overrides pipeline endpoints.
            if (!redirect(command)) _exit(1);
            auto& args = command.words;
            if (isBuiltin(args[0])) _exit(finishOutput(builtin(args, true)));
            std::vector<char*> argv;
            for (auto& arg : args) argv.push_back(arg.data());
            argv.push_back(nullptr);
            execvp(argv[0], argv.data());
            _exit(systemError(args[0], errno == ENOENT ? 127 : 126));
        }
        if (!job.group) job.group = pid;
        job.processes.push_back({pid});
        // Both sides call setpgid so the group exists regardless of scheduling.
        if (setpgid(pid, job.group) < 0) {
            systemError("setpgid");
            failed = true;
            break;
        }
        // Drop the writer at the end of this iteration. Keeping a copy in
        // the parent would prevent downstream readers from ever seeing EOF.
        previous = std::move(next.reader);
    }
    previous.reset();
    gate.reader.reset();
    if (!failed) return jobs_.start(std::move(job), statement.background, gate.writer);

    // On partial launch failure a child might not have joined the group yet.
    for (auto& process : job.processes) kill(process.pid, SIGKILL);
    for (auto& process : job.processes)
        while (waitpid(process.pid, nullptr, 0) < 0 && errno == EINTR) {}
    return 1;
}

} // namespace mini
