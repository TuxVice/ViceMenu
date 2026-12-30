/**
 *
 * running another program and waiting for it, as the menu ran tar.exe on windows: for the clipboard, bsdtar and curl
 */
#pragma once
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <spawn.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#include <atomic>
#include <cerrno>
#include <chrono>
#include <cstdlib>
#include <string>
#include <vector>

extern char** environ;

namespace vm {

/**
 *
 * whether a program is on PATH
 *
 * @param name its name
 *
 * @returns {bool} true when an executable file of that name is in a folder of PATH
 */
inline bool onPath(const std::string& name) {
    const char* path = getenv("PATH");
    std::string dirs = path && *path ? path : "/usr/local/bin:/usr/bin:/bin";
    for (size_t at = 0; at <= dirs.size();) {
        const size_t end = std::min(dirs.find(':', at), dirs.size());
        const std::string dir = dirs.substr(at, end - at);
        const std::string file = (dir.empty() ? "." : dir) + "/" + name;
        struct stat st {};
        if (stat(file.c_str(), &st) == 0 && S_ISREG(st.st_mode) && access(file.c_str(), X_OK) == 0) return true;
        at = end + 1;
    }
    return false;
}

/**
 *
 * a program found on PATH, run until it ends or its time is up (then it is killed)
 *
 * @param argv the program's name, then its arguments
 * @param input what goes to its standard input, null for none
 * @param out its output and errors, kept up to 4 MiB; null sends them nowhere, as for a program that stays behind (a
 * clipboard owner) and would hold the pipe open
 * @param timeoutMs how long it may take
 * @param stop once it is set the program is killed (the plugin is unloading), null for none
 *
 * @returns {int} its exit code, -1 when it didn't start, was killed or ended by a signal
 */
inline int run(const std::vector<std::string>& argv, const std::string* input, std::string* out, int timeoutMs,
               const std::atomic<bool>* stop = nullptr) {
    if (argv.empty()) return -1;
    int in[2] = {-1, -1}, from[2] = {-1, -1};
    auto closeAll = [&] {
        for (int fd : {in[0], in[1], from[0], from[1]})
            if (fd >= 0) close(fd);
    };
    // the input goes through a socket: a write after the program has gone fails with MSG_NOSIGNAL, where a pipe would
    // raise SIGPIPE and end the game
    if ((input && socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, in) != 0) || (out && pipe2(from, O_CLOEXEC) != 0))
        return closeAll(), -1;
    posix_spawn_file_actions_t acts;
    posix_spawn_file_actions_init(&acts);
    if (input) posix_spawn_file_actions_adddup2(&acts, in[0], 0);
    else posix_spawn_file_actions_addopen(&acts, 0, "/dev/null", O_RDONLY, 0);
    if (out) {
        posix_spawn_file_actions_adddup2(&acts, from[1], 1);
        posix_spawn_file_actions_adddup2(&acts, from[1], 2);
    } else {
        posix_spawn_file_actions_addopen(&acts, 1, "/dev/null", O_WRONLY, 0);
        posix_spawn_file_actions_addopen(&acts, 2, "/dev/null", O_WRONLY, 0);
    }
    std::vector<char*> args;
    for (const std::string& a : argv) args.push_back(const_cast<char*>(a.c_str()));
    args.push_back(nullptr);
    pid_t pid = -1;
    const int spawned = posix_spawnp(&pid, args[0], &acts, nullptr, args.data(), environ);
    posix_spawn_file_actions_destroy(&acts);
    if (in[0] >= 0) close(in[0]), in[0] = -1;
    if (from[1] >= 0) close(from[1]), from[1] = -1;
    if (spawned != 0) return closeAll(), -1;

    // the input and the output together, so a program that answers before it has read everything doesn't stall
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);
    size_t sent = 0;
    if (input && input->empty()) close(in[1]), in[1] = -1;
    if (in[1] >= 0) fcntl(in[1], F_SETFL, O_NONBLOCK);
    bool late = false;
    while (in[1] >= 0 || from[0] >= 0) {
        const auto left = std::chrono::duration_cast<std::chrono::milliseconds>(deadline - std::chrono::steady_clock::now()).count();
        if (left <= 0 || (stop && *stop)) {
            late = true;
            break;
        }
        pollfd fds[2];
        int n = 0;
        if (in[1] >= 0) fds[n++] = {in[1], POLLOUT, 0};
        if (from[0] >= 0) fds[n++] = {from[0], POLLIN, 0};
        if (poll(fds, n, static_cast<int>(std::min<long long>(left, 100))) < 0) continue;
        for (int i = 0; i < n; i++) {
            if (!fds[i].revents) continue;
            if (fds[i].fd == in[1]) {
                const ssize_t w = send(in[1], input->data() + sent, input->size() - sent, MSG_NOSIGNAL);
                if (w > 0) sent += static_cast<size_t>(w);
                if ((w < 0 && errno != EAGAIN) || sent >= input->size()) close(in[1]), in[1] = -1;
            } else {
                char b[4096];
                const ssize_t r = read(from[0], b, sizeof(b));
                if (r <= 0) close(from[0]), from[0] = -1;
                else if (out->size() < (4u << 20)) out->append(b, static_cast<size_t>(r));
            }
        }
    }
    int status = 0;
    if (late) {
        kill(pid, SIGKILL);
        waitpid(pid, &status, 0);
        return closeAll(), -1;
    }
    // the pipes are closed: the program has ended, or (with no output wanted) is about to
    for (;;) {
        const pid_t got = waitpid(pid, &status, WNOHANG);
        if (got == pid) break;
        if (got < 0 || std::chrono::steady_clock::now() >= deadline || (stop && *stop)) {
            if (got >= 0) kill(pid, SIGKILL), waitpid(pid, &status, 0);
            return closeAll(), -1;
        }
        usleep(2000);
    }
    closeAll();
    return WIFEXITED(status) ? WEXITSTATUS(status) : -1;
}

}  // namespace vm
