// Sound: the Z80, the YM2612 (ymfm) and the SN76489 PSG.
//
// Bio-Hazard Battle's music runs on the 68000 ($0F9000), which queues YM2612 register writes
// in Z80 RAM ($1D00-$1FFF). The Z80 program forwards them to the YM2612 while it mixes two
// 4-bit DPCM sample channels read from cartridge ROM through the bank window, one DAC sample
// per expiry of YM2612 timer A. See docs/sound.md.
#pragma once

#include <cstdint>
#include <vector>

#include "opn2.h"
#include "psg.h"
#include "surround.h"

extern "C" {
#include "z80.h"
}

class Bus;
class StateWriter;
class StateReader;

void save_z80(StateWriter& w, const z80& cpu);
void load_z80(StateReader& r, z80& cpu);

class Sound : public ymfm::ymfm_interface {
public:
    static constexpr double kZ80Clock = 3579545.0;
    static constexpr double kYmClock = 7670453.0;
    static constexpr int kYmClocksPerSample = 144;

    explicit Sound(Bus& bus);

    void power_on();                // Z80 held in reset, chips cleared

    void save_state(StateWriter& w);
    bool load_state(StateReader& r);

    int sample_rate() const { return (int)(kYmClock / kYmClocksPerSample); }

    // Advance by `z80_cycles` of time, appending stereo samples to `out`.
    void run(double z80_cycles, std::vector<int16_t>& out);

    // Z80 control lines, driven by the 68000 through $A11100/$A11200.
    void set_reset(bool held);
    void set_bus_requested(bool requested) { bus_requested = requested; }
    void raise_irq() { if (!reset_held) z80_gen_int(&cpu, 0xFF); }
    void clear_irq() { cpu.int_pending = false; }

    void psg_write(uint8_t value);
    // The 68000 wrote a byte of the driver's YM2612 queue (Z80 $1D00-$1FFF).
    void queue_written(uint16_t address);

    // Extra Sound Channels (main.cpp's patch set, kExtraChannelsPatches): the game's effects on
    // a YM2612 and PSG of their own, so they no longer take the music's channels. The patched
    // driver says through I/O addresses $A130F1-$A130F9 (nothing on the cartridge) when it runs,
    // starts or ends an effect on a channel, or ends them all; its writes then go to the effect chips. The two
    // sounds that take every channel (the pause's $BF, and $20) stay on the console's chips and
    // still stop the music. main.cpp sets `extra` between frames, with the patches.
    bool extra = false;
    void hook_write(uint32_t address, uint8_t value);
    uint8_t hook_read(uint32_t address);
    void silence_effect_chips();
    // Extra Sound Channels comes on (the setting, or a state saved without it) with effects playing
    // on the console's chips: they end there, and the music has its channels back.
    void end_console_effects();

    // Game > Volume > Music and Sound Effects (main.cpp sets them; 1 is the full volume, with the
    // output exactly as without them). Music and effects share the console's chips' channels,
    // but at any moment a channel is played by one or the other: the driver's effect tracks
    // say which, so each channel is mixed at its owner's gain.
    float music_gain = 1.0f, effects_gain = 1.0f;

    // Enhancements > Audio, as CoI's (main.cpp sets them): Clear FM, the YM2612 without the first
    // consoles' "ladder effect" (Opn2::ladder); Clean PSG, the PSG band-limited instead of
    // averaged (Psg::sample_clean); Model 1 Low-Pass, the first console's output filter.
    bool clear_fm = false, clean_psg = false, low_pass = false;

    // Surround (surround.h): the music and the effects also apart, kParts samples (music L and
    // R, effects panned L and R, effects on both sides; at their gains) added to `parts` for
    // each of the output's frames.
    static constexpr int kParts = Surround::kParts;
    bool apart = false;
    std::vector<float> parts;
    // A sound asked for (main.cpp's kSoundRequestPatches, while `apart`): the ship's death ($3E)
    // and the big explosions ($3B) move round the room, from the front to the back (Surround).
    void request(uint8_t id);
    double lowest_limit = 1;        // statistics: the furthest the limiter went down
    // The 68000 reading or writing the YM2612 ($A04000-$A04003).
    uint8_t ym_read(uint32_t port) { return ym.read(port & 3); }
    void ym_write(uint32_t port, uint8_t value) { ym.write(port & 3, value); }

