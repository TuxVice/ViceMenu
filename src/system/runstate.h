/**
 *
 * values kept for one run of the game, past a plugin reload. windows kept them in the process environment; here a
 * setenv could race the game's own getenv, so they live in a small file of the runtime folder, named by the process
 */
#pragma once
#include <dirent.h>
#include <signal.h>
#include <unistd.h>

#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <string>

#include "common/platform.h"

namespace vm {

/**
 *
 * the folder the run files go in: the user's runtime folder, else /tmp
 *
 * @returns {std::string} the folder
 */
inline std::string runFolder() {
    const char* dir = getenv("XDG_RUNTIME_DIR");
    return dir && *dir ? dir : "/tmp";
}

/**
 *
 * this run's file: the process id and its start time, so a process id used again is another run
 *
 * @param dir the folder, "" for runFolder
 *
 * @returns {std::string} the file's path
 */
inline std::string runFile(const std::string& dir = "") {
    return (dir.empty() ? runFolder() : dir) + "/vicemenu-" + std::to_string(getpid()) + "-" + std::to_string(vl::processStart());
}

/**
 *
 * the values of a run file, a key=value line each
 *
 * @param path the file
 *
 * @returns {std::map<std::string, std::string>} its values, none when there is no file
 */
inline std::map<std::string, std::string> readRunFile(const std::string& path) {
    std::map<std::string, std::string> out;
    if (FILE* f = fopen(path.c_str(), "r")) {
        char line[512];
        while (fgets(line, sizeof(line), f)) {
            std::string l = line;
            while (!l.empty() && (l.back() == '\n' || l.back() == '\r')) l.pop_back();
            const size_t eq = l.find('=');
            if (eq != std::string::npos && eq > 0) out[l.substr(0, eq)] = l.substr(eq + 1);
        }
        fclose(f);
    }
    return out;
}

/**
 *
 * a value of this run
 *
 * @param key its name
 * @param dir the folder, "" for runFolder
 *
 * @returns {std::string} the value, "" when none was kept
 */
inline std::string runValue(const std::string& key, const std::string& dir = "") {
    const auto values = readRunFile(runFile(dir));
    const auto it = values.find(key);
    return it == values.end() ? "" : it->second;
}

/**
 *
 * the run files of games that have ended, gone: each names its process
 *
 * @param dir the folder
 */
inline void dropEndedRuns(const std::string& dir) {
    DIR* d = opendir(dir.c_str());
    if (!d) return;
    while (dirent* e = readdir(d)) {
        int pid = 0;
        unsigned long long start = 0;
        char tail = 0;
        if (sscanf(e->d_name, "vicemenu-%d-%llu%c", &pid, &start, &tail) != 2 || pid <= 0) continue;
        if (kill(pid, 0) != 0 && errno == ESRCH) unlink((dir + "/" + e->d_name).c_str());
    }
    closedir(d);
}

/**
 *
 * keep a value for the rest of this run
 *
 * @param key its name, without = or a line break
 * @param value the value, "" to forget it
 * @param dir the folder, "" for runFolder
 *
 * @returns {bool} false when the file couldn't be written
 */
inline bool setRunValue(const std::string& key, const std::string& value, const std::string& dir = "") {
    const std::string folder = dir.empty() ? runFolder() : dir, path = runFile(folder);
    auto values = readRunFile(path);
    if (values.empty()) dropEndedRuns(folder);  // the first value of a run: the files of runs that ended go
    if (value.empty()) values.erase(key);
    else values[key] = value;
    if (values.empty()) return unlink(path.c_str()) == 0 || errno == ENOENT;
    FILE* f = fopen(path.c_str(), "w");
    if (!f) return false;
    for (const auto& [k, v] : values) fprintf(f, "%s=%s\n", k.c_str(), v.c_str());
    return fclose(f) == 0;
}

}  // namespace vm
