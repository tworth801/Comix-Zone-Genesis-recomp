// The recompiler.  No part of the game is in this program: the code below reads the player's ROM, follows its 68000 code
// from the reset vector and the addresses in entries.h, and writes x86-64 code for it into memory.
//
// Each 68000 instruction does what the interpreter does for it, in the same number of cycles, so that both run the same
// machine tick for tick (headless lockstep checks that).  Branches, DBcc and MOVEQ are written out in full; the others
// call the runtime's function for their opcode directly, without the interpreter's fetching and decoding.
//
//   rbx = the MD, r12 = where each address' code starts (0: none), r13 = the first byte of the code
#include "translate.h"
#include "game.h"
#include "entries.h"
#include <chrono>
#ifdef _WIN32
#include <windows.h>
#else
#include <sys/mman.h>
#endif

// ---- decoding: length and flow only ----
struct Form { uint16_t mask, match, modes; const char* ops; uint8_t flow, move; };
enum { NEXT, BRANCH, CALL, JUMP, END };
static const Form FORMS[] = {
#include "m68k_forms.inc"
};
struct Ins { uint32_t at; uint16_t op; uint8_t len, flow; bool fixed; uint32_t target; };
static int mode_bit(int ea) { static const int M[] = { 0x800, 0x400, 0x200, 0x100, 0x080, 0x040, 0x020 }, R[] = { 0x010, 0x008, 0x002, 0x001, 0x004, 0, 0, 0 }; return ea >> 3 < 7 ? M[ea >> 3] : R[ea & 7]; }
static uint16_t word(const std::vector<uint8_t>& r, uint32_t a) { return a + 1 < r.size() ? uint16_t(r[a] << 8 | r[a + 1]) : 0xFFFF; }
static Ins decode(const std::vector<uint8_t>& rom, uint32_t at) {
    static std::vector<int16_t> table;
    if (table.empty()) { table.assign(65536, -1);
        for (int op = 0; op < 65536; op++) for (size_t i = 0; i < std::size(FORMS); i++) { const Form& f = FORMS[i]; if ((op & f.mask) != f.match) continue;
            if (f.move && !(mode_bit((op >> 9 & 7) | (op >> 3 & 0x38)) & 0xBF8)) continue;
            if (!f.modes || mode_bit(op & 63) & f.modes) { table[op] = int16_t(i); break; } } }
    Ins n{ at, word(rom, at), 2, END, false, 0 }; if (table[n.op] < 0) return n; const Form& f = FORMS[table[n.op]]; n.flow = f.flow;
    auto ea = [&](int m, bool l) {
        const uint32_t a = at + n.len; if (m >> 3 == 5 || m >> 3 == 6) n.len += 2;
        else if (m == 0x38) { n.target = uint32_t(int32_t(int16_t(word(rom, a)))) & 0xFFFFFF; n.fixed = true; n.len += 2; }
        else if (m == 0x39) { n.target = (uint32_t(word(rom, a)) << 16 | word(rom, a + 2)) & 0xFFFFFF; n.fixed = true; n.len += 4; }
        else if (m == 0x3A) { n.target = (a + int16_t(word(rom, a))) & 0xFFFFFF; n.fixed = true; n.len += 2; }
        else if (m == 0x3B) n.len += 2; else if (m == 0x3C) n.len += l ? 4 : 2; };
    for (const char* o = f.ops; *o; o++) switch (*o) {
        case 'e': ea(n.op & 63, false); break; case 'E': ea(n.op & 63, true); break; case 'd': ea((n.op >> 9 & 7) | (n.op >> 3 & 0x38), false); break;
        case 'w': n.len += 2; break; case 'L': n.len += 4; break;
        case 'b': n.target = (at + 2 + int8_t(n.op)) & 0xFFFFFF; n.fixed = true; break;
        case 'r': n.target = (at + 2 + int16_t(word(rom, at + 2))) & 0xFFFFFF; n.fixed = true; n.len += 2; break; }
    if (n.flow == NEXT || n.flow == END) n.fixed = false;      // the address of an operand, not of code
    return n;
}
static std::vector<Ins> walk(const std::vector<uint8_t>& rom) {
    const uint32_t size = uint32_t(std::min<size_t>(rom.size(), 0x400000)); std::vector<uint8_t> seen(size); std::vector<uint32_t> todo; std::vector<Ins> out;
    for (uint32_t v = 4; v < 256; v += 4) todo.push_back((uint32_t(word(rom, v)) << 16 | word(rom, v + 2)) & 0xFFFFFF);
    for (uint32_t e : ENTRIES) todo.push_back(e);
    while (!todo.empty()) { const uint32_t a = todo.back(); todo.pop_back(); if (a >= size - 1 || a & 1 || seen[a]) continue;
        const Ins n = decode(rom, a); if (a + n.len > size) continue; seen[a] = 1; out.push_back(n);
        if (n.flow != JUMP && n.flow != END) todo.push_back(a + n.len); if (n.fixed) todo.push_back(n.target); }
    std::sort(out.begin(), out.end(), [](const Ins& x, const Ins& y) { return x.at < y.at; }); return out;
}
int translate_list(const std::vector<uint8_t>& rom, std::vector<std::pair<uint32_t, int>>& code) { code.clear(); for (auto& n : walk(rom)) code.push_back({ n.at, n.len }); return int(code.size()); }

