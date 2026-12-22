// Bio-Hazard Battle port.
//
// Boots the cartridge on Musashi (68000), the VDP renderer, the Z80 and the YM2612/PSG from
// the Castle of Illusion port. With no --frames it opens a window to play in (src/window.cpp);
// with --frames N it runs N frames with no window, for checking the core: pictures (--capture),
// sound (--wav), per-frame hashes (--state-hash), scripted presses (--press), RAM watches and a
// log of every instruction address run (--coverage).
// The 68000 code runs translated (src/native.cpp, port/recomp) unless --no-native is given.

#include <algorithm>
#include <cstdint>
#include <climits>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <functional>
#include <filesystem>
#include <fstream>
#include <map>
#include <set>
#include <string>
#include <utility>
#include <vector>

extern "C" {
#include "m68k.h"
}

#include "bus.h"
#include "version.h"
#include "native.h"
#include "sound.h"
#include "cheats.h"
#include "display.h"
#include "frame_timing.h"
#ifdef __ANDROID__
#include "android_pacing.h"
#endif
#include "gpu_vdp.h"
#include "lights.h"
#include "power_star.h"
#include "ships.h"
#include "smooth_enemies.h"
#include "smooth_scroll.h"
#include "stages.h"
#include "state_io.h"
#include "vdp.h"
#include "window.h"
#ifdef __ANDROID__
#include "android_rom.h"
#include <android/log.h>
#include <thread>
#include <unistd.h>
#endif

#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>                   // (the entry point of a Windows GUI program: see show_console)
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#undef near                                    // (old macros of windows.h's, names used below)
#undef far
#endif

namespace fs = std::filesystem;

namespace {

constexpr int kLines = 262;                         // NTSC
constexpr int kCyclesPerLine = 488;                 // 7.67 MHz / 59.92 Hz / 262 lines
constexpr double kZ80CyclesPerLine = Sound::kZ80Clock / 59.92 / kLines;
constexpr char kRomSha1[] = "dca9d505302ce9ff1f98c4da95505139c7d3cafc";
constexpr size_t kRomSize = 0x100000;

Bus g_bus;
Vdp g_vdp(g_bus);
Sound g_sound(g_bus);
int g_irq_pending = 0;                              // bit n = interrupt level n pending
std::vector<int16_t> g_audio;
std::vector<uint8_t> g_seen;                        // --coverage: one flag per ROM byte (instruction starts)

void update_irq()
{
    int level = 0;
    for (int l = 7; l > 0; l--)
        if (g_irq_pending & (1 << l)) {
            level = l;
            break;
        }
    m68k_set_irq(level);
}

void raise_irq(int level)
{
    g_irq_pending |= 1 << level;
    update_irq();
}

// ---------------------------------------------------------------------------
// SHA-1, for the ROM check
// ---------------------------------------------------------------------------

std::string sha1_hex(const std::vector<uint8_t>& data)
{
    uint32_t h[5] = {0x67452301, 0xEFCDAB89, 0x98BADCFE, 0x10325476, 0xC3D2E1F0};
    std::vector<uint8_t> m(data);
    const uint64_t bits = (uint64_t)data.size() * 8;
    m.push_back(0x80);
    while (m.size() % 64 != 56)
        m.push_back(0);
    for (int i = 7; i >= 0; i--)
        m.push_back((uint8_t)(bits >> (i * 8)));
    auto rol = [](uint32_t v, int n) { return (v << n) | (v >> (32 - n)); };
    for (size_t off = 0; off < m.size(); off += 64) {
        uint32_t w[80];
        for (int i = 0; i < 16; i++)
            w[i] = m[off + i * 4] << 24 | m[off + i * 4 + 1] << 16 | m[off + i * 4 + 2] << 8 | m[off + i * 4 + 3];
        for (int i = 16; i < 80; i++)
            w[i] = rol(w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16], 1);
        uint32_t a = h[0], b = h[1], c = h[2], d = h[3], e = h[4];
        for (int i = 0; i < 80; i++) {
            uint32_t f, k;
            if (i < 20) f = (b & c) | (~b & d), k = 0x5A827999;
            else if (i < 40) f = b ^ c ^ d, k = 0x6ED9EBA1;
            else if (i < 60) f = (b & c) | (b & d) | (c & d), k = 0x8F1BBCDC;
            else f = b ^ c ^ d, k = 0xCA62C1D6;
            uint32_t t = rol(a, 5) + f + e + k + w[i];
            e = d, d = c, c = rol(b, 30), b = a, a = t;
        }
        h[0] += a, h[1] += b, h[2] += c, h[3] += d, h[4] += e;
    }
    char out[41];
    for (int i = 0; i < 5; i++)
        std::snprintf(out + i * 8, 9, "%08x", h[i]);
    return out;
}

// ---------------------------------------------------------------------------
// Output files
// ---------------------------------------------------------------------------

void write_bmp(const std::string& path, const std::vector<uint32_t>& pixels, int width, int height)
{
    std::ofstream f(path, std::ios::binary);
    const int row = width * 3 + (4 - width * 3 % 4) % 4;
    const uint32_t size = 54 + row * height;
    auto put32 = [&](uint32_t v) { f.write(reinterpret_cast<const char*>(&v), 4); };
    auto put16 = [&](uint16_t v) { f.write(reinterpret_cast<const char*>(&v), 2); };
    f.write("BM", 2);
    put32(size), put32(0), put32(54), put32(40), put32(width), put32(height);
    put16(1), put16(24), put32(0), put32(row * height), put32(2835), put32(2835), put32(0), put32(0);
    std::vector<uint8_t> line(row, 0);
    for (int y = height - 1; y >= 0; y--) {
        for (int x = 0; x < width; x++) {
            const uint32_t p = pixels[y * width + x];
            line[x * 3] = p & 0xFF, line[x * 3 + 1] = (p >> 8) & 0xFF, line[x * 3 + 2] = (p >> 16) & 0xFF;
        }
        f.write(reinterpret_cast<const char*>(line.data()), row);
    }
}

void write_wav(const std::string& path, const std::vector<int16_t>& samples, int rate, int channels = 2)
{
    std::ofstream f(path, std::ios::binary);
    auto put32 = [&](uint32_t v) { f.write(reinterpret_cast<const char*>(&v), 4); };
    auto put16 = [&](uint16_t v) { f.write(reinterpret_cast<const char*>(&v), 2); };
    const uint32_t bytes = (uint32_t)samples.size() * 2;
    f.write("RIFF", 4), put32(36 + bytes), f.write("WAVEfmt ", 8);
    put32(16), put16(1), put16((uint16_t)channels), put32(rate), put32(rate * channels * 2), put16((uint16_t)(channels * 2)), put16(16);
    f.write("data", 4), put32(bytes);
    f.write(reinterpret_cast<const char*>(samples.data()), bytes);
}

uint64_t fnv(uint64_t h, const void* p, size_t n)
{
    const uint8_t* b = static_cast<const uint8_t*>(p);
    for (size_t i = 0; i < n; i++)
        h = (h ^ b[i]) * 0x100000001B3ull;
    return h;
}

// The machine's state between frames: 68000 registers, RAM, Z80 RAM, VDP memory and registers.
uint64_t state_hash()
{
    uint64_t h = 0xCBF29CE484222325ull;
    for (int r = M68K_REG_D0; r <= M68K_REG_SR; r++) {
        uint32_t v = native::cpu_reg((m68k_register_t)r);
        h = fnv(h, &v, 4);
    }
    h = fnv(h, g_bus.ram, sizeof(g_bus.ram));
    h = fnv(h, g_bus.z80_ram, sizeof(g_bus.z80_ram));
    h = fnv(h, g_vdp.vram, sizeof(g_vdp.vram));
    h = fnv(h, g_vdp.cram, sizeof(g_vdp.cram));
    h = fnv(h, g_vdp.vsram, sizeof(g_vdp.vsram));
    h = fnv(h, g_vdp.reg, sizeof(g_vdp.reg));
    return h;
}

// ---------------------------------------------------------------------------
// Save states
// ---------------------------------------------------------------------------
// Taken between frames: the 68000 (native.cpp), the interrupt lines, the bus (RAM, the Z80's
// RAM, the I/O ports), the VDP, and the Z80, YM2612 and PSG (Sound). The file: "BHBSTATE", the
// format version, a hash of the ROM, the frame and the time it was saved, then each part as a
// tagged section with its size. A state from another ROM or format, or damaged, is refused
// with a message, and nothing changes.
constexpr char kStateMagic[8] = {'B', 'H', 'B', 'S', 'T', 'A', 'T', 'E'};
constexpr uint32_t kStateVersion = 1;

uint64_t rom_hash()
{
    static const uint64_t hash = fnv(0xCBF29CE484222325ull, g_bus.rom.data(), g_bus.rom.size());
    return hash;
}

void section(StateWriter& w, const char (&tag)[5], const std::function<void(StateWriter&)>& save)
{
    StateWriter part;
    save(part);
    w.bytes(tag, 4);
    w.put<uint32_t>(uint32_t(part.data.size()));
    w.bytes(part.data.data(), part.data.size());
}

// The next section, which must be `tag`; `load` must use all of it.
bool load_section(StateReader& r, const char (&tag)[5], const std::function<bool(StateReader&)>& load)
{
    char got[4];
    r.bytes(got, 4);
    const uint32_t size = r.get<uint32_t>();
    if (!r.ok() || std::memcmp(got, tag, 4) != 0 || size > r.left())
        return false;
    std::vector<uint8_t> data(size);
    r.bytes(data.data(), size);
    StateReader part(data.data(), data.size());
    return load(part) && part.done();
}

std::vector<uint8_t> save_machine(int frame)
{
    StateWriter w;
    w.bytes(kStateMagic, sizeof(kStateMagic));
    w.put(kStateVersion);
    w.put(rom_hash());
    w.put<int32_t>(frame);
    w.put<int64_t>(int64_t(std::time(nullptr)));
    section(w, "CPU ", [](StateWriter& s) {
        native::save_cpu(s);
        s.put<int32_t>(g_irq_pending);
    });
    section(w, "BUS ", [](StateWriter& s) { g_bus.save_state(s); });
    section(w, "VDP ", [](StateWriter& s) { g_vdp.save_state(s); });
    section(w, "SND ", [](StateWriter& s) { g_sound.save_state(s); });
    return std::move(w.data);
}

bool load_parts(StateReader& r)
{
    bool ok = load_section(r, "CPU ", [](StateReader& s) {
        if (!native::load_cpu(s))
            return false;
        g_irq_pending = s.get<int32_t>();
        return s.ok();
    });
    ok = ok && load_section(r, "BUS ", [](StateReader& s) { return g_bus.load_state(s); });
    ok = ok && load_section(r, "VDP ", [](StateReader& s) { return g_vdp.load_state(s); });
    ok = ok && load_section(r, "SND ", [](StateReader& s) { return g_sound.load_state(s); });
    return ok && r.done();
}

// Loads a state; `frame` is set to the frames run before it. False, with the reason, if it
// can't be: then nothing has changed.
bool load_machine(const std::vector<uint8_t>& data, int& frame, std::string& error)
{
    StateReader r(data.data(), data.size());
    char magic[8];
    r.bytes(magic, sizeof(magic));
    if (!r.ok() || std::memcmp(magic, kStateMagic, sizeof(magic)) != 0) {
        error = "isn't a save state";
        return false;
    }
    if (r.get<uint32_t>() != kStateVersion) {
        error = "was saved by another version of the port";
        return false;
    }
    const uint64_t rom = r.get<uint64_t>();
    const int32_t saved_frame = r.get<int32_t>();
    r.get<int64_t>();
    if (!r.ok()) {
        error = "is damaged";
        return false;
    }
    if (rom != rom_hash()) {
        error = "was saved with another ROM";
        return false;
    }
    const std::vector<uint8_t> before = save_machine(frame);
    if (!load_parts(r)) {
        StateReader back(before.data(), before.size());
        back.bytes(magic, sizeof(magic));
        back.get<uint32_t>(), back.get<uint64_t>(), back.get<int32_t>(), back.get<int64_t>();
        load_parts(back);
        error = "is damaged";
        return false;
    }
    frame = saved_frame;
    return true;
}

// The stage being played (1-8: StageIndex + 1) while a stage script runs (StageScript is set
// when a stage starts), 0 otherwise. `ram`: the 68000's 64 KB.
// Stage 3's boss: the level X where the hollow tree's art ends (the right edge of the console's
// view with the camera stopped at $3ABF, rounded up to the 32-pixel chunk).
constexpr int kStage3TreeEdge = 0x3C00;
// Past it the right strip mirrors the trunk twice, joined along a seam chosen line by line
// (g_tree_seam: how many pixels past the edge each line's join is; see run_frame).
int g_tree_seam[224];
bool g_tree_seam_ok = false;
bool g_plane_off_view[2];                         // (see run_frame)
constexpr int kArenaWall = 0x21E8;               // stage 8's final arena: its right wall (level X)

// The attract sequence (the Sega logo, the title and the demo played from recorded input): the
// game keeps the stack pointer to go back to when Start ends the demo at $FFF1DE ($0079DE),
// nonzero until a game starts. The cheats and Twin-Stick leave it alone (update_wide_play).
bool in_attract(const uint8_t* ram)
{
    return ram[0xF1DE] | ram[0xF1DF] | ram[0xF1E0] | ram[0xF1E1];
}

// Start pressed in the attract demo goes straight to the title, and leaves the play flag ($F1FC) and
// the stage script set: through the title, and through the next Player Select, up to where the next
// demo's stage starts. (A demo that ends by itself clears the flag.) Read as a stage being played,
// that put Visual Effects' stage pieces, darkness and sparks over those screens.
enum class PlayFlag { Real, Left, LeftNextLoading };
PlayFlag g_play_flag = PlayFlag::Real;

// The logo and the title: the stack pointer kept there is the top one ($7FFC; $7FF8 from the
// attract sequence's Player Select on).
bool at_title(const uint8_t* ram)
{
    return in_attract(ram) && ram[0xF1E1] == 0xFC;
}

// Before each frame. The next demo's stage takes the score bar up with $F202 cleared ($000C5A), and
// sets it with the play flag ($000CFA): from there the flag is the new stage's.
void watch_play_flag(const uint8_t* ram, bool score_bar)
{
    if (!in_attract(ram) || !ram[0xF1FC])
        g_play_flag = PlayFlag::Real;
    else if (at_title(ram) || !score_bar)
        g_play_flag = PlayFlag::Left;
    else if (g_play_flag == PlayFlag::Left && !ram[0xF202])
        g_play_flag = PlayFlag::LeftNextLoading;
}

int stage_of(const uint8_t* ram)
{
    if (at_title(ram))
        return 0;
    if (ram == g_bus.ram && (g_play_flag == PlayFlag::Left || (g_play_flag == PlayFlag::LeftNextLoading && !ram[0xF202])))
        return 0;
    // The stage script ($F1F6) is left set when the attract demo ends, so play ($F1FC: 1 in a game
    // or the demo, cleared by the title loop at $000398) is checked as well.
    const bool in_stage = (ram[0xF1F6] || ram[0xF1F7]) && ram[0xF1FC];
    return in_stage ? std::min(ram[0xF1A9] + 1, 8) : 0;
}

// In a game: a stage played, or between two (cleared, its name, the next one fading in), where the
// Bioships still fly and fire. The score bar is up then, and in no menu; the attract sequence is out,
// and Game Over and Continue have no lives left. (The credits are stage 9.)
bool in_game(const uint8_t* ram, bool score_bar)
{
    return stage_of(ram) > 0
        || (score_bar && !in_attract(ram) && (ram[0xF248] || ram[0xF25C]) && ram[0xF1A9] < 8);
}

// The stage the strips draw (run_frame). As a stage is cleared, and at Game Over, the game's
// RAM stops saying "in a stage" (the play flag and stage script cleared) while the level is
// still shown, fading out under the score bar: the strips' rules went with it, leaving them
// to the bare planes (stage 3's mirrored tree gone from the right strip, stage 3's clouds
// cut). So the last stage is kept while the score bar is up and the level's maps ($FFF1BC,
// $FFF1C0) are those it had.
int g_shown_stage = 0;
int shown_stage(const uint8_t* ram, bool score_bar)
{
    static int kept = 0;
    static uint32_t kept_maps[2];
    const uint32_t maps[2] = {uint32_t(ram[0xF1BC] << 24 | ram[0xF1BD] << 16 | ram[0xF1BE] << 8 | ram[0xF1BF]),
                              uint32_t(ram[0xF1C0] << 24 | ram[0xF1C1] << 16 | ram[0xF1C2] << 8 | ram[0xF1C3])};
    if (const int stage = stage_of(ram)) {
        kept = stage;
        kept_maps[0] = maps[0], kept_maps[1] = maps[1];
        return stage;
    }
    if (kept && !(score_bar && maps[0] == kept_maps[0] && maps[1] == kept_maps[1]))
        kept = 0;
    return kept;
}

bool read_file(const std::string& path, std::vector<uint8_t>& out)
{
    std::ifstream f(path, std::ios::binary);
    if (!f)
        return false;
    out.assign(std::istreambuf_iterator<char>(f), {});
    return true;
}

bool write_file(const std::string& path, const std::vector<uint8_t>& data)
{
    std::ofstream f(path, std::ios::binary);
    f.write(reinterpret_cast<const char*>(data.data()), std::streamsize(data.size()));
    return bool(f);
}

// ---------------------------------------------------------------------------
// The frame
// ---------------------------------------------------------------------------

int screen_width() { return (g_vdp.reg[12] & 0x81) ? 320 : 256; }

// Widescreen: the view drawn kWideMargin pixels further on each side (400 x 224 for 16:9) while
// g_widescreen is on and the screen is 320 wide.
constexpr int kWideMargin = 40;
bool g_widescreen = false;