    // Statistics for testing.
    unsigned timer_expirations[2] = {};
    unsigned dac_writes = 0;        // writes to YM2612 register $2A (the DAC)
    unsigned bank_reads = 0;        // Z80 reads through the bank window

    // Whether the game's driver is playing music (any of its ten music tracks).
    bool music_playing();

private:
    void ymfm_set_timer(uint32_t tnum, int32_t duration_in_clocks) override;
    // The effect chip's YM2612 has its own (its timers do nothing).
    struct QuietInterface : ymfm::ymfm_interface {};

    // The driver's RAM (the long at ROM $FC: $FFF26E): its tracks, ten for the music and ten for
    // the effects (+$42 and +$3EE, $5E bytes each, one per channel: FM 1-6, PSG 1-3, noise; bit
    // 7 of the first byte set while it plays), the channel locks (+$1C), and the volume and
    // frequency last written to each channel (+$24, +$2E).
    uint8_t* driver_ram(uint32_t offset);
    bool effect_playing(int channel);
    bool on_effect_chips(int channel) const { return extra && !takes_all[channel]; }
    void enter(int channel);
    void leave();
    void swap_caches(int channel);
    void update_owners();
    bool effect_chips_busy();

    static uint8_t z80_read(void* user, uint16_t address);
    static void z80_write(void* user, uint16_t address, uint8_t value);
    static uint8_t z80_in(z80*, uint8_t) { return 0xFF; }
    static void z80_out(z80*, uint8_t, uint8_t) {}
    void hook_cpu();

    Bus& bus;
    z80 cpu{};
    Opn2 ym;
    Psg psg;
    uint16_t bank = 0;              // 9-bit bank register: Z80 $8000-$FFFF = 68000 (bank << 15)
    bool reset_held = true;
    bool bus_requested = false;
    uint8_t ym_address[2] = {};     // last register selected on each YM2612 port
    int32_t timer_clocks[2] = {-1, -1};   // YM2612 clocks until each timer expires; -1 = stopped
    double z80_budget = 0;          // Z80 cycles owed to the current sample
    double z80_cycles_per_sample;
    double dc_in[2] = {}, dc_out[2] = {};   // DC-blocking filter, like the console's output capacitors
    double lp[2] = {};              // Model 1 Low-Pass state
    struct Part { double dc_in = 0, dc_out = 0, lp = 0; } part_filters[kParts];   // `parts`' own filters
    bool part_filters_fresh = true;
    double limit = 1;               // the effect chips' limiter: the gain that keeps the mix from clipping

    bool fm_effect[6] = {}, psg_effect[4] = {};     // the console's channel is an effect's (fm_effect: until music next keys it on)

    QuietInterface quiet;
    Opn2 fx_ym{quiet};
    Psg fx_psg;
    bool takes_all[10] = {};        // the channel's effect is one that takes every channel ($1C bit 0 as it started)
    int context = -1;               // the channel whose effect the driver is running (hooks), or -1
    bool context_routed = false;    // ...and its writes go to the effect chips
    uint8_t fx_volume[10] = {};     // the effects' copies of the driver's volume and frequency caches
    uint8_t fx_frequency[10][2] = {};   // (+$24, +$2E), swapped in while one of theirs runs
    int query = 0;                  // the channel $A130F5 was last written
    uint8_t queue_routed[256] = {}; // each 3-byte entry of the driver's queue: an effect's, for the effect chips
    bool entry_routed = false;      // the queue entry the Z80 is reading
    bool fm_routed[2] = {};         // the register selected on each port is the effect chip's
    int fx_quiet = 1 << 30;         // samples since the effect chips last had an effect

    // Surround's moving effects (request): the channels of the one asked for (for a few frames,
    // while it starts), the channels it plays on, and how far it has moved.
    void watch_moving();
    uint16_t pending_mask = 0;
    int pending_samples = 0;
    double pending_seconds = 0;
    bool moving[10] = {}, was_playing[10] = {};
    double sweep_age = 1e9, sweep_length = 1;   // samples
};
