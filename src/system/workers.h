/**
 *
 * the menu's work off the script thread (an install, a version check, a save backup). on windows each thread held the
 * plugin loaded and let it go as it ended (FreeLibraryAndExitThread); linux has no such call, so ViceMenu's unload
 * handler stops them and joins them all before ViceHook unloads its library. only a joined thread runs none of its code
 */
#pragma once
#include <atomic>
#include <functional>
#include <memory>
#include <mutex>
#include <thread>
#include <vector>

namespace vm {

/** threads that a plugin's unload waits for */
class Workers {
public:
    /**
     *
     * start a job on a thread of its own
     *
     * @param job what it does; it should look at stopping() and end soon once that is true
     *
     * @returns {bool} false once stopAll has run, or when no thread could be made
     */
    bool start(std::function<void()> job) {
        std::lock_guard<std::mutex> lock(lock_);
        if (stop_) return false;
        reap();
        auto done = std::make_shared<std::atomic<bool>>(false);
        try {
            threads_.push_back({std::thread([job = std::move(job), done] {
                                    job();
                                    *done = true;
                                }),
                                done});
        } catch (...) {
            return false;
        }
        return true;
    }

    /**
     *
     * whether the jobs should end now
     *
     * @returns {bool} true once stopAll has run
     */
    bool stopping() const { return stop_; }

    /**
     *
     * the flag a job hands on to what it waits for (vm::run kills its program once it is set)
     *
     * @returns {const std::atomic<bool>*} the flag
     */
    const std::atomic<bool>* stopFlag() const { return &stop_; }

    /** no new jobs, and every running one ended and joined: for the plugin's unload handler */
    void stopAll() {
        std::vector<Thread> all;
        {
            std::lock_guard<std::mutex> lock(lock_);
            stop_ = true;
            all.swap(threads_);
        }
        for (Thread& t : all)
            if (t.thread.joinable()) t.thread.join();
    }

    ~Workers() { stopAll(); }

private:
    struct Thread {
        std::thread thread;
        std::shared_ptr<std::atomic<bool>> done;
    };

    /** the threads that have ended, joined: lock_ held */
    void reap() {
        for (auto it = threads_.begin(); it != threads_.end();) {
            if (*it->done) {
                it->thread.join();
                it = threads_.erase(it);
            } else {
                ++it;
            }
        }
    }

    std::mutex lock_;
    std::vector<Thread> threads_;
    std::atomic<bool> stop_{false};
};

}  // namespace vm
