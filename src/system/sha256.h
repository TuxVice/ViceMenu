/**
 *
 * SHA-256 (FIPS 180-4), for the hashes a package's record keeps of its plugins, where windows had bcrypt
 */
#pragma once
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <string>

namespace vm {

/** the hash of bytes fed in parts */
class Sha256 {
public:
    /**
     *
     * more bytes
     *
     * @param data where they are
     * @param n how many
     */
    void add(const void* data, size_t n) {
        const auto* p = static_cast<const uint8_t*>(data);
        total_ += n;
        while (n) {
            const size_t take = std::min(n, sizeof(block_) - used_);
            for (size_t i = 0; i < take; i++) block_[used_ + i] = p[i];
            used_ += take, p += take, n -= take;
            if (used_ == sizeof(block_)) step(), used_ = 0;
        }
    }

    /**
     *
     * the hash of everything added, in capitals as install.ps1 records it
     *
     * @returns {std::string} 64 hex digits
     */
    std::string hex() {
        const uint64_t bits = total_ * 8;
        const uint8_t one = 0x80, zero = 0;
        add(&one, 1);
        while (used_ != 56) add(&zero, 1);
        for (int i = 7; i >= 0; i--) {
            const uint8_t b = static_cast<uint8_t>(bits >> (i * 8));
            add(&b, 1);
        }
        std::string out;
        char two[3];
        for (uint32_t w : h_)
            for (int i = 3; i >= 0; i--) snprintf(two, sizeof(two), "%02X", (w >> (i * 8)) & 0xFF), out += two;
        return out;
    }

private:
    static uint32_t rotr(uint32_t x, int n) { return (x >> n) | (x << (32 - n)); }

    void step() {
        static const uint32_t k[64] = {
            0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5, 0xd807aa98, 0x12835b01,
            0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174, 0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc,
            0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da, 0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147,
            0x06ca6351, 0x14292967, 0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85,
            0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070, 0x19a4c116, 0x1e376c08,
            0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3, 0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208,
            0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2};
        uint32_t w[64];
        for (int i = 0; i < 16; i++)
            w[i] = static_cast<uint32_t>(block_[i * 4]) << 24 | static_cast<uint32_t>(block_[i * 4 + 1]) << 16 |
                   static_cast<uint32_t>(block_[i * 4 + 2]) << 8 | block_[i * 4 + 3];
        for (int i = 16; i < 64; i++) {
            const uint32_t s0 = rotr(w[i - 15], 7) ^ rotr(w[i - 15], 18) ^ (w[i - 15] >> 3);
            const uint32_t s1 = rotr(w[i - 2], 17) ^ rotr(w[i - 2], 19) ^ (w[i - 2] >> 10);
            w[i] = w[i - 16] + s0 + w[i - 7] + s1;
        }
        uint32_t a = h_[0], b = h_[1], c = h_[2], d = h_[3], e = h_[4], f = h_[5], g = h_[6], h = h_[7];
        for (int i = 0; i < 64; i++) {
            const uint32_t t1 = h + (rotr(e, 6) ^ rotr(e, 11) ^ rotr(e, 25)) + ((e & f) ^ (~e & g)) + k[i] + w[i];
            const uint32_t t2 = (rotr(a, 2) ^ rotr(a, 13) ^ rotr(a, 22)) + ((a & b) ^ (a & c) ^ (b & c));
            h = g, g = f, f = e, e = d + t1, d = c, c = b, b = a, a = t1 + t2;
        }
        h_[0] += a, h_[1] += b, h_[2] += c, h_[3] += d, h_[4] += e, h_[5] += f, h_[6] += g, h_[7] += h;
    }

    uint32_t h_[8] = {0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a, 0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19};
    uint8_t block_[64] = {};
    size_t used_ = 0;
    uint64_t total_ = 0;
};

/**
 *
 * a file's SHA-256 in capitals, as install.ps1 records it
 *
 * @param path the file
 *
 * @returns {std::string} 64 hex digits, "" when it can't be read
 */
inline std::string sha256Of(const std::string& path) {
    FILE* f = fopen(path.c_str(), "rb");
    if (!f) return "";
    Sha256 h;
    char b[65536];
    for (size_t n; (n = fread(b, 1, sizeof(b), f)) > 0;) h.add(b, n);
    const bool bad = ferror(f) != 0;
    fclose(f);
    return bad ? "" : h.hex();
}

/**
 *
 * the SHA-256 of bytes in memory, for the offline test
 *
 * @param bytes the bytes
 *
 * @returns {std::string} 64 hex digits in capitals
 */
inline std::string sha256Text(const std::string& bytes) {
    Sha256 h;
    h.add(bytes.data(), bytes.size());
    return h.hex();
}

}  // namespace vm
