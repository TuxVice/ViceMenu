/**
 *
 * the keyboard's lock state, which windows gave through GetKeyState: on linux each keyboard's lock lights show it
 */
#pragma once
#include <dirent.h>

#include <cstdio>
#include <cstring>
#include <string>

namespace vm {

/**
 *
 * whether NumLock is on, from the keyboards' numlock lights in /sys/class/leds
 *
 * @param leds the lights' folder, for the offline test
 *
 * @returns {bool} true when a light is on, or when no keyboard has one to say
 */
inline bool numLockOn(const std::string& leds = "/sys/class/leds") {
    DIR* d = opendir(leds.c_str());
    if (!d) return true;
    bool any = false, on = false;
    while (dirent* e = readdir(d)) {
        const size_t n = strlen(e->d_name);
        if (n < 9 || strcmp(e->d_name + n - 9, "::numlock") != 0) continue;
        if (FILE* f = fopen((leds + "/" + e->d_name + "/brightness").c_str(), "r")) {
            int level = 0;
            if (fscanf(f, "%d", &level) == 1) any = true, on = on || level > 0;
            fclose(f);
        }
    }
    closedir(d);
    return any ? on : true;
}

}  // namespace vm
