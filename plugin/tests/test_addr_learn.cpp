// Host-side unit tests for plugin/src/addr_learn.hpp.
// Build + run:  g++ -std=c++17 -O2 -I plugin/src plugin/tests/test_addr_learn.cpp -o t && ./t
// Encodings below were produced by GNU as (Intel syntax) so they are real bytes.
#include "addr_learn.hpp"

#include <cstdio>
#include <random>

using namespace addrlearn;

static int g_fail = 0;
#define CHECK(cond) do { if (!(cond)) { std::printf("FAIL %s:%d  %s\n", __FILE__, __LINE__, #cond); ++g_fail; } } while (0)

struct Case {
    const char* asm_text;
    std::vector<uint8_t> bytes;
    bool ok;
    int len = 0, base = 0, index = 0, scale = 0; int64_t disp = 0; bool rip = false;
    int src = 0, width = 0; bool mov = false;
};

static void test_decoder() {
    const Case cases[] = {
        // The three instructions the plugin breaks on in the original build.
        {"mov [rdi+0x10], rcx", {0x48,0x89,0x4f,0x10}, true, 4, REG_RDI, NO_REG, 1, 0x10, false, REG_RCX, 8, true},
        {"mov [rsi+0x62c], edi", {0x89,0xbe,0x2c,0x06,0x00,0x00}, true, 6, REG_RSI, NO_REG, 1, 0x62c, false, REG_RDI, 4, true},
        {"mov [rbx+0x10], rcx", {0x48,0x89,0x4b,0x10}, true, 4, REG_RBX, NO_REG, 1, 0x10, false, REG_RCX, 8, true},
        {"mov [r12+r13*8+0x20], r9", {0x4f,0x89,0x4c,0xec,0x20}, true, 5, REG_R12, REG_R13, 8, 0x20, false, REG_R9, 8, true},
        {"mov [rip+0x12345], rax", {0x48,0x89,0x05,0x45,0x23,0x01,0x00}, true, 7, NO_REG, NO_REG, 1, 0x12345, true, REG_RAX, 8, true},
        {"mov qword [rsp+0x28], 0", {0x48,0xc7,0x44,0x24,0x28,0,0,0,0}, true, 9, REG_RSP, NO_REG, 1, 0x28, false, NO_REG, 8, false},
        {"mov dword [rbp-8], 0x1234", {0xc7,0x45,0xf8,0x34,0x12,0,0}, true, 7, REG_RBP, NO_REG, 1, -8, false, NO_REG, 4, false},
        {"add [rax], rdx", {0x48,0x01,0x10}, true, 3, REG_RAX, NO_REG, 1, 0, false, REG_RDX, 8, false},
        {"sub qword [r10+0x100], 5", {0x49,0x83,0xaa,0x00,0x01,0x00,0x00,0x05}, true, 8, REG_R10, NO_REG, 1, 0x100, false, NO_REG, 8, false},
        {"add dword [rcx+rdx*4], 0x1000", {0x81,0x04,0x91,0x00,0x10,0x00,0x00}, true, 7, REG_RCX, REG_RDX, 4, 0, false, NO_REG, 4, false},
        {"inc qword [r8]", {0x49,0xff,0x00}, true, 3, REG_R8, NO_REG, 1, 0, false, NO_REG, 8, false},
        {"mov [rax+rbx], cl", {0x88,0x0c,0x18}, true, 3, REG_RAX, REG_RBX, 1, 0, false, REG_RCX, 1, true},
        {"mov [rax], ah", {0x88,0x20}, true, 2, REG_RAX, NO_REG, 1, 0, false, NO_REG, 1, false},
        {"mov word [rdx+2], 7", {0x66,0xc7,0x42,0x02,0x07,0x00}, true, 6, REG_RDX, NO_REG, 1, 2, false, NO_REG, 2, false},
        {"movsd [rsp+0x40], xmm0", {0xf2,0x0f,0x11,0x44,0x24,0x40}, true, 6, REG_RSP, NO_REG, 1, 0x40, false, NO_REG, 8, false},
        {"movss [rdi+0x62c], xmm1", {0xf3,0x0f,0x11,0x8f,0x2c,0x06,0x00,0x00}, true, 8, REG_RDI, NO_REG, 1, 0x62c, false, NO_REG, 4, false},
        {"movups [rax+0x10], xmm2", {0x0f,0x11,0x50,0x10}, true, 4, REG_RAX, NO_REG, 1, 0x10, false, NO_REG, 16, false},
        {"movdqu [r14], xmm9", {0xf3,0x45,0x0f,0x7f,0x0e}, true, 5, REG_R14, NO_REG, 1, 0, false, NO_REG, 16, false},
        {"movq [rcx+8], xmm3", {0x66,0x0f,0xd6,0x59,0x08}, true, 5, REG_RCX, NO_REG, 1, 8, false, NO_REG, 8, false},
        {"vmovups [rdx+0x20], ymm1", {0xc5,0xfc,0x11,0x4a,0x20}, true, 5, REG_RDX, NO_REG, 1, 0x20, false, NO_REG, 32, false},
        {"vmovsd [r11+0x18], xmm4", {0xc4,0xc1,0x7b,0x11,0x63,0x18}, true, 6, REG_R11, NO_REG, 1, 0x18, false, NO_REG, 8, false},
        {"vmovdqu [rax], ymm8", {0xc5,0x7e,0x7f,0x00}, true, 4, REG_RAX, NO_REG, 1, 0, false, NO_REG, 32, false},
        {"lock xadd [rbx+0x10], rax", {0xf0,0x48,0x0f,0xc1,0x43,0x10}, true, 6, REG_RBX, NO_REG, 1, 0x10, false, REG_RAX, 8, false},
        {"mov [0x1000], eax", {0x89,0x04,0x25,0x00,0x10,0x00,0x00}, true, 7, NO_REG, NO_REG, 1, 0x1000, false, REG_RAX, 4, true},
        // Not stores — must be rejected.
        {"mov rcx, [rdi+0x10]", {0x48,0x8b,0x4f,0x10}, false},
        {"cmp qword [rdi+0x10], 0", {0x48,0x83,0x7f,0x10,0x00}, false},
        {"mov rax, rcx", {0x48,0x89,0xc8}, false},
        {"lea rax, [rdi+0x10]", {0x48,0x8d,0x47,0x10}, false},
        {"mov fs:[0x10], rax", {0x64,0x48,0x89,0x04,0x25,0x10,0x00,0x00,0x00}, false},
    };
    for (const Case& c : cases) {
        StoreInsn s;
        bool ok = decode_store(c.bytes.data(), c.bytes.size(), &s);
        if (ok != c.ok) { std::printf("FAIL decode ok mismatch: %s\n", c.asm_text); ++g_fail; continue; }
        if (!ok) continue;
        bool good = s.len == c.len && s.base == c.base && s.index == c.index &&
                    s.scale == c.scale && s.disp == c.disp && s.rip_rel == c.rip &&
                    s.src == c.src && s.width == c.width && s.mov_from_reg == c.mov;
        if (!good) {
            std::printf("FAIL %s: len=%d base=%d index=%d scale=%d disp=%lld rip=%d src=%d width=%d mov=%d\n",
                        c.asm_text, s.len, s.base, s.index, s.scale, (long long)s.disp,
                        s.rip_rel, s.src, s.width, s.mov_from_reg);
            ++g_fail;
        }
    }
}

