// The native loop: the game's 68000 code as translated machine code (port/recomp), slice by
// slice, as Musashi's m68k_execute would run it. Carried over from the Castle of Illusion port
// (its main.cpp, docs/native.md there) without its ROM variants, translating ahead or harness.
//
// Each scanline's slice: an interrupt due at its start taken first (as Musashi takes one), then
// translated code, entered again wherever it stops, until the slice's cycles are used. Musashi
// runs only where translated code can't go on (code not translated, a computed jump to a target
// it doesn't know): it gets the rest of the slice, and its instruction hook (musashi_conf.h)
// brings translated code back at the next instruction it can run. Between slices the CPU lives
// here (g_ns); Musashi's registers are written back only when it has to run.

#include "native.h"

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <set>

#include "jit.h"
#include "native_rt.h"
#include "program.h"
#include "recomp_lists.h"
#include "x64.h"
#include "arm64.h"

extern "C" {
int genesis_int_ack(int level);                     // main.cpp
unsigned int* coi_m68k_registers(void);             // musashi_regs.c
unsigned int* coi_m68k_usp(void);
void coi_m68k_clear_nmi(void);
int coi_m68k_halted(void);
void coi_m68k_reset_state(void);
int coi_m68k_stopped(void);
void coi_m68k_set_stopped(int stopped);
unsigned int coi_m68k_state_save(unsigned int* out);
void coi_m68k_state_load(const unsigned int* in);
extern const uint8_t coi_exception_cycles_68000[256];   // recomp/cycles68000.c
}

