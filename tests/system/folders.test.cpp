// src/system/folders.h with a made-up home and trash: build/test_system_folders
#include <cstdlib>
#include <string>

#include "../../src/system/folders.h"
#include "support/check.h"
#include "support/files.h"

using test::check;
namespace fs = std::filesystem;

int main() {
    const std::string root = test::tempRoot("vm-folders"), home = root + "/home";
    test::makeDir(home);
    setenv("HOME", home.c_str(), 1);

    // the downloads folder, from user-dirs.dirs
    const std::string dirs = root + "/user-dirs.dirs";
    check(vm::downloadsFolder(root + "/missing.dirs") == home + "/Downloads", "downloads: no user-dirs.dirs");
    test::put(dirs, "# a comment\nXDG_DESKTOP_DIR=\"$HOME/Desktop\"\nXDG_DOWNLOAD_DIR=\"$HOME/Transferências\"\n");
    check(vm::downloadsFolder(dirs) == home + "/Transferências", "downloads: under $HOME, in another language");
    test::put(dirs, "XDG_DOWNLOAD_DIR=\"/data/downloads\"\n");
    check(vm::downloadsFolder(dirs) == "/data/downloads", "downloads: an absolute folder");
    test::put(dirs, "XDG_DOWNLOAD_DIR=\"downloads\"\n");
    check(vm::downloadsFolder(dirs) == home + "/Downloads", "downloads: a relative folder isn't taken");
    test::put(dirs, "XDG_DOWNLOAD_DIR=\"$HOME/broken\n");
    check(vm::downloadsFolder(dirs) == home + "/Downloads", "downloads: a line without its closing quote");
    setenv("HOME", "", 1);
    check(vm::downloadsFolder(dirs).empty() && vm::homeFolder().empty(), "downloads: no home");
    setenv("HOME", home.c_str(), 1);

    // the trash
    const std::string trash = root + "/Trash", mods = root + "/my mods";
    test::makeDir(mods);
    test::put(mods + "/a.so", "one");
    check(vm::toTrash(mods + "/a.so", trash), "trash: a file goes");
    check(!fs::exists(mods + "/a.so") && test::get(trash + "/files/a.so") == "one", "trash: it is in files/");
    const std::string info = test::get(trash + "/info/a.so.trashinfo");
    check(info.rfind("[Trash Info]\nPath=" + root + "/my%20mods/a.so\nDeletionDate=", 0) == 0, "trash: its info, the path encoded");
    check(info.size() > 20 && info.find('T', info.find("DeletionDate=")) != std::string::npos, "trash: a deletion date");

    test::put(mods + "/a.so", "two");
    check(vm::toTrash(mods + "/a.so", trash) && test::get(trash + "/files/a.so.2") == "two" &&
              fs::exists(trash + "/info/a.so.2.trashinfo") && test::get(trash + "/files/a.so") == "one",
          "trash: a second file of that name beside the first");

    test::makeDir(mods + "/scripts");
    test::put(mods + "/scripts/main.lua", "-- lua");
    check(vm::toTrash(mods + "/scripts", trash) && test::get(trash + "/files/scripts/main.lua") == "-- lua", "trash: a folder goes whole");

    check(!vm::toTrash("relative/a.so", trash), "trash: a relative path isn't taken");
    check(!vm::toTrash(mods + "/missing.so", trash), "trash: a path that isn't there");
    check(!fs::exists(trash + "/info/missing.so.trashinfo"), "trash: no info left for what wasn't moved");

    // the user's own trash, under XDG_DATA_HOME
    setenv("XDG_DATA_HOME", (root + "/data").c_str(), 1);
    test::put(mods + "/b.so", "b");
    check(vm::toTrash(mods + "/b.so") && fs::exists(root + "/data/Trash/files/b.so"), "trash: the user's own");

    std::error_code e;
    fs::remove_all(root, e);
    return test::done();
}