static void test_effective_address_and_backwalk() {
    uint64_t regs[16] = {};
    regs[REG_RDI] = 0x200000000ULL;
    regs[REG_RCX] = 123456;

    // Code stream: some unrelated bytes, then "mov [rdi+0x10], rcx", then the
    // watchpoint reports next_ip just past it.
    std::vector<uint8_t> code = {0x90, 0x48, 0x8b, 0x07, 0x48, 0x89, 0x4f, 0x10};
    const uint64_t code_addr = 0x140001000ULL;
    uint64_t next_ip = code_addr + code.size();
    StoreInsn s;
    int L = find_store_ending_at(code.data(), code.size(), next_ip, regs,
                                 regs[REG_RDI] + 0x10, 8, &s);
    CHECK(L == 4);
    CHECK(s.base == REG_RDI && s.src == REG_RCX && s.disp == 0x10 && s.mov_from_reg);
    CHECK(effective_address(s, regs, next_ip - L) == regs[REG_RDI] + 0x10);

    // Wrong watch address → nothing found.
    CHECK(find_store_ending_at(code.data(), code.size(), next_ip, regs, 0x1234, 8, &s) == 0);

    // RIP-relative: mov [rip+0x100], rax at 0x140002000 writes 0x140002107.
    std::vector<uint8_t> rip = {0x48, 0x89, 0x05, 0x00, 0x01, 0x00, 0x00};
    uint64_t at = 0x140002000ULL;
    CHECK(find_store_ending_at(rip.data(), rip.size(), at + 7, regs, at + 7 + 0x100, 8, &s) == 7);
    CHECK(s.rip_rel);

    // XP: mov [rsi+0x62c], edi with a 4-byte watch.
    regs[REG_RSI] = 0x300000000ULL;
    std::vector<uint8_t> xp = {0xcc, 0xcc, 0x89, 0xbe, 0x2c, 0x06, 0x00, 0x00};
    CHECK(find_store_ending_at(xp.data(), xp.size(), 0x1000 + xp.size(), regs,
                               regs[REG_RSI] + 0x62c, 4, &s) == 6);
    CHECK(s.src == REG_RDI && s.width == 4);
}