namespace native {

bool live = false;
bool strict = std::getenv("BHB_NATIVE_STRICT") && std::atoi(std::getenv("BHB_NATIVE_STRICT"));
int frame = 0;

namespace {

#if defined(__aarch64__) || defined(_M_ARM64)
constexpr bool kArm64 = true;
#else
constexpr bool kArm64 = false;
#endif

const CoiNativeCode* g_code = nullptr;
size_t g_rom_size = 0;
std::vector<CoiNativeFn> g_at;                      // per ROM word: a function that resumes there
int64_t g_cycles = 0;                               // run by translated code
int64_t g_fallbacks = 0;                            // slices finished by Musashi
int64_t g_interrupts = 0, g_exceptions = 0;
std::map<uint32_t, int64_t> g_interpreted;          // where translated code handed over, how often
std::map<std::pair<std::string, uint32_t>, int64_t> g_allowed;     // (strict) handovers allowed
uint32_t g_skip = ~0u;                              // the hook hands this PC to Musashi at once
const CoiCpu* g_running = nullptr;

// The CPU between slices while the native loop runs: translated code's registers and the PC.
// While `ours` is set, Musashi's copy is stale.
struct NativeState {
    CoiCpu cpu{};
    uint32_t pc = 0;
    bool ours = false;
};
NativeState g_ns;
int g_reset_cycles = 0;                             // eaten at the next slice's start, as m68k_execute

unsigned exception_cycles(unsigned vector) { return coi_exception_cycles_68000[vector & 0xFF]; }

// Musashi's registers into ours.
void take()
{
    if (g_ns.ours)
        return;
    const unsigned int* dar = coi_m68k_registers();
    std::memcpy(g_ns.cpu.d, dar, sizeof(g_ns.cpu.d));
    std::memcpy(g_ns.cpu.a, dar + 8, sizeof(g_ns.cpu.a));
    g_ns.cpu.usp = *coi_m68k_usp();
    const uint32_t sr = m68k_get_reg(nullptr, M68K_REG_SR);
    rt_set_ccr(&g_ns.cpu, sr & 0x1F);
    g_ns.cpu.sr_high = uint16_t(sr >> 8);
    g_ns.pc = m68k_get_reg(nullptr, M68K_REG_PC);
    g_ns.cpu.stopped = uint8_t(coi_m68k_stopped());
    g_ns.ours = true;
}

// Ours into Musashi's (the SR first: it may swap Musashi's stack pointers).
void sync()
{
    if (!g_ns.ours)
        return;
    m68k_set_reg(M68K_REG_SR, (uint32_t(g_ns.cpu.sr_high) << 8) | rt_ccr(&g_ns.cpu));
    unsigned int* dar = coi_m68k_registers();
    std::memcpy(dar, g_ns.cpu.d, sizeof(g_ns.cpu.d));
    std::memcpy(dar + 8, g_ns.cpu.a, sizeof(g_ns.cpu.a));
    *coi_m68k_usp() = g_ns.cpu.usp;
    m68k_set_reg(M68K_REG_PC, g_ns.pc);
    m68k_set_reg(M68K_REG_PPC, g_ns.pc);
    coi_m68k_set_stopped(g_ns.cpu.stopped);
    g_ns.ours = false;
}

// The interpreter is about to run the instruction at `pc`: in strict mode, allowed only for a
// computed jsr/jmp to a target the translation doesn't know; anything else stops the run.
void strict_check(uint32_t pc, const char* why, const CoiCpu* cpu)
{
    if (!strict)
        return;
    const uint32_t a = pc & 0xFFFFFF;
    const uint16_t op = uint16_t(m68k_read_memory_16(a));
    if (!why[0] && cpu) {
        const int ea = op & 0x3F, mode = ea >> 3;
        if (((op & 0xFFC0) == 0x4E80 || (op & 0xFFC0) == 0x4EC0) && (mode == 2 || mode == 5 || mode == 6 || ea == 0x3B)) {
            g_allowed[{"computed jsr/jmp to a target not translated", a}]++;
            return;
        }
        why = "an instruction translated code stopped at";
    }
    std::fflush(stdout);
    std::fprintf(stderr, "native strict: frame %d: the interpreter ran $%06X (opcode $%04X): %s\n", frame, pc, op, why);
    std::fflush(stderr);
    std::_Exit(3);
}

void tables()
{
    if (!g_at.empty())
        return;
    g_at.assign(g_rom_size / 2 + 1, nullptr);
    for (int i = 0; i < g_code->resume_count; i++)
        if (g_code->resume[i].address / 2 < g_at.size())
            g_at[g_code->resume[i].address / 2] = g_code->resume[i].fn;
}

CoiNativeFn lookup(uint32_t a) { return a / 2 < g_at.size() && !(a & 1) ? g_at[a / 2] : nullptr; }

// Runs translated code on `cpu` from `pc`, chaining until the budget is spent or it reaches code
// it can't run: the cycles used, with `next` where it stopped, or -1 if it can't start here.
int run(CoiCpu& cpu, uint32_t pc, int cycles_left, uint32_t& next)
{
    tables();
    // The PC's top byte (the vector number, in this game's interrupt handlers) rides along in
    // pc_hi, as Musashi keeps it; the code is looked up by the low 24 bits.
    CoiNativeFn fn = lookup(pc & 0xFFFFFF);
    if (!fn) {
        g_interpreted[pc]++;
        strict_check(pc, "not translated", &cpu);
        return -1;
    }
    if (cpu.stopped)
        return -1;
    cpu.cycles = 0;
    cpu.cycle_limit = cycles_left;
    cpu.fail = cpu.missing = 0;
    cpu.jump = 0;
    cpu.pc_hi = pc & 0xFF000000;
    g_running = &cpu;
    next = pc;
    for (;;) {
        const uint32_t r = g_code->run(&cpu, fn, next & 0xFFFFFF);
        if (cpu.fail) {
            next = (cpu.fail & 0xFFFFFF) | cpu.pc_hi;
            break;
        }
        next = r;                                   // all 32 bits, as the PC holds them
        cpu.pc_hi = next & 0xFF000000;
        if (cpu.cycles >= cycles_left || !(fn = lookup(next & 0xFFFFFF)))
            break;
    }
    g_running = nullptr;
    if (next == pc && cpu.cycles == 0) {
        g_interpreted[pc]++;
        strict_check(pc, cpu.missing ? "a call to code not translated" : "", &cpu);
        return -1;
    }
    g_cycles += cpu.cycles;
    return int(cpu.cycles);
}

// An interrupt due at a slice's start, taken as m68k_execute would: the cycles it used.
int slice_interrupt()
{
    CoiCpu& cpu = g_ns.cpu;
    if (coi_native_irq_level() <= (cpu.sr_high & 7u))
        return 0;
    cpu.cycles = 0;
    g_ns.pc = coi_native_interrupt(&cpu, g_ns.pc);
    g_cycles += cpu.cycles;
    return int(cpu.cycles);
}

}  // namespace

bool init(const std::vector<uint8_t>& rom, std::string* error, int variant)
{
    static std::map<int, const CoiNativeCode*> translated;    // each variant's, kept for switching back
    if (const auto found = translated.find(variant); found != translated.end()) {
        g_code = found->second;
        g_at.clear();                               // (tables() rebuilds them from g_code)
        recomp::jit::select(g_code);
        return true;
    }
    const auto t0 = std::chrono::steady_clock::now();
    try {
        recomp::use_opcode_table(m68ki_cycles[0]);
        recomp::Config config;
        recomp::read_config(kRecompConfig, "config/recomp.txt", config);
        recomp::read_config(kRecompSites, "config/recomp_sites.txt", config);
        const recomp::Rom r{rom};
        recomp::Program program(r, config);
        program.add_all(recomp::read_function_list(kRecompFunctions), nullptr);
        g_code = kArm64 ? recomp::translate_arm64(program, false, error) : recomp::translate_x64(program, false, error);
        if (!g_code)
            return false;
        translated[variant] = g_code;
        g_at.clear();
        recomp::jit::select(g_code);
        g_rom_size = rom.size();
        const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
        std::printf("jit: %zu functions, %d instructions translated in %.0f ms", program.functions().size(),
                    g_code->resume_count, ms);
        if (!program.failed().empty())
            std::printf("; %zu left out", program.failed().size());
        std::printf("\n");
        if (const char* path = std::getenv("BHB_JIT_LIST"))
            if (FILE* f = std::fopen(path, "w")) {
                for (int i = 0; i < g_code->resume_count; i++)
                    std::fprintf(f, "%06X\n", g_code->resume[i].address);
                for (const auto& [address, why] : program.failed())
                    std::fprintf(f, "# left out: %06X %s\n", address, why.c_str());
                for (uint32_t address : program.unresolved())
                    std::fprintf(f, "# computed jump or call with no known targets: %06X\n", address);
                std::fclose(f);
            }
        live = true;
        return true;
    } catch (const std::exception& ex) {
        if (error)
            *error = ex.what();
        return false;
    }
}

int cpu_execute(int cycles)
{
    if (const int rc = g_reset_cycles) {            // as m68k_execute: not counted as used
        g_reset_cycles = 0;
        cycles -= rc;
        if (cycles <= 0)
            return rc;
    }
    if (!live || coi_m68k_halted()) {
        sync();
        if (live) {
            g_fallbacks++;
            strict_check(m68k_get_reg(nullptr, M68K_REG_PC), "Musashi halted", nullptr);
        }
        return m68k_execute(cycles);
    }
    take();
    int used = slice_interrupt();
    if (g_ns.cpu.stopped)                           // waiting at a stop: the slice goes by
        return cycles;
    do {
        uint32_t next = 0;
        const int r = run(g_ns.cpu, g_ns.pc, cycles - used > 0 ? cycles - used : 1, next);
        if (r < 0) {
            g_fallbacks++;
            g_skip = g_ns.pc;
            sync();
            return used + m68k_execute(cycles - used);
        }
        g_ns.pc = next;
        used += r;
    } while (used < cycles);
    return used;
}

constexpr uint32_t kMusashiWords = 48;              // (musashi_regs.c: COI_M68K_STATE_FIELDS)

void save_cpu(StateWriter& w)
{
    sync();                                         // (translated code takes them back next slice)
    unsigned int words[kMusashiWords];
    const uint32_t n = coi_m68k_state_save(words);
    w.put(n);
    for (uint32_t i = 0; i < n; i++)
        w.put<uint32_t>(words[i]);
    w.put<int32_t>(g_reset_cycles);
}

bool load_cpu(StateReader& r)
{
    if (r.get<uint32_t>() != kMusashiWords)
        return false;
    unsigned int words[kMusashiWords];
    for (unsigned int& v : words)
        v = r.get<uint32_t>();
    const int32_t reset_cycles = r.get<int32_t>();
    if (!r.ok())
        return false;
    coi_m68k_state_load(words);
    g_ns.ours = false;
    g_skip = ~0u;
    g_reset_cycles = reset_cycles;
    return true;
}

void cpu_reset()
{
    if (!live) {
        m68k_pulse_reset();
        g_ns.ours = false;
        return;
    }
    take();
    CoiCpu& cpu = g_ns.cpu;
    if (!(cpu.sr_high & 0x20))
        cpu.usp = cpu.a[7];
    cpu.sr_high = 0x27;
    cpu.a[7] = m68k_read_memory_32(0);
    g_ns.pc = m68k_read_memory_32(4);
    g_reset_cycles = int(exception_cycles(0));
    coi_m68k_reset_state();
}

uint32_t cpu_reg(m68k_register_t r)
{
    if (!g_ns.ours)
        return m68k_get_reg(nullptr, r);
    if (r >= M68K_REG_D0 && r <= M68K_REG_D7) return g_ns.cpu.d[r - M68K_REG_D0];
    if (r >= M68K_REG_A0 && r <= M68K_REG_A7) return g_ns.cpu.a[r - M68K_REG_A0];
    if (r == M68K_REG_PC || r == M68K_REG_PPC) return g_ns.pc;
    if (r == M68K_REG_SR) return (uint32_t(g_ns.cpu.sr_high) << 8) | rt_ccr(&g_ns.cpu);
    if (r == M68K_REG_USP) return g_ns.cpu.sr_high & 0x20 ? g_ns.cpu.usp : g_ns.cpu.a[7];
    sync();
    return m68k_get_reg(nullptr, r);
}

uint32_t current_pc()
{
    return g_running ? g_running->pc : cpu_reg(M68K_REG_PPC);
}

void report()
{
    if (!g_code)
        return;
    std::printf("native: %lld cycles translated; %lld slices handed to Musashi; interrupts taken %lld, "
                "other exceptions %lld\n", (long long)g_cycles, (long long)g_fallbacks, (long long)g_interrupts,
                (long long)g_exceptions);
    int shown = 0;
    for (const auto& [pc, n] : g_interpreted)
        if (shown++ < 12)
            std::printf("  handed over %lld times at $%06X\n", (long long)n, pc);
    if (strict)
        for (const auto& [k, n] : g_allowed)
            std::printf("  strict: allowed %lld times at $%06X: %s\n", (long long)n, k.second, k.first.c_str());
}

}  // namespace native

