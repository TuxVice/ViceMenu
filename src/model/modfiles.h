// ViceMenu's Mods page: an unpacked mod's folder, checked, moved into the mods folder and removed. Only file system
// calls, so tests/model/settings.test.cpp checks it without the game.
#pragma once

#include <strings.h>

#include <algorithm>
#include <filesystem>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

#include "modlist.h"
#include "common/wholefile.h"

namespace vm {

/**
 *
 * text in a one-byte code page as UTF-8. 437 is the zip format's own, 1252 Windows' western one
 *
 * @param s the text
 * @param cp 437 or 1252, any other leaves the text as it is
 *
 * @returns {std::string} the text in UTF-8
 */
inline std::string fromCodePage(const std::string& s, int cp) {
    static const char16_t k437[128] = {
        0xC7, 0xFC, 0xE9, 0xE2, 0xE4, 0xE0, 0xE5, 0xE7, 0xEA, 0xEB, 0xE8, 0xEF, 0xEE, 0xEC, 0xC4, 0xC5,
        0xC9, 0xE6, 0xC6, 0xF4, 0xF6, 0xF2, 0xFB, 0xF9, 0xFF, 0xD6, 0xDC, 0xA2, 0xA3, 0xA5, 0x20A7, 0x192,
        0xE1, 0xED, 0xF3, 0xFA, 0xF1, 0xD1, 0xAA, 0xBA, 0xBF, 0x2310, 0xAC, 0xBD, 0xBC, 0xA1, 0xAB, 0xBB,
        0x2591, 0x2592, 0x2593, 0x2502, 0x2524, 0x2561, 0x2562, 0x2556, 0x2555, 0x2563, 0x2551, 0x2557, 0x255D, 0x255C, 0x255B, 0x2510,
        0x2514, 0x2534, 0x252C, 0x251C, 0x2500, 0x253C, 0x255E, 0x255F, 0x255A, 0x2554, 0x2569, 0x2566, 0x2560, 0x2550, 0x256C, 0x2567,
        0x2568, 0x2564, 0x2565, 0x2559, 0x2558, 0x2552, 0x2553, 0x256B, 0x256A, 0x2518, 0x250C, 0x2588, 0x2584, 0x258C, 0x2590, 0x2580,
        0x3B1, 0xDF, 0x393, 0x3C0, 0x3A3, 0x3C3, 0xB5, 0x3C4, 0x3A6, 0x398, 0x3A9, 0x3B4, 0x221E, 0x3C6, 0x3B5, 0x2229,
        0x2261, 0xB1, 0x2265, 0x2264, 0x2320, 0x2321, 0xF7, 0x2248, 0xB0, 0x2219, 0xB7, 0x221A, 0x207F, 0xB2, 0x25A0, 0xA0};
    // 1252 is latin-1 but for 0x80 to 0x9f, where five bytes are unused (they stay as their latin-1 controls)
    static const char16_t k1252[32] = {
        0x20AC, 0x81, 0x201A, 0x192, 0x201E, 0x2026, 0x2020, 0x2021, 0x2C6, 0x2030, 0x160, 0x2039, 0x152, 0x8D, 0x17D, 0x8F,
        0x90, 0x2018, 0x2019, 0x201C, 0x201D, 0x2022, 0x2013, 0x2014, 0x2DC, 0x2122, 0x161, 0x203A, 0x153, 0x9D, 0x17E, 0x178};
    if (cp != 437 && cp != 1252) return s;
    std::string out;
    for (unsigned char b : s) {
        const unsigned c = b < 0x80 ? b : cp == 437 ? k437[b - 0x80] : b < 0xA0 ? k1252[b - 0x80] : b;
        if (c < 0x80) out += static_cast<char>(c);
        else if (c < 0x800) out += static_cast<char>(0xC0 | c >> 6), out += static_cast<char>(0x80 | (c & 63));
        else out += static_cast<char>(0xE0 | c >> 12), out += static_cast<char>(0x80 | (c >> 6 & 63)), out += static_cast<char>(0x80 | (c & 63));
    }
    return out;
}

/**
 *
 * whether text is well-formed UTF-8
 *
 * @param s the text
 *
 * @returns {bool} true when every sequence is whole and shortest
 */
inline bool validUtf8(const std::string& s) {
    for (size_t i = 0; i < s.size();) {
        const unsigned char b = static_cast<unsigned char>(s[i]);
        const size_t n = b < 0x80 ? 1 : (b >> 5) == 6 ? 2 : (b >> 4) == 14 ? 3 : (b >> 3) == 30 ? 4 : 0;
        if (!n || i + n > s.size() || (n == 2 && b < 0xC2)) return false;
        unsigned c = n == 1 ? b : b & (0x7F >> n);
        for (size_t k = 1; k < n; k++) {
            const unsigned char t = static_cast<unsigned char>(s[i + k]);
            if ((t & 0xC0) != 0x80) return false;
            c = c << 6 | (t & 63);
        }
        if ((n == 3 && (c < 0x800 || (c >= 0xD800 && c < 0xE000))) || (n == 4 && (c < 0x10000 || c > 0x10FFFF))) return false;
        i += n;
    }
    return true;
}

// A zip's file name as UTF-8. Explorer writes a name with an accent in the PC's OEM code page and doesn't say so, other
// programs write UTF-8. Linux has no OEM code page: a name that isn't UTF-8 is read in 437, the zip format's own.
inline std::string entryName(const std::string& name, bool utf8, int cp = 437) {
    if (utf8 || name.empty() || validUtf8(name)) return name;
    return fromCodePage(name, cp);
}

/**
 *
 * what is at a path, without following a link
 *
 * @param path the path
 *
 * @returns {std::filesystem::file_type} its type, not_found when there is nothing
 */
inline std::filesystem::file_type typeAt(const std::string& path) {
    std::error_code e;
    return std::filesystem::symlink_status(path, e).type();
}

/**
 *
 * whether anything is at a path, a broken link too
 *
 * @param path the path
 *
 * @returns {bool} true when something is there
 */
inline bool existsAt(const std::string& path) {
    const auto t = typeAt(path);
    return t != std::filesystem::file_type::not_found && t != std::filesystem::file_type::none;
}

// True when everything under DIR can be read and is a plain file or folder, DIR too. A link, a device or a pipe is not.
inline bool plainTree(const std::string& dir) {
    namespace fs = std::filesystem;
    if (typeAt(dir) != fs::file_type::directory) return false;
    std::error_code e;
    fs::directory_iterator it(dir, e), end;
    if (e) return false;
    for (; it != end; it.increment(e)) {
        const fs::file_type t = it->symlink_status(e).type();
        if (e) return false;
        if (t == fs::file_type::directory) {
            if (!plainTree(it->path().string())) return false;
        } else if (t != fs::file_type::regular) {
            return false;
        }
    }
    return !e;
}

// PATH, a file or a folder with all that is in it, gone for good. A link goes, what it leads to stays. True when it is
// gone.
inline bool removeTree(const std::string& path) {
    namespace fs = std::filesystem;
    std::error_code e;
    if (typeAt(path) == fs::file_type::directory) {
        // a read-only folder keeps what is in it: made writable first, as a read-only file is on windows
        fs::permissions(path, fs::perms::owner_all, fs::perm_options::add, e);
        std::vector<std::string> names;
        for (fs::directory_iterator it(path, e), end; !e && it != end; it.increment(e)) names.push_back(it->path().string());
        for (const std::string& name : names) removeTree(name);
    }
    fs::remove(path, e);
    return !existsAt(path);
}

/**
 *
 * a file moved, replacing one of the same name: renamed, or copied then removed when TO is on another file system
 *
 * @param from the file
 * @param to where it goes
 *
 * @returns {bool} true when it is there and gone from FROM
 */
inline bool moveFile(const std::string& from, const std::string& to) {
    namespace fs = std::filesystem;
    std::error_code e;
    fs::rename(from, to, e);
    if (!e) return true;
    e.clear();
    fs::copy_file(from, to, fs::copy_options::overwrite_existing, e);
    if (e) return false;
    fs::remove(from, e);
    return !e;
}

// Every file under FROM into TO (folders made), replacing files of the same name; others in TO are kept. TOP: FROM is
// the mod's own folder, where vh.store keeps the player's values in store.json and config.ini has their settings. One
// that is already in TO stays. A link is not moved, and the answer is false.
inline bool moveTree(const std::string& from, const std::string& to, bool top = true) {
    namespace fs = std::filesystem;
    if (typeAt(from) != fs::file_type::directory) return false;
    std::error_code e;
    fs::create_directory(to, e);
    fs::directory_iterator it(from, e), end;
    if (e) return false;
    // listed first: the moves change the folder being listed
    std::vector<std::pair<std::string, fs::file_type>> names;
    for (; it != end; it.increment(e)) names.push_back({it->path().filename().string(), it->symlink_status(e).type()});
    bool ok = !e;
    for (const auto& [name, type] : names) {
        const std::string a = from + "/" + name, b = to + "/" + name;
        if (type == fs::file_type::directory) ok = moveTree(a, b, false) && ok;
        else if (type != fs::file_type::regular) ok = false;
        else if (top && (strcasecmp(name.c_str(), "store.json") == 0 || strcasecmp(name.c_str(), "config.ini") == 0) && existsAt(b)) continue;
        else ok = moveFile(a, b) && ok;
    }
    return ok;
}

// The plugins that the records of the other packages in DIR name. READ gives a file's text. GONE: the lines that ID's own
// record gives up. Where the plugin there is still the one ID put there (HASHOF), the others' records get its SHA-256, so
// the last package that has it can take it out.
template <class Read, class HashOf>
std::vector<std::string> othersPlugins(const std::string& dir, const std::string& id,
                                       const std::vector<std::pair<std::string, std::string>>& gone, Read read, HashOf hashOf) {
    std::vector<std::string> out;
    std::error_code e;
    std::vector<std::string> records;
    for (std::filesystem::directory_iterator it(dir + "/ViceHook-mods", e), end; !e && it != end; it.increment(e)) {
        const std::string name = it->path().filename().string();
        if (name.size() > 5 && strcasecmp(name.c_str() + name.size() - 5, ".json") == 0) records.push_back(name);
    }
    std::sort(records.begin(), records.end());
    for (const std::string& record : records) {
        if (strcasecmp(record.c_str(), (id + ".json").c_str()) == 0) continue;
        const std::string path = dir + "/ViceHook-mods/" + record;
        std::string text = read(path);
        bool changed = false;
        for (const auto& x : recordedMod(text).asi) {
            out.push_back(x.first);
            for (const auto& g : gone) {
                const std::string& w = x.first;
                if (x.second.empty() || g.second.empty() || !plainPart(x.first) || strcasecmp(g.first.c_str(), w.c_str()) != 0 ||
                    strcasecmp(g.second.c_str(), x.second.c_str()) == 0) continue;
                bool here = false;
                for (const char* off : {"", ".off", ".disabled"})
                    here = here || strcasecmp(hashOf(dir + "/" + w + off).c_str(), g.second.c_str()) == 0;
                // The writers put the hash right after the file's name.
                const size_t name = text.find("\"" + x.first + "\""), at = name == std::string::npos ? name : text.find("\"" + x.second + "\"", name);
                if (!here || at == std::string::npos || at > text.find('}', name)) continue;
                text.replace(at + 1, x.second.size(), g.second);
                changed = true;
            }
        }
        if (changed) writeWhole(path, text, 10);
    }
    return out;
}

// The plugins in DIR that WAS, the last version's record, names and NOW, the file names to keep, doesn't have,
// deleted, turned off or not, when HASHOF says they are still the ones it put there. ANY: something was deleted. Gives
// back the lines of those that are in use.
template <class HashOf>
std::vector<std::pair<std::string, std::string>> removeOldPlugins(const std::string& dir, const RecordedMod& was,
                                                                  const std::vector<std::string>& now, HashOf hashOf, bool* any) {
    std::vector<std::pair<std::string, std::string>> left;
    for (const auto& x : was.asi) {
        const std::string& w = x.first;
        bool keep = !plainPart(x.first) || x.first.find('/') != std::string::npos || !pluginFile(x.first) || x.second.empty(), stuck = false;
        for (const std::string& n : now) keep = keep || strcasecmp(n.c_str(), w.c_str()) == 0;
        if (keep) continue;
        for (const char* off : {"", ".off", ".disabled"}) {
            const std::string p = dir + "/" + w + off;
            const auto at = typeAt(p);
            if (at == std::filesystem::file_type::not_found || at == std::filesystem::file_type::directory) continue;
            const std::string h = hashOf(p);
            if (!h.empty() && strcasecmp(h.c_str(), x.second.c_str()) != 0) continue;  // the player changed it
            if (!h.empty() && removeTree(p)) *any = true;
            else stuck = true;
        }
        if (stuck) left.push_back(x);
    }
    return left;
}

}  // namespace vm