// Simulate a game update: the function moves, call/jump displacements inside
// it change, and the rest of the binary is different.  The signature from the
// old build must still find the instruction; an unrelated region must not match.
static void test_signature_search() {
    std::mt19937 rng(1234);
    auto rand_bytes = [&](size_t n) {
        std::vector<uint8_t> v(n);
        for (auto& b : v) b = (uint8_t)(rng() & 0xFF);
        return v;
    };
    std::vector<uint8_t> func = rand_bytes(128);
    const size_t insn_off = 64;
    func[insn_off] = 0x48; func[insn_off + 1] = 0x89; func[insn_off + 2] = 0x4f; func[insn_off + 3] = 0x10;

    // New build: same function with ~15% of bytes changed in 4-byte runs (rel32
    // fields), placed at a different offset inside 4 MB of other code.
    std::vector<uint8_t> moved = func;
    for (int k = 0; k < 5; ++k) {
        size_t at = (rng() % 30) * 4;
        if (at <= insn_off + 4 && at + 4 > insn_off) continue;  // keep the instruction itself
        for (size_t j = 0; j < 4; ++j) moved[at + j] = (uint8_t)(rng() & 0xFF);
    }
    std::vector<uint8_t> text = rand_bytes(4 * 1024 * 1024);
    const size_t place = 2'345'678;
    std::copy(moved.begin(), moved.end(), text.begin() + place);
    // Decoys: the bare instruction bytes all over the place.
    for (int k = 0; k < 2000; ++k) {
        size_t at = rng() % (text.size() - 4);
        text[at] = 0x48; text[at + 1] = 0x89; text[at + 2] = 0x4f; text[at + 3] = 0x10;
    }
    SigMatch m = find_signature(text.data(), text.size(), func.data(), func.size(), insn_off);
    CHECK(m.pos == (int64_t)(place + insn_off));
    CHECK(sig_accepted(m));

    // A signature for code that does not exist in the new build must be rejected.
    std::vector<uint8_t> absent = rand_bytes(128);
    SigMatch n = find_signature(text.data(), text.size(), absent.data(), absent.size(), 64);
    CHECK(!sig_accepted(n));
}

static void test_tokens_and_hex() {
    uint64_t t = 0;
    CHECK(encode_scs_token("fresno", &t));
    // decode (same algorithm as the DLL's decode_scs_token)
    static const char CH[] = "\0" "0123456789abcdefghijklmnopqrstuvwxyz_";
    std::string d;
    for (uint64_t v = t; v; v /= 38) d.push_back(CH[v % 38]);
    CHECK(d == "fresno");
    CHECK(encode_scs_token("kansas_ci_mo", &t));
    CHECK(!encode_scs_token("thirteen_char", &t));
    CHECK(!encode_scs_token("Bad", &t));

    const char* nine = "123456789";
    CHECK(crc32_update(0, (const uint8_t*)nine, 9) == 0xCBF43926u);          // standard check value
    CHECK(crc32_update(crc32_update(0, (const uint8_t*)nine, 4), (const uint8_t*)nine + 4, 5) ==
          0xCBF43926u);                                                       // chaining

    std::vector<uint8_t> v;
    CHECK(from_hex(to_hex((const uint8_t*)"\x48\x89\x4f\x10", 4), &v));
    CHECK(v.size() == 4 && v[0] == 0x48 && v[3] == 0x10);
    CHECK(!from_hex("4G", &v));
}

int main() {
    test_decoder();
    test_effective_address_and_backwalk();
    test_signature_search();
    test_tokens_and_hex();
    if (g_fail) { std::printf("%d failure(s)\n", g_fail); return 1; }
    std::printf("all addr_learn tests passed\n");
    return 0;
}