// --- What translated code calls (native_rt.h) ------------------------------------------------

int coi_native_tracing = 0;
extern "C" void coi_native_trace(const CoiCpu*, uint32_t) {}

// Takes the interrupt waiting, as Musashi's m68ki_exception_interrupt (68000) does: acknowledged
// (autovectored), the PC and SR pushed, trace off, supervisor, the mask at the level, the
// exception's cycles. `pc` is the address it returns to; returns the handler's.
extern "C" uint32_t coi_native_interrupt(CoiCpu* c, uint32_t pc)
{
    unsigned int level = coi_native_irq_level();
    if (level == 8) {
        coi_m68k_clear_nmi();
        level = 7;
    }
    int vector = genesis_int_ack(int(level));
    if (vector == int(M68K_INT_ACK_AUTOVECTOR))
        vector = 24 + int(level);
    else if (vector == int(M68K_INT_ACK_SPURIOUS))
        vector = 24;
    else if (vector > 255)
        return pc;
    const uint32_t sr = (uint32_t(c->sr_high) << 8) | rt_ccr(c);
    rt_set_sr(c, sr | 0x2000);
    c->sr_high = uint16_t(0x20 | level);
    uint32_t handler = m68k_read_memory_32(uint32_t(vector) << 2);
    if (handler == 0)
        handler = m68k_read_memory_32(15 << 2);
    c->a[7] -= 4;
    m68k_write_memory_32(c->a[7] & 0xFFFFFF, pc);
    c->a[7] -= 2;
    m68k_write_memory_16(c->a[7] & 0xFFFFFF, sr);
    c->cycles += native::exception_cycles(unsigned(vector));
    c->stopped = 0;
    native::g_interrupts++;
    return handler;
}