// ---------------------------------------------------------------------------
// Wide Play Area (Modern mode: it comes with Video > Widescreen)
// ---------------------------------------------------------------------------
// With widescreen, the game is played across all 400 pixels instead of the console's 320:
// - the ship's limits (ROM $00DA50: X 24-288, Y 7-192) move 40 pixels further out each side;
// - the game's on-screen test ($00789C, in the object loop: an object is on screen while its
//   mapping box overlaps X 0-319) takes in the strips (X -40 to 359), through a routine in the
//   ROM's unused space. Everything the game does for objects on screen then happens in the
//   strips too: it draws them, they shoot and can be shot, and the many objects that remove
//   themselves on leaving the screen ($010404) last until they leave the strips.
// Enemies are made where the game always makes them (X 336-352 for most), so they reach the
// console's 320 when they always did; they show, and can be fought, from there.
// The ROM is patched in memory and translated again (native.h's variants), between frames.
// Save states hold no trace of it: the game recomputes the on-screen marks every frame.
struct RomPatch {
    uint32_t address;
    std::vector<uint8_t> classic, modern;
};
const RomPatch kWidePlayPatches[] = {
    {0x00DA50, {0x00, 0x18, 0x80, 0x00, 0x01, 0x20, 0x80, 0x00},    // X limits 24 and 288 (16.16)
               {0xFF, 0xF0, 0x80, 0x00, 0x01, 0x48, 0x80, 0x00}},   // -16 and 328
    // tst.w d1 / ble.s off / cmp.w #$140,d0 / bge.s off  ->  jsr $0F7700 / bcs.s off / nop
    {0x00789C, {0x4A, 0x41, 0x6F, 0x14, 0xB0, 0x7C, 0x01, 0x40, 0x6C, 0x0E},
               {0x4E, 0xB9, 0x00, 0x0F, 0x77, 0x00, 0x65, 0x10, 0x4E, 0x71}},
    // $0F7700: cmp.w #-40,d1 / ble.s off / cmp.w #$168,d0 / bge.s off / andi #$FE,ccr / rts
    //    off:  ori #1,ccr / rts   (carry set: not on screen)
    {0x0F7700, std::vector<uint8_t>(24, 0xFF),
               {0xB2, 0x7C, 0xFF, 0xD8, 0x6F, 0x0C, 0xB0, 0x7C, 0x01, 0x68, 0x6C, 0x06,
                0x02, 0x3C, 0x00, 0xFE, 0x4E, 0x75, 0x00, 0x3C, 0x00, 0x01, 0x4E, 0x75}},
    // The final arena's left wall (stage 8; see kArenaWall): its two halves ($019278) are made
    // at the camera's X, the console's left edge (sub at $018354); made 40 further left, at the
    // 400-pixel view's edge.   move.w ($F22A).w,$2C(a4)  ->  jsr $0F7730
    {0x018384, {0x39, 0x78, 0xF2, 0x2A, 0x00, 0x2C}, {0x4E, 0xB9, 0x00, 0x0F, 0x77, 0x30}},
    {0x0183B2, {0x39, 0x78, 0xF2, 0x2A, 0x00, 0x2C}, {0x4E, 0xB9, 0x00, 0x0F, 0x77, 0x30}},
    // $0F7730: move.w ($F22A).w,d0 / sub.w #40,d0 / move.w d0,$2C(a4) / rts  (d0 is loaded
    // again straight after)
    {0x0F7730, std::vector<uint8_t>(14, 0xFF),
               {0x30, 0x38, 0xF2, 0x2A, 0x90, 0x7C, 0x00, 0x28, 0x39, 0x40, 0x00, 0x2C, 0x4E, 0x75}},
    // Stage 4's swinging pods ($00CA22, nine from camera X $6B0 to $8B0, every 64): the script
    // makes each when the camera reaches its X, at camera + $160, stuck to the floor or ceiling
    // and already reaching into the console's view (X 308). They are made 40 pixels of scroll
    // sooner, at the same place in the level: cmp.w #X,d1 -> #X-40, add.w #$160,d1 -> move.w
    // #X+$160,d1. A pod takes one of the game's four slots ($FFE108) until its last piece has
    // left the view, so made sooner one more would find none and be skipped: jsr $00CA22 ->
    // jsr $0F7740, which instead leaves the script waiting (returns past it) while there is no
    // slot and the pod's place is still outside the console's view.
    // $0F7740: cmpi.w #9,($A5A8).w / bcs.s wait / jsr $01046A / bpl.s make
    //   wait: move.w ($F22A).w,d0 / addi.w #$160,d0 / cmp.w d1,d0 / bge.s make
    //         addq.l #4,sp / rts
    //   make: jmp $00CA22
    {0x0F7740, std::vector<uint8_t>(38, 0xFF),
               {0x0C, 0x78, 0x00, 0x09, 0xA5, 0xA8, 0x65, 0x08, 0x4E, 0xB9, 0x00, 0x01,
                0x04, 0x6A, 0x6A, 0x10, 0x30, 0x38, 0xF2, 0x2A, 0x06, 0x40, 0x01, 0x60,
                0xB0, 0x41, 0x6C, 0x04, 0x58, 0x8F, 0x4E, 0x75, 0x4E, 0xF9, 0x00, 0x00,
                0xCA, 0x22}},
    {0x004A24, {0xB2, 0x7C, 0x06, 0xB0}, {0xB2, 0x7C, 0x06, 0x88}},
    {0x004A34, {0xD2, 0x7C, 0x01, 0x60}, {0x32, 0x3C, 0x08, 0x10}},
    {0x004A3E, {0x4E, 0xB9, 0x00, 0x00, 0xCA, 0x22}, {0x4E, 0xB9, 0x00, 0x0F, 0x77, 0x40}},
    {0x004A4C, {0xB2, 0x7C, 0x06, 0xF0}, {0xB2, 0x7C, 0x06, 0xC8}},
    {0x004A56, {0xD2, 0x7C, 0x01, 0x60}, {0x32, 0x3C, 0x08, 0x50}},
    {0x004A5C, {0x4E, 0xB9, 0x00, 0x00, 0xCA, 0x22}, {0x4E, 0xB9, 0x00, 0x0F, 0x77, 0x40}},
    {0x004A6A, {0xB2, 0x7C, 0x07, 0x30}, {0xB2, 0x7C, 0x07, 0x08}},
    {0x004A74, {0xD2, 0x7C, 0x01, 0x60}, {0x32, 0x3C, 0x08, 0x90}},
    {0x004A7E, {0x4E, 0xB9, 0x00, 0x00, 0xCA, 0x22}, {0x4E, 0xB9, 0x00, 0x0F, 0x77, 0x40}},
    {0x004A8C, {0xB2, 0x7C, 0x07, 0x70}, {0xB2, 0x7C, 0x07, 0x48}},
    {0x004A96, {0xD2, 0x7C, 0x01, 0x60}, {0x32, 0x3C, 0x08, 0xD0}},
    {0x004A9C, {0x4E, 0xB9, 0x00, 0x00, 0xCA, 0x22}, {0x4E, 0xB9, 0x00, 0x0F, 0x77, 0x40}},
    {0x004AAA, {0xB2, 0x7C, 0x07, 0xB0}, {0xB2, 0x7C, 0x07, 0x88}},
    {0x004AB4, {0xD2, 0x7C, 0x01, 0x60}, {0x32, 0x3C, 0x09, 0x10}},
    {0x004ABE, {0x4E, 0xB9, 0x00, 0x00, 0xCA, 0x22}, {0x4E, 0xB9, 0x00, 0x0F, 0x77, 0x40}},
    {0x004ACC, {0xB2, 0x7C, 0x07, 0xF0}, {0xB2, 0x7C, 0x07, 0xC8}},
    {0x004AD6, {0xD2, 0x7C, 0x01, 0x60}, {0x32, 0x3C, 0x09, 0x50}},
    {0x004ADC, {0x4E, 0xB9, 0x00, 0x00, 0xCA, 0x22}, {0x4E, 0xB9, 0x00, 0x0F, 0x77, 0x40}},
    {0x004AEA, {0xB2, 0x7C, 0x08, 0x30}, {0xB2, 0x7C, 0x08, 0x08}},
    {0x004AF4, {0xD2, 0x7C, 0x01, 0x60}, {0x32, 0x3C, 0x09, 0x90}},
    {0x004AFE, {0x4E, 0xB9, 0x00, 0x00, 0xCA, 0x22}, {0x4E, 0xB9, 0x00, 0x0F, 0x77, 0x40}},
    {0x004B0C, {0xB2, 0x7C, 0x08, 0x70}, {0xB2, 0x7C, 0x08, 0x48}},
    {0x004B16, {0xD2, 0x7C, 0x01, 0x60}, {0x32, 0x3C, 0x09, 0xD0}},
    {0x004B1C, {0x4E, 0xB9, 0x00, 0x00, 0xCA, 0x22}, {0x4E, 0xB9, 0x00, 0x0F, 0x77, 0x40}},
    {0x004B2A, {0xB2, 0x7C, 0x08, 0xB0}, {0xB2, 0x7C, 0x08, 0x88}},
    {0x004B34, {0xD2, 0x7C, 0x01, 0x60}, {0x32, 0x3C, 0x0A, 0x10}},
    {0x004B3E, {0x4E, 0xB9, 0x00, 0x00, 0xCA, 0x22}, {0x4E, 0xB9, 0x00, 0x0F, 0x77, 0x40}},
    // Stage 6's destroyer fires a beam leftwards: eight 32-pixel pieces ($013D3E, made by
    // $013CCE), each moving 16 pixels a frame and removing itself once its X is -16 or less,
    // whatever the on-screen mark, so the beam ended at the console's left edge. It goes on to
    // the 400-pixel view's edge: cmpi.w #-16,$2C(a5) -> #-56.
    {0x013D44, {0x0C, 0x6D, 0xFF, 0xF0, 0x00, 0x2C}, {0x0C, 0x6D, 0xFF, 0xC8, 0x00, 0x2C}},
    // The credits' starfield: a generator ($0196C6) makes each star at the camera's X, the
    // console's left edge, moving right 2-6 pixels a frame until it leaves the view ($01974C),
    // so the left strip had none. Made at the 400-pixel view's edge: jsr $0F7730 (d0 is loaded
    // again straight after, by the random number routine).
    {0x019700, {0x39, 0x78, 0xF2, 0x2A, 0x00, 0x2C}, {0x4E, 0xB9, 0x00, 0x0F, 0x77, 0x30}},
    // The Plasma Wall's pieces ($00E1F0 and its three siblings, through $00E30A) remove
    // themselves once their X reaches $148, just past the console's right edge, so the wall
    // stopped there and couldn't hit what was in the right strip: cmpi.w #$148,$2C(a5) ->
    // #$170, the same point past the 400-pixel view's.
    {0x00E30C, {0x01, 0x48}, {0x01, 0x70}},
    // The Spin Laser ($00EFC6, the beam from the Power Star to what it hits) is cut at X $144,
    // so it stopped at the console's right edge: move.w #$144,d3 -> #$16C, the same 4 pixels
    // past the 400-pixel view's.
    {0x00F038, {0x36, 0x3C, 0x01, 0x44}, {0x36, 0x3C, 0x01, 0x6C}},
    // The Seeker Laser ($00F202) homes on an enemy that sub_00F80C finds in the console's view
    // (its box's left under X $140), so it ignored those in the right strip: cmpi.w
    // #$140,$1A(a0) -> #$168, the 400-pixel view's edge.
    {0x00F82E, {0x01, 0x40}, {0x01, 0x68}},
    // The game sums the ROM's words at start-up ($01B5F6) and halts if they don't come to the
    // header's $2C04: this word, in the unused space, keeps the sum.
    {0x0F7718, {0xFF, 0xFF}, {0xE1, 0x67}},
};
// Cheats (the Cheats menu). Three are ROM patches, put in and taken out as the Wide Play Area's
// are, each with its own word in the unused space for the checksum:
// - Invincibility: the ship dies by touching the level ($00DC86: while its object's $24 is 0,
//   sub_010DCA tests the level and bne.w goes to the death at $00DE0C) or an enemy or shot
//   (sub_010F10: while $24 of the ship is 0 its routine becomes $00DE0C; the other object's hit
//   routine runs either way). Both tests are taken out, as they are for a ship just come back
//   ($24 counting down): it flies through both.
// - Infinite Lives: the death's end ($00DE92) takes one from the player's lives ($2 of the
//   player block, $FFF248 or $FFF25C); subq.b becomes tst.b, so the branch on none left stays.
// - Infinite Continues: the continue screen ($001058) takes one from $FFF204 (9 at the start).
const RomPatch kInvincibilityPatches[] = {
    {0x00DC98, {0x66, 0x00, 0x01, 0x72}, {0x4E, 0x71, 0x4E, 0x71}},      // bne.w $00DE0C
    {0x010F30, {0x29, 0x7C, 0x00, 0x00, 0xDE, 0x0C, 0x00, 0x0A},         // move.l #$DE0C,$A(a4)
               {0x4E, 0x71, 0x4E, 0x71, 0x4E, 0x71, 0x4E, 0x71}},
    {0x0F7720, {0xFF, 0xFF}, {0x98, 0x5D}},                          // (the checksum)
};
const RomPatch kInfiniteLivesPatches[] = {
    {0x00DE92, {0x53, 0x2B}, {0x4A, 0x2B}},                          // subq.b #1,$2(a3) -> tst.b
    {0x0F7722, {0xFF, 0xFF}, {0x08, 0xFF}},
};
const RomPatch kInfiniteContinuesPatches[] = {
    {0x001058, {0x53, 0x38}, {0x4A, 0x38}},                          // subq.b #1,($F204) -> tst.b
    {0x0F7724, {0xFF, 0xFF}, {0x08, 0xFF}},
};
// Rapid Fire: four times as many shots. Holding A (autofire) toggles the fire bit
// (sub_00112E: frame counter $FFF1EF & 3 == 0 for player 1, == 2 for player 2), and the weapons
// fire on its new presses: a shot every 4 frames. Now & 0 == 0: toggled every frame. Each weapon also allows only so many of its
// shots on screen ($52 of the ship or the Power Star): the Bioship's beam 3 ($00DD36) and the
// seed weapons' 4/8/12 ($00E704), 6 ($00E76C), 16 ($00E8C8), 8 ($00E936) and 4 ($00E9A0), each
// four times as many. (The Spin and Seeker Lasers fire one beam at a time, as before.) A press of B or C
// fires once, as before.
const RomPatch kRapidFirePatches[] = {
    {0x001188, {0x70, 0x03}, {0x70, 0x00}},                          // moveq #3,d0 -> #0
    {0x0011A2, {0x70, 0x03}, {0x70, 0x00}},
    {0x0011AA, {0x00, 0x02}, {0x00, 0x00}},                          // cmp.b #2,d0 -> #0
    {0x00DD38, {0x00, 0x03}, {0x00, 0x0C}},
    {0x00E704, {0x72, 0x04}, {0x72, 0x10}},
    {0x00E70A, {0x72, 0x08}, {0x72, 0x20}},
    {0x00E710, {0x72, 0x0C}, {0x72, 0x30}},
    {0x00E76E, {0x00, 0x06}, {0x00, 0x18}},
    {0x00E8CA, {0x00, 0x10}, {0x00, 0x40}},
    {0x00E938, {0x00, 0x08}, {0x00, 0x20}},
    {0x00E9A2, {0x00, 0x04}, {0x00, 0x10}},
    {0x0F772C, {0xFF, 0xFF}, {0xFF, 0x50}},                          // (the checksum)
};
// Fast Movement: every Bioship 1.5 times as fast. The ship's routine takes its step for the
// D-pad's direction from a table ($00DA9A: 16.16 X and Y, 3, 4.5 or 5 pixels a frame by ship).
// lsl.w #3,d0 / movem.l dat_00DA9A(pc,d0.w),d1-d2  ->  jmp $0F79A0, which loads the same step,
// adds half of it and goes on at $00DB5A (the limits and the walls as before):
// $0F79A0: lsl.w #3,d0 / move.l a0,-(sp) / lea $DA9A,a0 / movem.l 0(a0,d0.w),d1-d2 /
//          movea.l (sp)+,a0 / move.l d1,d0 / asr.l #1,d0 / add.l d0,d1 / (d2 the same) /
//          jmp $00DB5A
const RomPatch kFastMovementPatches[] = {
    {0x00DA8E, {0xE7, 0x48, 0x4C, 0xFB, 0x00, 0x06}, {0x4E, 0xF9, 0x00, 0x0F, 0x79, 0xA0}},
    {0x0F79A0, std::vector<uint8_t>(36, 0xFF),
               {0xE7, 0x48, 0x2F, 0x08, 0x41, 0xF9, 0x00, 0x00, 0xDA, 0x9A, 0x4C, 0xF0, 0x00, 0x06, 0x00, 0x00, 0x20, 0x5F, 0x20, 0x01, 0xE2, 0x80, 0xD2, 0x80, 0x20, 0x02, 0xE2, 0x80, 0xD4, 0x80, 0x4E, 0xF9, 0x00, 0x00, 0xDB, 0x5A}},
    {0x0F772E, {0xFF, 0xFF}, {0xF5, 0x00}},                          // (the checksum)
};
// Fast Plasma Wall Charge: full in 10 frames instead of 78. While B or C is held the charge ($6 of the
// player block) counts up 1 a frame to $4E, with a sound as it reaches $1A, the least that
// makes a wall (sub_00E032). addq.b #1,$6(a3) / cmpi.b #$1A,$6(a3)  ->  jsr $0F79E0 / nop / nop,
// which adds 8 (no further than $4E) and sets Z as the charge passes $1A, for the sound:
// $0F79E0: move.b $6(a3),d0 / addq.b #8,$6(a3) / cmpi.b #$4E,$6(a3) / bls.s 1f /
//          move.b #$4E,$6(a3) / 1: cmp.b #$1A,d0 / bcc.s no / cmpi.b #$1A,$6(a3) / bcs.s no /
//          cmp.b d0,d0 / rts / no: moveq #1,d0 / rts
const RomPatch kFastChargePatches[] = {
    {0x00E04C, {0x52, 0x2B, 0x00, 0x06, 0x0C, 0x2B, 0x00, 0x1A, 0x00, 0x06},
               {0x4E, 0xB9, 0x00, 0x0F, 0x79, 0xE0, 0x4E, 0x71, 0x4E, 0x71}},
    {0x0F79E0, std::vector<uint8_t>(44, 0xFF),
               {0x10, 0x2B, 0x00, 0x06, 0x50, 0x2B, 0x00, 0x06, 0x0C, 0x2B, 0x00, 0x4E, 0x00, 0x06, 0x63, 0x06, 0x17, 0x7C, 0x00, 0x4E, 0x00, 0x06, 0xB0, 0x3C, 0x00, 0x1A, 0x64, 0x0C, 0x0C, 0x2B, 0x00, 0x1A, 0x00, 0x06, 0x65, 0x04, 0xB0, 0x00, 0x4E, 0x75, 0x70, 0x01, 0x4E, 0x75}},
    {0x0F7770, {0xFF, 0xFF}, {0xCE, 0x88}},                          // (the checksum)
};
// Extra Sound Channels (Enhancements > Audio; sound.h): the sound driver (68000, $0F9000) keeps
// a music track and an effect track for each channel (FM 1-6, PSG 1-3, noise); while an effect
// plays on a channel, the music's track there goes on silently. These patches tell the port,
// through I/O addresses nothing on the cartridge uses ($A130F1-$A130F9), whenever the driver
// runs, starts or ends an effect on a channel, so its writes go to the effect chips; the music's
// track then keeps its channel. Five routines in the unused space ($0F7780), each reached by a
// jmp in place of 6 bytes of the driver's:
// - $0F95C0 (an effect track, sub_0F95C0): bset #31,d7 / bra.s  ->  jmp $0F7780: the same, with
//   the channel (d7) written to $A130F1 before and $A130F7 after.
// - $0F93B6 (an effect starting: its channels silenced): lea $3EE(a5),a4 / moveq #0,d7  ->
//   jmp $0F7798: the same loop, each channel written to $A130F3 (which notes whether the sound
//   takes every channel: the pause's $BF and $20 lock channel 0, which no effect uses; those
//   stay on the console's chips and still stop the music).
// - $0F90DA (pause and unpause end every effect): lea $79A(a5),a4 / moveq #9,d7  ->  jmp $0F77C6:
//   a write to $A130F9 (the port silences the effect chips), then the same. (Ending each effect
//   a second time for the effect chips, through the driver, queued twice the YM2612 writes in
//   one frame: more than its 256-entry queue holds, which it doesn't check.)
// - $0F95C6 (a music track, sub_0F95C6): tst.b $3AC(a4) / bpl.s  ->  jmp $0F77D8: silent only
//   while the effect on its channel is on the console's chips (asked through $A130F5).
// - $0F9CDA (an effect's end): tst.b -$3AC(a4) / bpl.s  ->  jmp $0F77F6: the music's track is
//   left alone (not stopped until its next note) if the effect was on the effect chips.
const RomPatch kExtraChannelsPatches[] = {
    {0x0F95C0, {0x08, 0xC7, 0x00, 0x1F, 0x60, 0x0A}, {0x4E, 0xF9, 0x00, 0x0F, 0x77, 0x80}},
    {0x0F95C6, {0x4A, 0x2C, 0x03, 0xAC, 0x6A, 0x04}, {0x4E, 0xF9, 0x00, 0x0F, 0x77, 0xD8}},
    {0x0F93B6, {0x49, 0xED, 0x03, 0xEE, 0x7E, 0x00}, {0x4E, 0xF9, 0x00, 0x0F, 0x77, 0x98}},
    {0x0F90DA, {0x49, 0xED, 0x07, 0x9A, 0x7E, 0x09}, {0x4E, 0xF9, 0x00, 0x0F, 0x77, 0xC6}},
    {0x0F9CDA, {0x4A, 0x2C, 0xFC, 0x54, 0x6A, 0x72}, {0x4E, 0xF9, 0x00, 0x0F, 0x77, 0xF6}},
    {0x0F7780, std::vector<uint8_t>(144, 0xFF),
               {
                0x08, 0xC7, 0x00, 0x1F, 0x13, 0xC7, 0x00, 0xA1, 0x30, 0xF1, 0x4E, 0xB9,
                0x00, 0x0F, 0x95, 0xD0, 0x13, 0xC7, 0x00, 0xA1, 0x30, 0xF7, 0x4E, 0x75,
                0x7E, 0x00, 0x38, 0x03, 0xE2, 0x4C, 0x64, 0x16, 0x13, 0xC7, 0x00, 0xA1,
                0x30, 0xF3, 0x4E, 0xB9, 0x00, 0x0F, 0x92, 0x1A, 0x13, 0xC7, 0x00, 0xA1,
                0x30, 0xF7, 0x52, 0x07, 0x60, 0xE6, 0x67, 0x04, 0x52, 0x07, 0x60, 0xE0,
                0x49, 0xED, 0x03, 0xEE, 0x4E, 0xF9, 0x00, 0x0F, 0x94, 0x24, 0x13, 0xC0,
                0x00, 0xA1, 0x30, 0xF9, 0x49, 0xED, 0x07, 0x9A, 0x7E, 0x09, 0x4E, 0xF9,
                0x00, 0x0F, 0x90, 0xE0, 0x4A, 0x2C, 0x03, 0xAC, 0x6A, 0x12, 0x13, 0xC7,
                0x00, 0xA1, 0x30, 0xF5, 0x4A, 0x39, 0x00, 0xA1, 0x30, 0xF5, 0x66, 0x04,
                0x08, 0xC7, 0x00, 0x0F, 0x4E, 0xF9, 0x00, 0x0F, 0x95, 0xD0, 0x4A, 0x2C,
                0xFC, 0x54, 0x6A, 0x0E, 0x4A, 0x39, 0x00, 0xA1, 0x30, 0xF1, 0x66, 0x06,
                0x4E, 0xF9, 0x00, 0x0F, 0x9C, 0xE0, 0x4E, 0xF9, 0x00, 0x0F, 0x9D, 0x52}},
    {0x0F7726, {0xFF, 0xFF}, {0x32, 0x46}},                          // (the checksum)
};
// Twin-stick (Enhancements > Gameplay; Modern): the Power Star aimed with a second stick or the
// mouse. The ship's routine steers the star a little each frame toward the opposite of the
// D-pad's direction ($00DD7C: its angle $44 by up to 4 of 256 a frame, its distance $4C growing
// to $80 while it swings and falling back to $30 once it is there). The patch asks the port
// first, through I/O addresses nothing on the cartridge uses: the ship's object is written to
// $A130FB, which then reads nonzero while its player aims, and $A130FD gives the angle. The star
// is then steered toward that angle instead, the same way (distance and widening the game's own).
// move.b $45(a5),d0 / clr.b $45(a5)  ->  jmp $0F7810. With it, the title menu's choice of 1PLAY or 2PLAY START ($000434: move.b
// d0,($FFFFF1FF).w / rts, d0 0 or 1) is also written to $A130FD, so the window knows which
// device picked a two-player game (that device is player 1): jmp $0F7880, the same and the write.
const RomPatch kTwinStickPatches[] = {
    {0x000434, {0x11, 0xC0, 0xF1, 0xFF, 0x4E, 0x75}, {0x4E, 0xF9, 0x00, 0x0F, 0x78, 0x80}},
    {0x0F7880, std::vector<uint8_t>(12, 0xFF),
               {0x11, 0xC0, 0xF1, 0xFF, 0x13, 0xC0, 0x00, 0xA1, 0x30, 0xFD, 0x4E, 0x75}},
    {0x00DD7C, {0x10, 0x2D, 0x00, 0x45, 0x42, 0x2D}, {0x4E, 0xF9, 0x00, 0x0F, 0x78, 0x10}},
    {0x0F7810, std::vector<uint8_t>(68, 0xFF),
               {
                0x10, 0x2D, 0x00, 0x45, 0x42, 0x2D, 0x00, 0x45, 0x3F, 0x0D, 0x13, 0xD7,
                0x00, 0xA1, 0x30, 0xFB, 0x13, 0xEF, 0x00, 0x01, 0x00, 0xA1, 0x30, 0xFB,
                0x54, 0x8F, 0x4A, 0x39, 0x00, 0xA1, 0x30, 0xFB, 0x67, 0x0C, 0x10, 0x39,
                0x00, 0xA1, 0x30, 0xFD, 0x4E, 0xF9, 0x00, 0x00, 0xDD, 0x8E, 0x4A, 0x00,
                0x6B, 0x0C, 0xE6, 0x18, 0xD0, 0x3C, 0x00, 0x80, 0x4E, 0xF9, 0x00, 0x00,
                0xDD, 0x8E, 0x4E, 0xF9, 0x00, 0x00, 0xDD, 0xBC}},
    // The game's vertical menus (sub_010CB0: the title's 1PLAY and 2PLAY START and OPTIONS,
    // Continue, the stage select), for the mouse: its first item's X and Y (screen pixels;
    // the items are 16 apart) are written to $A130E1 and $A130E3 as it starts (movea.l a7,a5 /
    // move.w #$E0,($FFFFF142).w -> jsr $0F7890 / nop), and each frame (jsr $0077F8 -> jsr
    // $0F7920) the cursor and the items' count to $A130E5 and $A130E7, and $A130E5 read back:
    // the item the mouse is on ($FF none), the cursor's (with the cursor's sound, $21, as Up and
    // Down play it) if the game hasn't turned it off.
    {0x010CB0, {0x2A, 0x4F, 0x31, 0xFC, 0x00, 0xE0, 0xF1, 0x42}, {0x4E, 0xB9, 0x00, 0x0F, 0x78, 0x90, 0x4E, 0x71}},
    {0x010D10, {0x4E, 0xB9, 0x00, 0x00, 0x77, 0xF8}, {0x4E, 0xB9, 0x00, 0x0F, 0x79, 0x20}},
    {0x0F7890, std::vector<uint8_t>(24, 0xFF),
               {0x13, 0xC1, 0x00, 0xA1, 0x30, 0xE1, 0x13, 0xC2, 0x00, 0xA1, 0x30, 0xE3,
                0x4B, 0xEF, 0x00, 0x04, 0x31, 0xFC, 0x00, 0xE0, 0xF1, 0x42, 0x4E, 0x75}},
    {0x0F7920, std::vector<uint8_t>(52, 0xFF),
               {0x4E, 0xB9, 0x00, 0x00, 0x77, 0xF8, 0x13, 0xC1, 0x00, 0xA1, 0x30, 0xE5,
                0x13, 0xC7, 0x00, 0xA1, 0x30, 0xE7, 0x10, 0x39, 0x00, 0xA1, 0x30, 0xE5,
                0x6B, 0x18, 0xB0, 0x07, 0x64, 0x14, 0x01, 0x04, 0x66, 0x10, 0xB2, 0x00,
                0x67, 0x0C, 0x72, 0x00, 0x12, 0x00, 0x70, 0x21, 0x4E, 0xB9, 0x00, 0x0F,
                0x90, 0x00, 0x4E, 0x75}},
    // Player Select, for the mouse: each frame of its loop ($00091E: bsr.w sub_00112E / bsr.w
    // sub_0077F8 -> jsr $0F78E0 / nop, which calls both) writes 1 to $A130E9. The cursors are
    // $FFF247 and $FFF25B (0-3: the ships left to right, top to bottom), moved by the D-pad.
    {0x00091E, {0x61, 0x00, 0x08, 0x0E, 0x61, 0x00, 0x6E, 0xD4}, {0x4E, 0xB9, 0x00, 0x0F, 0x78, 0xE0, 0x4E, 0x71}},
    {0x0F78E0, std::vector<uint8_t>(22, 0xFF),
               {0x4E, 0xB9, 0x00, 0x00, 0x11, 0x2E, 0x4E, 0xB9, 0x00, 0x00, 0x77, 0xF8, 0x13, 0xFC, 0x00, 0x01, 0x00, 0xA1, 0x30, 0xE9, 0x4E, 0x75}},
    // Options, for the mouse: each frame of its loop ($0004DE: bsr.w sub_0077F8 / move.b
    // ($FFFFF1EC).w,d1 -> jsr $0F7900 / nop, which does both) writes 1 to $A130EB. Its cursor is
    // $FFF1FD (0-3: Level, Lives, Sound Test, Exit), moved by Up and Down.
    {0x0004DE, {0x61, 0x00, 0x73, 0x18, 0x12, 0x38, 0xF1, 0xEC}, {0x4E, 0xB9, 0x00, 0x0F, 0x79, 0x00, 0x4E, 0x71}},
    {0x0F7900, std::vector<uint8_t>(20, 0xFF),
               {0x4E, 0xB9, 0x00, 0x00, 0x77, 0xF8, 0x12, 0x38, 0xF1, 0xEC, 0x13, 0xFC, 0x00, 0x01, 0x00, 0xA1, 0x30, 0xEB, 0x4E, 0x75}},
    // Leaving Options ($000746: clr.b ($FFFFF1FC).w / clr.b ($FFFFF1FF).w -> jsr $0F7960 / nop,
    // which does both) plays the title menu's select sound, $22: the game leaves in silence.
    {0x000746, {0x42, 0x38, 0xF1, 0xFC, 0x42, 0x38, 0xF1, 0xFF}, {0x4E, 0xB9, 0x00, 0x0F, 0x79, 0x60, 0x4E, 0x71}},
    {0x0F7960, std::vector<uint8_t>(18, 0xFF),
               {0x70, 0x22, 0x4E, 0xB9, 0x00, 0x0F, 0x90, 0x00, 0x42, 0x38, 0xF1, 0xFC, 0x42, 0x38, 0xF1, 0xFF, 0x4E, 0x75}},
    {0x0F7728, {0xFF, 0xFF}, {0x48, 0x6E}},                          // (the checksum)
};
// Surround's sound requests (applied while Surround plays; surround.h): SoundCommand ($0F9000)
// writes each sound asked for to $A130FF first, so the mix can place some effects round the
// room. cmp.b #$F0,d0 / bcc.s  ->  jmp $0F7860: the write, then the same.
const RomPatch kSoundRequestPatches[] = {
    {0x0F9000, {0xB0, 0x3C, 0x00, 0xF0, 0x64, 0x34}, {0x4E, 0xF9, 0x00, 0x0F, 0x78, 0x60}},
    {0x0F7860, std::vector<uint8_t>(24, 0xFF),
               {
                0x13, 0xC0, 0x00, 0xA1, 0x30, 0xFF, 0xB0, 0x3C, 0x00, 0xF0, 0x64, 0x06,
                0x4E, 0xF9, 0x00, 0x0F, 0x90, 0x06, 0x4E, 0xF9, 0x00, 0x0F, 0x90, 0x3A}},
    {0x0F772A, {0xFF, 0xFF}, {0x35, 0x09}},                          // (the checksum)
};
Cheats g_cheats;

bool g_wide_play_setting = false;   // the setting (it plays only with widescreen on)
bool g_wide_play = false;           // the Wide Play Area's patches are in
int g_patched = 0;                  // which sets are in: 1 widescreen's streaming, 2 Wide Play Area,
                                    // 4 Invincibility, 8 Infinite Lives, 16 Infinite Continues,
                                    // 32 Extra Sound Channels, 64 Twin-stick,
                                    // 128 Surround's sound requests
