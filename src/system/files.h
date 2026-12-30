/**
 *
 * what the menu asks about a file, where windows had GetFileAttributesEx
 */
#pragma once
#include <sys/stat.h>

#include <cstdint>
#include <string>

namespace vm {

/**
 *
 * when a file was last written
 *
 * @param path the file
 * @param at its time in nanoseconds since 1970
 *
 * @returns {bool} false when there is no such file
 */
inline bool modifiedAt(const std::string& path, uint64_t* at) {
    struct stat st {};
    if (stat(path.c_str(), &st) != 0) return false;
    *at = static_cast<uint64_t>(st.st_mtim.tv_sec) * 1000000000ull + static_cast<uint64_t>(st.st_mtim.tv_nsec);
    return true;
}

}  // namespace vm