// The other exceptions, as Musashi's 68000 takes them: returns the handler's address; the whole
// instruction costs the exception's cycles.
extern "C" uint32_t coi_native_exception(CoiCpu* c, uint32_t vector, uint32_t pc, uint32_t opcode)
{
    const uint32_t sr = (uint32_t(c->sr_high) << 8) | rt_ccr(c);
    rt_set_sr(c, sr | 0x2000);
    c->sr_high = uint16_t((c->sr_high & 0x07) | 0x20);
    c->a[7] -= 4;
    m68k_write_memory_32(c->a[7] & 0xFFFFFF, pc);
    c->a[7] -= 2;
    m68k_write_memory_16(c->a[7] & 0xFFFFFF, sr);
    const uint32_t handler = m68k_read_memory_32(vector << 2);
    c->cycles += int64_t(native::exception_cycles(vector)) - m68ki_cycles[0][opcode & 0xFFFF];
    native::g_exceptions++;
    return handler;
}

// stop #sr, as Musashi's (see the Castle of Illusion port's notes).
extern "C" uint32_t coi_native_stop(CoiCpu* c, uint32_t sr, uint32_t next)
{
    rt_set_sr(c, sr);
    c->stopped = 1;
    uint32_t pc = next;
    if (((sr >> 8) & 7) < coi_native_irq_level())
        pc = coi_native_interrupt(c, next);
    if (c->cycle_limit) {
        const int64_t own = m68ki_cycles[0][0x4E72];
        int64_t left = c->cycle_limit - (c->cycles - own);
        left = left >= own ? own : left % own;
        c->cycles = c->cycle_limit - (left - own);
    }
    return pc;
}

