// src/system/process.h with the shell's own programs: build/test_system_process
#include <atomic>
#include <chrono>
#include <string>
#include <thread>

#include "../../src/system/process.h"
#include "support/check.h"

using test::check;
using Clock = std::chrono::steady_clock;

static long long msSince(Clock::time_point t) {
    return std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - t).count();
}

int main() {
    check(vm::onPath("sh") && !vm::onPath("vicemenu-no-such-program"), "path: sh is there, a made-up name isn't");

    std::string out;
    check(vm::run({"echo", "hello", "there"}, nullptr, &out, 5000) == 0 && out == "hello there\n", "run: its output");
    out.clear();
    check(vm::run({"sh", "-c", "echo oops >&2; exit 3"}, nullptr, &out, 5000) == 3 && out == "oops\n", "run: its exit code and errors");
    check(vm::run({"vicemenu-no-such-program"}, nullptr, &out, 5000) == -1, "run: a program that isn't there");
    check(vm::run({}, nullptr, &out, 5000) == -1, "run: nothing to run");
    check(vm::run({"true"}, nullptr, nullptr, 5000) == 0, "run: no output wanted");

    // a mebibyte in and out at once: neither side waits for the other
    std::string big(1 << 20, 'v');
    for (size_t i = 0; i < big.size(); i += 61) big[i] = '\n';
    out.clear();
    check(vm::run({"cat"}, &big, &out, 10000) == 0 && out == big, "run: a mebibyte through cat");
    const std::string empty;
    out.clear();
    check(vm::run({"cat"}, &empty, &out, 5000) == 0 && out.empty(), "run: no input");

    // a program that stops reading: no SIGPIPE, which would end the game
    check(vm::run({"true"}, &big, nullptr, 5000) == 0, "run: input to a program that doesn't read it");

    auto t = Clock::now();
    check(vm::run({"sleep", "5"}, nullptr, &out, 200) == -1 && msSince(t) < 2000, "run: killed when its time is up");
    t = Clock::now();
    check(vm::run({"sleep", "5"}, nullptr, nullptr, 200) == -1 && msSince(t) < 2000, "run: killed when its time is up, no output wanted");

    std::atomic<bool> stop{false};
    std::thread later([&] {
        std::this_thread::sleep_for(std::chrono::milliseconds(150));
        stop = true;
    });
    t = Clock::now();
    const int code = vm::run({"sleep", "5"}, nullptr, &out, 10000, &stop);
    later.join();
    check(code == -1 && msSince(t) < 2000, "run: killed once the stop flag is set");
    check(vm::run({"echo", "late"}, nullptr, &out, 5000, &stop) == -1, "run: nothing runs after the stop");
    return test::done();
}
