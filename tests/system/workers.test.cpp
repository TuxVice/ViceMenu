// src/system/workers.h: build/test_system_workers
#include <atomic>
#include <chrono>
#include <thread>

#include "../../src/system/workers.h"
#include "support/check.h"

using test::check;

int main() {
    {
        vm::Workers w;
        std::atomic<int> ran{0};
        bool started = true;
        for (int i = 0; i < 40; i++) started = w.start([&] { ran++; }) && started;
        check(started, "workers: jobs start");
        w.stopAll();
        check(ran == 40, "workers: stopAll waits for every job");
        check(!w.start([&] { ran++; }) && ran == 40 && w.stopping(), "workers: no job after stopAll");
    }
    {
        vm::Workers w;
        std::atomic<bool> looping{false}, ended{false};
        w.start([&] {
            looping = true;
            while (!w.stopping()) std::this_thread::sleep_for(std::chrono::milliseconds(5));
            ended = true;
        });
        while (!looping) std::this_thread::yield();
        check(!*w.stopFlag(), "workers: the flag is down while they run");
        w.stopAll();
        check(ended && *w.stopFlag(), "workers: a job that waits for stopping() ends, and is joined");
    }
    {
        std::atomic<bool> ended{false};
        {
            vm::Workers w;
            w.start([&] {
                std::this_thread::sleep_for(std::chrono::milliseconds(50));
                ended = true;
            });
        }
        check(ended, "workers: the destructor joins too");
    }
    return test::done();
}