bool g_extra_channels = false;      // the Extra Sound Channels setting
bool g_twin_stick = false;          // the Twin-Stick setting

// Twin-stick's aims, one for each player, given by the window (or --aim): a direction (a stick's
// x, y, or the mouse's movement added up). Kept until another comes: the star stays where it was
// aimed.
struct Aim {
    bool given = false;
    float x = 0, y = 0;
};
Aim g_aim[2];
uint16_t g_aim_object;              // the ship whose routine asks ($A130FB, written a byte at a time)
uint8_t g_aim_angle, g_last_angle[2];
int g_start_chosen;                 // players picked on the title menu since the window asked ($A130FD)
// The game's vertical menu on screen ($A130E1-$A130E7), and the item the mouse asks for.
struct GameMenu {
    int x = 0, y = 0, count = 0, cursor = 0;
    long long frame = -10;          // when it last waited for a frame (it is up while that's recent)
    uint8_t pick = 0xFF;
} g_menu;
// When Player Select ($A130E9) and Options ($A130EB) last waited for a frame.
long long g_player_select_frame = -10, g_options_frame = -10;

// Whether a screen that last waited at `frame` is still up.
bool screen_up(long long frame)
{
    return g_twin_stick && frame <= native::frame && native::frame - frame <= 2;
}

// A reset starts the frame count again: no screen is up, whatever frame it was last seen.
void forget_screens()
{
    g_menu = {};
    g_player_select_frame = g_options_frame = -10;
    g_start_chosen = 0;
    smooth_enemies::clear();
    lights::clear();
}
bool g_last_valid[2];

// $A130FB: whether the ship's player aims (the angle then ready at $A130FD).
uint8_t patch_read(uint32_t address)
{
    if (address == 0xA130FD)
        return g_aim_angle;
    if (address == 0xA130E5)                        // (the item the mouse is on: once)
        return std::exchange(g_menu.pick, 0xFF);
    if (address < 0xA130FB)
        return 0xFF;
    const uint8_t* ram = g_bus.ram;
    const uint16_t o = g_aim_object;
    // The ship's player block ($14 of its object): $F246 for player 1, $F25A for player 2.
    const int p = (ram[(o + 0x14) & 0xFFFF] << 8 | ram[(o + 0x15) & 0xFFFF]) == 0xF25A ? 1 : 0;
    const Aim& aim = g_aim[p];
    if (!aim.given) {                               // (none yet: the game's own steering)
        g_aim_angle = g_last_angle[p];
        return g_last_valid[p];
    }
    // The star's circle is half as wide again as it is tall (sub_00E5E2: 3 and 2 times its
    // distance): the angle whose point on it lies the way aimed. 0 is right, $40 down.
    const double angle = std::atan2(aim.y / 2.0, aim.x / 3.0) * 128.0 / 3.14159265358979323846;
    g_aim_angle = g_last_angle[p] = uint8_t(int(std::lround(angle)) & 0xFF);
    g_last_valid[p] = true;
    return 1;
}

void patch_write(uint32_t address, uint8_t value)
{
    if (address == 0xA130E1)
        g_menu.x = value;
    else if (address == 0xA130E3)
        g_menu.y = value;
    else if (address == 0xA130E5)
        g_menu.cursor = value;
    else if (address == 0xA130E9)
        g_player_select_frame = native::frame;
    else if (address == 0xA130EB)
        g_options_frame = native::frame;
    else if (address == 0xA130E7) {
        g_menu.count = value;
        g_menu.frame = native::frame;
    } else if (address == 0xA130FB)
        g_aim_object = uint16_t(g_aim_object << 8 | value);
    else if (address == 0xA130FD)
    {
        g_start_chosen = value ? 2 : 1;             // (the title menu's 1PLAY or 2PLAY START)
        std::printf("Title menu: %d player%s\n", g_start_chosen, g_start_chosen == 2 ? "s" : "");
    }
    else if (address == 0xA130FF) {
        g_sound.request(value);
    }
}

template <size_t N>
bool patches_match(const RomPatch (&patches)[N])
{
    for (const RomPatch& p : patches)
        if (p.address + p.classic.size() > g_bus.rom.size()
            || (std::memcmp(&g_bus.rom[p.address], p.classic.data(), p.classic.size()) != 0
                && std::memcmp(&g_bus.rom[p.address], p.modern.data(), p.modern.size()) != 0))
            return false;
    return true;
}

template <size_t N>
void apply_patches(const RomPatch (&patches)[N], bool on)
{
    for (const RomPatch& p : patches) {
        const std::vector<uint8_t>& bytes = on ? p.modern : p.classic;
        std::memcpy(&g_bus.rom[p.address], bytes.data(), bytes.size());
    }
}

bool wide_play_available() { return patches_match(kWidePlayPatches); }

uint64_t rom_hash();

// While the window starts, its settings come one at a time: the patches wait for all of them
// (start_patches), so that only the sets the game will run are translated.
bool g_patches_wait = false;

Cheats g_cli_cheats;                                // --cheat: kept on in the window too
bool g_cli_glow = false;                            // --glow: Visual Effects on in the window too
bool g_cli_dark_cave = false;                       // --dark-cave: Dark Cave on in the window too

// Which patch sets the settings ask for, in the attract sequence or out of it.
int wanted_patches(bool attract)
{
    // The cheats and Twin-Stick are left out of the attract sequence: its demo replays recorded
    // input, which the cheats change and Twin-Stick's few cycles a frame can put out of step.
    const bool cheats = !attract;
    return (g_widescreen && g_wide_play_setting && wide_play_available() ? 2 : 0)
           | (cheats && g_cheats.invincibility && patches_match(kInvincibilityPatches) ? 4 : 0)
           | (cheats && g_cheats.infinite_lives && patches_match(kInfiniteLivesPatches) ? 8 : 0)
           | (cheats && g_cheats.infinite_continues && patches_match(kInfiniteContinuesPatches) ? 16 : 0)
           | (g_extra_channels && patches_match(kExtraChannelsPatches) ? 32 : 0)
           | (cheats && g_twin_stick && patches_match(kTwinStickPatches) ? 64 : 0)
           | (g_sound.apart && patches_match(kSoundRequestPatches) ? 128 : 0)
           | (cheats && g_cheats.rapid_fire && patches_match(kRapidFirePatches) ? 256 : 0)
           | (cheats && g_cheats.fast_movement && patches_match(kFastMovementPatches) ? 512 : 0)
           | (cheats && g_cheats.fast_charge && patches_match(kFastChargePatches) ? 1024 : 0);
}

// Puts those patch sets in and takes the others out, and switches to that ROM's translation.
void set_patches(int want)
{
    if (want == g_patched)
        return;
    rom_hash();                                     // (taken from the ROM as it came, for save states)
    apply_patches(kWidePlayPatches, want & 2);
    apply_patches(kInvincibilityPatches, want & 4);
    apply_patches(kInfiniteLivesPatches, want & 8);
    apply_patches(kInfiniteContinuesPatches, want & 16);
    apply_patches(kExtraChannelsPatches, want & 32);
    apply_patches(kTwinStickPatches, want & 64);
    apply_patches(kSoundRequestPatches, want & 128);
    apply_patches(kRapidFirePatches, want & 256);
    apply_patches(kFastMovementPatches, want & 512);
    apply_patches(kFastChargePatches, want & 1024);
    if ((want ^ g_patched) & 32) {
        g_sound.silence_effect_chips();            // (an effect playing there stops)
        g_sound.extra = want & 32;
        if (g_sound.extra)
            g_sound.end_console_effects();
    }
    g_patched = want;
    g_wide_play = want & 2;
    if (native::live) {
        std::string error;
        if (!native::init(g_bus.rom, &error, want)) {
            std::fprintf(stderr, "jit: %s (the interpreter runs everything)\n", error.c_str());
            native::live = false;
        }
    }
}

// As the settings say now. Between frames.
void update_wide_play()
{
    if (!g_patches_wait)
        set_patches(wanted_patches(in_attract(g_bus.ram)));
}

// The window's settings are all in: the patches go in, and the sets for both the attract sequence
// and the game are translated now (about 0.2 s each), so that neither stops the game later.
// `translate`: main left the first translation, and the reset after it, for here.
void start_patches(bool translate)
{
    g_patches_wait = false;
    update_wide_play();
    if (translate) {
        std::string error;
        if (!native::init(g_bus.rom, &error, g_patched))
            std::fprintf(stderr, "jit: %s (the interpreter runs everything)\n", error.c_str());
        native::cpu_reset();
    }
    if (native::live) {
        const int now = g_patched;
        set_patches(wanted_patches(!in_attract(g_bus.ram)));
        set_patches(now);
    }
}

// ---------------------------------------------------------------------------
// Widescreen's strip sprites
// ---------------------------------------------------------------------------
// The game draws only objects marked on screen (bit 0 of their first byte), which it sets
// each frame for objects whose box overlaps X 0-319 ($007876), and many objects' own code reads
// that mark. So the game is left alone, and the port draws the objects that lie wholly in the
// widened strips itself: the sprite builder's work ($0104BA), done again for them, read-only.

uint16_t ram_w(uint32_t a) { return uint16_t(g_bus.ram[a & 0xFFFF] << 8 | g_bus.ram[(a + 1) & 0xFFFF]); }
uint8_t rom_b(uint32_t a) { return a < g_bus.rom.size() ? g_bus.rom[a] : 0; }
uint32_t rom_l(uint32_t a) { return uint32_t(rom_b(a) << 24 | rom_b(a + 1) << 16 | rom_b(a + 2) << 8 | rom_b(a + 3)); }

// Objects the console never shows, though they carry a picture, waiting just outside its view,
// which widescreen would: stage 5's fish generators ($011D0E, made by sub_011CDA), parked just
// past the right edge with a fish's picture, releasing a fish every 32 frames.
bool never_shown(uint16_t obj)
{
    const uint32_t routine = (uint32_t(ram_w(obj + 0xA)) << 16 | ram_w(obj + 0xC)) & 0xFFFFFF;
    return routine == 0x011D0E;
}
// Smooth Scrolling (Enhancements > Graphics; Modern, GPU renderer): the picture is drawn
// kSubpixels texels per game pixel across and each line's planes are moved by a fraction of a
// pixel towards where their steps say they should be (smooth_scroll.cpp, CoI's). Sprites of
// objects placed in the level (flag bit 1: X less the camera $FFF22A) move with that camera's
// own fraction; those placed on the screen (the Bioships, their shots, most enemies) don't.
constexpr int kSubpixels = 8;
bool g_smooth_scroll = false;
int g_picture_scale = 1;                            // texels per game pixel of the last frame run
ScrollSmoother g_smoother;
// Smooth Scrolling with an upscaler (hqx, cleanEdge): they work on whole pixels, so the frame is
// drawn as LayeredFrame's eight layers at whole pixels (on the CPU), with each line's shifts, and
// the display upscales each layer and moves it by its fraction of a pixel (display.cpp's
// draw_layers, as CoI's). kLayerMargin pixels beyond each side are drawn too, to move in.
// --layers-check: each layered line is also drawn flat, unmoved, and compared with the layers
// stacked (without Smooth Scrolling, so every shift is 0).
constexpr int kLayerMargin = 2;
bool g_layered_wanted = false, g_layered = false;   // asked for; the last frame was layered
bool g_layers_check = false;
long long g_layers_differ = 0, g_layer_lines = 0;
std::vector<uint32_t> g_layer_pixels[LayeredFrame::kLayers];
float g_layer_shifts[Vdp::kScreenHeight * 4];
uint32_t g_layer_backdrop[Vdp::kScreenHeight];
int g_layer_width = 0, g_layer_clip = 0;            // the layers' texels across; the view's pixels
// The layers drawn by the GPU renderer (GpuVdp::render_layers) this frame, not render_layer_line;
// --gpu-layers-check: both, each layer of the GPU's compared with the CPU's.
bool g_gpu_layers = false, g_gpu_layers_check = false, g_gpu_layers_drawn = false;
int g_gpu_layer_left = 0;
long long g_gpu_layer_frames = 0, g_gpu_layer_differ = 0;
// --strip-check FILE (testing; draws in layers): follows each plane's pixels from frame to frame
// by their line's scroll; a pixel that changes while it scrolls (a piece of the level popping in)
// is counted by where it is (left strip, the console's view, right strip), a line a frame and
// plane in FILE: frame plane region pixels x0 x1 y0 y1 (screen X, 0-399 wide).
FILE* g_strip_check = nullptr;
struct PlaneFrame {
    // Plane A, plane B (high over low), the level's sprites (their layers: with Smooth Scrolling,
    // SpritesLow and SpritesHigh), per layer texel; for the sprites only pixels appearing count.
    std::vector<uint32_t> px[3];
    int hs[Vdp::kScreenHeight][3];
    bool skip[Vdp::kScreenHeight];                  // window line, or a column-scrolled frame
    int vs[3];
    int stride = 0, margin = 0, width = 0;
    bool valid = false;
};
PlaneFrame g_planes[2];                             // this frame, the last
long long g_strip_columns[3][512];                  // changed pixels by plane and screen X, over the run
// Per sprite table entry (and per strip sprite): 1 if its object is placed in the level, with
// the camera they were built with; as built, and as sent to the VDP (sprite_table_sent).
std::vector<uint8_t> g_sprite_level_built, g_sprite_level, g_extra_level_built, g_extra_level;
int g_sprite_camera_built = 0, g_sprite_camera = 0;
int g_sprite_camera_y_built = 0, g_sprite_camera_y = 0;   // ($FFF22E, for --strip-check)


// Sprites (sprite table format) for the objects the builder would draw if their box were in the
// view from -kWideMargin to 320 + kWideMargin, but which it doesn't draw. With `all`, for every
// object the builder would draw, on screen or not (to check this against the game's own table).
std::vector<uint8_t> strip_sprites(bool all, std::vector<uint16_t>* owners = nullptr)
{
    std::vector<uint8_t> out;
    static const int kHalfH[16] = {4, 8, 12, 16, 4, 8, 12, 16, 4, 8, 12, 16, 4, 8, 12, 16};
    static const int kHalfW[16] = {4, 4, 4, 4, 8, 8, 8, 8, 12, 12, 12, 12, 16, 16, 16, 16};
    uint16_t obj = 0xA5E2;
    int count = ram_w(0xA5A6);                      // (the loop starts at its dbra)
    for (int guard = 0; count > 0 && guard < 1024; guard++) {
        obj = ram_w(obj + 4);                       // the next object in drawing order
        const uint16_t word = ram_w(obj);
        if (!word)
            continue;                               // (an empty slot: not counted)
        count--;
        const uint8_t flags = g_bus.ram[obj];
        const int8_t blink = (int8_t)g_bus.ram[obj + 0x2A];
        if (blink >= 0 && (int8_t)g_bus.ram[obj + 0x2B] == blink)
            continue;                               // its blink counter ran out this frame
        const bool tile_row = (g_bus.ram[obj + 1] & 0x20) != 0;
        if (tile_row && !all)
            continue;                               // (a row of tiles: never culled across)
        const int index = g_bus.ram[obj + 0x28] + (int16_t)ram_w(obj + 0x26);
        if ((int16_t)ram_w(obj + 0x26) < 0)
            continue;
        int x = (int16_t)ram_w(obj + 0x2C), y = (int16_t)ram_w(obj + 0x30);
        if (flags & 2)
            x -= (int16_t)ram_w(0xF22A), y -= (int16_t)ram_w(0xF22E);
        const uint32_t map = rom_l(0x1C000 + (index & 0x3FFF) * 4) & 0xFFFFFF;
        if (!all) {
            // The box test ($007876), widened.
            if (flags & 1)
                continue;                           // drawn by the game
            if (never_shown(obj))
                continue;
            int x0 = (int8_t)rom_b(map - 4), x1 = (int8_t)rom_b(map - 3);
            int y0 = (int8_t)rom_b(map - 2), y1 = (int8_t)rom_b(map - 1);
            if (flags & 8)
                std::swap(x0, x1), x0 = -x0, x1 = -x1;
            if (flags & 0x10)
                std::swap(y0, y1), y0 = -y0, y1 = -y1;
            x0 += x, x1 += x, y0 += y, y1 += y;
            if (x1 <= -kWideMargin || x0 >= 320 + kWideMargin || y1 <= 0 || y0 >= (int16_t)ram_w(0xF116))
                continue;
        } else if (!(flags & 1)) {
            continue;
        }
        const int16_t base = (int16_t)ram_w(0x2C08 + index * 2);
        if (base < 0)
            continue;
        uint16_t attr = uint16_t((word & 0xF800) ^ (g_bus.ram[0xF11C] ? 0x8000 : 0));
        attr = uint16_t(attr | uint16_t(base + ram_w(0xF112)));
        uint32_t p = map - 4;
        if (tile_row) {                             // (the Spin Laser, $010576: +$52 cells, 4 a sprite)
            int cells = ram_w(obj + 0x52);
            if (!cells)
                continue;
            const uint8_t size = rom_b(p - 4);
            const int dy = (int8_t)rom_b(p - 1);
            const int sy = 0x80 + y + ((attr & 0x1000) ? -dy : dy) - kHalfH[size & 15];
            for (int sx = 0x80 + x; cells > 0 && out.size() < 80 * 8; cells -= 4, sx += 32) {
                const uint8_t e[8] = {uint8_t(sy >> 8), uint8_t(sy), uint8_t(size - (cells < 4 ? (4 - cells) << 2 : 0)), 0,
                                      uint8_t(attr >> 8), uint8_t(attr), uint8_t(sx >> 8), uint8_t(sx)};
                out.insert(out.end(), e, e + 8);
                if (owners)
                    owners->push_back(obj);
            }
            continue;
        }
        for (int piece = 0; piece < 64; piece++) {
            int dy = (int8_t)rom_b(p - 1), dx = (int8_t)rom_b(p - 2);
            const uint8_t size = rom_b(p - 4);
            const int8_t next = (int8_t)rom_b(p - 3);
            p -= 4;
            if (attr & 0x0800)
                dx = (int8_t)-dx;
            if (attr & 0x1000)
                dy = (int8_t)-dy;
            const int sx = 0x80 + x + dx - kHalfW[size & 15], sy = 0x80 + y + dy - kHalfH[size & 15];
            const uint8_t e[8] = {uint8_t(sy >> 8), uint8_t(sy), size, 0, uint8_t(attr >> 8), uint8_t(attr),
                                  uint8_t(sx >> 8), uint8_t(sx)};
            out.insert(out.end(), e, e + 8);
            if (owners)
                owners->push_back(obj);
            if (!next)
                break;
            attr = uint16_t(attr + next);
        }
    }
    return out;
}

// The strip sprites to draw: built whenever the game sends its sprite table to the VDP (VInt
// copies its buffer at $FF394E when the builder has left a count in $F110), from the objects as
// the game's builder saw them, so they stay in step with the game's own sprites (on frames the
// game runs late, too).
std::vector<uint8_t> g_strip_sprites;
constexpr uint32_t kSpriteBuffer = 0xFF394E;

std::vector<uint8_t> g_strips_built, g_all_built;   // at the builder's last run
uint16_t g_last_count = 0;                          // $F110 on the last line
uint64_t g_last_table = 0;                          // $F110 and the buffer, on the last line

// ---------------------------------------------------------------------------
// Wide Play Area's entrances
// ---------------------------------------------------------------------------
// The game makes most enemies just past the console's edge (the squids' spawner at X 350 or so),
// so in the Wide Play Area they appeared inside the strips, the big ones' first 10 pixels at
// once. Making them further out would change when they reach the console's view. Instead an
// object that appears inside a strip, away from any object already there (so not a shot or an
// explosion's piece), is drawn moved out to the screen's edge and slides to where it is, at
// least 2 pixels a frame and fast enough to be there before it reaches the console's view (one
// made right at the console's edge, as power-ups are, within a few frames of crossing it).
// Objects appearing together (a formation, an enemy of several objects) move as one. Only the
// picture moves: the game sees, and collides with, the object where it is.
struct ObjectBox {
    int x0, x1, y0, y1;
    bool drawn;                                     // (marked on screen)
};
struct Entrance {
    int offset;                                     // pixels right (+) or left (-) of where it is
    int last_edge;                                  // its box's inner edge last time
};
std::map<uint16_t, ObjectBox> g_last_boxes;         // every object with a picture, last time
std::map<uint16_t, Entrance> g_entrances;
std::vector<int> g_sprite_dx_built, g_sprite_dx;    // per sprite table entry, pixels
constexpr int kHideSprite = 0x7FFF;                 // (in g_sprite_dx: not drawn)

bool object_box(uint16_t obj, ObjectBox& b)
{
    const int16_t first = (int16_t)ram_w(obj + 0x26);
    if (first < 0)
        return false;
    const int index = g_bus.ram[obj + 0x28] + first;
    const uint32_t map = rom_l(0x1C000 + (index & 0x3FFF) * 4) & 0xFFFFFF;
    const uint8_t flags = g_bus.ram[obj];
    int x = (int16_t)ram_w(obj + 0x2C), y = (int16_t)ram_w(obj + 0x30);
    if (flags & 2)
        x -= (int16_t)ram_w(0xF22A), y -= (int16_t)ram_w(0xF22E);
    int x0 = (int8_t)rom_b(map - 4), x1 = (int8_t)rom_b(map - 3);
    int y0 = (int8_t)rom_b(map - 2), y1 = (int8_t)rom_b(map - 1);
    if (flags & 8)
        std::swap(x0, x1), x0 = -x0, x1 = -x1;
    if (flags & 0x10)
        std::swap(y0, y1), y0 = -y0, y1 = -y1;
    b = {x0 + x, x1 + x, y0 + y, y1 + y, (flags & 1) != 0};
    return true;
}

void update_entrances()
{
    static const bool log = std::getenv("BHB_ENTRANCE_LOG") != nullptr;   // (each entrance, each frame)
    constexpr int kRight = 320 + kWideMargin, kLeft = -kWideMargin;
    std::map<uint16_t, ObjectBox> boxes;
    uint16_t obj = 0xA5AE;
    for (int guard = 0; guard < 256; guard++) {    // the object list ($007816)
        obj = ram_w(obj + 8);
        if (!ram_w(obj))
            break;
        ObjectBox b;
        if (!never_shown(obj) && object_box(obj, b))
            boxes[obj] = b;
    }
    // The ones moving in already.
    for (auto it = g_entrances.begin(); it != g_entrances.end();) {
        const auto found = boxes.find(it->first);
        Entrance& e = it->second;
        if (found == boxes.end()) {
            it = g_entrances.erase(it);
            continue;
        }
        const ObjectBox& b = found->second;
        const bool right = e.offset > 0;
        const int edge = right ? b.x0 : b.x1;
        const int speed = right ? e.last_edge - edge : edge - e.last_edge;   // towards the view
        const int to_go = right ? b.x0 - 320 : -b.x1;    // before the console's view
        int step = 2;
        if (to_go <= 0)                             // (made at the console's edge: there quickly)
            step = std::max(4, std::abs(e.offset) / 4);
        else if (speed > 0)
            step = std::max(step, (std::abs(e.offset) * speed + to_go - 1) / to_go);
        e.offset = right ? std::max(0, e.offset - step) : std::min(0, e.offset + step);
        e.last_edge = edge;
        if (log)
            std::printf("  entrance %04X: frame %d box X %d-%d offset %d\n", it->first, native::frame, b.x0, b.x1, e.offset);
        if (!e.offset)
            it = g_entrances.erase(it);
        else
            ++it;
    }
    // New ones inside a strip, away from anything that was there.
    auto near = [](const ObjectBox& a, const ObjectBox& b, int gap) {
        return a.x0 - gap < b.x1 && b.x0 - gap < a.x1 && a.y0 - gap < b.y1 && b.y0 - gap < a.y1;
    };
    std::vector<std::pair<uint16_t, int>> fresh;
    for (const auto& [o, b] : boxes) {
        if (g_last_boxes.count(o) || b.y1 <= 0 || b.y0 >= (int16_t)ram_w(0xF116))
            continue;
        int offset = 0;
        if (b.x0 >= 320 && b.x0 < kRight)
            offset = kRight - b.x0;
        else if (b.x1 <= 0 && b.x1 > kLeft)
            offset = kLeft - b.x1;
        if (!offset)
            continue;
        bool alone = true;
        for (const auto& [p, last] : g_last_boxes)
            if (last.drawn && near(b, last, 8))
                alone = false;
        static const bool popin = std::getenv("BHB_POPIN_LOG") != nullptr;   // (testing)
        if (popin && offset > 0)
            std::printf("popin: frame %d object %04X routine %06X level %d box X %d-%d Y %d-%d alone %d\n",
                        native::frame, o, (ram_w(o + 0xA) << 16 | ram_w(o + 0xC)) & 0xFFFFFF, (g_bus.ram[o] & 2) != 0,
                        b.x0, b.x1, b.y0, b.y1, alone);
        if (alone)
            fresh.push_back({o, offset});
    }
    // Together: objects appearing side by side, or in a chain of neighbours (a formation), take
    // the largest offset among them.
    for (bool changed = true; changed;) {
        changed = false;
        for (auto& [o, offset] : fresh)
            for (const auto& [p, other] : fresh)
                if ((offset > 0) == (other > 0) && near(boxes[o], boxes[p], 32) && std::abs(other) > std::abs(offset)) {
                    offset = other;
                    changed = true;
                }
    }
    for (const auto& [o, offset] : fresh) {
        g_entrances[o] = {offset, offset > 0 ? boxes[o].x0 : boxes[o].x1};
        if (log)
            std::printf("entrance: frame %d object %04X box X %d-%d Y %d-%d offset %d\n", native::frame, o,
                        boxes[o].x0, boxes[o].x1, boxes[o].y0, boxes[o].y1, offset);
    }
    g_last_boxes = std::move(boxes);
}

