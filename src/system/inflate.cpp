// raw deflate for the zip reader: the zlib inflate of ViceHook 0.38.0's src/ttpf.cpp, unchanged but for its namespace
#include "inflate.h"

#include <cstring>
#include <memory>
#include <vector>

namespace vm {
namespace {

inline void fail(std::string* why, const std::string& s) {
    if (why) *why = s;
}

// =====================================================================================================================
// zlib inflate (RFC 1950 / 1951). Stops once `cap` bytes are out (the chunk's unpacked size, like reading a zlib
// stream through take(vlen)); a stream that ends before that is an error.
// =====================================================================================================================
struct BitIn {
    const uint8_t* p;
    size_t n, pos = 0;
    uint64_t buf = 0;
    unsigned cnt = 0;
    void refill() {
        while (cnt <= 56 && pos < n) {
            buf |= (uint64_t)p[pos++] << cnt;
            cnt += 8;
        }
    }
    bool get(unsigned k, uint32_t* v) {  // k <= 32
        if (cnt < k) refill();
        if (cnt < k) return false;
        *v = (uint32_t)(buf & ((k == 32) ? 0xFFFFFFFFull : ((1ull << k) - 1)));
        buf = k == 64 ? 0 : buf >> k;
        cnt -= k;
        return true;
    }
};

const unsigned kFastBits = 10;
struct Huff {
    uint16_t count[16];
    uint16_t sym[288];
    uint16_t fast[1 << kFastBits];  // (len << 9) | symbol, 0 = longer code or none
};

// Canonical Huffman code from code lengths. Over-subscribed sets are errors; incomplete ones decode until an unused
// code turns up (an error then).
bool huffBuild(Huff* h, const uint8_t* len, unsigned num) {
    std::memset(h->count, 0, sizeof h->count);
    for (unsigned s = 0; s < num; s++) h->count[len[s]]++;
    int left = 1;
    for (unsigned l = 1; l < 16; l++) {
        left <<= 1;
        left -= h->count[l];
        if (left < 0) return false;
    }
    uint16_t offs[16];
    offs[1] = 0;
    for (unsigned l = 1; l < 15; l++) offs[l + 1] = (uint16_t)(offs[l] + h->count[l]);
    for (unsigned s = 0; s < num; s++)
        if (len[s]) h->sym[offs[len[s]]++] = (uint16_t)s;
    std::memset(h->fast, 0, sizeof h->fast);
    uint32_t code = 0, next[16];
    h->count[0] = 0;
    for (unsigned l = 1; l < 16; l++) {
        code = (code + h->count[l - 1]) << 1;
        next[l] = code;
    }
    for (unsigned s = 0; s < num; s++) {
        unsigned l = len[s];
        if (!l) continue;
        uint32_t c = next[l]++, r = 0;
        for (unsigned i = 0; i < l; i++) r |= ((c >> i) & 1) << (l - 1 - i);
        if (l <= kFastBits)
            for (uint32_t k = r; k < (1u << kFastBits); k += 1u << l) h->fast[k] = (uint16_t)(l << 9 | s);
    }
    return true;
}

// One symbol, or -1 (no such code / out of input).
int huffDecode(BitIn* in, const Huff* h) {
    if (in->cnt < 15) in->refill();
    uint16_t e = h->fast[in->buf & ((1u << kFastBits) - 1)];
    if (e) {
        unsigned l = e >> 9;
        if (l > in->cnt) return -1;
        in->buf >>= l;
        in->cnt -= l;
        return e & 511;
    }
    int code = 0, first = 0, index = 0;
    for (unsigned l = 1; l < 16; l++) {
        if (l > in->cnt) return -1;
        code |= (int)((in->buf >> (l - 1)) & 1);
        int c = h->count[l];
        if (code - c < first) {
            in->buf >>= l;
            in->cnt -= l;
            return h->sym[index + (code - first)];
        }
        index += c;
        first += c;
        first <<= 1;
        code <<= 1;
    }
    return -1;
}

const uint16_t kLenBase[29] = {3,  4,  5,  6,  7,  8,  9,  10, 11,  13,  15,  17,  19,  23, 27,
                               31, 35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258};
const uint8_t kLenExtra[29] = {0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0};
const uint16_t kDistBase[30] = {1,   2,   3,   4,   5,   7,    9,    13,   17,   25,   33,   49,   65,    97,    129,
                                193, 257, 385, 513, 769, 1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577};
const uint8_t kDistExtra[30] = {0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6, 7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13};

bool inflateZlib(const uint8_t* src, size_t n, uint8_t* out, size_t cap, std::string* why) {
    if (n < 2) return fail(why, "zlib chunk too short"), false;
    unsigned cmf = src[0], flg = src[1];
    if ((cmf & 15) != 8 || (cmf >> 4) > 7 || ((cmf << 8) | flg) % 31 != 0 || (flg & 0x20))
        return fail(why, "chunk is not a zlib stream"), false;
    BitIn in{src + 2, n - 2};
    size_t o = 0;
    std::unique_ptr<Huff> litP(new Huff), distP(new Huff);
    Huff* lit = litP.get();
    Huff* dist = distP.get();
    const char* err = nullptr;
    for (;;) {
        uint32_t final_ = 0, type = 0;
        if (!in.get(1, &final_) || !in.get(2, &type)) {
            err = "zlib stream truncated";
            break;
        }
        if (type == 0) {
            in.buf >>= in.cnt & 7;
            in.cnt -= in.cnt & 7;
            uint32_t len = 0, nlen = 0;
            if (!in.get(16, &len) || !in.get(16, &nlen) || (len ^ 0xFFFF) != nlen) {
                err = "bad zlib stored block";
                break;
            }
            for (uint32_t i = 0; i < len && o < cap; i++) {
                uint32_t b;
                if (!in.get(8, &b)) {
                    err = "zlib stream truncated";
                    break;
                }
                out[o++] = (uint8_t)b;
            }
            if (err) break;
        } else if (type == 1 || type == 2) {
            uint8_t lens[320];
            unsigned nlit = 288, ndist = 30;
            if (type == 1) {
                for (unsigned i = 0; i < 144; i++) lens[i] = 8;
                for (unsigned i = 144; i < 256; i++) lens[i] = 9;
                for (unsigned i = 256; i < 280; i++) lens[i] = 7;
                for (unsigned i = 280; i < 288; i++) lens[i] = 8;
                for (unsigned i = 0; i < 30; i++) lens[288 + i] = 5;
            } else {
                uint32_t hl, hd, hc;
                if (!in.get(5, &hl) || !in.get(5, &hd) || !in.get(4, &hc)) {
                    err = "zlib stream truncated";
                    break;
                }
                nlit = hl + 257;
                ndist = hd + 1;
                if (nlit > 286 || ndist > 30) {
                    err = "bad zlib block header";
                    break;
                }
                static const uint8_t order[19] = {16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15};
                uint8_t cl[19] = {};
                for (unsigned i = 0; i < hc + 4; i++) {
                    uint32_t v;
                    if (!in.get(3, &v)) {
                        err = "zlib stream truncated";
                        break;
                    }
                    cl[order[i]] = (uint8_t)v;
                }
                if (err) break;
                if (!huffBuild(lit, cl, 19)) {
                    err = "bad zlib code lengths";
                    break;
                }
                unsigned i = 0;
                while (i < nlit + ndist) {
                    int s = huffDecode(&in, lit);
                    if (s < 0) {
                        err = "bad zlib code lengths";
                        break;
                    }
                    if (s < 16) {
                        lens[i++] = (uint8_t)s;
                        continue;
                    }
                    uint32_t rep = 0, v = 0;
                    uint8_t fill = 0;
                    if (s == 16) {
                        if (i == 0 || !in.get(2, &v)) {
                            err = "bad zlib code lengths";
                            break;
                        }
                        fill = lens[i - 1];
                        rep = 3 + v;
                    } else if (s == 17) {
                        if (!in.get(3, &v)) {
                            err = "zlib stream truncated";
                            break;
                        }
                        rep = 3 + v;
                    } else {
                        if (!in.get(7, &v)) {
                            err = "zlib stream truncated";
                            break;
                        }
                        rep = 11 + v;
                    }
                    if (i + rep > nlit + ndist) {
                        err = "bad zlib code lengths";
                        break;
                    }
                    while (rep--) lens[i++] = fill;
                }
                if (err) break;
                if (lens[256] == 0) {
                    err = "zlib block has no end code";
                    break;
                }
                std::memmove(lens + 288, lens + nlit, ndist);
            }
            if (!huffBuild(lit, lens, nlit) || !huffBuild(dist, lens + 288, ndist)) {
                err = "bad zlib Huffman code";
                break;
            }
            for (;;) {
                if (o >= cap) break;
                int s = huffDecode(&in, lit);
                if (s < 0) {
                    err = "bad zlib data";
                    break;
                }
                if (s < 256) {
                    out[o++] = (uint8_t)s;
                    continue;
                }
                if (s == 256) break;
                s -= 257;
                if (s >= 29) {
                    err = "bad zlib length code";
                    break;
                }
                uint32_t e = 0, de = 0;
                if (!in.get(kLenExtra[s], &e)) {
                    err = "zlib stream truncated";
                    break;
                }
                size_t len = kLenBase[s] + e;
                int d = huffDecode(&in, dist);
                if (d < 0 || d >= 30) {
                    err = "bad zlib distance code";
                    break;
                }
                if (!in.get(kDistExtra[d], &de)) {
                    err = "zlib stream truncated";
                    break;
                }
                size_t back = kDistBase[d] + de;
                if (back > o) {
                    err = "zlib distance before the start";
                    break;
                }
                if (len > cap - o) len = cap - o;
                const uint8_t* from = out + o - back;
                for (size_t k = 0; k < len; k++) out[o + k] = from[k];
                o += len;
            }
            if (err) break;
        } else {
            err = "bad zlib block type";
            break;
        }
        if (o >= cap) break;
        if (final_) {
            err = "zlib stream shorter than the chunk";
            break;
        }
    }
    if (err) return fail(why, err), false;
    return true;
}

}  // namespace

bool inflateRaw(const uint8_t* src, size_t n, uint8_t* out, size_t cap, std::string* why) {
    std::vector<uint8_t> z(n + 2);
    z[0] = 0x78, z[1] = 0x01;
    if (n) std::memcpy(z.data() + 2, src, n);
    return inflateZlib(z.data(), z.size(), out, cap, why);
}

}  // namespace vm
