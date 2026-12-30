// src/system/keyboard.h with made-up keyboard lights: build/test_system_keyboard
#include <string>

#include "../../src/system/keyboard.h"
#include "support/check.h"
#include "support/files.h"

using test::check;

int main() {
    const std::string root = test::tempRoot("vm-keyboard"), leds = root + "/leds";
    check(vm::numLockOn(leds), "numlock: no lights folder, taken as on");
    test::makeDir(leds);
    check(vm::numLockOn(leds), "numlock: no keyboard with a light, taken as on");

    test::makeDir(leds + "/input3::capslock");
    test::put(leds + "/input3::capslock/brightness", "1\n");
    test::makeDir(leds + "/input3::numlock");
    test::put(leds + "/input3::numlock/brightness", "0\n");
    check(!vm::numLockOn(leds), "numlock: off, CapsLock on");

    test::makeDir(leds + "/input7::numlock");
    test::put(leds + "/input7::numlock/brightness", "1\n");
    check(vm::numLockOn(leds), "numlock: on for one of two keyboards");

    test::put(leds + "/input7::numlock/brightness", "");
    check(!vm::numLockOn(leds), "numlock: a light that can't be read doesn't count");

    std::error_code e;
    std::filesystem::remove_all(root, e);
    return test::done();
}