// Each entry of the table the game has just built: how far to move it (its object's entrance).
// From the builder's copy, when it matches the game's table entry for entry.
void entrance_offsets()
{
    g_sprite_dx_built.clear();
    // (Objects never meant to be seen are looked for too: the Wide Play Area's on-screen test
    // takes in the strips, so the game draws those parked there itself.)
    bool hidden = false;
    for (uint16_t obj = 0xA5AE, guard = 0; guard < 256; guard++) {
        obj = ram_w(obj + 8);
        if (!ram_w(obj))
            break;
        hidden |= never_shown(obj);
    }
    if (g_entrances.empty() && !hidden)
        return;
    std::vector<uint16_t> owners;
    const std::vector<uint8_t> mine = strip_sprites(true, &owners);
    const int header = g_bus.ram[0xF11D] ? 2 : 0, count = std::min<int>(ram_w(0xF110), 80);
    for (int n = header; n < count; n++) {
        const size_t i = size_t(n - header);
        static const bool popin = std::getenv("BHB_POPIN_LOG") != nullptr;   // (testing)
        if (i >= owners.size()) {
            if (popin)
                std::printf("popin: frame %d table longer than the copy (%d of %d) with %d entrances\n",
                            native::frame, n, count, (int)g_entrances.size());
            return;
        }
        uint8_t e[8];
        std::memcpy(e, &g_bus.ram[(kSpriteBuffer + n * 8) & 0xFFFF], 8);
        e[3] = 0;
        if (std::memcmp(e, &mine[i * 8], 8) != 0) {
            if (popin)
                std::printf("popin: frame %d table differs from the copy at %d with %d entrances\n",
                            native::frame, n, (int)g_entrances.size());
            g_sprite_dx_built.clear();             // (not the table the copy expects: none moved)
            return;
        }
        const auto found = g_entrances.find(owners[i]);
        if (found != g_entrances.end() || never_shown(owners[i])) {
            g_sprite_dx_built.resize(n + 1, 0);
            g_sprite_dx_built[n] = never_shown(owners[i]) ? kHideSprite : found->second.offset;
        }
    }
}

// Whether an object moves with the level. The Bioships never do: in the ending they are placed in
// it, but keep pace with the camera ($01A94C, $01A99E), so its fraction would swing them about.
uint8_t in_level(uint16_t obj)
{
    return (g_bus.ram[obj] & 2) != 0 && ships::which((int16_t)ram_w(obj + 0x26)) < 0;
}

// Smooth Scrolling: which of the builder's new table's sprites (and of the strip sprites, from
// `extra_owners`) belong to objects placed in the level. The table is matched against the
// builder's work again (strip_sprites); if it doesn't match, none are (a pixel off for a frame).
void sprite_levels(const std::vector<uint16_t>& extra_owners)
{
    g_sprite_camera_built = (int16_t)ram_w(0xF22A);
    g_sprite_camera_y_built = (int16_t)ram_w(0xF22E);
    g_sprite_level_built.assign(80, 0);
    g_extra_level_built.assign(extra_owners.size() + 1, 0);
    for (size_t i = 0; i < extra_owners.size(); i++)
        g_extra_level_built[i] = in_level(extra_owners[i]);
    std::vector<uint16_t> owners;
    const std::vector<uint8_t> mine = strip_sprites(true, &owners);
    const int header = g_bus.ram[0xF11D] ? 2 : 0, count = std::min<int>(ram_w(0xF110), 80);
    for (int n = header; n < count; n++) {
        const size_t i = size_t(n - header);
        if (i >= owners.size())
            break;
        uint8_t e[8];
        std::memcpy(e, &g_bus.ram[(kSpriteBuffer + n * 8) & 0xFFFF], 8);
        e[3] = 0;
        if (std::memcmp(e, &mine[i * 8], 8) != 0) {
            g_sprite_level_built.assign(80, 0);
            return;
        }
        g_sprite_level_built[n] = in_level(owners[i]);
    }
}

// The object of each entry of the builder's new table, from entry `header` on (from the
// builder's work again; none if it doesn't match the table, as sprite_levels).
std::vector<uint16_t> table_owners()
{
    std::vector<uint16_t> owners;
    const std::vector<uint8_t> mine = strip_sprites(true, &owners);
    const int header = g_bus.ram[0xF11D] ? 2 : 0, count = std::min<int>(ram_w(0xF110), 80);
    for (int n = header; n < count; n++) {
        const size_t i = size_t(n - header);
        if (i >= owners.size())
            break;
        uint8_t e[8];
        std::memcpy(e, &g_bus.ram[(kSpriteBuffer + n * 8) & 0xFFFF], 8);
        e[3] = 0;
        if (std::memcmp(e, &mine[i * 8], 8) != 0) {
            owners.clear();
            break;
        }
    }
    return owners;
}

// Visual Effects: the sprites of the new table (and of the strips') that are drawn its own way
// (lights::own_drawing), as they are built, sent and shown.
std::vector<uint8_t> g_soft_built, g_soft, g_soft_extra_built, g_soft_extra;

// The Power Star's smooth roll (power_star.h): the objects shown, by player, stars then flashes,
// and the frame each is at. (Taken each time the builder runs: a pose changes when the table,
// which only has the drawing, doesn't.)
uint16_t g_star_objects[4] = {};
int g_star_poses_built[4] = {}, g_star_poses[4] = {};
// The Bioships' smooth poses (ships.h), by player: the object, and how it is posed.
uint16_t g_ship_objects[2] = {};
Vdp::OwnShip g_ships_built[2], g_ships[2];
void star_poses()
{
    for (int i = 0; i < 2; i++)
        if (g_ship_objects[i])
            g_ships_built[i].tilt = ram_w(g_ship_objects[i] + 0x4A), g_ships_built[i].clock = g_bus.ram[0xF1F3];
    for (int i = 0; i < 4; i++) {
        const uint16_t obj = g_star_objects[i];
        if (!obj)
            continue;
        const int drawing = g_bus.ram[obj + 0x28];
        g_star_poses_built[i] = i < 2 ? (drawing & 3) * 8 + (g_bus.ram[0xF1F3] & 7)     // (the roll's counter)
                                      : drawing * 4 + (g_bus.ram[obj + 0x29] >> 6);
    }
}

void soft_sprites_table(const std::vector<uint16_t>& extra_owners)
{
    g_soft_built.clear();
    g_soft_extra_built.clear();
    std::fill(g_star_objects, g_star_objects + 4, (uint16_t)0);
    std::fill(g_ship_objects, g_ship_objects + 2, (uint16_t)0);
    if (!lights::lighting())
        return;
    static const bool ships_good = ships::usable(g_bus.rom.data(), g_bus.rom.size());
    auto soft = [](uint16_t obj) -> uint8_t {
        const int first = (int16_t)ram_w(obj + 0x26), own = lights::own_drawing(first);
        const int ship = ships_good ? ships::which(first) : -1;
        if (ship >= 0) {                            // (drawn by its tilt, $00DCD0: not a still of it)
            const int tilt = ram_w(obj + 0x4A), clock = g_bus.ram[0xF1F3], shown = g_bus.ram[obj + 0x28];
            if (tilt < 0x10 || tilt > 0x4F0
                || (shown != ships::drawing(ship, tilt, clock) && shown != ships::drawing(ship, tilt, clock - 1 & 0xFF)))
                return 0;
            int slot = 0;
            if (g_ship_objects[slot] && g_ship_objects[slot] != obj && g_ship_objects[++slot] && g_ship_objects[slot] != obj)
                return 0;
            g_ship_objects[slot] = obj;
            g_ships_built[slot].ship = ship;
            return uint8_t(0x40 | slot);
        }
        if (own < 5 || own == 7)
            return (uint8_t)own;
        const int drawing = g_bus.ram[obj + 0x28];
        if (drawing > (own == 5 ? 3 : 2))
            return 0;
        int slot = (own - 5) * 2;                   // (the first of its kind, or the other player's)
        if (g_star_objects[slot] && g_star_objects[slot] != obj && g_star_objects[++slot] && g_star_objects[slot] != obj)
            return 0;
        g_star_objects[slot] = obj;
        return uint8_t(0x80 | power_star::lead(first + drawing) << 4 | slot);
    };
    bool any = false;                               // (seldom: the rest only when one is there)
    uint16_t obj = 0xA5E2;
    for (int left = ram_w(0xA5A6), guard = 0; left > 0 && guard < 1024 && !any; guard++) {
        obj = ram_w(obj + 4);
        if (!ram_w(obj))
            continue;
        left--;
        any = soft(obj) != 0;
    }
    if (!any)
        return;
    const std::vector<uint16_t> owners = table_owners();
    const int header = g_bus.ram[0xF11D] ? 2 : 0;
    g_soft_built.assign(80, 0);
    for (size_t i = 0; i < owners.size() && i + header < 80; i++)
        g_soft_built[i + header] = soft(owners[i]);
    g_soft_extra_built.resize(extra_owners.size());
    for (size_t i = 0; i < extra_owners.size(); i++)
        g_soft_extra_built[i] = soft(extra_owners[i]);
    // A ship's picture goes with its first sprite (in the table, or else in the strips).
    for (int slot = 0; slot < 2; slot++) {
        const uint16_t ship = g_ship_objects[slot];
        auto first = [&](std::vector<uint8_t>& list, auto entry) {
            for (size_t i = 0; ship && i < list.size(); i++) {
                if (list[i] != (0x40 | slot))
                    continue;
                list[i] |= 8;
                int x = (int16_t)ram_w(ship + 0x2C), y = (int16_t)ram_w(ship + 0x30);
                if (g_bus.ram[ship] & 2)
                    x -= (int16_t)ram_w(0xF22A), y -= (int16_t)ram_w(0xF22E);
                g_ships_built[slot].dx = x - ships::kLeft - (((entry(i, 6) << 8 | entry(i, 7)) & 0x1FF) - 128);
                g_ships_built[slot].dy = y - ships::kUp - (((entry(i, 0) << 8 | entry(i, 1)) & 0x3FF) - 128);
                return true;
            }
            return false;
        };
        if (!first(g_soft_built, [](size_t i, int b) { return g_bus.ram[(kSpriteBuffer + i * 8 + b) & 0xFFFF]; }))
            first(g_soft_extra_built, [](size_t i, int b) { return g_strips_built[i * 8 + b]; });
    }
    star_poses();
}

// Smooth Animations: the builder's new table, with the object of each entry.
void smooth_enemies_table()
{
    const std::vector<uint16_t> owners = table_owners();
    const int header = g_bus.ram[0xF11D] ? 2 : 0, count = std::min<int>(ram_w(0xF110), 80);
    frame_timing::Scope timed(frame_timing::Smooth);
    smooth_enemies::table_built(g_bus.ram, g_bus.rom.data(), g_bus.rom.size(), owners, header, count);
}

// Called each line: when the builder has just left a new table (its count in $F110 and the
// buffer), the objects are as it saw them, so the strip sprites are built now.
void check_sprite_builder()
{
    const uint16_t count = ram_w(0xF110);
    uint64_t table = 1469598103934665603ull ^ count;
    for (int i = 0; i < count * 8 && i < 640; i++)
        table = (table ^ g_bus.ram[(kSpriteBuffer + i) & 0xFFFF]) * 1099511628211ull;
    if (count && table != g_last_table) {
        g_strips_built.clear();
        std::vector<uint16_t> extra_owners;
        if (g_widescreen)
            g_strips_built = strip_sprites(false, &extra_owners);
        if (g_smooth_scroll)
            sprite_levels(extra_owners);
        if (g_wide_play) {
            update_entrances();
            entrance_offsets();
        } else if (!g_entrances.empty() || !g_last_boxes.empty()) {
            g_entrances.clear();
            g_last_boxes.clear();
            g_sprite_dx_built.clear();
        }
        static const bool test = std::getenv("BHB_STRIP_TEST") != nullptr;
        if (test)
            g_all_built = strip_sprites(true);
        if (smooth_enemies::enabled())
            smooth_enemies_table();
        soft_sprites_table(extra_owners);
        if (lights::enabled()) {                    // (lights.h: from the objects as the builder saw them)
            frame_timing::Scope timed(frame_timing::Lights);
            uint32_t colors[64];
            for (int i = 0; i < 64; i++)
                colors[i] = g_vdp.shown_color(i);
            lights::table_built(g_bus.ram, g_bus.rom.data(), g_bus.rom.size(), colors, g_widescreen ? kWideMargin : 0,
                                stage_of(g_bus.ram), g_shown_stage, g_vdp.reg[18] != 0, g_vdp.vram);
        }
    } else if (count && !g_last_count) {
        star_poses();                               // (the same table again)
    }
    g_last_count = count;
    g_last_table = table;
}

void sprite_table_sent()
{
    smooth_enemies::table_sent();
    lights::table_sent();
    g_strip_sprites = g_strips_built;
    g_soft = g_soft_built;
    std::copy(g_star_poses_built, g_star_poses_built + 4, g_star_poses);
    std::copy(g_ships_built, g_ships_built + 2, g_ships);
    g_soft_extra = g_soft_extra_built;
    g_sprite_dx = g_sprite_dx_built;
    g_sprite_level = g_sprite_level_built;
    g_extra_level = g_extra_level_built;
    g_sprite_camera = g_sprite_camera_built;
    g_sprite_camera_y = g_sprite_camera_y_built;
    static const bool test = std::getenv("BHB_STRIP_TEST") != nullptr;
    if (!test)
        return;
    // BHB_STRIP_TEST: the builder's copy, for every object it draws, against the game's buffer.
    static int checked = 0, differ = 0;
    const std::vector<uint8_t>& mine = g_all_built;
    std::vector<uint8_t> game;
    const int header = g_bus.ram[0xF11D] ? 2 : 0, count = ram_w(0xF110);
    for (int n = header; n < count && n < 80; n++) {
        uint8_t e[8];
        std::memcpy(e, &g_bus.ram[(kSpriteBuffer + n * 8) & 0xFFFF], 8);
        e[3] = 0;
        game.insert(game.end(), e, e + 8);
    }
    if (mine.empty() && count == 1 && !header)
        game.clear();                               // (the empty table's one blank entry)
    if (game.size() >= 78 * 8)                      // (the builder stops at 80)
        game.resize(std::min(game.size(), mine.size()));
    checked++;
    if (mine != game && differ++ < 10) {
        std::printf("strip test: frame %d differs (%zu vs %zu sprites)\n", native::frame, mine.size() / 8, game.size() / 8);
        size_t first = 0;
        while (first < mine.size() && first < game.size() && mine[first] == game[first])
            first++;
        first -= first % 8;
        for (int k = 0; k < 2; k++) {
            const std::vector<uint8_t>& v = k ? game : mine;
            std::printf("  %s from %zu:", k ? "game" : "mine", first / 8);
            for (size_t i = first; i < v.size() && i < first + 48; i++)
                std::printf("%s%02X", i % 8 ? "" : " ", v[i]);
            std::printf("\n");
        }
    }
    if (checked % 1000 == 0)
        std::printf("strip test: %d of %d tables differ\n", differ, checked);
}

// Widescreen, stage 1's descent: both planes, while not scrolled across. The game draws them for
// the console's view and leaves the rest of each plane as it happens to be:
// - the starfield (all 64 rows; plane A's stars are the nearer layer) is 48 columns wide while
//   the ship descends, plane B's then filling all 64 (about frame 2170 of the stage);
// - the game wipes each column by column from the left (plane A about frame 1910, plane B about
//   2250), plane A keeping stars in columns 48-63 until it scrolls again (about 2420);
// - then it draws plane B's sky picture into columns 0-47 and rows 25-62.
// So the left strip shows the starfield's columns 43-47 from 256 lines away (beside the view the
// same stars would show twice, in both strips), whether or not the game has filled columns
// 48-63; other pictures repeat within the 384 pixels they span (once columns 40-47 are drawn)
// or else within the console's 320; and each strip is empty once the view's column next to it
// is (the wipes pass the left strip first and the right one last).
struct StripB {
    bool active = false, starfield = false, left_empty = false, right_empty = false;
    int wrap = 0;
};
// Slowdown. Each frame the game's main loop runs the objects ($007816), builds the sprite list
// ($010674) and then waits at $007902 for VInt to set $FFF1FB. When the work takes longer than a
// frame, VInt comes first: that frame shows nothing new and the game updates every other frame.
int g_late_frames = 0;                              // frames in play where VInt came before the wait
// Enhancements > Gameplay > No Slowdown (Modern): a late frame's work is finished before VInt.
// The extra time comes at the start of vertical blanking, with the picture already drawn and
// the sound chips not run, so only the game's logic sees a faster processor.
bool g_no_slowdown = false;

int g_caught_up_frames = 0;                         // frames No Slowdown gave extra time
constexpr int kSlowdownLines = 262 * 3;             // (up to three more frames' worth)
constexpr int kLoadingLines = 262 * 10;             // (the same while interrupts are off, below)

bool at_frame_wait()
{
    const uint32_t pc = native::current_pc() & 0xFFFFFF;
    return pc >= 0x007902 && pc < 0x00790A;         // (bclr #7,$F1FB / beq.s: 8 bytes)
}

// The game turns interrupts off while it unpacks graphics into VRAM: the title's take 5 frames
// ($00131C), and the music, driven from VInt, stands still meanwhile.
bool interrupts_off()
{
    return (native::cpu_reg(M68K_REG_SR) & 0x0700) >= 0x0600;
}

bool in_play()
{
    return g_vdp.reg[18] != 0 && stage_of(g_bus.ram) > 0;   // (register 18: the score bar)
}

StripB g_strip_a, g_strip_b;

StripB stage1_plane(int base, int hs)
{
    StripB s;
    if ((g_vdp.reg[16] & 3) != 1 || ((g_vdp.reg[16] >> 4) & 3) != 1 || (g_vdp.reg[11] & 3) != 0
        || (hs & 511) != 0 || g_vdp.reg[18] == 0 || g_shown_stage != 1)
        return s;   // (register 18: see the level start rule below)
    bool cols[64] = {}, rows[64] = {};
    for (int row = 0; row < 64; row++)
        for (int col = 0; col < 64; col++) {
            const uint8_t* e = &g_vdp.vram[(base + (row * 64 + col) * 2) & 0xFFFF];
            if (e[0] | e[1])
                cols[col] = rows[row] = true;
        }
    auto all = [](const bool* from, const bool* to) { return std::all_of(from, to, [](bool u) { return u; }); };
    s.active = true;
    s.starfield = all(rows, rows + 64);
    s.left_empty = !cols[0];
    s.right_empty = !cols[39];
    s.wrap = all(cols + 40, cols + 48) ? 384 : 320;
    if (!s.starfield && all(cols, cols + 64))
        s.active = false;                           // (a full picture: as it is)
    return s;
}

// Widescreen: plane A drawn only 40 columns wide (the mother ship, as stage 1 opens and in the
// ending: its hull runs off the console's right edge) has its last 40 pixels repeated into the
// right strip, mirrored about that edge (judged to look better than a plain copy):
// true when plane A is 64 cells wide, not scrolled across, with columns 40-63 empty
// and something in 0-39. Stage 1 and the ending ($FFF1A9 past the last stage, no score bar)
// only: elsewhere a plane scrolled across can pass through a multiple of 512 with those columns
// empty for a frame or two (stage 6's destroyer, stage 7), and the right strip flickered.
bool plane_a_is_320_wide(int hs_a)
{
    const bool ending = g_bus.ram[0xF1A9] == 8 && g_vdp.reg[18] == 0;
    if ((g_vdp.reg[16] & 3) != 1 || (hs_a & 511) != 0 || (g_shown_stage != 1 && !ending))
        return false;
    const int base = (g_vdp.reg[2] & 0x38) << 10, rows = ((g_vdp.reg[16] >> 4) & 3) == 1 ? 64 : 32;
    bool used = false;
    for (int row = 0; row < rows; row++)
        for (int col = 0; col < 64; col++) {
            const uint8_t* e = &g_vdp.vram[(base + (row * 64 + col) * 2) & 0xFFFF];
            const bool set = (e[0] | e[1]) != 0;
            if (col >= 40 && set)
                return false;
            used |= set;
        }
    return used;
}

bool stage1_strip(const StripB& s, int view_x, int& plane_x, int& plane_y)
{
    const bool left = view_x < 0;
    if (left ? s.left_empty : s.right_empty) {
        plane_x = left ? (plane_x & 7) : 312 + (plane_x & 7);   // the view's empty edge column
        return true;
    }
    const int x = plane_x & 511;
    if (s.starfield) {
        if (!left)
            return false;                           // (columns 40-44: drawn with the rest)
        plane_x = x - 128;                          // columns 43-47, half the plane away
        plane_y += 256;
        return true;
    }
    if (x < s.wrap)
        return false;
    // Past the picture's right end, or left of its start.
    plane_x = x < (s.wrap + 512) / 2 ? x - s.wrap : x - 512 + s.wrap;
    return true;
}

// Widescreen's strips from the level map. The game draws each plane's tiles in 32-pixel chunks
// as its camera crosses a 32-pixel step ($008076, for plane A at $008048 and plane B at $008060,
// the steps at $FFF1B2 and $FFF1B4; a plane's scroll is minus its camera): from the old step O,
// moving right it draws chunk O+$180 and lets go of the one $1A0 behind that; moving left it
// draws O-$40 and lets go of the one $1A0 ahead. So the chunks held are those from 32 left of the
// step S to 384 right of it (13): the console's view and one chunk more on the left. The tiles
// come from a pool ($FFFFF1CC) sized for those 13 (with more held, as the port's first versions
// did, it ran out: a chunk drawn while it was empty stays without tiles on into the view, as
// stage 3's domes did). So the game streams as on the console, and the strips' pixels outside
// the chunks held (the left strip's outer 8 while the camera is under 8 past a step, the right
// strip's outer 8 while it is 24 or more past) are drawn by the port from the level map itself:
// the map at $FFFFF1BC (plane A) or $FFFFF1C0 (plane B) is a word giving its width, then a word
// per chunk giving the offset of the chunk's 256 words, LZ-packed (sub_007E58), in 4 columns
// of 64 rows. A word with bit 14 set names a source tile (its low 11 bits; the rest are the name
// table entry's flags), drawn from the VRAM tile the allocator gave it while it has one (its
// table at $FFFF3BCE, a long per source tile: the VRAM tile or negative, and a use count; so
// tiles the game animates stay live), else from the source tiles at the address in $FFFFF1C4;
// any other word is a fixed tile, entry | $6000.
uint16_t bus_word(uint32_t a)
{
    a &= 0xFFFFFF;
    if (a >= 0xFF0000)
        return ram_w(a);
    return uint16_t(rom_b(a) << 8 | rom_b(a + 1));
}

uint8_t bus_byte(uint32_t a)
{
    a &= 0xFFFFFF;
    return a >= 0xFF0000 ? g_bus.ram[a & 0xFFFF] : rom_b(a);
}

uint32_t ram_l(uint32_t a) { return uint32_t(ram_w(a)) << 16 | ram_w(a + 2); }

// A chunk's 256 words (column-major: word column * 64 + row), unpacked as sub_007E58 does.
// False where the game draws nothing (left of 0 or past the map's width).
bool unpack_chunk(uint32_t map, int x, uint16_t* out)
{
    if (x < 0 || (x & 0x3FE0) >= bus_word(map))
        return false;
    uint32_t a = map + bus_word(map + 2 + ((x & 0x3FE0) >> 4));
    uint16_t buffer[1024];
    int n = 0;
    buffer[n++] = bus_word(a);
    a += 2;
    uint16_t flags = 0;
    for (int bits = 0; n < 1024;) {
        if (bits == 0) {
            flags = bus_word(a);
            a += 2;
            bits = 16;
        }
        const bool literal = flags & 0x8000;
        flags = uint16_t(flags << 1);
        bits--;
        if (literal) {
            buffer[n++] = bus_word(a);
            a += 2;
            continue;
        }
        const int back = bus_byte(a) - 256, count = bus_byte(a + 1);
        a += 2;
        if (count == 0)
            break;
        for (int i = 0; i <= count && n < 1024; i++, n++)
            buffer[n] = n + back >= 0 ? buffer[n + back] : 0;
    }
    std::memcpy(out, buffer, 256 * sizeof(uint16_t));
    return true;
}

// The unpacked chunks most recently asked for, per plane.
struct MapChunk {
    uint32_t map = 0;
    int x = -1;
    bool drawn = false;
    uint16_t words[256];
};
MapChunk g_map_chunks[2][16];

const MapChunk& map_chunk(int plane, uint32_t map, int x)
{
    x &= ~31;
    MapChunk& c = g_map_chunks[plane][(x >> 5) & 15];
    if (c.map != map || c.x != x) {
        c.map = map;
        c.x = x;
        c.drawn = unpack_chunk(map, x, c.words);
    }
    return c;
}