// ---- what the written code calls ----
static inline bool leave(const MD& m) { const M68K& c = m.cpu; return m.t >= m.next || c.ipl > ((c.sr >> 8) & 7) || (c.ipl == 7 && c.nmi_pending) || c.stopped || c.halted || (c.sr & SR_T) || c.trace_pending; }
static inline void spend(MD& m) { m.t += uint64_t(m.cpu.cyc) * m.cpu_t; m.cpu.cyc = 0; }
// one instruction through the runtime's function for it; true: back to the runtime.  An address error stops here, so that
// no C++ exception ever has to pass through the written code
static int call_op(MD* m, M68KHandler op) {
    M68K& c = m->cpu;
    try { op(c); if (c.pc & 1) address_error(c, c.pc, true, true, prog_fc(c)); spend(*m); m->n_native++; }
    catch (const AddressError& e) { m68k_fault(c, e); spend(*m); return 1; }
    return leave(*m);
}
static int call_hook(MD* m, uint32_t at) { try { return game_code(*m, at); } catch (const AddressError& e) { m68k_fault(m->cpu, e); spend(*m); return HOOK_LEAVE; } }

// ---- writing x86-64 ----
struct Writer {
    uint8_t *base, *p, *end; bool full = false;
    void b(std::initializer_list<int> v) { if (p + v.size() > end) { full = true; return; } for (int x : v) *p++ = uint8_t(x); }
    void d(uint32_t v) { b({ int(v & 255), int(v >> 8 & 255), int(v >> 16 & 255), int(v >> 24) }); }
    void q(uint64_t v) { d(uint32_t(v)); d(uint32_t(v >> 32)); }
    void store32(int at, uint32_t v) { b({ 0xC7, 0x83 }); d(at); d(v); }                                     // mov dword [rbx+at], v
    void store16(int at, uint16_t v) { b({ 0x66, 0xC7, 0x83 }); d(at); b({ v & 255, v >> 8 }); }
    void call(const void* f) { b({ 0x48, 0xB8 }); q(uint64_t(f)); b({ 0xFF, 0xD0 }); }                        // mov rax, f; call rax
    uint8_t* jcc(int cc) { b({ 0x0F, 0x80 | cc }); d(0); return p; }
    uint8_t* jmp() { b({ 0xE9 }); d(0); return p; }
    void aim(uint8_t* from, const uint8_t* to) { if (full) return; const int32_t r = int32_t(to - from); std::memcpy(from - 4, &r, 4); }
};
enum { JB = 2, JAE = 3, JE = 4, JNE = 5 };
static uint8_t* memory; static size_t memory_size; static std::vector<uint32_t> starts; static MD* owner;
static void (*enter)(MD*, const uint32_t*, uint8_t*);

static void native_run(MD& m) { enter(&m, starts.data(), memory); }
static bool native_has(uint32_t pc) { return pc < starts.size() * 2 && !(pc & 1) && starts[pc >> 1]; }

