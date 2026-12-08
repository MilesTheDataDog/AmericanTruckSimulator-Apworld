// addr_learn.hpp — portable helpers for finding game instructions without a
// human in Cheat Engine.  No Windows dependencies, so it is unit-tested on the
// build host (plugin/tests/test_addr_learn.cpp) and shared by the DLL.
//
// Three pieces:
//
//  1. decode_store()        — a small x86-64 decoder for instructions that WRITE
//                             memory (mov [base+index*scale+disp], reg / imm,
//                             read-modify-write ALU ops, SSE/AVX stores).  Enough
//                             to tell which register holds the object pointer and
//                             which holds the value being written.
//  2. find_store_ending_at() — given a data watchpoint hit (the CPU reports the
//                             address of the NEXT instruction), walks back to the
//                             instruction that wrote the watched address.  This is
//                             Cheat Engine's "find out what writes to this address".
//  3. find_signature()      — locates an instruction in a new game build from the
//                             bytes around it in an old build ("seed and vote").
//                             Between builds the absolute address moves by an
//                             unpredictable amount, but the surrounding code is
//                             mostly identical: only call/jump targets and
//                             RIP-relative displacements change.
#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>
#include <unordered_map>
#include <vector>
#include <algorithm>

namespace addrlearn {

// Register numbering matches the x86-64 encoding (REX bit 3 selects r8-r15).
enum : int {
    REG_RAX = 0, REG_RCX, REG_RDX, REG_RBX, REG_RSP, REG_RBP, REG_RSI, REG_RDI,
    REG_R8, REG_R9, REG_R10, REG_R11, REG_R12, REG_R13, REG_R14, REG_R15,
    NO_REG = -1,
};

struct StoreInsn {
    int     len    = 0;         // total instruction length in bytes
    int     base   = NO_REG;  // base register, or NO_REG (RIP-relative / absolute)
    int     index  = NO_REG;  // index register, or NO_REG
    int     scale  = 1;
    int64_t disp   = 0;
    bool    rip_rel = false;    // [rip + disp32]; disp is relative to the NEXT instruction
    int     src    = NO_REG;  // general-purpose source register, if any
    int     width  = 0;         // bytes written
    bool    mov_from_reg = false;  // plain MOV r/m, reg: src holds the exact value written
};

// Decode one instruction at p (n readable bytes) that writes to memory.
// Returns false for anything else (register destinations, loads, compares,
// unsupported encodings) — callers treat "false" as "not a store we understand".
inline bool decode_store(const uint8_t* p, size_t n, StoreInsn* out) {
    StoreInsn s;
    size_t i = 0;
    bool opsize16 = false, rep_f3 = false, rep_f2 = false;

    // Legacy prefixes.  fs/gs overrides and 32-bit addressing are rejected:
    // the effective-address math below would not hold for them.
    for (int k = 0; k < 4 && i < n; ++k) {
        uint8_t b = p[i];
        if (b == 0x66) { opsize16 = true; ++i; }
        else if (b == 0xF3) { rep_f3 = true; ++i; }
        else if (b == 0xF2) { rep_f2 = true; ++i; }
        else if (b == 0xF0 || b == 0x2E || b == 0x36 || b == 0x3E || b == 0x26) ++i;
        else if (b == 0x64 || b == 0x65 || b == 0x67) return false;
        else break;
    }
    if (i >= n) return false;

    bool W = false, R = false, X = false, B = false, has_rex = false;
    int  map = 0;           // 0 = one-byte table, 1 = 0F table
    int  vex_l = 0;         // VEX.L (0 = 128-bit, 1 = 256-bit)
    int  vex_pp = 0;        // VEX implied prefix: 0 none, 1 66, 2 F3, 3 F2
    bool vex = false;

    uint8_t b = p[i];
    if (b >= 0x40 && b <= 0x4F) {
        has_rex = true;
        W = b & 8; R = b & 4; X = b & 2; B = b & 1;
        if (++i >= n) return false;
        b = p[i];
    } else if ((b == 0xC5 || b == 0xC4) && i + 2 < n) {
        vex = true;
        if (b == 0xC5) {
            uint8_t v1 = p[i + 1];
            R = !(v1 & 0x80); vex_l = (v1 >> 2) & 1; vex_pp = v1 & 3;
            map = 1; i += 2;
        } else {
            uint8_t v1 = p[i + 1], v2 = p[i + 2];
            R = !(v1 & 0x80); X = !(v1 & 0x40); B = !(v1 & 0x20);
            if ((v1 & 0x1F) != 1) return false;     // only the 0F map is needed
            W = v2 & 0x80; vex_l = (v2 >> 2) & 1; vex_pp = v2 & 3;
            map = 1; i += 3;
        }
        if (i >= n) return false;
        b = p[i];
    }

    if (!vex && b == 0x0F) {
        map = 1;
        if (++i >= n) return false;
        b = p[i];
    }
    uint8_t op = b;
    ++i;
    if (i >= n) return false;
    uint8_t modrm = p[i++];
    int mod = modrm >> 6, regf = ((modrm >> 3) & 7) | (R ? 8 : 0), rm = modrm & 7;
    if (mod == 3) return false;  // register destination — not a memory write

    int gpr_width = W ? 8 : (opsize16 ? 2 : 4);
    int imm = 0;
    bool reg_is_gpr_src = false;
    bool sse_pp66 = vex ? vex_pp == 1 : opsize16;
    bool sse_f3   = vex ? vex_pp == 2 : rep_f3;
    bool sse_f2   = vex ? vex_pp == 3 : rep_f2;
    int  vec      = 16 << vex_l;

    if (map == 0) {
        if (vex) return false;
        switch (op) {
        case 0x88: s.width = 1; reg_is_gpr_src = true; s.mov_from_reg = true; break;
        case 0x89: s.width = gpr_width; reg_is_gpr_src = true; s.mov_from_reg = true; break;
        case 0x00: case 0x08: case 0x10: case 0x18: case 0x20: case 0x28: case 0x30:
        case 0x86:
            s.width = 1; reg_is_gpr_src = true; break;
        case 0x01: case 0x09: case 0x11: case 0x19: case 0x21: case 0x29: case 0x31:
        case 0x87:
            s.width = gpr_width; reg_is_gpr_src = true; break;
        case 0xC6: if ((regf & 7) != 0) return false; s.width = 1; imm = 1; break;
        case 0xC7: if ((regf & 7) != 0) return false; s.width = gpr_width;
                   imm = opsize16 ? 2 : 4; break;
        case 0x80: if ((regf & 7) == 7) return false; s.width = 1; imm = 1; break;
        case 0x81: if ((regf & 7) == 7) return false; s.width = gpr_width;
                   imm = opsize16 ? 2 : 4; break;
        case 0x83: if ((regf & 7) == 7) return false; s.width = gpr_width; imm = 1; break;
        case 0xFE: if ((regf & 7) > 1) return false; s.width = 1; break;
        case 0xFF: if ((regf & 7) > 1) return false; s.width = gpr_width; break;
        case 0xF6: if ((regf & 7) != 2 && (regf & 7) != 3) return false; s.width = 1; break;
        case 0xF7: if ((regf & 7) != 2 && (regf & 7) != 3) return false; s.width = gpr_width; break;
        default: return false;
        }
    } else {
        switch (op) {
        case 0x11:  // movups/movupd (vec), movss (F3, 4), movsd (F2, 8)
            s.width = sse_f3 ? 4 : sse_f2 ? 8 : vec; break;
        case 0x29: case 0x2B:  // movaps/movapd, movntps/movntpd
            if (sse_f3 || sse_f2) return false;
            s.width = vec; break;
        case 0x7F:  // movdqa (66) / movdqu (F3); bare 0F 7F is an 8-byte MMX store
            if (sse_f2) return false;
            s.width = (sse_pp66 || sse_f3) ? vec : 8; break;
        case 0xE7:  // movntdq
            if (!sse_pp66) return false;
            s.width = vec; break;
        case 0xD6:  // movq m64, xmm
            if (!sse_pp66) return false;
            s.width = 8; break;
        case 0x7E:  // 66: movd/movq r/m, xmm (store); F3 0F 7E is a load
            if (!sse_pp66) return false;
            s.width = W ? 8 : 4; break;
        case 0xC3:  // movnti
            if (vex) return false;
            s.width = W ? 8 : 4; reg_is_gpr_src = true; break;
        case 0xB0: case 0xC0:  // cmpxchg / xadd r/m8
            if (vex) return false;
            s.width = 1; reg_is_gpr_src = true; break;
        case 0xB1: case 0xC1:  // cmpxchg / xadd r/m
            if (vex) return false;
            s.width = gpr_width; reg_is_gpr_src = true; break;
        default: return false;
        }
    }

    // Addressing.
    if (rm == 4) {
        if (i >= n) return false;
        uint8_t sib = p[i++];
        int ss = sib >> 6, idx = ((sib >> 3) & 7) | (X ? 8 : 0), bs = sib & 7;
        s.scale = 1 << ss;
        s.index = (idx == REG_RSP) ? NO_REG : idx;   // index 100b without REX.X = none
        if (bs == 5 && mod == 0) {
            s.base = NO_REG;
            if (i + 4 > n) return false;
            int32_t d; memcpy(&d, p + i, 4); s.disp = d; i += 4;
        } else {
            s.base = bs | (B ? 8 : 0);
        }
    } else if (rm == 5 && mod == 0) {
        s.rip_rel = true;
        if (i + 4 > n) return false;
        int32_t d; memcpy(&d, p + i, 4); s.disp = d; i += 4;
    } else {
        s.base = rm | (B ? 8 : 0);
    }
    if (mod == 1) {
        if (i + 1 > n) return false;
        s.disp = (int8_t)p[i]; i += 1;
    } else if (mod == 2) {
        if (i + 4 > n) return false;
        int32_t d; memcpy(&d, p + i, 4); s.disp = d; i += 4;
    }
    if (i + imm > n) return false;
    i += imm;

    if (reg_is_gpr_src) {
        // Without REX, byte registers 4-7 are AH/CH/DH/BH — not a full GPR.
        if (s.width == 1 && !has_rex && regf >= 4) { s.src = NO_REG; s.mov_from_reg = false; }
        else s.src = regf;
    }
    s.len = (int)i;
    *out = s;
    return true;
}

// Address the store writes to.  insn_addr is where the instruction starts.
inline uint64_t effective_address(const StoreInsn& s, const uint64_t regs[16],
                                  uint64_t insn_addr) {
    uint64_t ea = (uint64_t)s.disp;
    if (s.rip_rel) ea += insn_addr + (uint64_t)s.len;
    if (s.base  != NO_REG) ea += regs[s.base];
    if (s.index != NO_REG) ea += regs[s.index] * (uint64_t)s.scale;
    return ea;
}

// A data watchpoint fires AFTER the write; the CPU reports next_ip.  `before`
// holds the nbefore bytes ending at next_ip.  Find the instruction ending
// exactly at next_ip whose destination covers [watch, watch+wlen).
//
// Walking backwards is ambiguous: the tail of a real instruction often decodes
// on its own (`89 4F 10` inside `48 89 4F 10`, minus the REX.W prefix).  Rank
// candidates by: destination exactly at the watched address, then write width
// equal to the watched width, then the longest decode (prefixes included).
// Returns the instruction length (0 if none) and fills *out.
inline int find_store_ending_at(const uint8_t* before, size_t nbefore, uint64_t next_ip,
                                const uint64_t regs[16], uint64_t watch, unsigned wlen,
                                StoreInsn* out) {
    int best_len = 0, best_rank = -1; StoreInsn best;
    for (size_t L = 2; L <= 15 && L <= nbefore; ++L) {
        StoreInsn s;
        if (!decode_store(before + nbefore - L, L, &s) || (size_t)s.len != L) continue;
        uint64_t ea = effective_address(s, regs, next_ip - L);
        bool overlap = ea < watch + wlen && watch < ea + (uint64_t)s.width;
        if (!overlap) continue;
        int rank = (ea == watch ? 2 : 0) + ((unsigned)s.width == wlen ? 1 : 0);
        if (rank >= best_rank) {            // ties go to the longer decode
            best = s; best_len = (int)L; best_rank = rank;
        }
    }
    if (best_len) *out = best;
    return best_len;
}

// ── Signature search ──────────────────────────────────────────────────────────

// Fraction of positions where two equal-length byte ranges agree.
inline double similarity(const uint8_t* a, const uint8_t* b, size_t n) {
    if (!n) return 0.0;
    size_t same = 0;
    for (size_t i = 0; i < n; ++i) same += (a[i] == b[i]);
    return (double)same / (double)n;
}

struct SigMatch {
    int64_t pos    = -1;   // offset into text of the instruction, or -1
    double  best   = 0.0;  // similarity of the best candidate
    double  second = 0.0;  // similarity of the runner-up (ambiguity measure)
    size_t  candidates = 0;
};

// Accept a match only when it is both similar and clearly better than any
// alternative.  Tuned on consecutive builds of this plugin: true matches scored
// 83-95% against runners-up of 23-39%; rewritten functions scored <60% with no
// clear winner and are rejected rather than guessed.
static const double SIG_MIN_SCORE  = 0.60;
static const double SIG_MIN_MARGIN = 0.20;
inline bool sig_accepted(const SigMatch& m) {
    return m.pos >= 0 && m.best >= SIG_MIN_SCORE && m.best - m.second >= SIG_MIN_MARGIN;
}

// Find where ctx (old-build bytes; the instruction starts at ctx[insn_off]) sits
// in text.  Seeds are K-byte slices of ctx; every occurrence in text votes for
// an alignment.  Seeds that occur too often carry no information and are
// skipped.  The most-voted alignments are then scored byte-for-byte.
inline SigMatch find_signature(const uint8_t* text, size_t n,
                               const uint8_t* ctx, size_t ctxlen, size_t insn_off) {
    const size_t K = 6, STEP = 2, MAX_SEED_HITS = 64, TOP = 20;
    SigMatch m;
    if (ctxlen < K || n < ctxlen || insn_off >= ctxlen) return m;

    // One pass over text: a 64K-bit prefilter rejects almost every position
    // before the hash-map lookup, so a 50 MB .text section takes well under
    // a second.  Seeds hitting more than MAX_SEED_HITS times are dropped.
    auto key_at = [](const uint8_t* q) {
        uint64_t k = 0;
        memcpy(&k, q, K);
        return k;
    };
    auto bucket = [](uint64_t k) { return (size_t)((k * 0x9E3779B97F4A7C15ULL) >> 48); };
    std::unordered_map<uint64_t, std::vector<size_t>> seed_pos;   // key -> seed offsets in ctx
    std::vector<uint64_t> filter(1 << 10, 0);                      // 65536 bits
    for (size_t si = 0; si + K <= ctxlen; si += STEP) {
        uint64_t k = key_at(ctx + si);
        seed_pos[k].push_back(si);
        size_t b = bucket(k);
        filter[b >> 6] |= 1ULL << (b & 63);
    }
    std::unordered_map<uint64_t, std::vector<size_t>> seed_hits;  // key -> positions in text
    for (size_t t = 0; t + K <= n; ++t) {
        uint64_t k = key_at(text + t);
        size_t b = bucket(k);
        if (!(filter[b >> 6] & (1ULL << (b & 63)))) continue;
        if (!seed_pos.count(k)) continue;
        auto& h = seed_hits[k];
        if (h.size() <= MAX_SEED_HITS) h.push_back(t);
    }
    std::unordered_map<int64_t, int> votes;
    for (const auto& kv : seed_hits) {
        if (kv.second.size() > MAX_SEED_HITS) continue;  // too common to be informative
        for (size_t si : seed_pos[kv.first])
            for (size_t h : kv.second)
                votes[(int64_t)h - (int64_t)si + (int64_t)insn_off]++;
    }

    std::vector<std::pair<int, int64_t>> ranked;
    ranked.reserve(votes.size());
    for (const auto& kv : votes) ranked.push_back({kv.second, kv.first});
    std::sort(ranked.begin(), ranked.end(),
              [](const std::pair<int, int64_t>& a, const std::pair<int, int64_t>& b) {
                  return a.first != b.first ? a.first > b.first : a.second < b.second;
              });
    if (ranked.size() > TOP) ranked.resize(TOP);
    m.candidates = votes.size();

    for (const auto& r : ranked) {
        int64_t pos   = r.second;
        int64_t start = pos - (int64_t)insn_off;
        // Score only the part of the window that lies inside text.
        int64_t lo = std::max<int64_t>(0, -start);
        int64_t hi = std::min<int64_t>((int64_t)ctxlen, (int64_t)n - start);
        if (hi - lo < (int64_t)ctxlen / 2) continue;
        double sc = similarity(ctx + lo, text + start + lo, (size_t)(hi - lo)) *
                    (double)(hi - lo) / (double)ctxlen;
        if (sc > m.best) { m.second = m.best; m.best = sc; m.pos = pos; }
        else if (sc > m.second) m.second = sc;
    }
    return m;
}

// ── SCS tokens ────────────────────────────────────────────────────────────────
// SCS packs identifiers of up to 12 chars of [0-9a-z_] into a u64 (base 38,
// first character least significant).  Inverse of decode_scs_token in the DLL.
inline bool encode_scs_token(const std::string& s, uint64_t* out) {
    if (s.empty() || s.size() > 12) return false;
    uint64_t v = 0;
    for (size_t k = s.size(); k-- > 0;) {
        char c = s[k];
        uint64_t d;
        if (c >= '0' && c <= '9') d = 1 + (uint64_t)(c - '0');
        else if (c >= 'a' && c <= 'z') d = 11 + (uint64_t)(c - 'a');
        else if (c == '_') d = 37;
        else return false;
        v = v * 38 + d;
    }
    *out = v;
    return true;
}

// ── Build fingerprint ─────────────────────────────────────────────────────────
// CRC-32 (zlib polynomial; chaining like zlib.crc32(data, prev)) so the Python
// tool can reproduce the DLL's fingerprint from amtrucks.exe on disk.
inline uint32_t crc32_update(uint32_t prev, const uint8_t* p, size_t n) {
    static uint32_t table[256];
    static bool init = false;
    if (!init) {
        for (uint32_t i = 0; i < 256; ++i) {
            uint32_t c = i;
            for (int k = 0; k < 8; ++k) c = (c & 1) ? 0xEDB88320u ^ (c >> 1) : c >> 1;
            table[i] = c;
        }
        init = true;
    }
    uint32_t c = ~prev;
    for (size_t i = 0; i < n; ++i) c = table[(c ^ p[i]) & 0xFF] ^ (c >> 8);
    return ~c;
}
// Code sample hashed into the fingerprint: 4 KB from every 64 KB of each
// executable section.  Any code change shifts everything after it, so this
// tells builds apart even when the PE timestamp and image size match.
static const size_t FP_SAMPLE_STRIDE = 0x10000, FP_SAMPLE_LEN = 0x1000;

// ── Hex helpers (for the learned-address file) ────────────────────────────────
inline std::string to_hex(const uint8_t* p, size_t n) {
    static const char* H = "0123456789ABCDEF";
    std::string s;
    s.reserve(n * 2);
    for (size_t i = 0; i < n; ++i) { s.push_back(H[p[i] >> 4]); s.push_back(H[p[i] & 15]); }
    return s;
}
inline bool from_hex(const std::string& s, std::vector<uint8_t>* out) {
    auto nib = [](char c) -> int {
        if (c >= '0' && c <= '9') return c - '0';
        if (c >= 'a' && c <= 'f') return c - 'a' + 10;
        if (c >= 'A' && c <= 'F') return c - 'A' + 10;
        return -1;
    };
    if (s.size() % 2) return false;
    out->clear();
    for (size_t i = 0; i < s.size(); i += 2) {
        int a = nib(s[i]), b = nib(s[i + 1]);
        if (a < 0 || b < 0) return false;
        out->push_back((uint8_t)(a * 16 + b));
    }
    return true;
}

}  // namespace addrlearn
