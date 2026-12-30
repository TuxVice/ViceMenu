/**
 *
 * raw deflate (RFC 1951), as a zip entry holds it: ViceHook's own decoder, taken from its texture store reader
 */
#pragma once
#include <cstddef>
#include <cstdint>
#include <string>

namespace vm {

/**
 *
 * a raw deflate stream into exactly cap bytes, from any thread
 *
 * @param src the packed bytes
 * @param n how many
 * @param out where the unpacked bytes go
 * @param cap how many there must be
 * @param why the reason when it fails, may be null
 *
 * @returns {bool} false for a broken stream
 */
bool inflateRaw(const uint8_t* src, size_t n, uint8_t* out, size_t cap, std::string* why);

}  // namespace vm