bool translate(MD& m, Translation& info) {
    const auto t0 = std::chrono::steady_clock::now(); translate_off(m); const std::vector<Ins> code = walk(m.rom); memory_size = code.size() * 160 + 4096;
#ifdef _WIN32
    memory = (uint8_t*)VirtualAlloc(nullptr, memory_size, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
#else
    memory = (uint8_t*)mmap(nullptr, memory_size, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0); if (memory == MAP_FAILED) memory = nullptr;
#endif
    if (!memory) return false;
    starts.assign(m.rom.size() / 2, 0); Writer w{ memory, memory, memory + memory_size }; M68K& c = m.cpu;
    auto off = [&](const void* f) { return int((const uint8_t*)f - (const uint8_t*)&m); };
    const int PC = off(&c.pc), SR = off(&c.sr), CYC = off(&c.cyc), IR = off(&c.ir), IPC = off(&c.ipc), D0 = off(&c.d[0]), T = off(&m.t), DUE = off(&m.next), CPU_T_ = off(&m.cpu_t), COUNT = off(&m.n_native);

    // enter(md, starts, code): save registers, then go to where the PC points
    w.b({ 0x53, 0x41, 0x54, 0x41, 0x55, 0x48, 0x83, 0xEC, 0x20 });                                           // push rbx, r12, r13; sub rsp, 32
#ifdef _WIN32
    w.b({ 0x48, 0x89, 0xCB, 0x49, 0x89, 0xD4, 0x4D, 0x89, 0xC5 });                                           // rbx, r12, r13 = rcx, rdx, r8
#else
    w.b({ 0x48, 0x89, 0xFB, 0x49, 0x89, 0xF4, 0x49, 0x89, 0xD5 });                                           // ... = rdi, rsi, rdx
#endif
    const uint8_t* dispatch = w.p; w.b({ 0x8B, 0x83 }); w.d(PC); w.b({ 0x3D }); w.d(uint32_t(m.rom.size()));  // mov eax, pc; cmp eax, size
    uint8_t* o1 = w.jcc(JAE); w.b({ 0xA8, 1 }); uint8_t* o2 = w.jcc(JNE);                                    // outside the ROM, or odd
    w.b({ 0x41, 0x8B, 0x04, 0x44, 0x85, 0xC0 }); uint8_t* o3 = w.jcc(JE);                                    // mov eax, [r12+rax*2]; test eax, eax
    w.b({ 0x4C, 0x01, 0xE8, 0xFF, 0xE0 });                                                                   // add rax, r13; jmp rax
    const uint8_t* out = w.p; for (auto* o : { o1, o2, o3 }) w.aim(o, out); w.b({ 0x48, 0x83, 0xC4, 0x20, 0x41, 0x5D, 0x41, 0x5C, 0x5B, 0xC3 });
    w.b({ 0x90, 0x90, 0x90, 0x90 });

    struct Fix { uint8_t* from; uint32_t to; }; std::vector<Fix> fixes;
    auto go = [&](uint32_t to) { fixes.push_back({ w.jmp(), to }); };
    // spend CYCLES, count the instruction; then on to TO, unless something is due
    auto done = [&](int cycles, uint32_t to) {
        w.store32(PC, to); w.b({ 0x48, 0x69, 0x83 }); w.d(CPU_T_); w.d(cycles);                              // imul rax, [cpu_t], cycles
        w.b({ 0x48, 0xFF, 0x83 }); w.d(COUNT); w.b({ 0x48, 0x03, 0x83 }); w.d(T); w.b({ 0x48, 0x89, 0x83 }); w.d(T);   // inc count; add rax, t; mov t, rax
        w.b({ 0x48, 0x3B, 0x83 }); w.d(DUE); w.aim(w.jcc(JAE), out); go(to); };
    auto begin = [&](const Ins& n) { w.store32(IPC, n.at); w.store16(IR, n.op); };
    auto test_cond = [&](int cc) {                       // the flags are the low 4 bits of SR: look the condition up in 16 bits
        uint32_t set = 0; for (int f = 0; f < 16; f++) { M68K x; x.sr = uint16_t(f); if (cond(x, cc)) set |= 1u << f; }
        w.b({ 0x8B, 0x83 }); w.d(SR); w.b({ 0x83, 0xE0, 15, 0xB9 }); w.d(set); w.b({ 0x0F, 0xA3, 0xC1 }); }; // mov eax, sr; and eax, 15; mov ecx, set; bt ecx, eax (carry: true)
    for (const Ins& n : code) {
        starts[n.at >> 1] = uint32_t(w.p - memory); const uint32_t next = n.at + n.len; const int cc = n.op >> 8 & 15;
        if (game_hooked(n.at)) {
#ifdef _WIN32
            w.b({ 0x48, 0x89, 0xD9, 0xBA });                                                                 // mov rcx, rbx; mov edx, at
#else
            w.b({ 0x48, 0x89, 0xDF, 0xBE });
#endif
            w.d(n.at); w.call((void*)call_hook); w.b({ 0x83, 0xF8, 1 }); w.aim(w.jcc(JE), dispatch); w.aim(w.jcc(7), out);   // 0: go on, 1: the PC moved, 2: leave
        }
        if (n.op >> 12 == 7 && n.flow == NEXT) {         // MOVEQ
            const uint32_t v = uint32_t(int32_t(int8_t(n.op))); begin(n); w.store32(D0 + (n.op >> 9 & 7) * 4, v);
            w.b({ 0x66, 0x83, 0xA3 }); w.d(SR); w.b({ 0xF0 }); if (const int f = v ? v >> 31 ? SR_N : 0 : SR_Z) { w.b({ 0x66, 0x83, 0x8B }); w.d(SR); w.b({ f }); }   // and sr, ~15; or sr, flags
            done(4, next); continue; }
        if (n.op >> 12 == 6 && cc != 1 && !(n.target & 1)) {   // BRA, Bcc
            const bool wide = !(n.op & 255); begin(n); if (!cc) { done(10, n.target); continue; }
            test_cond(cc); uint8_t* no = w.jcc(JAE); done(10, n.target); w.aim(no, w.p); done(wide ? 12 : 8, next); continue; }
        if ((n.op & 0xF0F8) == 0x50C8 && !(n.target & 1)) {    // DBcc
            begin(n); uint8_t* no = nullptr; if (cc != 1) { test_cond(cc); no = w.jcc(JAE); done(12, next); w.aim(no, w.p); }
            w.b({ 0x66, 0xFF, 0x8B }); w.d(D0 + (n.op & 7) * 4); w.b({ 0x66, 0x83, 0xBB }); w.d(D0 + (n.op & 7) * 4); w.b({ 0xFF });   // dec word [dn]; cmp word [dn], -1
            uint8_t* end = w.jcc(JE); done(10, n.target); w.aim(end, w.p); done(14, next); continue; }
        begin(n); w.store32(PC, n.at + 2); w.store32(CYC, 4);
#ifdef _WIN32
        w.b({ 0x48, 0x89, 0xD9, 0x48, 0xBA });                                                               // mov rcx, rbx; mov rdx, handler
#else
        w.b({ 0x48, 0x89, 0xDF, 0x48, 0xBE });
#endif
        w.q(uint64_t(m68k_op[n.op])); w.call((void*)call_op); w.b({ 0x85, 0xC0 }); w.aim(w.jcc(JNE), out);
        if (n.flow == JUMP && n.fixed) { go(n.target); continue; }
        if (n.flow == END || n.flow == JUMP || n.flow == CALL) { w.aim(w.jmp(), dispatch); continue; }
        w.b({ 0x81, 0xBB }); w.d(PC); w.d(next); w.aim(w.jcc(JNE), dispatch); go(next);                      // an exception may have moved the PC
    }
    for (auto& f : fixes) w.aim(f.from, f.to < m.rom.size() && !(f.to & 1) && starts[f.to >> 1] ? memory + starts[f.to >> 1] : out);
    if (w.full) { translate_off(m); return false; }
#ifdef _WIN32
    DWORD was; const bool ok = VirtualProtect(memory, memory_size, PAGE_EXECUTE_READ, &was) && FlushInstructionCache(GetCurrentProcess(), memory, memory_size);
#else
    const bool ok = !mprotect(memory, memory_size, PROT_READ | PROT_EXEC);
#endif
    if (!ok) { translate_off(m); return false; }
    enter = (decltype(enter))(void*)memory; owner = &m; m.native_run = native_run; m.native_has = native_has;
    info = { int(code.size()), int(w.p - memory), std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count() }; return true;
}
void translate_off(MD& m) {
    m.native_run = nullptr; m.native_has = nullptr; starts.clear(); owner = nullptr; if (!memory) return;
#ifdef _WIN32
    VirtualFree(memory, 0, MEM_RELEASE);
#else
    munmap(memory, memory_size);
#endif
    memory = nullptr;
}
