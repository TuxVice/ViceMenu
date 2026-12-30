/**
 *
 * what the tests asked of windows for their files, on linux: folders, a file held from the menu, whole files
 */
#pragma once
#include <sys/stat.h>
#include <unistd.h>

#include <cstdio>
#include <filesystem>
#include <string>

namespace test {

/** a file another program holds: on windows a share-none handle, here a file nobody may read */
struct Held {
    std::string path;
    bool folder = false;  // the file's folder is read-only, not the file
};

/**
 *
 * hold a file so the host can't read it
 *
 * @param path the file
 *
 * @returns {Held*} the hold, null when the file isn't there
 */
inline Held* hold(const std::string& path) {
    if (chmod(path.c_str(), 0) != 0) return nullptr;
    return new Held{path};
}

/**
 *
 * hold a file so the host can read it but not replace it: its folder is made read-only, so no new file can be put
 * beside it (on windows a share-read handle)
 *
 * @param path the file
 *
 * @returns {Held*} the hold, null when the file isn't there
 */
inline Held* holdWrites(const std::string& path) {
    const std::string dir = std::filesystem::path(path).parent_path().string();
    if (access(path.c_str(), F_OK) != 0 || chmod(dir.c_str(), 0555) != 0) return nullptr;
    return new Held{dir, true};
}

/**
 *
 * let a held file go
 *
 * @param h the hold, null for none
 */
inline void letGo(Held* h) {
    if (!h) return;
    chmod(h->path.c_str(), h->folder ? 0755 : 0644);
    delete h;
}

/**
 *
 * make a folder, its parent being there
 *
 * @param path the folder
 */
inline void makeDir(const std::string& path) { mkdir(path.c_str(), 0755); }

/**
 *
 * a new folder for one run of a test, in /tmp
 *
 * @param name what the folder is called before the process id
 *
 * @returns {std::string} its path, without a trailing slash
 */
inline std::string tempRoot(const std::string& name) {
    const std::string root = "/tmp/" + name + "-" + std::to_string(getpid());
    std::error_code e;
    std::filesystem::remove_all(root, e);
    std::filesystem::create_directories(root, e);
    return root;
}

/**
 *
 * a file with this text, made or replaced
 *
 * @param path the file
 * @param text what it holds
 */
inline void put(const std::string& path, const char* text) {
    if (FILE* f = fopen(path.c_str(), "wb")) fputs(text, f), fclose(f);
}

/**
 *
 * the text of a file
 *
 * @param path the file
 *
 * @returns {std::string} what it holds, "" when it can't be read
 */
inline std::string get(const std::string& path) {
    std::string s;
    if (FILE* f = fopen(path.c_str(), "rb")) {
        for (int c; (c = fgetc(f)) != EOF;) s += static_cast<char>(c);
        fclose(f);
    }
    return s;
}

}  // namespace test