// Musashi running (a slice it was handed): its instruction hook calls this before each
// instruction; translated code runs from there on Musashi's registers and hands back the cycles
// it used, or -1 for Musashi to run the instruction.
extern "C" int coi_native_enter(unsigned int pc, int cycles_left)
{
    if (!native::live)
        return -1;
    if (pc == native::g_skip) {
        native::g_skip = ~0u;
        return -1;
    }
    static unsigned int* const dar = coi_m68k_registers();
    const uint32_t sr = m68k_get_reg(nullptr, M68K_REG_SR);
    CoiCpu cpu{};
    std::memcpy(cpu.d, dar, sizeof(cpu.d));
    std::memcpy(cpu.a, dar + 8, sizeof(cpu.a));
    cpu.usp = *coi_m68k_usp();
    rt_set_ccr(&cpu, sr & 0x1F);
    cpu.sr_high = uint16_t(sr >> 8);
    uint32_t next = pc;
    const int ran = native::run(cpu, pc, cycles_left, next);
    if (ran < 0)
        return -1;
    if (cpu.stopped)
        coi_m68k_set_stopped(1);
    m68k_set_reg(M68K_REG_SR, (uint32_t(cpu.sr_high) << 8) | rt_ccr(&cpu));
    std::memcpy(dar, cpu.d, sizeof(cpu.d));
    std::memcpy(dar + 8, cpu.a, sizeof(cpu.a));
    *coi_m68k_usp() = cpu.usp;
    m68k_set_reg(M68K_REG_PC, next);
    return int(cpu.cycles);
}