// The tile allocation table ($FF3BCE, 4 bytes for each of the map's 2048 tile sources) as it
// was when the frame began. The game hands a new chunk's sources their VRAM tiles during the
// frame, but their art reaches VRAM only in the next vertical blank: read live, the frame a
// chunk came in showed a column of other tiles in the right strip (stage 6's destroyer).
uint8_t g_alloc_seen[0x2000];
// Each frame's strip state for a plane.
struct MapStrip {
    bool active = false;
    int camera = 0;             // the scroll drawn: level X at view X 0
    int held_from = 0, held_to = 0;     // level X of the chunks surely in VRAM
    uint32_t map = 0;
    int hs = 0;                         // the plane's horizontal scroll
    bool is_map = true;                 // the chunks held are the map's (see run_frame)
};
MapStrip g_map_strip[2];
bool g_strip_full_scroll;       // this frame scrolls each plane as a whole (see run_frame)
bool g_strip_line_scroll;       // a level scrolled by lines (stages 3 and 5) or 8-line rows
int g_strip_camera_a;           // plane A's camera as the frame's scroll was drawn (run_frame)

// A level's start in a stage scrolled by lines (stage 3's clouds and parallax): each line has its
// own scroll, so the camera can't say where X 0 is; but near the start (plane A's camera, the
// fastest line, within 120 of it) a pixel left of the view whose plane column lies in the 80
// before the plane's wrap is left of X 0, where the game draws nothing (seen as the left strip's
// clouds missing through stage 3's fade-in). It repeats the level from 64 pixels in, as the
// whole-plane rule does.
bool level_start_by_line(int view_x, int plane_x)
{
    return g_strip_line_scroll && view_x < 0 && g_strip_camera_a >= 0 && g_strip_camera_a < 120
           && (plane_x & 511) >= 512 - 80;
}

// A plane pixel at level X `level_x`, plane Y `plane_y`, from the map: palette | pixel (0 clear),
// or -1 where the map has nothing.
int map_pixel(int plane, int level_x, int plane_y, bool& priority)
{
    const MapChunk& c = map_chunk(plane, g_map_strip[plane].map, level_x);
    if (!c.drawn)
        return -1;
    const uint16_t word = c.words[((level_x >> 3) & 3) * 64 + ((plane_y & 511) >> 3)];
    uint16_t entry;
    uint32_t art = 0;                               // (0: the entry's VRAM tile)
    if (word & 0x4000) {
        const int source = word & 0x7FF;
        const uint16_t tile = uint16_t(g_alloc_seen[source * 4] << 8 | g_alloc_seen[source * 4 + 1]);
        entry = uint16_t((word & 0xF800) | (tile & 0x7FF));
        if (tile & 0x8000)
            art = ram_l(0xF1C4) + source * 32;
    } else {
        entry = word ? uint16_t(word | 0x6000) : 0;
    }
    priority = entry & 0x8000;
    int fx = level_x & 7, fy = plane_y & 7;
    if (entry & 0x0800) fx = 7 - fx;
    if (entry & 0x1000) fy = 7 - fy;
    const int offset = fy * 4 + (fx >> 1);
    const uint8_t pair = art ? bus_byte(art + offset) : g_vdp.vram[((entry & 0x7FF) * 32 + offset) & 0xFFFF];
    const int pixel = (fx & 1) ? pair & 15 : pair >> 4;
    return pixel ? ((entry >> 9) & 0x30) | pixel : 0;
}

// For an extend_plane rule: true where the strip pixel at view X `view_x` is outside the chunks
// held and the map has it (drawn by strip_cache, the plane coordinates left as they are).
// The level X a strip pixel at plane X `plane_x` shows, or INT_MIN where the chunk is held (in
// VRAM). The plane's 512 pixels hold the chunks from `held_from` to `held_to`; a plane X outside
// them is, in the right strip, the chunk to be drawn next past `held_to` and, in the left strip,
// the one let go before `held_from` (512 pixels less). (The plane's scroll, not the camera, puts
// it in a strip: with stage 6's offsets the camera says nothing of where the view is.)
int strip_level(const MapStrip& s, int plane_x)
{
    const int level_x = s.held_from + ((plane_x - s.held_from) & 511);
    if (level_x < s.held_to)
        return INT_MIN;
    const bool right = ((plane_x + s.hs) & 511) < 416;    // (view X 320-415; 416-511 is -96 to -1)
    return right ? level_x : level_x - 512;
}

// For an extend_plane rule: true where the strip pixel at plane X `plane_x` (its line's scroll
// applied) is outside the chunks held and the map has it (drawn by strip_cache, the plane
// coordinates left as they are).
bool map_strip_pixel(int plane, int plane_x)
{
    const MapStrip& s = g_map_strip[plane];
    if (!s.active || !s.is_map)
        return false;
    const int level_x = strip_level(s, plane_x & 511);
    return level_x != INT_MIN && map_chunk(plane, s.map, level_x).drawn;
}

// The GPU renderer (gpu_vdp.h): g_gpu is set while it is on (with an OpenGL context). It draws
// every frame from what run_frame captures of each line; with --gpu-vdp-check the CPU draws
// them too and each picture is compared.
GpuVdp* g_gpu = nullptr;
bool g_gpu_check = false;
int g_gpu_width = 0, g_gpu_left = 0;                // the frame being captured (render_line's width, left)
long long g_gpu_frames = 0, g_gpu_differ = 0;
// --log-scroll FILE (tools/scroll_study.py): each frame, as its lines are drawn, every line's
// horizontal scroll (Vdp::line_scroll, planes A and B) and VSRAM's first two words, int16 each;
// then the cameras $FFF1AA, $FFF1AE, $FFF22A, $FFF22E and registers 11 and 18.
std::FILE* g_scroll_log = nullptr;

// Draws one line as layers (g_layered) into their row `line`: `width` pixels of view from
// `margin` left of the original picture, kLayerMargin more each side; with the shifts that move
// them when drawn.
void render_layer_line(int line, int width, int margin)
{
    using L = Vdp::LineLayers;
    const int stride = width + 2 * kLayerMargin;
    Vdp::LineLayers layers;
    for (int i = 0; i < L::kCount; i++) {
        uint32_t* row = &g_layer_pixels[i][(size_t)line * stride];
        std::fill(row, row + stride, 0u);
        layers.layer[i] = row;
    }
    layers.sub_scale = kSubpixels;
    g_vdp.render_line(line, nullptr, stride, margin + kLayerMargin, 1, &layers);

    float* shift = &g_layer_shifts[line * 4];
    shift[0] = layers.window_line ? 0.0f : (float)layers.sub_a / kSubpixels;   // the window stays put
    shift[1] = g_smooth_scroll ? (float)g_vdp.sub_sprites_b / kSubpixels : 0.0f; // the level's sprites
    shift[2] = (float)layers.sub_b / kSubpixels;
    shift[3] = 0.0f;                                                            // the screen's sprites
    g_layer_backdrop[line] = layers.backdrop;

    if (g_strip_check) {
        PlaneFrame& f = g_planes[0];
        f.stride = stride, f.margin = margin, f.width = width;
        for (int p = 0; p < 3; p++) {
            f.px[p].resize((size_t)stride * Vdp::kScreenHeight);
            const uint32_t* hi = layers.layer[p == 2 ? L::SpritesHigh : p ? L::BHigh : L::AHigh];
            const uint32_t* lo = layers.layer[p == 2 ? L::SpritesLow : p ? L::BLow : L::ALow];
            for (int x = 0; x < stride; x++)
                f.px[p][(size_t)line * stride + x] = hi[x] ? hi[x] : lo[x];
        }
        g_vdp.line_scroll(line, f.hs[line][0], f.hs[line][1]);
        f.hs[line][2] = -g_sprite_camera;
        f.skip[line] = layers.window_line || (g_vdp.reg[11] & 0x04);
        f.vs[0] = g_vdp.vsram[0] & 0x3FF, f.vs[1] = g_vdp.vsram[1] & 0x3FF, f.vs[2] = g_sprite_camera_y & 0x3FF;
    }

    // Back to front (SpritesBLow just after SpritesLow), and the shift each layer moves by.
    static const int kOrder[L::kCount] = {L::BLow, L::ALow, L::SpritesLow, L::SpritesBLow,
                                          L::BHigh, L::AHigh, L::SpritesB, L::SpritesHigh};
    static const int kMoves[L::kCount] = {2, 0, 1, 2, 0, 3, 1, 3};   // by layer: shift's index
    // hqx blends each pixel with its neighbours, so parts of a layer hidden behind another
    // would bleed into its visible parts (the flat picture never has them). Where a layer
    // moves with the layer in front of it, its hidden pixels take the front pixel's colour.
    for (int x = 0; x < stride; x++) {
        int top = L::kCount - 1;
        while (top > 0 && !layers.layer[kOrder[top]][x])
            top--;
        const int front = kOrder[top];
        for (int i = 0; i < top; i++)
            if (shift[kMoves[kOrder[i]]] == shift[kMoves[front]])
                layers.layer[kOrder[i]][x] = layers.layer[front][x];
    }

    if (g_layers_check) {                           // the layers stacked, unmoved, against the flat line
        static uint32_t flat[Vdp::kMaxWidth];
        auto smooth = std::move(g_vdp.smooth_scroll);
        g_vdp.smooth_scroll = nullptr;
        g_vdp.render_line(line, flat, stride, margin + kLayerMargin, 1);
        g_vdp.smooth_scroll = std::move(smooth);
        int differ = 0, first = -1;
        for (int x = 0; x < stride; x++) {
            uint32_t c = layers.backdrop;
            for (int i = 0; i < L::kCount; i++)
                if (const uint32_t p = layers.layer[kOrder[i]][x])
                    c = p;
            if (c != flat[x] && differ++ == 0)
                first = x;
        }
        g_layer_lines++;
        if (differ && ++g_layers_differ <= 20)
            std::printf("layers: frame %d line %d differs in %d pixels, first at %d: %08X, flat %08X\n",
                        native::frame, line, differ, first, layers.layer[0][first], flat[first]);
    }
}

// --strip-check: this frame's planes against the last's (see g_strip_check).
void strip_check_frame()
{
    PlaneFrame &now = g_planes[0], &was = g_planes[1];
    now.valid = true;
    if (was.valid && was.stride == now.stride && was.margin == now.margin) {
        const int k = kLayerMargin, w = now.width, m = now.margin;
        for (int p = 0; p < 3; p++) {
            // (A line's plane row is its line + the vertical scroll: line y now showed at line y + dv.)
            int dv = (now.vs[p] - was.vs[p]) & 0x3FF;
            if (dv >= 0x200)
                dv -= 0x400;
            if (dv > 32 || dv < -32)
                continue;
            int count[3] = {}, box[3][4];
            for (auto& b : box)
                b[0] = b[2] = INT_MAX, b[1] = b[3] = INT_MIN;
            for (int y = 0; y < Vdp::kScreenHeight; y++) {
                const int yw = y + dv;
                if (yw < 0 || yw >= Vdp::kScreenHeight || now.skip[y] || was.skip[yw])
                    continue;
                const int d = was.hs[yw][p] - now.hs[y][p];
                if (d > 64 || d < -64)
                    continue;
                const uint32_t* a = &now.px[p][(size_t)y * now.stride];
                const uint32_t* b = &was.px[p][(size_t)yw * now.stride];
                for (int i = k; i < k + w; i++) {
                    const int j = i + d;
                    if (j < k || j >= k + w || a[i] == b[j] || (p == 2 && (!a[i] || b[j])))
                        continue;
                    const int x = i - k, r = x < m ? 0 : x >= m + 320 ? 2 : 1;
                    count[r]++;
                    if (x < 512)
                        g_strip_columns[p][x]++;
                    box[r][0] = std::min(box[r][0], x), box[r][1] = std::max(box[r][1], x);
                    box[r][2] = std::min(box[r][2], y), box[r][3] = std::max(box[r][3], y);
                }
            }
            for (int r = 0; r < 3; r++)
                if (count[r])
                    std::fprintf(g_strip_check, "%d %c %c %d %d %d %d %d\n", native::frame, "ABS"[p], "LVR"[r],
                                 count[r], box[r][0], box[r][1], box[r][2], box[r][3]);
        }
    }
    std::swap(g_planes[0], g_planes[1]);
}

