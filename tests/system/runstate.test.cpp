// src/system/runstate.h in a folder of its own: build/test_system_runstate
#include <sys/wait.h>
#include <unistd.h>

#include <string>

#include "../../src/system/runstate.h"
#include "support/check.h"
#include "support/files.h"

using test::check;
namespace fs = std::filesystem;

int main() {
    const std::string dir = test::tempRoot("vm-runstate");
    check(vm::runValue("changed_model", dir).empty(), "run: nothing kept yet");
    check(vm::setRunValue("changed_model", "1", dir) && vm::setRunValue("model_risk", "taken", dir), "run: two values kept");
    check(vm::runValue("changed_model", dir) == "1" && vm::runValue("model_risk", dir) == "taken", "run: read back");
    check(vm::setRunValue("changed_model", "2", dir) && vm::runValue("changed_model", dir) == "2", "run: a value changed");
    check(vm::readRunFile(vm::runFile(dir)).size() == 2, "run: one file for the run");

    check(vm::setRunValue("changed_model", "", dir) && vm::runValue("changed_model", dir).empty() &&
              vm::runValue("model_risk", dir) == "taken",
          "run: one value forgotten");
    check(vm::setRunValue("model_risk", "", dir) && !fs::exists(vm::runFile(dir)), "run: the file goes with its last value");

    // a run that ended: a process that has gone
    const pid_t gone = fork();
    if (gone == 0) _exit(0);
    waitpid(gone, nullptr, 0);
    const std::string ended = dir + "/vicemenu-" + std::to_string(gone) + "-123";
    const std::string alive = dir + "/vicemenu-" + std::to_string(getpid()) + "-1";
    test::put(ended, "changed_model=1\n");
    test::put(alive, "changed_model=1\n");
    test::put(dir + "/other-file", "x");
    check(vm::setRunValue("saves_start", "5", dir), "run: the first value of a run");
    check(!fs::exists(ended), "run: the file of a game that ended goes");
    check(fs::exists(alive) && fs::exists(dir + "/other-file"), "run: a running game's file and other files stay");
    check(vm::runValue("changed_model", dir).empty(), "run: a process id's earlier run isn't this one");

    check(vm::readRunFile(dir + "/missing").empty(), "run: no file, no values");

    std::error_code e;
    fs::remove_all(dir, e);
    return test::done();
}
