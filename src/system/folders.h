/**
 *
 * the desktop's folders and its trash, where windows had known folders and the recycle bin (the freedesktop specs)
 */
#pragma once
#include <fcntl.h>
#include <unistd.h>

#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <string>
#include <system_error>

namespace vm {

/**
 *
 * the user's home folder
 *
 * @returns {std::string} $HOME, "" without one
 */
inline std::string homeFolder() {
    const char* home = getenv("HOME");
    return home && *home ? home : "";
}

/**
 *
 * the user's downloads folder, as xdg-user-dirs names it
 *
 * @param config the user-dirs.dirs file, "" for the user's own
 *
 * @returns {std::string} the folder, "" without a home
 */
inline std::string downloadsFolder(std::string config = "") {
    const std::string home = homeFolder();
    if (home.empty()) return "";
    if (config.empty()) {
        const char* xdg = getenv("XDG_CONFIG_HOME");
        config = (xdg && *xdg ? std::string(xdg) : home + "/.config") + "/user-dirs.dirs";
    }
    // XDG_DOWNLOAD_DIR="$HOME/Downloads": a shell line, with $HOME the only variable it may use
    if (FILE* f = fopen(config.c_str(), "r")) {
        char line[4096];
        std::string found;
        while (fgets(line, sizeof(line), f)) {
            std::string l = line;
            const std::string key = "XDG_DOWNLOAD_DIR=\"";
            if (l.rfind(key, 0) != 0) continue;
            const size_t end = l.find('"', key.size());
            if (end == std::string::npos) continue;
            std::string v = l.substr(key.size(), end - key.size());
            if (v.rfind("$HOME", 0) == 0) v = home + v.substr(5);
            if (!v.empty() && v[0] == '/') found = v;
        }
        fclose(f);
        if (!found.empty()) return found;
    }
    return home + "/Downloads";
}

/**
 *
 * a file or folder into the user's trash, so a removal can be undone: the trash spec's home trash. a path on another
 * file system than the trash isn't moved
 *
 * @param path an absolute path
 * @param trash the trash folder, "" for the user's own
 *
 * @returns {bool} true when it is in the trash
 */
inline bool toTrash(const std::string& path, std::string trash = "") {
    namespace fs = std::filesystem;
    std::error_code e;
    if (path.empty() || path[0] != '/' || fs::symlink_status(path, e).type() == fs::file_type::not_found) return false;
    if (trash.empty()) {
        const char* xdg = getenv("XDG_DATA_HOME");
        const std::string home = homeFolder();
        if (!(xdg && *xdg) && home.empty()) return false;
        trash = (xdg && *xdg ? std::string(xdg) : home + "/.local/share") + "/Trash";
    }
    fs::create_directories(trash + "/files", e);
    fs::create_directories(trash + "/info", e);
    std::string name = fs::path(path).filename().string();
    if (name.empty()) return false;
    // the info file is made first and alone (O_EXCL): it claims the name
    std::string info;
    int fd = -1;
    for (int n = 1; n < 1000 && fd < 0; n++) {
        const std::string pick = n == 1 ? name : name + "." + std::to_string(n);
        info = trash + "/info/" + pick + ".trashinfo";
        fd = open(info.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
        if (fd >= 0) name = pick;
    }
    if (fd < 0) return false;
    std::string encoded;
    for (unsigned char c : path) {
        if (isalnum(c) || strchr("/-_.~", c)) encoded += static_cast<char>(c);
        else {
            char b[4];
            snprintf(b, sizeof(b), "%%%02X", c);
            encoded += b;
        }
    }
    char when[32];
    const time_t now = time(nullptr);
    tm local{};
    localtime_r(&now, &local);
    strftime(when, sizeof(when), "%Y-%m-%dT%H:%M:%S", &local);
    const std::string text = "[Trash Info]\nPath=" + encoded + "\nDeletionDate=" + when + "\n";
    const bool written = write(fd, text.data(), text.size()) == static_cast<ssize_t>(text.size());
    close(fd);
    if (written && rename(path.c_str(), (trash + "/files/" + name).c_str()) == 0) return true;
    unlink(info.c_str());
    return false;
}

}  // namespace vm