void run_frame(std::vector<uint32_t>* pixels)
{
    update_wide_play();                             // (the cheats' patches: out in the attract sequence)
    watch_play_flag(g_bus.ram, g_vdp.reg[18] != 0);
    // Start cuts the attract demo off without a fade: its lights and sparks go with it.
    static bool was_title = false;
    const bool title = at_title(g_bus.ram);
    if (title && !was_title)
        lights::clear();
    was_title = title;
    // BHB_NO_EFFECTS=1 (testing): from frame 400 (after the start-up checksum) the game's effects
    // ($21-$4F: not the all-channel $20 and pause $BF) are silent, their entries in the sound
    // table ($0F9F9C) emptied, which the driver skips. The music as it is with none (sound.cpp's
    // BHB_CHIP_LOG).
    if (native::frame == 400 && std::getenv("BHB_NO_EFFECTS"))
        for (int id = 0x21; id < 0x50; id++)
            g_bus.rom[0xF9F9C + id * 2] = g_bus.rom[0xF9F9C + id * 2 + 1] = 0;
    // Cheats > Max Energy Seed Power: both players' Power Star power ($5 of each player block,
    // $FFF24B and $FFF25F; 0-2, one more for each seed of the weapon's colour) held at 2. The
    // game reads it each time it fires, and a seed of a new colour or a death lowers it.
    if (g_cheats.max_power && in_play() && !in_attract(g_bus.ram)) {
        g_bus.ram[0xF24B] = 2;
        g_bus.ram[0xF25F] = 2;
    }
    std::memcpy(g_alloc_seen, &g_bus.ram[0x3BCE], sizeof g_alloc_seen);
    g_vdp.start_frame();
    const int native_width = screen_width();
    const int margin = g_widescreen && native_width == 320 ? kWideMargin : 0;
    const int width = native_width + 2 * margin;
    g_layered = pixels && (g_layered_wanted || g_layers_check || g_strip_check);
    // (The smoother works at kSubpixels for the layers too: their shifts are fractions.)
    const int scale = g_smooth_scroll && !g_layered ? kSubpixels : 1;
    g_picture_scale = scale;
    // (While the GPU renderer draws the frame, the CPU's picture is only its size: not filled. With
    // Smooth Scrolling it is 8 times as wide, about 3 MB, and filling it each frame cost more than
    // emulating the frame on a phone: --frame-time.)
    if (pixels && g_gpu && !g_gpu_check && !g_layered)
        pixels->resize(width * scale * Vdp::kScreenHeight);
    else if (pixels)
        pixels->assign(width * scale * Vdp::kScreenHeight, 0xFF000000);
    g_gpu_layers = g_layered && g_gpu && g_gpu->layers_ready() && !g_layers_check && !g_strip_check;
    if (g_gpu)
        g_gpu->layered = g_gpu_layers;
    g_gpu_layer_left = margin + kLayerMargin;
    if (g_layered) {
        g_layer_width = width + 2 * kLayerMargin;
        g_layer_clip = width;
        for (std::vector<uint32_t>& l : g_layer_pixels)
            l.resize((size_t)g_layer_width * Vdp::kScreenHeight);
    }
    // Smooth Scrolling: the smoother keeps a history per line, so it is asked once a line (by
    // the GPU's capture, or here) and the shifts are kept for the CPU's line.
    static int shifts[Vdp::kScreenHeight][2];
    g_vdp.smooth_scroll = nullptr;
    g_vdp.sprite_level.clear();
    g_vdp.extra_sprite_level.clear();
    g_vdp.sub_sprites_b = 0;
    if (g_smooth_scroll) {
        g_smoother.begin_frame();
        g_vdp.sub_sprites_b = g_smoother.camera(-g_sprite_camera, g_layered ? kSubpixels : scale);
        g_vdp.sprite_level = g_sprite_level.empty() ? std::vector<uint8_t>(1, 0) : g_sprite_level;
        g_vdp.extra_sprite_level = g_extra_level.empty() ? std::vector<uint8_t>(1, 0) : g_extra_level;
        g_vdp.smooth_scroll = [](int line, int hs_a, int hs_b, int sc, int& sub_a, int& sub_b) {
            g_smoother.line(line, hs_a, hs_b, sc, sub_a, sub_b);
            shifts[line][0] = sub_a, shifts[line][1] = sub_b;
        };
    }
    g_vdp.extra_sprites.clear();
    if (margin)
        g_vdp.extra_sprites = g_strip_sprites;
    g_vdp.soft_sprites.clear();
    g_vdp.soft_extra_sprites.clear();
    if (lights::lighting() && !g_gpu_layers_check) {
        g_vdp.soft_sprites = g_soft;
        g_vdp.soft_extra_sprites = g_soft_extra;
        std::copy(g_ships, g_ships + 2, g_vdp.own_ships);
        g_vdp.own_rom = g_bus.rom.data(), g_vdp.own_rom_size = g_bus.rom.size();
        for (int i = 0; i < 4; i++)
            g_vdp.own_pictures[i] = (i < 2 ? power_star::star : power_star::flash)(g_bus.rom.data(), g_bus.rom.size(), g_star_poses[i]);
        if (!(g_bus.ram[0xF1FC] & 0x80))            // (not while paused)
            g_vdp.helix_phase = (g_vdp.helix_phase + 1) & 7;
    }
    {
        frame_timing::Scope timed(frame_timing::Smooth);
        smooth_enemies::apply(g_vdp);
    }
    lights::frame_start();                          // (the lights of the table shown in this frame)
    g_vdp.extend_plane_b = nullptr;
    g_vdp.extend_plane_a = nullptr;
    g_vdp.sprite_offset = nullptr;
    if (margin && pixels && g_wide_play && !g_sprite_dx.empty())
        g_vdp.sprite_offset = [](int index, int, uint16_t, int scale, int& dx, int& dy) {
            if ((size_t)index >= g_sprite_dx.size())
                return;
            if (g_sprite_dx[index] == kHideSprite)
                dy += 512 * scale;                  // (below the picture)
            else
                dx += g_sprite_dx[index] * scale;
        };
    const int hscroll = (g_vdp.reg[13] & 0x3F) << 10;
    // A plane holding only an object's picture, scrolled about an otherwise empty plane (the
    // final boss, plane B; stage 6's boss and what is left of its destroyer): out of the
    // console's view the game leaves it scrolled off to one side, where the 512-pixel plane
    // would wrap it into a strip (the beaten final boss at the left edge; a piece of stage 6's
    // destroyer, flashing with its boss, in the bottom left corner). While the score bar is up (on
    // through the fade after a stage, when the RAM already says no stage), when none of a
    // plane's columns is in the console's 320 pixels, its strips are left empty (a plane holding
    // the level always has some).
    for (int plane = 0; plane < 2; plane++) {
        g_plane_off_view[plane] = false;
        if (!(margin && pixels && (g_vdp.reg[11] & 3) == 0 && g_vdp.reg[18] != 0))
            continue;
        const int base = plane ? (g_vdp.reg[4] & 7) << 13 : (g_vdp.reg[2] & 0x38) << 10;
        const int hs = int16_t(g_vdp.vram[hscroll + plane * 2] << 8 | g_vdp.vram[hscroll + plane * 2 + 1]);
        bool any = false, shown = false;
        for (int col = 0; col < 64 && !shown; col++)
            for (int row = 0; row < 64; row++) {
                const int at = (base + (row * 64 + col) * 2) & 0xFFFF;
                if ((g_vdp.vram[at] << 8 | g_vdp.vram[at + 1]) & 0x7FF) {
                    const int view_x = (col * 8 + hs) & 511;
                    any = true;
                    shown = view_x < 316 || view_x > 512 - 4;   // (4 pixels or more in view)
                    break;
                }
            }
        g_plane_off_view[plane] = any && !shown;
    }
    if (g_plane_off_view[0])
        g_vdp.extend_plane_a = [](int view_x, int, int&, int&) { return view_x < 0 || view_x >= 320; };
    if (g_plane_off_view[1])
        g_vdp.extend_plane_b = [](int view_x, int, int&, int&) { return view_x < 0 || view_x >= 320; };
    g_shown_stage = shown_stage(g_bus.ram, g_vdp.reg[18] != 0);
    if (!g_vdp.extend_plane_a && margin && pixels && (g_vdp.reg[11] & 3) == 0
        && plane_a_is_320_wide(g_vdp.vram[hscroll] << 8 | g_vdp.vram[hscroll + 1]))
        g_vdp.extend_plane_a = [](int view_x, int, int& plane_x, int&) {
            if (view_x < 320)
                return false;
            plane_x -= 2 * (view_x - 320) + 1;      // the last 40 pixels again, mirrored
            return true;
        };
    const bool strips = margin && pixels;
    g_strip_a = strips && !g_vdp.extend_plane_a
        ? stage1_plane((g_vdp.reg[2] & 0x38) << 10, g_vdp.vram[hscroll] << 8 | g_vdp.vram[hscroll + 1]) : StripB{};
    g_strip_b = strips ? stage1_plane((g_vdp.reg[4] & 7) << 13, g_vdp.vram[hscroll + 2] << 8 | g_vdp.vram[hscroll + 3])
                       : StripB{};
    if (g_strip_a.active && !g_plane_off_view[0])
        g_vdp.extend_plane_a = [](int view_x, int, int& plane_x, int& plane_y) {
            return stage1_strip(g_strip_a, view_x, plane_x, plane_y);
        };
    if (g_strip_b.active && !g_plane_off_view[1])
        g_vdp.extend_plane_b = [](int view_x, int, int& plane_x, int& plane_y) {
            return stage1_strip(g_strip_b, view_x, plane_x, plane_y);
        };
    // A level's start: the game draws nothing left of X 0 (the streamer skips chunks there) and
    // its cameras ($F1AA for plane A, $F1AE for plane B) start at 0, so while one is within 40
    // pixels of it, the left strip's pixels left of the start repeat the level's first columns
    // from 64 pixels in (the levels' textures repeat in 16s, 32s or 64s). The scroll drawn is the
    // one the cameras had a frame before (the RAM is a frame ahead of the scroll table), so the
    // test uses last frame's cameras: with this frame's, the frame a camera stepped left a column
    // of the start unfilled (a flickering line, every 16 frames at stage 4's start).
    // Elsewhere the strips' pixels outside the chunks held are drawn from the level map (see
    // map_pixel): held for sure are those of both this frame's step and last frame's ($FFF1B2,
    // $FFF1B4), as a chunk let go may already be redrawn and one just drawn may not be yet. Only
    // where the plane's scroll is minus its camera (stages 1 and 4 park plane B's camera and
    // scroll it by other means, wrapping round its 512 pixels).
    static int camera_a, camera_b, next_a, next_b, step_a, step_b;
    camera_a = next_a;
    g_strip_camera_a = camera_a;
    camera_b = next_b;
    next_a = (int16_t)ram_w(0xF1AA);
    next_b = (int16_t)ram_w(0xF1AE);
    g_vdp.strip_cache = nullptr;
    const bool in_stage = margin && (g_vdp.reg[11] & 3) == 0 && g_vdp.reg[18] != 0 && g_shown_stage > 0;
    // Stage 5 scrolls per line, plane A (the seabed, streamed from the map) at its camera with a
    // ripple of up to 10 pixels: a plane whose lines all scroll within 16 pixels of each other
    // takes its strips from the map as well (plane B there, parked and scrolled by other means
    // at several speeds, does not).
    const int scroll_mode = g_vdp.reg[11] & 3;
    const bool in_level = margin && scroll_mode != 1 && g_vdp.reg[18] != 0 && g_shown_stage > 0;
    g_strip_full_scroll = in_stage;
    g_strip_line_scroll = in_level && scroll_mode != 0;
    for (int plane = 0; plane < 2; plane++) {
        MapStrip& s = g_map_strip[plane];
        // The streamer writes its first map ($FFF1BC, camera $FFF1AA, step $FFF1B2) to VRAM $C000
        // and its second ($FFF1C0, $FFF1AE, $FFF1B4) to $E000, whichever plane shows them: stage
        // 6's second part swaps the planes' name tables, plane A showing the second map.
        const int base = plane ? (g_vdp.reg[4] & 7) << 13 : (g_vdp.reg[2] & 0x38) << 10;
        const int map = base == 0xE000 ? 1 : 0;
        int& step = map ? step_b : step_a;
        const int step_now = (int16_t)(ram_w(map ? 0xF1B4 : 0xF1B2) & 0x3FE0);
        const int hs = int16_t(g_vdp.vram[hscroll + plane * 2] << 8 | g_vdp.vram[hscroll + plane * 2 + 1]);
        const int camera = map ? camera_b : camera_a, camera_next = map ? next_b : next_a;
        s.active = in_level && (g_vdp.reg[16] & 0x33) == 0x11 && !(plane ? g_strip_b.active : g_strip_a.active)
                   && (base == 0xC000 || base == 0xE000);
        int low = hs, high = hs;                    // (the lines' scrolls, per-line scroll)
        if (s.active && scroll_mode) {
            const int lines = g_vdp.reg[18] & 0x80 ? (g_vdp.reg[18] & 0x1F) * 8 : 224;   // (above the score bar)
            for (int line = 0; line < lines; line += scroll_mode == 3 ? 1 : 8) {
                const int at = hscroll + line * 4 + plane * 2;
                const int h = int16_t(g_vdp.vram[at] << 8 | g_vdp.vram[at + 1]);
                low = std::min(low, h);
                high = std::max(high, h);
            }
            s.active = high - low <= 16;
        }
        // The scroll is minus the camera a frame before; but while the camera also moves up or
        // down (stage 4's first diagonal, about frame 2525 of a run from its start) the scroll is
        // now and then a pixel further behind, from two frames before. Those frames had no
        // camera, so the strips were left to the plane: the right strip's last 8 pixels, outside
        // the chunks held, flashed stale tiles. Within kScrollLag the camera is taken from the
        // scroll (the safeguard below still checks the map against the plane).
        constexpr int kScrollLag = 4;
        // (Stage 6's destroyer, drawn once, is scrolled with the ships' motion: there plane A is
        // shown 116 pixels right of its camera and plane B 116 left. Such an offset is taken
        // when it has held for 30 frames, is within 128 and the camera still moves, not for a
        // camera parked while the plane wraps round.)
        static int offset_was[2], offset_frames[2], camera_was[2], camera_moved[2];
        const int offset = ((-hs - camera + 256) & 511) - 256;
        offset_frames[plane] = offset == offset_was[plane] ? offset_frames[plane] + 1 : 0;
        offset_was[plane] = offset;
        camera_moved[plane] = camera != camera_was[plane] ? 0 : camera_moved[plane] + 1;
        camera_was[plane] = camera;
        if (offset == 0)
            s.camera = camera;
        else if (scroll_mode && ((low <= -camera && -camera <= high) || (low <= -camera_next && -camera_next <= high)))
            s.camera = camera;                      // (stage 5's ripple about its camera)
        else if (((camera_next + hs) & 511) == 0)
            s.camera = camera_next;
        else if (std::abs(offset) <= kScrollLag)
            s.camera = camera + offset;             // (the scroll a frame or two behind: stage 4's diagonals)
        else if (offset_frames[plane] >= 30 && std::abs(offset) <= 128 && camera_moved[plane] < 120)
            s.camera = camera + offset;
        else
            s.active = false;
        s.held_from = std::max(step, step_now) - 32;
        s.held_to = std::min(step, step_now) + 384;
        s.map = ram_l(map ? 0xF1C0 : 0xF1BC);
        step = step_now;
        // A safeguard: a plane's strips are drawn from the map only while the chunks it holds
        // match the map's (sampled over the window held, as BHB_MAP_TEST does, 97% of pixels).
        // With the maps paired to the planes by name table, every stage passes throughout; paired
        // by plane, stage 6's second part failed and its strips showed stale VRAM.
        s.hs = hs;
        s.is_map = true;
        if (s.active) {
            const int vs = g_vdp.vsram[plane] & 1023;
            int same = 0, compared = 0;
            for (int x = std::max(0, s.held_from + 32); x < s.held_to - 32; x += 11)
                for (int line = 0; line < 224; line += 7) {
                    bool pr;
                    const int y = vs + line;
                    const int m = map_pixel(plane, x, y, pr);
                    if (m < 0)
                        continue;
                    const int at = (base + (((y & 511) >> 3) * 64 + ((x >> 3) & 63)) * 2) & 0xFFFF;
                    const uint16_t e = uint16_t(g_vdp.vram[at] << 8 | g_vdp.vram[at | 1]);
                    int fx = x & 7, fy = y & 7;
                    if (e & 0x800) fx = 7 - fx;
                    if (e & 0x1000) fy = 7 - fy;
                    const uint8_t pair = g_vdp.vram[((e & 0x7FF) * 32 + fy * 4 + (fx >> 1)) & 0xFFFF];
                    const int v = (fx & 1) ? pair & 15 : pair >> 4;
                    same += (v ? ((e >> 9) & 0x30) | v : 0) == m;
                    compared++;
                }
            s.is_map = same * 100 >= compared * 97;
        }
    }
    if (g_vdp.extend_plane_a)
        g_map_strip[0].active = false;              // (the console's 320-pixel plane A rule)
    if (static const bool test = std::getenv("BHB_MAP_TEST") != nullptr; test) {
        static long checked = 0, wrong = 0;
        for (int plane = 0; plane < 2; plane++) {
            const MapStrip& s = g_map_strip[plane];
            if (!s.active)
                continue;
            const int base = plane ? (g_vdp.reg[4] & 7) << 13 : (g_vdp.reg[2] & 0x38) << 10;
            for (int x = std::max(0, s.held_from + 32); x < s.held_to - 32; x += 3)
                for (int y = 0; y < 512; y += 5) {
                    bool p1, p2;
                    const int m = map_pixel(plane, x, y, p1);
                    if (m < 0)
                        continue;
                    const int at = (base + ((y >> 3) * 64 + ((x >> 3) & 63)) * 2) & 0xFFFF;
                    const uint16_t e = uint16_t(g_vdp.vram[at] << 8 | g_vdp.vram[at | 1]);
                    int fx = x & 7, fy = y & 7;
                    if (e & 0x800) fx = 7 - fx;
                    if (e & 0x1000) fy = 7 - fy;
                    const uint8_t pr = g_vdp.vram[((e & 0x7FF) * 32 + fy * 4 + (fx >> 1)) & 0xFFFF];
                    const int px = (fx & 1) ? pr & 15 : pr >> 4;
                    const int v = px ? ((e >> 9) & 0x30) | px : 0;
                    p2 = e & 0x8000;
                    checked++;
                    if (v != m || (v && p1 != p2)) {
                        if (wrong < 10)
                            std::fprintf(stderr, "map test: frame %d plane %d x %d y %d map %d vram %d (entry %04X)\n",
                                         native::frame, plane, x, y, m, v, e);
                        wrong++;
                    }
                }
        }
        if (native::frame % (std::getenv("BHB_MAP_EVERY") ? atoi(std::getenv("BHB_MAP_EVERY")) : 1000) == 0)
            std::fprintf(stderr, "map test: %ld of %ld differ; reg11 %02X reg16 %02X hs %04X %04X cam %d %d (%d %d) active %d %d\n",
                         wrong, checked, g_vdp.reg[11], g_vdp.reg[16],
                         g_vdp.vram[hscroll] << 8 | g_vdp.vram[hscroll + 1], g_vdp.vram[hscroll + 2] << 8 | g_vdp.vram[hscroll + 3],
                         camera_a, camera_b, next_a, next_b, g_map_strip[0].active, g_map_strip[1].active);
    }
    // Stage 3's boss: the seam for each line, where the two mirrors of the trunk differ least
    // (the colours on both sides of the join), moving at most a pixel from line to line, so the
    // join follows the bark instead of a straight line. From the map, as the plane shows it.
    // (Worked out again only when the view, the map or the colours change.)
    static uint64_t seam_key = 0;
    const bool seam_here = in_level && strips && g_shown_stage == 3 && g_map_strip[0].map
                           && camera_a > kStage3TreeEdge - 400 && camera_a < kStage3TreeEdge;
    const int vs = g_vdp.vsram[0] & 1023;
    uint64_t key = 1469598103934665603ull;
    for (const uint64_t v : {uint64_t(camera_a), uint64_t(vs), uint64_t(g_map_strip[0].map)})
        key = (key ^ v) * 1099511628211ull;
    for (const uint16_t c : g_vdp.cram)
        key = (key ^ c) * 1099511628211ull;
    if (!seam_here)
        g_tree_seam_ok = false;
    else if (!g_tree_seam_ok || key != seam_key) {
        seam_key = key;
        constexpr int kLow = 1, kHigh = 24, kSpan = kHigh - kLow + 1;
        auto rgb = [](int index, int& r, int& g, int& b) {
            const uint16_t c = g_vdp.cram[index & 63];
            r = c >> 1 & 7, g = c >> 5 & 7, b = c >> 9 & 7;
        };
        auto differ = [&](int x1, int x2, int y) {
            bool p;
            const int a = map_pixel(0, x1, y, p), b = map_pixel(0, x2, y, p);
            if (a < 0 || b < 0)
                return 64;
            if ((a & 15) == 0 || (b & 15) == 0)
                return (a & 15) == (b & 15) ? 0 : 24;
            int r1, g1, b1, r2, g2, b2;
            rgb(a, r1, g1, b1);
            rgb(b, r2, g2, b2);
            return std::abs(r1 - r2) + std::abs(g1 - g2) + std::abs(b1 - b2);
        };
        static int cost[224][kSpan];
        static int8_t from[224][kSpan];
        for (int line = 0; line < 224; line++)
            for (int k = 0; k < kSpan; k++) {
                const int d = kLow + k, y = vs + line;
                // (the pixel each side of the join against what the other mirror has there)
                const int here = differ(kStage3TreeEdge - 1 - d, kStage3TreeEdge - 44 - d, y)
                                 + differ(kStage3TreeEdge - d, kStage3TreeEdge - 43 - d, y);
                int best = 0;
                if (line > 0) {
                    best = INT_MAX;
                    for (int step = -1; step <= 1; step++)
                        if (k + step >= 0 && k + step < kSpan && cost[line - 1][k + step] < best) {
                            best = cost[line - 1][k + step];
                            from[line][k] = int8_t(k + step);
                        }
                }
                cost[line][k] = best + here;
            }
        int k = int(std::min_element(cost[223], cost[223] + kSpan) - cost[223]);
        for (int line = 223; line >= 0; line--) {
            g_tree_seam[line] = kLow + k;
            if (line > 0)
                k = from[line][k];
        }
        g_tree_seam_ok = true;
    }
    if (g_map_strip[0].active || g_map_strip[1].active || g_plane_off_view[0] || g_plane_off_view[1])
        g_vdp.strip_cache = [](int plane, int plane_x, int plane_y, bool& priority) {
            if (g_plane_off_view[plane]) {
                priority = false;
                return 0;
            }
            const MapStrip& s = g_map_strip[plane];
            if (!s.active || !s.is_map)
                return -1;
            const int level_x = strip_level(s, plane_x);
            if (level_x == INT_MIN)
                return -1;
            return map_pixel(plane, level_x, plane_y, priority);
        };
    // (In play the score bar is the window plane, register 18 $99; the title screens have none,
    // and the game's RAM can still say "in a stage" there after the attract demo.)
    // The final arena (stage 8, the camera stopping at $20B8), with the Wide Play Area: its
    // walls are moved out to the edges of the 400-pixel view, the ships having all of it. The
    // right wall is plane A, 24 pixels of the level from X $21E8 (the console's 304 to 328):
    // the 32 pixels from there show the ceiling and floor beyond it, and the wall shows in the
    // 24 after (336 to 360). The left wall's halves are made 40 further left (kWidePlayPatches).
    g_vdp.extend_plane_a_inside = in_stage && strips && g_wide_play && !g_vdp.extend_plane_a
                                  && g_shown_stage == 8 && camera_a > kArenaWall - 400 && camera_a <= kArenaWall;
    if (in_level && strips) {
        if (!g_vdp.extend_plane_a)
            g_vdp.extend_plane_a = [](int view_x, int line, int& plane_x, int&) {
                // Stage 3's boss: the camera stops at $3ABF in front of the hollow tree, whose
                // art (plane A) ends with the console's view, at level X $3C00; past it the level
                // has only vines and floor. The right strip's plane A there mirrors the trunk,
                // first at the edge, then about the middle of its hole (22 pixels in), joined
                // along g_tree_seam: the hole's rim closes and the trunk's left edge closes the
                // trunk, with the forest (plane B) beyond.
                const int level_x = camera_a + view_x;
                if (g_vdp.extend_plane_a_inside) {  // (the final arena, below)
                    if (level_x >= kArenaWall && level_x < kArenaWall + 32) {
                        plane_x += 24;
                        return true;
                    }
                    if (level_x >= kArenaWall + 32 && level_x < kArenaWall + 56) {
                        plane_x -= 32;
                        return true;
                    }
                    if (view_x >= 0 && view_x < 320)
                        return false;
                }
                if (view_x >= 320 && level_x >= kStage3TreeEdge && level_x < kStage3TreeEdge + 400
                    && g_shown_stage == 3) {
                    // Mirrored at the edge itself up to the line's seam (the hole's rim closing
                    // without a break), then about the middle of the hole (the trunk's left side
                    // as its right, closing it about 10 pixels on).
                    const int d = level_x - kStage3TreeEdge;
                    const int seam = g_tree_seam_ok && line >= 0 && line < 224 ? g_tree_seam[line] : 0;
                    plane_x += (d < seam ? kStage3TreeEdge - 1 - d : kStage3TreeEdge - 44 - d) - level_x;
                    return true;
                }
                if (map_strip_pixel(0, plane_x))
                    return true;                    // (drawn from the map by strip_cache)
                if (g_strip_full_scroll && view_x < 0 && camera_a >= 0 && level_x < 0) {
                    plane_x += 64;                  // (the level's start, as its textures)
                    return true;
                }
                if (level_start_by_line(view_x, plane_x)) {
                    plane_x += 64;
                    return true;
                }
                return false;
            };
        if (!g_vdp.extend_plane_b)
            g_vdp.extend_plane_b = [](int view_x, int, int& plane_x, int&) {
                if (map_strip_pixel(1, plane_x))
                    return true;
                // (By the plane's own column, as its scroll can be a pixel from the camera's.
                // Stage 7's sky repeats every 128 pixels.)
                if (g_strip_full_scroll && view_x < 0 && camera_b >= 0 && camera_b < 40 && (plane_x & 511) >= 448) {
                    plane_x += g_shown_stage == 7 ? 128 : 64;
                    return true;
                }
                if (level_start_by_line(view_x, plane_x)) {
                    plane_x += 64;
                    return true;
                }
                return false;
            };
    }
    // The ending (the stage number $F1A9 past the last stage, no score bar): the planet below
    // the mother ship is plane B, 384 pixels from the view's left edge, so the left strip is
    // drawn from 64 pixels on (the same rows of its dithered bands).
    if (margin && !g_vdp.extend_plane_b && g_bus.ram[0xF1A9] == 8 && g_vdp.reg[18] == 0
        && (g_vdp.reg[11] & 3) == 0)
        g_vdp.extend_plane_b = [](int view_x, int, int& plane_x, int&) {
            if (view_x >= 0)
                return false;
            plane_x += 64;
            return true;
        };
    g_gpu_width = width * scale;
    g_gpu_left = margin;
    for (int line = 0; line < kLines; line++) {
        g_vdp.set_line(line);
        if (g_scroll_log && line < Vdp::kScreenHeight) {
            static int16_t rows[Vdp::kScreenHeight][4];
            int hs_a, hs_b;
            g_vdp.line_scroll(line, hs_a, hs_b);
            rows[line][0] = int16_t(hs_a), rows[line][1] = int16_t(hs_b);
            rows[line][2] = int16_t(g_vdp.vsram[0]), rows[line][3] = int16_t(g_vdp.vsram[1]);
            if (line == Vdp::kScreenHeight - 1) {
                const int16_t tail[6] = {int16_t(ram_w(0xF1AA)), int16_t(ram_w(0xF1AE)), int16_t(ram_w(0xF22A)),
                                         int16_t(ram_w(0xF22E)), int16_t(g_vdp.reg[11]), int16_t(g_vdp.reg[18])};
                std::fwrite(rows, sizeof rows, 1, g_scroll_log);
                std::fwrite(tail, sizeof tail, 1, g_scroll_log);
            }
        }
        frame_timing::Scope lines_timed(frame_timing::Lines);
        if (line < Vdp::kScreenHeight && g_gpu_layers) {
            g_gpu->scale = 1;
            g_gpu->layer_sub = kSubpixels;
            g_gpu->capture_line(g_vdp, line, width + 2 * kLayerMargin, margin + kLayerMargin);
            int sub_a, sub_b;
            bool window_line;
            float* shift = &g_layer_shifts[line * 4];   // (as render_layer_line's)
            g_gpu->layer_line(line, sub_a, sub_b, window_line, g_layer_backdrop[line]);
            shift[0] = window_line ? 0.0f : (float)sub_a / kSubpixels;
            shift[1] = g_smooth_scroll ? (float)g_vdp.sub_sprites_b / kSubpixels : 0.0f;
            shift[2] = (float)sub_b / kSubpixels;
            shift[3] = 0.0f;
            if (g_gpu_layers_check) {                   // the CPU's too: the capture's shifts replayed
                auto smooth = std::move(g_vdp.smooth_scroll);
                if (smooth)
                    g_vdp.smooth_scroll = [](int line, int, int, int, int& sub_a, int& sub_b) {
                        sub_a = shifts[line][0], sub_b = shifts[line][1];
                    };
                float kept[4];
                std::memcpy(kept, shift, sizeof kept);
                const uint32_t kept_backdrop = g_layer_backdrop[line];
                render_layer_line(line, width, margin);
                g_vdp.smooth_scroll = std::move(smooth);
                if (std::memcmp(kept, shift, sizeof kept) || kept_backdrop != g_layer_backdrop[line])
                    std::printf("gpu-layers: frame %d line %d: shifts or backdrop differ\n", native::frame, line);
            }
            g_gpu_layers_drawn = true;
        } else if (line < Vdp::kScreenHeight && g_layered) {
            render_layer_line(line, width, margin);
        } else if (line < Vdp::kScreenHeight && pixels) {
            if (g_gpu) {
                g_gpu->scale = scale;
                g_gpu->capture_line(g_vdp, line, width, margin);
            }
            if (!g_gpu || g_gpu_check) {
                if (g_gpu && g_smooth_scroll) {     // (the capture asked the smoother: replayed)
                    auto smooth = std::move(g_vdp.smooth_scroll);
                    g_vdp.smooth_scroll = [](int line, int, int, int, int& sub_a, int& sub_b) {
                        sub_a = shifts[line][0], sub_b = shifts[line][1];
                    };
                    g_vdp.render_line(line, pixels->data() + line * width * scale, width, margin, scale);
                    g_vdp.smooth_scroll = std::move(smooth);
                } else {
                    g_vdp.render_line(line, pixels->data() + line * width * scale, width, margin, scale);
                }
            }
        }
        lines_timed.stop();
        if (line == Vdp::kScreenHeight && g_layered && g_strip_check)
            strip_check_frame();
        if (line == Vdp::kScreenHeight) {
            if (g_no_slowdown && in_play() && !at_frame_wait()) {
                // Modern: the frame's work goes on before VInt, as if the 68000 were faster,
                // until the main loop waits (at most kSlowdownLines more lines' worth).
                for (int extra = 0; extra < kSlowdownLines && !at_frame_wait(); extra++) {
                    native::cpu_execute(kCyclesPerLine);
                    check_sprite_builder();
                }
                g_caught_up_frames++;
            }
            if (g_no_slowdown && g_vdp.vint_enabled() && interrupts_off() && g_sound.music_playing()) {
                // Modern: likewise, so that the VInt due now isn't missed and the music goes on.
                int extra = 0;
                for (; extra < kLoadingLines && interrupts_off(); extra++) {
                    native::cpu_execute(kCyclesPerLine);
                    check_sprite_builder();
                }
                static const bool log = std::getenv("BHB_LATE_LOG") != nullptr;
                if (log)
                    std::fprintf(stderr, "interrupts off %d: %d lines\n", native::frame, extra);
            }
            if (in_play() && !at_frame_wait()) {
                g_late_frames++;
                static const bool log = std::getenv("BHB_LATE_LOG") != nullptr;
                if (log)
                    std::fprintf(stderr, "late %d\n", native::frame);
            }
            g_vdp.set_vblank(true);
            check_sprite_builder();
            if (g_vdp.vint_enabled() && ram_w(0xF110))
                sprite_table_sent();                // (VInt is about to send the builder's table)
            if (g_vdp.vint_enabled())
                raise_irq(6);
            g_sound.raise_irq();                    // the Z80 interrupt is held for about one line
        } else if (line == Vdp::kScreenHeight + 1) {
            g_sound.clear_irq();
        }
        if (g_vdp.hint_line() && g_vdp.hint_enabled())
            raise_irq(4);
        native::cpu_execute(kCyclesPerLine);
        check_sprite_builder();
        g_sound.run(kZ80CyclesPerLine, g_audio);
    }
}

// --jumps: where each computed jmp/jsr went (site -> targets). The instruction after an
// indirect jmp/jsr is its target, unless an interrupt came between: the handlers' entries
// are left out for that reason (a computed jump to them would be missed, which is harmless).
std::map<uint32_t, std::set<uint32_t>> g_jumps;
bool g_log_jumps = false;
uint32_t g_jump_site = 0xFFFFFFFF;

bool indirect_jump(uint16_t op)
{
    if ((op & 0xFF80) != 0x4E80)                    // jsr 4E80-4EBF, jmp 4EC0-4EFF
        return false;
    const int mode = (op >> 3) & 7, reg = op & 7;
    return mode == 2 || mode == 5 || mode == 6 || (mode == 7 && reg == 3);
}

void coverage_hook(unsigned int pc)
{
    pc &= 0xFFFFFF;
    if (pc < g_seen.size())
        g_seen[pc] = 1;
    if (!g_log_jumps)
        return;
    if (g_jump_site != 0xFFFFFFFF && pc != 0x007BB8 && pc != 0xFFFF06)
        g_jumps[g_jump_site].insert(pc);
    g_jump_site = indirect_jump(g_bus.read16(pc)) ? pc : 0xFFFFFFFF;
}

// --aim DEG@FIRST-LAST (--aim2: player 2): a stick held that way (0 right, 90 down) from frame
// FIRST to LAST.
struct ScriptedAim {
    int player;
    float x, y;
    int first, last;
};

bool parse_aim(const std::string& spec, int player, ScriptedAim& aim)
{
    const size_t at = spec.find('@'), dash = spec.find('-', at == std::string::npos ? 0 : at);
    if (at == std::string::npos || dash == std::string::npos)
        return false;
    try {
        const std::string what = spec.substr(0, at);
        aim.player = player;
        aim.first = std::stoi(spec.substr(at + 1, dash - at - 1));
        aim.last = std::stoi(spec.substr(dash + 1));
        const double radians = std::stod(what) * 3.14159265358979323846 / 180.0;
        aim.x = float(std::cos(radians));
        aim.y = float(std::sin(radians));
    } catch (...) {
        return false;
    }
    return true;
}

struct Poke {
    int frame;                                      // 0: every frame (--hold)
    uint16_t address;
    uint8_t value;
};

bool parse_poke(const std::string& spec, int frame, std::vector<Poke>& out)
{
    // ADDR=VAL[,ADDR=VAL...], hex; ADDR is a RAM address ($FFxxxx or its low 16 bits).
    size_t start = 0;
    while (start < spec.size()) {
        size_t comma = spec.find(',', start);
        const std::string item = spec.substr(start, comma == std::string::npos ? std::string::npos : comma - start);
        const size_t eq = item.find('=');
        if (eq == std::string::npos)
            return false;
        out.push_back({frame, (uint16_t)std::stoul(item.substr(0, eq), nullptr, 16),
                       (uint8_t)std::stoul(item.substr(eq + 1), nullptr, 16)});
        if (comma == std::string::npos)
            break;
        start = comma + 1;
    }
    return true;
}

// ---------------------------------------------------------------------------
// Command line
// ---------------------------------------------------------------------------

struct Press {
    int port;
    uint8_t button;
    int first, last;
    int period = 0;                                 // >0: pressed `period` frames, then released as long
};

bool parse_press(const std::string& spec, int port, Press& press)
{
    static const struct { const char* name; uint8_t bit; } kNames[] = {
        {"up", BTN_UP}, {"down", BTN_DOWN}, {"left", BTN_LEFT}, {"right", BTN_RIGHT},
        {"a", BTN_A}, {"b", BTN_B}, {"c", BTN_C}, {"start", BTN_START}};
    const size_t at = spec.find('@'), dash = spec.find('-', at);
    if (at == std::string::npos)
        return false;
    const std::string name = spec.substr(0, at);
    for (const auto& n : kNames)
        if (name == n.name) {
            press.port = port;
            press.button = n.bit;
            press.first = std::stoi(spec.substr(at + 1, dash == std::string::npos ? std::string::npos : dash - at - 1));
            press.last = dash == std::string::npos ? press.first : std::stoi(spec.substr(dash + 1));
            const size_t slash = spec.find('/');            // BTN@F-L/P: pressed P frames, released P
            press.period = slash == std::string::npos ? 0 : std::stoi(spec.substr(slash + 1));
            return true;
        }
    return false;
}

// Debug > Stage Select and --stage: from power-on, through the title screens as the test
// scenarios go (Start at frames 400, 700 and 900), with StageIndex ($FFF1A9) set at frame 850,
// before the game reads it, until the stage's script starts (about frame 1090). Not drawn, not
// heard. `frame` counts on; returns false if the stage didn't start.
// After a frame drawn with `pixels`: the GPU draws it, and with --gpu-vdp-check it is compared
// with the CPU's picture in `pixels`; otherwise, with `read_back`, the GPU's picture is read into
// `pixels` (headless captures). Returns the texture to show, or 0.
unsigned gpu_vdp_finish(std::vector<uint32_t>& pixels, int frame, bool read_back)
{
    if (g_gpu) {                                    // (lights.h: the glow, the GPU renderer's only)
        g_gpu->light_list.clear();
        if (lights::enabled())
            g_gpu->light_list = lights::shown();
        g_gpu->darkness = lights::enabled() ? lights::shown_darkness() : 0.0f;
        g_gpu->ambient = lights::kAmbient;
        g_gpu->plane_glow = lights::enabled() ? lights::shown_plane_glow() : lights::PlaneGlow{};
        g_gpu->sky = lights::enabled() && !g_gpu_layers_check ? lights::shown_sky() : lights::Sky{};
        g_gpu->smooth_colors = lights::enabled() && !g_gpu_layers_check ? lights::shown_colors() : std::vector<lights::SmoothColor>{};
        g_gpu->far_things = lights::enabled() && !g_gpu_layers_check ? lights::shown_scenery() : nullptr;
        g_gpu->backdrop = lights::enabled() && !g_gpu_layers_check ? lights::shown_backdrop() : backdrop::Shown{};
    }
    // (The layered frame: the display lays the light over it. After render_layers when it draws:
    // the plane glow reads the frame it uploads.)
    if (g_gpu && g_layered && !g_gpu_layers_drawn)
        g_gpu->draw_light_buffer(g_layer_clip, g_gpu_layer_left - kLayerMargin);
    if (g_gpu && g_layered && g_gpu_layers_drawn) {   // the layers: layered_frame shows them
        g_gpu_layers_drawn = false;
        g_gpu->render_layers(g_layer_width, g_gpu_layer_left,
                             g_smooth_scroll ? g_vdp.sub_sprites_b : 0);
        g_gpu->draw_light_buffer(g_layer_clip, g_gpu_layer_left - kLayerMargin);
        g_gpu_layer_frames++;
        if (g_gpu_layers_check) {
            static std::vector<uint32_t> got;
            int differ = 0;
            for (int i = 0; i < LayeredFrame::kLayers; i++) {
                g_gpu->read_layer(i, got);
                const std::vector<uint32_t>& want = g_layer_pixels[i];
                for (int y = 0; y < Vdp::kScreenHeight; y++)
                    for (int x = 0; x < g_layer_width; x++) {
                        const uint32_t g = got[(size_t)y * g_layer_width + x], c = want[(size_t)y * g_layer_width + x];
                        // (A clear texel's colour doesn't matter: alpha 0 on both is the same.)
                        if (g != c && ((g >> 24) || (c >> 24))) {
                            if (differ++ == 0 && ++g_gpu_layer_differ <= 20)
                                std::printf("gpu-layers: frame %d layer %d differs, first at (%d, %d): GPU %08X, CPU %08X\n",
                                            frame, i, x, y, g, c);
                        }
                    }
            }
        }
        if (g_gpu_layers_check && g_gpu_layer_frames % 300 == 0)   // (Android's window never prints the report)
            std::printf("gpu-layers: %lld frames checked, %lld differ\n", g_gpu_layer_frames, g_gpu_layer_differ);
        return 0;
    }
    if (!g_gpu || g_layered)                        // (layers: drawn on the CPU)
        return 0;
    g_gpu->render(g_gpu_width, g_gpu_left);
    g_gpu_frames++;
    if (g_gpu_check) {
        static std::vector<uint32_t> got;
        g_gpu->read(got, true);                     // (the VDP's picture: the CPU draws no glow)
        int differ = 0, first = -1;
        for (size_t i = 0; i < pixels.size() && i < got.size(); i++)
            if (got[i] != pixels[i]) {
                differ++;
                if (first < 0)
                    first = int(i);
            }
        if (differ && ++g_gpu_differ <= 20)
            std::printf("gpu-vdp: frame %d differs in %d pixels, first at (%d, %d): GPU %08X, CPU %08X\n", frame,
                        differ, first % g_gpu_width, first / g_gpu_width, got[first], pixels[first]);
    } else if (read_back) {
        g_gpu->read(pixels);
    }
    return g_gpu->texture();
}

void gpu_vdp_report()
{
    if (g_layers_check)
        std::printf("layers: %lld lines checked, %lld differ\n", g_layer_lines, g_layers_differ);
    if (g_gpu_layer_frames)
        std::printf("gpu-layers: %lld frames drawn by the GPU%s\n", g_gpu_layer_frames,
                    g_gpu_layers_check ? (", " + std::to_string(g_gpu_layer_differ) + " differ").c_str() : "");
    if (g_strip_check) {
        for (int p = 0; p < 3; p++) {
            std::fprintf(g_strip_check, "columns %c", "ABS"[p]);
            for (int x = 0; x < 512; x++)
                std::fprintf(g_strip_check, " %lld", g_strip_columns[p][x]);
            std::fprintf(g_strip_check, "\n");
        }
        std::fflush(g_strip_check);
    }
    if (!g_gpu)
        return;
    std::printf("gpu-vdp: %lld frames drawn by the GPU", g_gpu_frames);
    if (g_gpu_check)
        std::printf(", %lld differ", g_gpu_differ);
    const double n = g_gpu_frames ? (double)g_gpu_frames : 1.0;
    std::printf("; VRAM states %.2f a frame (at most %d), pages %.1f (at most %d, %lld frames past the pool)"
                "; %lld with remapped strips; %lld lines with too many sprites\n",
                g_gpu->copies / n, g_gpu->most_copies, g_gpu->pages / n, g_gpu->most_pages, g_gpu->pool_overflow,
                g_gpu->strip_frames, g_gpu->sprite_overflow);
}

// Sets up the GPU renderer with the current OpenGL context; off (with a message) if it can't be.
bool gpu_vdp_start(bool check)
{
    g_gpu = new GpuVdp;
    g_gpu_check = check;
    if (!g_gpu->init()) {
        std::fprintf(stderr, "gpu-vdp: not available, the CPU draws every frame\n");
        delete g_gpu;
        g_gpu = nullptr;
        return false;
    }
    return true;
}

void gpu_vdp_stop()
{
    if (!g_gpu)
        return;
    gpu_vdp_report();
    g_gpu->shutdown();
    delete g_gpu;
    g_gpu = nullptr;
}

bool start_at_stage(int stage, int ship, int& frame)
{
    for (int f = 1; f <= 2000; f++) {
        if (stage_of(g_bus.ram) == stage)
            return true;
        native::frame = ++frame;
        const bool start = (f >= 400 && f <= 405) || (f >= 700 && f <= 705) || (f >= 900 && f <= 905);
        g_bus.buttons[0] = start ? BTN_START : 0;
        g_bus.buttons[1] = 0;
        if (f == 850)
            g_bus.ram[0xF1A9] = uint8_t(stage - 1);
        if (f == 906)                               // (Player Select has been confirmed)
            g_bus.ram[0xF247] = uint8_t(ship >= 0 && ship < kShips ? ship : 0);   // (settings.ini may hold anything)
        run_frame(nullptr);
        g_audio.clear();
        g_sound.parts.clear();
    }
    return stage_of(g_bus.ram) == stage;
}

// Debug > View Credits and --credits: from power-on, the game's own credits code entered on the
// title screen as tools/cheats.py does (C held from frame 380; from frame 390, four frames a
// step, a clockwise circle of the D-pad from Up, a counter-clockwise one from Down and a
// clockwise one from Down; C let go at 503), which starts the credits at once. Not drawn, not
// heard. `frame` counts on. The game answers the code with the ship's death sound ($3E, $007F5A),
// just before the credits' music, so it would still be heard: its entry in the sound table is
// empty meanwhile (the driver, sub_0F9310, then starts nothing); only from the title screen on,
// as the game checks the ROM's sum at power-on.
void start_credits(int& frame)
{
    static const uint8_t kCircles[] = {
        BTN_UP, BTN_UP | BTN_RIGHT, BTN_RIGHT, BTN_DOWN | BTN_RIGHT, BTN_DOWN,      // clockwise from Up
        BTN_DOWN | BTN_LEFT, BTN_LEFT, BTN_UP | BTN_LEFT, BTN_UP,
        BTN_DOWN, BTN_DOWN | BTN_RIGHT, BTN_RIGHT, BTN_UP | BTN_RIGHT, BTN_UP,      // counter-clockwise
        BTN_UP | BTN_LEFT, BTN_LEFT, BTN_DOWN | BTN_LEFT, BTN_DOWN,                 // from Down
        BTN_DOWN, BTN_DOWN | BTN_LEFT, BTN_LEFT, BTN_UP | BTN_LEFT, BTN_UP,         // clockwise from Down
        BTN_UP | BTN_RIGHT, BTN_RIGHT, BTN_DOWN | BTN_RIGHT, BTN_DOWN,
    };
    const int steps = int(sizeof(kCircles)), last = 390 + steps * 4 + 5;
    rom_hash();                                     // (taken from the ROM as it came, for save states)
    uint8_t* death = &g_bus.rom[0x0F9F9C + 0x3E * 2];
    const uint8_t entry[2] = {death[0], death[1]};
    for (int f = 1; f <= last; f++) {
        if (f == 380)
            death[0] = death[1] = 0;
        native::frame = ++frame;
        uint8_t pad = f >= 380 ? BTN_C : 0;
        if (f >= 390 && f < 390 + steps * 4)
            pad |= kCircles[(f - 390) / 4];
        g_bus.buttons[0] = pad;
        g_bus.buttons[1] = 0;
        run_frame(nullptr);
        g_audio.clear();
        g_sound.parts.clear();
    }
    death[0] = entry[0];
    death[1] = entry[1];
}

// Debug > Original Stage Select and --stage-select: from power-on, the game's own level select
// code entered on the title screen as tools/cheats.py does (C held from frame 380 to 430; from
// frame 390, four frames a step, a clockwise circle of the D-pad from Up), then Start on the title
// and on 1PLAY START. The game's "Stage select" screen is up from frame 505; the title menu's
// select sound has died away by 554. Not drawn, not heard. `frame` counts on.
void start_stage_select(int& frame)
{
    static const uint8_t kCircle[] = {
        BTN_UP, BTN_UP | BTN_RIGHT, BTN_RIGHT, BTN_DOWN | BTN_RIGHT, BTN_DOWN,
        BTN_DOWN | BTN_LEFT, BTN_LEFT, BTN_UP | BTN_LEFT, BTN_UP,
    };
    for (int f = 1; f <= 560; f++) {
        native::frame = ++frame;
        uint8_t pad = f >= 380 && f <= 430 ? BTN_C : 0;
        if (f >= 390 && f < 390 + int(sizeof(kCircle)) * 4)
            pad |= kCircle[(f - 390) / 4];
        if ((f >= 456 && f <= 460) || (f >= 500 && f <= 505))
            pad |= BTN_START;
        g_bus.buttons[0] = pad;
        g_bus.buttons[1] = 0;
        run_frame(nullptr);
        g_audio.clear();
        g_sound.parts.clear();
    }
}

// The first ROM in a rom folder: beside the program, else in the current folder or up to three
// above it. (As UTF-8, like the command line's.)
std::string find_rom()
{
    const char* base = SDL_GetBasePath();
    for (const fs::path& dir : {fs::u8path(base ? base : "") / "rom", fs::path("rom"), fs::path("../rom"),
                                fs::path("../../rom"), fs::path("../../../rom")}) {
        std::error_code ec;
        if (!fs::is_directory(dir, ec))
            continue;
        for (const auto& e : fs::directory_iterator(dir, ec)) {
            std::u8string ext = e.path().extension().u8string();
            for (char8_t& c : ext)
                c = c >= 'A' && c <= 'Z' ? char8_t(c + 32) : c;
            if (e.is_regular_file() && (ext == u8".bin" || ext == u8".gen" || ext == u8".md")) {
                const std::u8string path = e.path().u8string();
                return std::string(path.begin(), path.end());
            }
        }
    }
    return {};
}

void usage()
{
    std::puts(
        "bhb [options]   (Bio-Hazard Battle PC port, version " BHB_VERSION ")\n"
        "  --rom FILE              the cartridge (default: the first .bin/.gen/.md in rom/)\n"
        "  --frames N              run N frames with no window (without it: play in a window)\n"
        "  --console               show a terminal window for messages (Windows; a Release build\n"
        "                          opens none otherwise; runs with no window show one anyway)\n"
        "  --save-state-at N FILE  save the machine as frame N ends\n"
        "  --load-state FILE       start from a save state (frames count on from it)\n"
        "  --wide                  draw 400 x 224 (widescreen) instead of 320\n"
        "  --wide-play             widescreen with the Wide Play Area (Modern's gameplay)\n"
        "  --no-slowdown           a late frame's work is finished before vertical blanking (Modern)\n"
        "  --twin-stick            the Power Star aimed (Modern): with --aim, --aim2\n"
        "  --aim DEG@F-L           player 1's stick aims that way (0 right, 90 down) from frame F to L\n"
        "  --aim2 DEG@F-L          the same for player 2\n"
        "  --menu-item N@F         Twin-Stick: the game's menu cursor to item N at frame F, as the mouse\n"
        "  --extra-sound-channels  the effects on sound chips of their own (Modern)\n"
        "  --clear-fm              the YM2612 without the ladder effect (Modern)\n"
        "  --clean-psg             the PSG band-limited instead of averaged (Modern)\n"
        "  --model1-low-pass       the Model 1's output filter (Classic)\n"
        "  --music-volume N        Game > Volume > Music, 0-100 (and --effects-volume N)\n"
        "  --surround 6|8          --wav in 5.1 or 7.1, as Surround mixes it; with the window, that\n"
        "                          output whatever the device reports (testing a virtualizer)\n"
        "  --cheat NAME            a cheat on (repeatable): invincibility, infinite-lives, max-power,\n"
        "                          infinite-continues, rapid-fire, fast-movement, fast-charge\n"
        "  --stage N               start at stage N (1-8), as Debug > Stage Select does\n"
        "  --credits               start the credits, as Debug > View Credits does\n"
        "  --stage-select          open the game's own stage select, as Debug > Original Stage Select does\n"
        "  --ship S                the Bioship --stage picks: 1-4 or Orestes, Electra, Hecuba, Polyxena\n"
        "  --dump-vdp N FILE       write the VDP's registers, VRAM, CRAM and VSRAM after frame N\n"
        "  --log-sprites FILE      append each frame's sprite table and strip sprites (2 x 80 x 8 bytes)\n"
        "  --capture N FILE.bmp    save frame N's picture (repeatable)\n"
        "  --capture-every N DIR   save every Nth frame's picture into DIR\n"
        "  --wav FILE              save the sound\n"
        "  --state-hash FILE       one hash of the machine state per frame\n"
        "  --press BTN@F[-L][/P]   hold a pad 1 button from frame F to L (up down left right a b c start);\n"
        "                          /P: P frames pressed, P released, over and over\n"
        "  --press2 BTN@F[-L]      the same for pad 2\n"
        "  --watch ADDR            log 68000 writes to a RAM word ($FFxxxx, hex)\n"
        "  --log-ram ADDR[:N]      print N bytes of RAM (hex address) every frame\n"
        "  --coverage FILE         write the address of every instruction run (hex, one per line)\n"
        "  --pal                   the version register says PAL (timing stays NTSC)\n"
        "  --jumps FILE            write every computed jmp/jsr site and where it went (hex)\n"
        "  --poke F ADDR=V[,...]   write RAM bytes before frame F (hex address and value)\n"
        "  --hold ADDR=V[,...]     write RAM bytes before every frame\n"
        "  --dump-ram-every N FILE append the 64 KB of RAM to FILE every Nth frame\n"
        "  --trace-vdp             log VDP register writes and commands\n"
        "  --log-scroll FILE       each frame's per-line scroll and the cameras (tools/scroll_study.py)\n"
        "  --refresh HZ            the window takes the display to run at HZ (testing the pacing)\n"
        "  --pacing-log            the window prints, each second, how many pictures game frames got\n"
        "  --smooth-enemies        Smooth Animations: large enemies get a new pose every frame\n"
        "  --smooth-time           print what Smooth Animations costs, every 300 frames\n"
        "  --glow                  Visual Effects: glowing shots, explosions, stage 1's sky (GPU renderer only)\n"
        "  --dark-cave             Dark Cave: stage 4 in the dark (GPU renderer only)\n"
        "  --frame-time            the window prints where each frame's time goes, every 5 seconds\n"
        "  --gpu-layers-check      the window draws the upscalers' layers on the CPU too, and compares\n"
        "  --perf-hint off|MS      Android: performance hints off, or each frame's target (16.7)\n"
        "  --no-fast-core          Android: don't keep the game thread on the fastest core(s)\n"
        "  --settings-dir DIR      settings, saves and screenshots from DIR (as BHB_SETTINGS_DIR)\n"
        "  --smooth-scroll         Smooth Scrolling: 8 texels a game pixel, planes moved by fractions\n"
        "  --gpu-vdp               draw with the GPU renderer (headless: through a hidden window)\n"
        "  --gpu-vdp-check         draw every frame with both renderers and compare them\n"
        "  --no-native             run the 68000 code on the interpreter only (--coverage and --jumps do)\n"
        "BHB_NATIVE_STRICT=1 stops the run wherever the interpreter would run the game's code.");
}

}  // namespace

// Musashi's memory interface
extern "C" {
unsigned int m68k_read_memory_8(unsigned int a) { return g_bus.read8(a); }
unsigned int m68k_read_memory_16(unsigned int a) { return g_bus.read16(a); }
unsigned int m68k_read_memory_32(unsigned int a) { return g_bus.read16(a) << 16 | g_bus.read16(a + 2); }
void m68k_write_memory_8(unsigned int a, unsigned int v) { g_bus.write8(a, v); }
void m68k_write_memory_16(unsigned int a, unsigned int v) { g_bus.write16(a, v); }
void m68k_write_memory_32(unsigned int a, unsigned int v) { g_bus.write16(a, v >> 16); g_bus.write16(a + 2, v & 0xFFFF); }
unsigned int m68k_read_disassembler_8(unsigned int a) { return g_bus.read8(a); }
unsigned int m68k_read_disassembler_16(unsigned int a) { return g_bus.read16(a); }
unsigned int m68k_read_disassembler_32(unsigned int a) { return m68k_read_memory_32(a); }

// The interrupt waiting, for translated code: its level (the Genesis has no NMI).
unsigned int coi_native_irq_level(void)
{
    for (int l = 7; l > 0; l--)
        if (g_irq_pending & (1 << l))
            return unsigned(l);
    return 0;
}

int genesis_int_ack(int level)
{
    g_irq_pending &= ~(1 << level);
    update_irq();
    return M68K_INT_ACK_AUTOVECTOR;
}
}

uint32_t current_pc() { return native::current_pc() & 0xFFFFFF; }

// On Windows a Release build is a GUI program (CMakeLists.txt), so no terminal window opens
// with it; a Debug build keeps its console. As CoI's: --console shows one for messages (the
// terminal it was started from, or a new window), and so do the runs with no window (--frames,
// --coverage, --jumps, --help). Output already redirected (to a file or a pipe) is left alone.
void show_console()
{
#ifdef _WIN32
    // Checked before attaching, which sets the standard handles to the console.
    auto unset = [](DWORD which) {
        HANDLE h = GetStdHandle(which);
        return h == nullptr || h == INVALID_HANDLE_VALUE || GetFileType(h) == FILE_TYPE_UNKNOWN;
    };
    const bool out_unset = unset(STD_OUTPUT_HANDLE), err_unset = unset(STD_ERROR_HANDLE);
    if (!out_unset && !err_unset)
        return;
    const bool attached = AttachConsole(ATTACH_PARENT_PROCESS);
    if (!attached && !AllocConsole())
        return;
    // Unbuffered, so messages show as they are printed rather than when the program exits.
    if (out_unset && std::freopen("CONOUT$", "w", stdout))
        std::setvbuf(stdout, nullptr, _IONBF, 0);
    if (err_unset && std::freopen("CONOUT$", "w", stderr))
        std::setvbuf(stderr, nullptr, _IONBF, 0);
    if (attached)                                   // the shell's prompt has already returned
        std::printf("\n");
#endif
}

#ifdef __ANDROID__
// Android has no terminal: the port's messages (stdout and stderr) go to the system log, tag BHB
// (adb logcat -s BHB), line by line, from a thread reading a pipe.
void log_to_logcat()
{
    static int pipe_ends[2];
    if (pipe(pipe_ends) != 0)
        return;
    std::setvbuf(stdout, nullptr, _IOLBF, 0);
    std::setvbuf(stderr, nullptr, _IONBF, 0);
    dup2(pipe_ends[1], 1);
    dup2(pipe_ends[1], 2);
    std::thread([] {
        std::string line;
        char buffer[512];
        for (ssize_t n; (n = read(pipe_ends[0], buffer, sizeof(buffer))) > 0;)
            for (ssize_t i = 0; i < n; i++) {
                if (buffer[i] == '\n') {
                    __android_log_write(ANDROID_LOG_INFO, "BHB", line.c_str());
                    line.clear();
                } else
                    line += buffer[i];
            }
    }).detach();
}
#endif

int main(int argc, char** argv)
{
#ifdef __ANDROID__
    log_to_logcat();
#endif
    for (int i = 1; i < argc; i++) {
        const std::string a = argv[i];
        if (a == "--console" || a == "--pacing-log" || a == "--frames" || a == "--coverage" || a == "--jumps" || a == "--help" || a == "-h") {
            show_console();
            break;
        }
    }
    int start_stage = 0;                            // --stage
    bool start_credits_now = false;                 // --credits
    bool start_stage_select_now = false;            // --stage-select
    int start_ship = 0;                             // --ship
    std::vector<std::pair<int, int>> menu_items;   // --menu-item: (frame, item)
    std::string rom_path, wav_path, hash_path, coverage_path, every_dir;
    int surround_channels = 0;          // --surround 6 or 8: --wav in 5.1 or 7.1 (the window: forced)
    int frames = 600, every = 0;
    std::map<int, std::string> captures;
    std::map<int, std::string> vdp_dumps;
    std::string vram_log_path;                      // --log-vram: each frame's registers, hscroll and VRAM
    std::string plane_log_path;                     // --log-planes: each frame's registers, hscroll and name tables
    std::string sprite_log_path;                    // --log-sprites: each frame's sprite table (80 x 8 bytes)           // --dump-vdp: regs (32), VRAM, CRAM, VSRAM
    std::vector<Press> presses;
    std::vector<ScriptedAim> aims;
    std::vector<std::pair<uint32_t, int>> log_ram;
    std::vector<Poke> pokes;
    std::string jumps_path, dump_path;
    std::string save_state_path, load_state_path;
    int save_state_frame = -1;
    int dump_every = 0;
    bool use_native = true;
    bool headless = false;
    int gpu_vdp = 0;                                // --gpu-vdp 1, --gpu-vdp-check 2
    double refresh_override = 0;                    // --refresh HZ (the window's pacing, testing)
    bool pacing_log = false;                        // --pacing-log
    std::vector<int> shots;                         // --shot-at FRAME (repeatable)
    for (int i = 1; i < argc; i++) {
        const std::string a = argv[i];
        auto next = [&]() -> std::string {
            if (i + 1 >= argc) {
                std::fprintf(stderr, "%s needs a value\n", a.c_str());
                std::exit(2);
            }
            return argv[++i];
        };
        if (a == "--rom") rom_path = next();
        else if (a == "--frames") { frames = std::stoi(next()); headless = true; }
        else if (a == "--capture") { const int f = std::stoi(next()); captures[f] = next(); }
        else if (a == "--dump-vdp") { const int f = std::stoi(next()); vdp_dumps[f] = next(); }
        else if (a == "--log-sprites") sprite_log_path = next();
        else if (a == "--log-planes") plane_log_path = next();
        else if (a == "--log-scroll") g_scroll_log = std::fopen(next().c_str(), "wb");
        else if (a == "--log-vram") vram_log_path = next();
        else if (a == "--capture-every") { every = std::stoi(next()); every_dir = next(); }
        else if (a == "--wav") wav_path = next();
        else if (a == "--save-state-at") { save_state_frame = std::stoi(next()); save_state_path = next(); }
        else if (a == "--load-state") load_state_path = next();
        else if (a == "--wide") g_widescreen = true;
        else if (a == "--wide-play") g_widescreen = g_wide_play_setting = true;
        else if (a == "--stage") start_stage = std::stoi(next());
        else if (a == "--credits") start_credits_now = true;
        else if (a == "--stage-select") start_stage_select_now = true;
        else if (a == "--no-slowdown") g_no_slowdown = true;
        else if (a == "--twin-stick") g_twin_stick = true;
        else if (a == "--aim" || a == "--aim2") {
            ScriptedAim aim;
            if (!parse_aim(next(), a == "--aim2", aim)) {
                std::fprintf(stderr, "bad aim: %s (--aim DEG@FIRST-LAST)\n", argv[i]);
                return 2;
            }
            aims.push_back(aim);
        }
        else if (a == "--menu-item") {
            int item = 0, frame = 0;
            if (std::sscanf(next().c_str(), "%d@%d", &item, &frame) != 2) {
                std::fprintf(stderr, "bad menu item: %s (--menu-item N@FRAME)\n", argv[i]);
                return 2;
            }
            menu_items.push_back({frame, item});
        }
        else if (a == "--clear-fm") g_sound.clear_fm = true;
        else if (a == "--clean-psg") g_sound.clean_psg = true;
        else if (a == "--model1-low-pass") g_sound.low_pass = true;
        else if (a == "--extra-sound-channels") g_extra_channels = true;
        else if (a == "--no-extra-sound-channels") g_extra_channels = false;
        else if (a == "--music-volume") { const int v = std::stoi(next()); g_sound.music_gain = float(v * v) / 10000.0f; }
        else if (a == "--effects-volume") { const int v = std::stoi(next()); g_sound.effects_gain = float(v * v) / 10000.0f; }
        else if (a == "--surround") surround_channels = std::stoi(next()) >= 8 ? 8 : 6;
        else if (a == "--cheat") {
            const std::string c = next();
            if (c == "invincibility") g_cheats.invincibility = true;
            else if (c == "infinite-lives") g_cheats.infinite_lives = true;
            else if (c == "max-power") g_cheats.max_power = true;
            else if (c == "infinite-continues") g_cheats.infinite_continues = true;
            else if (c == "rapid-fire") g_cheats.rapid_fire = true;
            else if (c == "fast-movement") g_cheats.fast_movement = true;
            else if (c == "fast-charge") g_cheats.fast_charge = true;
            else {
                std::fprintf(stderr, "--cheat: invincibility, infinite-lives, max-power, infinite-continues, "
                                     "rapid-fire, fast-movement or fast-charge\n");
                return 1;
            }
            g_cli_cheats = g_cheats;
        }
        else if (a == "--ship") {
            const std::string s = next();
            start_ship = -1;
            for (int i = 0; i < kShips; i++)
                if (s == std::to_string(i + 1) || SDL_strcasecmp(s.c_str(), kShipNames[i]) == 0)
                    start_ship = i;
            if (start_ship < 0) {
                std::fprintf(stderr, "--ship: 1-4 or a name (Orestes, Electra, Hecuba, Polyxena)\n");
                return 1;
            }
        }
        else if (a == "--state-hash") hash_path = next();
        else if (a == "--press" || a == "--press2") {
            Press p;
            if (!parse_press(next(), a == "--press2", p)) {
                std::fprintf(stderr, "bad press: %s\n", argv[i]);
                return 2;
            }
            presses.push_back(p);
        }
        else if (a == "--watch") g_bus.watches.push_back((uint16_t)std::stoul(next(), nullptr, 16));
        else if (a == "--log-ram") {
            const std::string s = next();
            const size_t colon = s.find(':');
            log_ram.push_back({(uint32_t)std::stoul(s.substr(0, colon), nullptr, 16) & 0xFFFF,
                               colon == std::string::npos ? 2 : std::stoi(s.substr(colon + 1))});
        }
        else if (a == "--coverage") coverage_path = next();
        else if (a == "--jumps") jumps_path = next();
        else if (a == "--poke" || a == "--hold") {
            const int f = a == "--poke" ? std::stoi(next()) : 0;
            if (!parse_poke(next(), f, pokes)) {
                std::fprintf(stderr, "bad poke: %s\n", argv[i]);
                return 2;
            }
        }
        else if (a == "--dump-ram-every") { dump_every = std::stoi(next()); dump_path = next(); }
        else if (a == "--pal") g_bus.pal = true;
        else if (a == "--trace-vdp") g_vdp.trace = true;
        else if (a == "--gpu-vdp") gpu_vdp = 1;
        else if (a == "--smooth-scroll") g_smooth_scroll = true;
        else if (a == "--smooth-enemies") smooth_enemies::set_enabled(true);
        else if (a == "--smooth-time") smooth_enemies::set_timing(true);
        else if (a == "--glow") g_cli_glow = true;
        else if (a == "--dark-cave") g_cli_dark_cave = true;
        else if (a == "--frame-time") frame_timing::set_enabled(true);
        else if (a == "--settings-dir") SDL_setenv_unsafe("BHB_SETTINGS_DIR", next().c_str(), 1);
        else if (a == "--layers-check") g_layers_check = true;
        else if (a == "--gpu-layers-check") g_gpu_layers_check = true;
        else if (a == "--no-fast-core") {
#ifdef __ANDROID__
            android_pacing_set_fast_core(false);
#endif
        }
        else if (a == "--perf-hint") {              // (Android: off, or the frame's target in ms)
            const std::string v = next();
#ifdef __ANDROID__
            android_pacing_set_hint(v == "off" ? 0.0 : std::atof(v.c_str()));
#endif
        }
        else if (a == "--strip-check") g_strip_check = std::fopen(next().c_str(), "w");
        else if (a == "--gpu-vdp-check") gpu_vdp = 2;
        else if (a == "--no-native") use_native = false;
        else if (a == "--help" || a == "-h") { usage(); return 0; }
        else if (a == "--console") {}           // (handled first thing in main)
        else if (a == "--refresh" && i + 1 < argc) refresh_override = std::atof(argv[++i]);
        else if (a == "--pacing-log") pacing_log = true;
        else if (a == "--shot-at" && i + 1 < argc) shots.push_back(std::atoi(argv[++i]));
        else {
            std::fprintf(stderr, "unknown option %s\n", a.c_str());
            usage();
            return 2;
        }
    }

    bool rom_picked = false;
#ifdef __ANDROID__
    // Android: the copy kept in the app's storage, else the system's file picker (first start).
    if (rom_path.empty())
        rom_path = android_kept_rom();
    if (rom_path.empty() && !headless) {
        rom_path = android_pick_rom([](const std::vector<uint8_t>& rom) { return sha1_hex(rom) == kRomSha1; });
        rom_picked = true;
    }
#endif
    if (rom_path.empty())
        rom_path = find_rom();
    std::ifstream rf(fs::u8path(rom_path), std::ios::binary);
    if (rom_path.empty() || !rf) {
        std::fprintf(stderr, "No ROM: put your Bio-Hazard Battle dump in rom/ or pass --rom FILE\n");
        if (!headless)
            SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "Bio-Hazard Battle",
                                     "No ROM found.\n\nPut your own dump of the US/European Genesis release (a .bin, .gen "
                                     "or .md file) in the rom folder beside the game, then start it again.", nullptr);
        return 1;
    }
    g_bus.rom.assign(std::istreambuf_iterator<char>(rf), {});
    const std::string sha1 = sha1_hex(g_bus.rom);
    std::printf("ROM %s: %zu bytes, SHA-1 %s%s\n", rom_path.c_str(), g_bus.rom.size(), sha1.c_str(),
                sha1 == kRomSha1 ? " (Bio-Hazard Battle, UE)" : " (NOT the expected dump)");
    if (g_bus.rom.size() != kRomSize)
        std::printf("warning: expected %zu bytes\n", kRomSize);
    if (sha1 != kRomSha1 && !headless && !rom_picked)     // (Android's picker has asked already)
        SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_WARNING, "Bio-Hazard Battle",
                                 "The ROM found isn't the US/European Genesis release the port is made for (its SHA-1 "
                                 "differs). It may not work properly.", nullptr);

    g_bus.vdp = &g_vdp;
    g_bus.sound = &g_sound;
    g_bus.patch_read = patch_read;
    g_bus.patch_write = patch_write;
    g_bus.power_on();
    g_vdp.power_on();
    g_sound.power_on();
    m68k_init();
    m68k_set_cpu_type(M68K_CPU_TYPE_68000);
    if (!coverage_path.empty() || !jumps_path.empty()) {
        g_seen.assign(g_bus.rom.size(), 0);
        g_log_jumps = !jumps_path.empty();
        m68k_set_instr_hook_callback(coverage_hook);
        use_native = false;                         // (the hook has to see every instruction)
    }
    g_sound.apart = surround_channels > 0;          // (--surround; the window decides its own)
    const bool in_window = !headless && coverage_path.empty() && jumps_path.empty();
    // A window playing from power on translates once, when it has its settings (start_patches);
    // frames run before it opens need it now.
    const bool translate_later = in_window && use_native && load_state_path.empty() && !start_stage && !start_credits_now
                                 && !start_stage_select_now;
    if (!translate_later)
        update_wide_play();                         // (--wide-play)
    if (use_native && !translate_later) {
        std::string error;
        if (!native::init(g_bus.rom, &error, g_patched))
            std::fprintf(stderr, "jit: %s (the interpreter runs everything)\n", error.c_str());
    }
    std::FILE* dump = dump_path.empty() ? nullptr : std::fopen(dump_path.c_str(), "wb");
    if (!translate_later)
        native::cpu_reset();

    int first_frame = 1;
    if (!load_state_path.empty()) {                 // --load-state: the frames count on from it
        std::vector<uint8_t> data;
        std::string error;
        int frame = 0;
        if (!read_file(load_state_path, data))
            error = "can't be read";
        if (!error.empty() || !load_machine(data, frame, error)) {
            std::fprintf(stderr, "%s %s\n", load_state_path.c_str(), error.c_str());
            return 1;
        }
        std::printf("Loaded %s (frame %d)\n", load_state_path.c_str(), frame);
        first_frame = frame + 1;
    }
    if (start_stage) {                              // --stage
        int frame = first_frame - 1;
        if (!start_at_stage(start_stage, start_ship, frame)) {
            std::fprintf(stderr, "stage %d didn't start\n", start_stage);
            return 1;
        }
        std::printf("Stage %d starts at frame %d\n", start_stage, frame + 1);
        first_frame = frame + 1;
    }

    if (start_credits_now) {                        // --credits
        int frame = first_frame - 1;
        start_credits(frame);
        std::printf("Credits start at frame %d\n", frame + 1);
        first_frame = frame + 1;
    }
    if (start_stage_select_now) {                   // --stage-select
        int frame = first_frame - 1;
        start_stage_select(frame);
        std::printf("Stage select from frame %d\n", frame + 1);
        first_frame = frame + 1;
    }

    if (in_window) {
        g_patches_wait = true;
        WindowHost host;
        host.start = [&] { start_patches(translate_later); };
        host.sample_rate = g_sound.sample_rate();
        host.frame_rate = 59.92;
        host.refresh_override = refresh_override;
        host.force_surround = surround_channels;
        host.pacing_log = pacing_log;
        host.shots = shots;
        int frame = first_frame - 1;
        host.save = [&] { return save_machine(frame); };
        host.load = [&](const std::vector<uint8_t>& data, std::string& error) { return load_machine(data, frame, error); };
        host.state_info = [](const std::vector<uint8_t>& data, int64_t& time, int& stage) {
            StateReader r(data.data(), data.size());
            char magic[8];
            r.bytes(magic, sizeof(magic));
            const uint32_t version = r.get<uint32_t>();
            const uint64_t rom = r.get<uint64_t>();
            r.get<int32_t>();
            time = r.get<int64_t>();
            // The stage, from the RAM in the BUS section (the CPU's section skipped).
            char tag[4];
            r.bytes(tag, 4);
            const uint32_t cpu_size = r.get<uint32_t>();
            stage = 0;
            if (r.ok() && cpu_size <= r.left()) {
                std::vector<uint8_t> skip(cpu_size);
                r.bytes(skip.data(), cpu_size);
                r.bytes(tag, 4);
                const uint32_t bus_size = r.get<uint32_t>();
                std::vector<uint8_t> ram(sizeof(g_bus.ram));
                if (r.ok() && std::memcmp(tag, "BUS ", 4) == 0 && bus_size >= ram.size()) {
                    r.bytes(ram.data(), ram.size());
                    stage = stage_of(ram.data());
                }
            }
            return r.ok() && std::memcmp(magic, kStateMagic, sizeof(magic)) == 0 && version == kStateVersion && rom == rom_hash();
        };
        host.stage = [] { return stage_of(g_bus.ram); };
        host.in_game = [] { return in_game(g_bus.ram, g_vdp.reg[18] != 0); };
        host.paused = [] { return (g_bus.ram[0xF1FC] & 0x80) != 0 || in_attract(g_bus.ram); };
        host.camera = [](int& x, int& y) {
            x = (int16_t)ram_w(0xF22A);
            y = (int16_t)ram_w(0xF22E);
        };
        host.set_widescreen = [](bool on) {
            g_widescreen = on;
            update_wide_play();
        };
        host.set_wide_play = [](bool on) {
            g_wide_play_setting = on;
            update_wide_play();
        };
        host.wide_play_available = wide_play_available;
        host.set_no_slowdown = [](bool on) { g_no_slowdown = on; };
        host.set_smooth_enemies = [](bool on) { smooth_enemies::set_enabled(on); };
        host.set_glow = [](bool on) { lights::set_lighting(on || g_cli_glow); };
        host.set_dark_cave = [](bool on) { lights::set_dark_cave(on || g_cli_dark_cave); };
        host.set_smooth_scroll = [](bool on) {
            if (on != g_smooth_scroll)
                g_smoother.reset();
            g_smooth_scroll = on;
        };
        host.picture_scale = [] { return g_picture_scale; };
        host.set_layered = [](bool on) { g_layered_wanted = on; };
        host.layered_frame = [](LayeredFrame& f) {
            if (!g_layered)
                return false;
            for (int i = 0; i < LayeredFrame::kLayers; i++)
                f.layers[i] = g_layer_pixels[i].data();
            f.width = g_layer_width;
            f.height = Vdp::kScreenHeight;
            f.margin = kLayerMargin;
            f.clip_left = 0;
            f.clip_right = g_layer_clip;
            f.shifts = g_layer_shifts;
            f.backdrop = g_layer_backdrop;
            if (g_gpu_layers) {                     // (drawn by render_layers: no upload)
                f.textures = g_gpu->layer_textures();
                f.empty = 0;
                f.has_area = 0;
            }
            return true;
        };
        host.set_cheats = [](const Cheats& c) {
            g_cheats = c;                           // (with those --cheat asked for, as well)
            g_cheats.invincibility |= g_cli_cheats.invincibility;
            g_cheats.infinite_lives |= g_cli_cheats.infinite_lives;
            g_cheats.max_power |= g_cli_cheats.max_power;
            g_cheats.infinite_continues |= g_cli_cheats.infinite_continues;
            g_cheats.rapid_fire |= g_cli_cheats.rapid_fire;
            g_cheats.fast_movement |= g_cli_cheats.fast_movement;
            g_cheats.fast_charge |= g_cli_cheats.fast_charge;
            update_wide_play();                     // (the ROM patches among them)
        };
        host.reset = [&] {                          // Game > Reset: the power switched off and on
            g_bus.power_on();
            g_vdp.power_on();
            g_sound.power_on();
            g_irq_pending = 0;
            update_irq();
            native::cpu_reset();
            frame = 0;
            forget_screens();
        };
        host.run_frame = [&](uint8_t pad1, uint8_t pad2, std::vector<uint32_t>& pixels, std::vector<int16_t>& audio) {
            native::frame = ++frame;
            g_bus.buttons[0] = pad1;
            g_bus.buttons[1] = pad2;
            for (const Press& p : presses)          // (--press: as headless, with the player's own)
                if (frame >= p.first && frame <= p.last && (!p.period || (frame - p.first) / p.period % 2 == 0))
                    g_bus.buttons[p.port] |= p.button;
            for (const Poke& p : pokes)
                if (p.frame == 0 || p.frame == frame)
                    g_bus.ram[p.address] = p.value;
            run_frame(&pixels);
            audio.insert(audio.end(), g_audio.begin(), g_audio.end());
            g_audio.clear();
        };
        // Game > Volume (percent, squared as loudness is heard: 100% is exactly 1) and
        // Enhancements > Audio.
        host.set_audio = [](int music, int effects, bool extra) {
            g_sound.music_gain = float(music * music) / 10000.0f;
            g_sound.effects_gain = float(effects * effects) / 10000.0f;
            if (extra != g_extra_channels) {
                g_extra_channels = extra;
                update_wide_play();                 // (the ROM patches among them)
            }
        };
        host.set_filters = [](bool clear_fm, bool clean_psg, bool low_pass) {
            g_sound.clear_fm = clear_fm;
            g_sound.clean_psg = clean_psg;
            g_sound.low_pass = low_pass;
        };
        // Enhancements > Gameplay > Twin-Stick, and each frame's aims.
        host.set_twin_stick = [](bool on) {
            if (on != g_twin_stick) {
                g_twin_stick = on;
                update_wide_play();
            }
        };
        host.set_aim = [](int player, float x, float y) { g_aim[player & 1] = {true, x, y}; };
        host.start_chosen = [] { return std::exchange(g_start_chosen, 0); };
        host.game_menu = [](int& x, int& y, int& count, int& cursor) {
            if (!screen_up(g_menu.frame))
                return false;
            x = g_menu.x, y = g_menu.y, count = g_menu.count, cursor = g_menu.cursor;
            return true;
        };
        host.game_menu_pick = [](int item) { g_menu.pick = (uint8_t)item; };
        host.player_select = [](int player) {
            if (!screen_up(g_player_select_frame))
                return -1;
            return (int)g_bus.ram[player ? 0xF25B : 0xF247] & 3;
        };
        host.options = [] { return screen_up(g_options_frame) ? g_bus.ram[0xF1FD] & 3 : -1; };
        host.attract = [] { return in_attract(g_bus.ram); };
        host.set_surround = [](bool on) {
            g_sound.apart = on;
            g_sound.parts.clear();
            update_wide_play();                     // (its sound requests patch)
        };
        host.mix_surround = [](Surround& surround, float gain, std::vector<int16_t>& out) {
            surround.mix(g_sound.parts.data(), g_sound.parts.size() / Surround::kParts, gain, out);
            g_sound.parts.clear();
        };
        host.go_to_stage = [&](int stage, int ship) {    // Debug > Stage Select (and Ship Type)
            host.reset();
            if (!start_at_stage(stage, ship, frame))
                std::fprintf(stderr, "stage %d didn't start\n", stage);
        };
        host.set_gpu_renderer = [&](bool on) {          // Debug > GPU Renderer
            if (on && !g_gpu)
                gpu_vdp_start(gpu_vdp == 2);
            else if (!on)
                gpu_vdp_stop();
            return g_gpu != nullptr;
        };
        host.frame_texture = [&](std::vector<uint32_t>& pixels) {
            return gpu_vdp_finish(pixels, frame, false);
        };
        host.set_glow_bake = [](bool bake) {
            if (g_gpu)
                g_gpu->bake_lights = bake;
        };
        host.glow_overlay = [](GlowOverlay& o) {
            o = GlowOverlay{};
            if (!g_gpu)
                return;
            o.texture = g_gpu->light_texture();
            o.hud_top = g_gpu->hud_top();
            o.gain = g_gpu->glow_gain;
            o.darkness = g_gpu->darkness;
            o.ambient = g_gpu->ambient;
        };
        host.go_to_credits = [&]() {                    // Debug > View Credits
            host.reset();
            start_credits(frame);
        };
        host.go_to_stage_select = [&]() {               // Debug > Original Stage Select
            host.reset();
            start_stage_select(frame);
        };
        const int code = run_window(host);
        native::report();
        return code;
    }

    if (gpu_vdp) {                                  // headless: OpenGL from a hidden window
        SDL_Init(SDL_INIT_VIDEO);
        SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
        SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 3);
        SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_CORE);
        SDL_Window* hidden = SDL_CreateWindow("bhb", 64, 64, SDL_WINDOW_OPENGL | SDL_WINDOW_HIDDEN);
        SDL_GLContext context = hidden ? SDL_GL_CreateContext(hidden) : nullptr;
        if (context && SDL_GL_MakeCurrent(hidden, context))
            gpu_vdp_start(gpu_vdp == 2);
        else
            std::fprintf(stderr, "gpu-vdp: no OpenGL context: %s\n", SDL_GetError());
    }
    lights::wait_for_backdrops(true);
    lights::set_lighting(g_cli_glow && g_gpu);      // (the lighting is the GPU renderer's)
    lights::set_dark_cave(g_cli_dark_cave && g_gpu);
    if ((g_cli_glow || g_cli_dark_cave) && !g_gpu)
        std::fprintf(stderr, "--glow and --dark-cave need the GPU renderer (--gpu-vdp)\n");
    std::FILE* hashes = hash_path.empty() ? nullptr : std::fopen(hash_path.c_str(), "w");
    if (!every_dir.empty())
        fs::create_directories(every_dir);
    std::vector<uint32_t> pixels;
    for (int frame = first_frame; frame <= frames; frame++) {
        native::frame = frame;
        g_bus.buttons[0] = g_bus.buttons[1] = 0;
        for (const Press& p : presses)
            if (frame >= p.first && frame <= p.last && (!p.period || (frame - p.first) / p.period % 2 == 0))
                g_bus.buttons[p.port] |= p.button;
        for (const ScriptedAim& a : aims)
            if (frame >= a.first && frame <= a.last)
                g_aim[a.player] = {true, a.x, a.y};
        for (const Poke& p : pokes)
            if (p.frame == 0 || p.frame == frame)
                g_bus.ram[p.address] = p.value;
        for (const auto& [at, item] : menu_items)
            if (at == frame)
                g_menu.pick = (uint8_t)item;
        const bool capture = captures.count(frame) || (every && frame % every == 0);
        run_frame(capture || g_gpu_check ? &pixels : nullptr);
        if (capture || g_gpu_check)
            gpu_vdp_finish(pixels, frame, capture);
        if (capture) {
            const int width = (int)pixels.size() / Vdp::kScreenHeight;
            if (captures.count(frame))
                write_bmp(captures[frame], pixels, width, Vdp::kScreenHeight);
            if (every && frame % every == 0) {
                char name[32];
                std::snprintf(name, sizeof(name), "/%06d.bmp", frame);
                write_bmp(every_dir + name, pixels, width, Vdp::kScreenHeight);
            }
        }
        if (!sprite_log_path.empty()) {
            static FILE* log = std::fopen(sprite_log_path.c_str(), "wb");
            const int sat = (g_vdp.reg[5] & 0x7F) << 9;
            if (log) {
                std::fwrite(g_vdp.vram + sat, 1, 640, log);
                std::vector<uint8_t> extra(g_strip_sprites);        // then the strip sprites sent with it (80 at most)
                extra.resize(640);
                std::fwrite(extra.data(), 1, 640, log);
            }
        }
        if (!vram_log_path.empty()) {              // (tools/strip_check.py)
            static FILE* log = std::fopen(vram_log_path.c_str(), "wb");
            if (log) {
                const int hscroll = (g_vdp.reg[13] & 0x3F) << 10;
                std::fwrite(g_vdp.reg, 1, 32, log);
                std::fwrite(g_vdp.vram + hscroll, 1, 4, log);
                std::fwrite(g_vdp.vram, 1, sizeof(g_vdp.vram), log);
            }
        }
        if (!plane_log_path.empty()) {             // (tools/plane_writes.py)
            static FILE* log = std::fopen(plane_log_path.c_str(), "wb");
            if (log) {
                const int hscroll = (g_vdp.reg[13] & 0x3F) << 10;
                std::fwrite(g_vdp.reg, 1, 32, log);
                std::fwrite(g_vdp.vram + hscroll, 1, 4, log);
                std::fwrite(g_vdp.vram + ((g_vdp.reg[2] & 0x38) << 10), 1, 8192, log);
                std::fwrite(g_vdp.vram + ((g_vdp.reg[4] & 7) << 13), 1, 8192, log);
            }
        }
        if (vdp_dumps.count(frame)) {
            std::vector<uint8_t> d(g_vdp.reg, g_vdp.reg + 32);
            d.insert(d.end(), g_vdp.vram, g_vdp.vram + sizeof(g_vdp.vram));
            const uint8_t* c = reinterpret_cast<const uint8_t*>(g_vdp.cram);
            d.insert(d.end(), c, c + sizeof(g_vdp.cram));
            const uint8_t* v = reinterpret_cast<const uint8_t*>(g_vdp.vsram);
            d.insert(d.end(), v, v + sizeof(g_vdp.vsram));
            write_file(vdp_dumps[frame], d);
        }
        if (frame == save_state_frame) {            // --save-state-at N FILE: as frame N ends
            if (write_file(save_state_path, save_machine(frame)))
                std::printf("Saved %s (frame %d)\n", save_state_path.c_str(), frame);
            else
                std::fprintf(stderr, "Could not write %s\n", save_state_path.c_str());
        }
        if (dump && frame % dump_every == 0)
            std::fwrite(g_bus.ram, 1, sizeof(g_bus.ram), dump);
        if (hashes)
            std::fprintf(hashes, "%d %016llx\n", frame, (unsigned long long)state_hash());
        for (const auto& [addr, n] : log_ram) {
            std::printf("[ram] frame %d $FF%04X:", frame, addr);
            for (int i = 0; i < n; i++)
                std::printf(" %02X", g_bus.ram[(addr + i) & 0xFFFF]);
            std::printf("\n");
        }
    }
    if (hashes)
        std::fclose(hashes);
    if (dump)
        std::fclose(dump);
    if (!jumps_path.empty()) {
        std::FILE* f = std::fopen(jumps_path.c_str(), "w");
        for (const auto& [site, targets] : g_jumps) {
            std::fprintf(f, "%06X", site);
            for (uint32_t t : targets)
                std::fprintf(f, " %06X", t);
            std::fprintf(f, "\n");
        }
        std::fclose(f);
        std::printf("jumps: %zu computed jump sites\n", g_jumps.size());
    }
    if (!wav_path.empty() && surround_channels) {
        Surround surround(g_sound.sample_rate());
        surround.set(surround_channels, 80);
        std::vector<int16_t> mixed;
        surround.mix(g_sound.parts.data(), g_sound.parts.size() / Surround::kParts, 1.0f, mixed);
        write_wav(wav_path, mixed, g_sound.sample_rate(), surround_channels);
        std::printf("Surround: lowest limiter gain %.3f\n", surround.lowest_limit);
    } else if (!wav_path.empty()) {
        write_wav(wav_path, g_audio, g_sound.sample_rate());
    }
    if (g_sound.lowest_limit < 1)
        std::printf("Extra Sound Channels: lowest limiter gain %.3f\n", g_sound.lowest_limit);
    if (!coverage_path.empty()) {
        std::FILE* f = std::fopen(coverage_path.c_str(), "w");
        size_t count = 0;
        for (size_t a = 0; a < g_seen.size(); a++)
            if (g_seen[a]) {
                std::fprintf(f, "%06zX\n", a);
                count++;
            }
        std::fclose(f);
        std::printf("coverage: %zu instruction addresses\n", count);
    }
    gpu_vdp_stop();
    native::report();
    std::printf("late frames (slowdown) %d; caught up %d\n", g_late_frames, g_caught_up_frames);
    std::printf("ran %d frames; PC $%06X; timer A expired %u times, B %u; DAC writes %u; Z80 bank reads %u\n",
                frames, current_pc(), g_sound.timer_expirations[0], g_sound.timer_expirations[1],
                g_sound.dac_writes, g_sound.bank_reads);
    return 0;
}
