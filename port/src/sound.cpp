#include "sound.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <cstdio>
#include <cstdlib>

#include "bus.h"
#include "native.h"
#include "state_io.h"

// (From the Castle of Illusion port's sound.cpp. Its Extra Sound Channels ran a copy of the Z80
// driver for each effect; here the driver is the 68000's, so they are a second pair of chips
// the patched driver's effects are sent to: see sound.h.)

void save_z80(StateWriter& w, const z80& cpu)
{
    w.put<uint64_t>(cpu.cyc);
    for (uint16_t v : {cpu.pc, cpu.sp, cpu.ix, cpu.iy, cpu.mem_ptr})
        w.put(v);
    for (uint8_t v : {cpu.a, cpu.b, cpu.c, cpu.d, cpu.e, cpu.h, cpu.l, cpu.a_, cpu.b_, cpu.c_, cpu.d_, cpu.e_, cpu.h_,
                      cpu.l_, cpu.f_, cpu.i, cpu.r})
        w.put(v);
    for (bool v : {(bool)cpu.sf, (bool)cpu.zf, (bool)cpu.yf, (bool)cpu.hf, (bool)cpu.xf, (bool)cpu.pf, (bool)cpu.nf,
                   (bool)cpu.cf})
        w.put(v);
    w.put(cpu.iff_delay);
    w.put(cpu.interrupt_mode);
    w.put(cpu.int_data);
    for (bool v : {(bool)cpu.iff1, (bool)cpu.iff2, (bool)cpu.halted, (bool)cpu.int_pending, (bool)cpu.nmi_pending})
        w.put(v);
}

void load_z80(StateReader& r, z80& cpu)
{
    cpu.cyc = (unsigned long)r.get<uint64_t>();
    for (uint16_t* v : {&cpu.pc, &cpu.sp, &cpu.ix, &cpu.iy, &cpu.mem_ptr})
        r.get(*v);
    for (uint8_t* v : {&cpu.a, &cpu.b, &cpu.c, &cpu.d, &cpu.e, &cpu.h, &cpu.l, &cpu.a_, &cpu.b_, &cpu.c_, &cpu.d_, &cpu.e_,
                       &cpu.h_, &cpu.l_, &cpu.f_, &cpu.i, &cpu.r})
        r.get(*v);
    cpu.sf = r.get<bool>(), cpu.zf = r.get<bool>(), cpu.yf = r.get<bool>(), cpu.hf = r.get<bool>();
    cpu.xf = r.get<bool>(), cpu.pf = r.get<bool>(), cpu.nf = r.get<bool>(), cpu.cf = r.get<bool>();
    r.get(cpu.iff_delay);
    r.get(cpu.interrupt_mode);
    r.get(cpu.int_data);
    cpu.iff1 = r.get<bool>(), cpu.iff2 = r.get<bool>(), cpu.halted = r.get<bool>();
    cpu.int_pending = r.get<bool>(), cpu.nmi_pending = r.get<bool>();
}

Sound::Sound(Bus& bus) : bus(bus), ym(*this)
{
    z80_cycles_per_sample = kYmClocksPerSample * kZ80Clock / kYmClock;
    ym.reset();
    silence_effect_chips();
    set_reset(true);
}

void Sound::power_on()
{
    set_reset(true);
    ym.reset();
    psg = Psg();
    bank = 0;
    bus_requested = false;
    timer_clocks[0] = timer_clocks[1] = -1;
    z80_budget = 0;
    dc_in[0] = dc_in[1] = dc_out[0] = dc_out[1] = 0;
    std::fill(std::begin(fm_effect), std::end(fm_effect), false);
    std::fill(std::begin(psg_effect), std::end(psg_effect), false);
    silence_effect_chips();
}

void Sound::silence_effect_chips()
{
    leave();
    fx_ym.reset();
    fx_psg = Psg();
    std::fill(std::begin(takes_all), std::end(takes_all), false);
    std::fill(std::begin(fx_volume), std::end(fx_volume), 0xFF);   // (the driver's "not known": written afresh)
    std::memset(fx_frequency, 0xFF, sizeof(fx_frequency));
    std::fill(std::begin(queue_routed), std::end(queue_routed), 0);
    entry_routed = fm_routed[0] = fm_routed[1] = false;
    fx_quiet = 1 << 30;
}

// As the driver ends an effect (sub_0F9CBA): its track stopped, its channel unlocked and silenced,
// the music's instrument written back, the music's track silent until its next note. Left to the
// patched driver it would never happen: the next effect there starts on the effect chips, and
// the music would go on with the last one's instrument.
void Sound::end_console_effects()
{
    const bool every = *driver_ram(0x1D) & 1;       // (one that takes every channel stays there)
    const uint8_t address[2] = {ym_address[0], ym_address[1]};
    for (int c = 0; c < 10; c++) {
        takes_all[c] = every && effect_playing(c);
        if (every || !effect_playing(c))
            continue;
        uint8_t* music = driver_ram(0x42 + c * 0x5E);
        *driver_ram(0x3EE + c * 0x5E) = 0;
        for (uint32_t lock : {0x1Cu, 0x1Eu})
            *driver_ram(lock + (c < 8 ? 1 : 0)) &= uint8_t(~(1 << (c & 7)));
        *driver_ram(0x24 + c) = 0xFF;               // (the volume: not known, written afresh)
        if (*music & 0x80)
            *music &= ~0x20;
        if (c >= 6) {
            psg.write(uint8_t(0x9F | (c - 6) << 5));
            continue;
        }
        const uint32_t port = c < 3 ? 0 : 2;
        auto write = [&](int reg, uint8_t value) {
            ym.write(port, uint8_t(reg + c % 3));
            ym.write(port + 1, value);
        };
        for (int op = 0; op < 4; op++)
            write(0x40 + op * 4, 0x7F), write(0x80 + op * 4, 0xFF);
        ym.write(0, 0x28);
        ym.write(1, uint8_t(c < 3 ? c : c + 1));
        if (!(*music & 0x80) || !music[2])
            continue;
        const uint8_t* from = &bus.rom[0x0FA2FD + music[2] * 32];   // (its instrument)
        write(0xB0, from[0]);
        for (int op = 0; op < 4; op++)
            write(0x30 + op * 4, from[1 + op]);
        for (int op = 0; op < 3 - music[3]; op++)   // (the others' levels are the volume's)
            write(0x40 + op * 4, from[5 + op]);
        for (int i = 0; i < 16; i++)
            write(0x50 + i * 4, from[9 + i]);
    }
    ym.write(2, address[1]);
    ym.write(0, address[0]);
}

void Sound::hook_cpu()
{
    cpu.read_byte = z80_read;
    cpu.write_byte = z80_write;
    cpu.port_in = z80_in;
    cpu.port_out = z80_out;
    cpu.userdata = this;
}

void Sound::save_state(StateWriter& w)
{
    save_z80(w, cpu);
    std::vector<uint8_t> chip;
    ymfm::ymfm_saved_state saved(chip, true);
    ym.save_restore(saved);
    w.put<uint32_t>((uint32_t)chip.size());
    w.bytes(chip.data(), chip.size());
    psg.save_state(w);
    w.put(bank);
    w.put(reset_held);
    w.put(bus_requested);
    w.put_array(ym_address);
    w.put_array(timer_clocks);
    w.put(z80_budget);
    w.put_array(dc_in);
    w.put_array(dc_out);
    // Extra Sound Channels (a state from before has none).
    std::vector<uint8_t> fx;
    ymfm::ymfm_saved_state fx_saved(fx, true);
    fx_ym.save_restore(fx_saved);
    w.put<uint32_t>((uint32_t)fx.size());
    w.bytes(fx.data(), fx.size());
    fx_psg.save_state(w);
    w.put_array(takes_all);
    w.put_array(fx_volume);
    w.bytes(&fx_frequency[0][0], sizeof(fx_frequency));
    w.put_array(queue_routed);
    w.put(entry_routed);
    w.put_array(fm_routed);
    w.put_array(fm_effect);
    w.put(fx_quiet);
    w.put(limit);
}

bool Sound::load_state(StateReader& r)
{
    hook_cpu();
    load_z80(r, cpu);
    const uint32_t size = r.get<uint32_t>();
    if (!r.ok() || size > r.left())
        return false;
    std::vector<uint8_t> chip(size);
    r.bytes(chip.data(), size);
    ymfm::ymfm_saved_state saved(chip, false);
    ym.save_restore(saved);
    psg.load_state(r);
    r.get(bank);
    r.get(reset_held);
    r.get(bus_requested);
    r.get_array(ym_address);
    r.get_array(timer_clocks);
    r.get(z80_budget);
    r.get_array(dc_in);
    r.get_array(dc_out);
    silence_effect_chips();
    limit = 1;
    if (r.ok() && r.left()) {
        const uint32_t fx_size = r.get<uint32_t>();
        if (!r.ok() || fx_size > r.left())
            return false;
        std::vector<uint8_t> fx(fx_size);
        r.bytes(fx.data(), fx_size);
        ymfm::ymfm_saved_state fx_saved(fx, false);
        fx_ym.save_restore(fx_saved);
        fx_psg.load_state(r);
        r.get_array(takes_all);
        r.get_array(fx_volume);
        r.bytes(&fx_frequency[0][0], sizeof(fx_frequency));
        r.get_array(queue_routed);
        r.get(entry_routed);
        r.get_array(fm_routed);
        r.get_array(fm_effect);
        r.get(fx_quiet);
        r.get(limit);
    }
    // Saved without Extra Sound Channels (an effect on the effect chips leaves fx_quiet near 0), or
    // before there were any. (The driver's RAM is loaded already.)
    if (r.ok() && extra && fx_quiet >= 1 << 30)
        end_console_effects();
    return r.ok();
}

void Opn2::generate_sample(output_data* out)
{
    if (ladder) {
        generate(out);
        return;
    }
    // As ymfm::ym3438::generate: the channels summed with no DAC discontinuity.
    m_fm.clock(fm_engine::ALL_CHANNELS);
    if (!m_dac_enable) {
        m_fm.output(out->clear(), 5, 256, fm_engine::ALL_CHANNELS);
    } else {
        int32_t dacval = int16_t(m_dac_data << 7) >> 7;
        out->data[0] = m_fm.regs().ch_output_0(0x102) ? dacval : 0;
        out->data[1] = m_fm.regs().ch_output_1(0x102) ? dacval : 0;
        m_fm.output(*out, 5, 256, fm_engine::ALL_CHANNELS ^ (1 << 5));
    }
    out->data[0] = (out->data[0] * 128) / 6;
    out->data[1] = (out->data[1] * 128) / 6;
}

void Opn2::generate_sample(double out[2], const double gain[6])
{
    // As generate (with the ladder effect) or generate_sample (without), channel by channel.
    m_fm.clock(fm_engine::ALL_CHANNELS);
    out[0] = out[1] = 0;
    for (int channel = 0; channel < 6; channel++) {
        output_data sample;
        sample.clear();
        if (channel == 5 && m_dac_enable) {
            const int32_t dacval = int16_t(m_dac_data << 7) >> 7;
            sample.data[0] = m_fm.regs().ch_output_0(0x102) ? dacval : 0;
            sample.data[1] = m_fm.regs().ch_output_1(0x102) ? dacval : 0;
        } else {
            m_fm.output(sample, 5, 256, 1 << channel);
        }
        for (int c = 0; c < 2; c++)
            out[c] += gain[channel] * (ladder ? dac_discontinuity(sample.data[c]) : sample.data[c]);
    }
    const double scale = ladder ? 128.0 * 64 / (6 * 65) : 128.0 / 6;
    out[0] *= scale;
    out[1] *= scale;
}

void Opn2::generate_split(double music[2], double effects[3], const bool effect[6])
{
    static const bool kNone[6] = {};
    double unused;
    generate_split(music, effects, effect, kNone, unused);
}

void Opn2::generate_split(double music[2], double effects[3], const bool effect[6], const bool moving[6], double& moved)
{
    m_fm.clock(fm_engine::ALL_CHANNELS);
    music[0] = music[1] = effects[0] = effects[1] = effects[2] = 0;
    moved = 0;
    const double silent = ladder ? dac_discontinuity(0) : 0;
    for (int channel = 0; channel < 6; channel++) {
        output_data sample;
        sample.clear();
        if (channel == 5 && m_dac_enable) {
            const int32_t dacval = int16_t(m_dac_data << 7) >> 7;
            sample.data[0] = m_fm.regs().ch_output_0(0x102) ? dacval : 0;
            sample.data[1] = m_fm.regs().ch_output_1(0x102) ? dacval : 0;
        } else {
            m_fm.output(sample, 5, 256, 1 << channel);
        }
        const bool panned = sample.data[0] != sample.data[1];
        for (int c = 0; c < 2; c++) {
            const double v = ladder ? dac_discontinuity(sample.data[c]) : sample.data[c];
            if (!effect[channel]) {
                music[c] += v;
                continue;
            }
            music[c] += silent;
            if (moving[channel])
                moved += (v - silent) / 2;
            else if (panned)
                effects[c] += v - silent;
            else if (c == 0)
                effects[2] += v - silent;
        }
    }
    const double scale = ladder ? 128.0 * 64 / (6 * 65) : 128.0 / 6;
    for (int c = 0; c < 2; c++)
        music[c] *= scale;
    for (int c = 0; c < 3; c++)
        effects[c] *= scale;
    moved *= scale;
}

// BHB_CHIP_LOG=FILE (testing): every write to the console's sound chips, as "port register value
// @frame" for the YM2612 (port 1 or 3: the data ports; the Z80 program's own timer, DAC and
// idle writes left out) and "P value @frame" for the PSG. With Extra Sound Channels the effects'
// writes go to their own chips, so a run's log with effects and one without
// (BHB_NO_EFFECTS, main.cpp) hold the same music writes, in the same order for each chip.
static std::FILE* chip_log()
{
    static std::FILE* log = std::getenv("BHB_CHIP_LOG") ? std::fopen(std::getenv("BHB_CHIP_LOG"), "w") : nullptr;
    return log;
}

uint8_t* Sound::driver_ram(uint32_t offset)
{
    const uint32_t base = (uint32_t)bus.rom[0xFC] << 24 | bus.rom[0xFD] << 16 | bus.rom[0xFE] << 8 | bus.rom[0xFF];
    return &bus.ram[(base + offset) & 0xFFFF];
}

bool Sound::music_playing()
{
    for (int c = 0; c < 10; c++)
        if (*driver_ram(0x42 + c * 0x5E) & 0x80)
            return true;
    return false;
}

bool Sound::effect_playing(int channel)
{
    return *driver_ram(0x3EE + channel * 0x5E) & 0x80;
}

// Which of the console's channels the driver's effects play on: an effect track is playing on
// its channel, and isn't on the effect chips. An FM channel stays the effect's after its track
// ends, while the last note dies away, until the music keys a note on there.
void Sound::update_owners()
{
    for (int c = 0; c < 10; c++) {
        const bool effect = effect_playing(c) && !on_effect_chips(c);
        if (c < 6)
            fm_effect[c] |= effect;
        else
            psg_effect[c - 6] = effect;
    }
}

// Any effect on the effect chips, or one in the last 2 seconds (while its notes die away):
// otherwise they aren't run.
bool Sound::effect_chips_busy()
{
    if (!extra)
        return false;
    for (int c = 0; c < 10; c++)
        if (effect_playing(c) && on_effect_chips(c))
            fx_quiet = 0;
    return fx_quiet < 2 * sample_rate();
}

void Sound::enter(int channel)
{
    leave();
    if (channel < 0 || channel >= 10)
        return;
    context = channel;
    context_routed = on_effect_chips(channel);
    if (context_routed) {
        swap_caches(channel);
        fx_quiet = 0;
    }
}

// The driver writes a channel's volume and frequency only when they differ from the last it
// wrote there (+$24, a byte each, and +$2E, a word each). The effects on their own chips have
// their own copies, swapped in while one of theirs runs.
void Sound::swap_caches(int channel)
{
    std::swap(*driver_ram(0x24 + channel), fx_volume[channel]);
    std::swap(*driver_ram(0x2E + channel * 2), fx_frequency[channel][0]);
    std::swap(*driver_ram(0x2F + channel * 2), fx_frequency[channel][1]);
}

void Sound::leave()
{
    if (context_routed)
        swap_caches(context);
    context = -1;
    context_routed = false;
}

void Sound::hook_write(uint32_t address, uint8_t value)
{
    switch (address & 0xFF) {
    case 0xF1:                                      // an effect is run (or ended) on channel `value`
        enter(value);
        break;
    case 0xF3:                                      // an effect starts there; one taking every channel has locked channel 0 ($1C bit 0)
        if (value < 10)
            takes_all[value] = *driver_ram(0x1D) & 1;
        enter(value);
        break;
    case 0xF5:
        query = value < 10 ? value : 0;
        break;
    case 0xF7:
        leave();
        break;
    case 0xF9:                                      // every effect ends (pause, unpause)
        if (extra)
            silence_effect_chips();
        break;
    }
}

uint8_t Sound::hook_read(uint32_t address)
{
    switch (address & 0xFF) {
    case 0xF1: return context_routed;               // the effect being run is on the effect chips
    case 0xF5: return on_effect_chips(query);       // an effect on that channel would be
    }
    return 0xFF;
}

void Sound::psg_write(uint8_t value)
{
    if (std::FILE* log = chip_log(); log && !context_routed)
        std::fprintf(log, "P %02X @%d\n", value, native::frame);
    if (context_routed)
        fx_psg.write(value);
    else
        psg.write(value);
}

void Sound::queue_written(uint16_t address)
{
    if (address >= 0x1D00 && address < 0x2000)
        queue_routed[(address - 0x1D00) / 3] = context_routed;
}

void Sound::set_reset(bool held)
{
    if (!held && reset_held) {
        z80_init(&cpu);
        hook_cpu();
        ym.reset();                                 // the Z80 reset line also resets the YM2612
        timer_clocks[0] = timer_clocks[1] = -1;
    }
    reset_held = held;
}

void Sound::ymfm_set_timer(uint32_t tnum, int32_t duration_in_clocks)
{
    if (tnum < 2)
        timer_clocks[tnum] = duration_in_clocks;
}

// Surround's moving effects: the ship's death and the big explosions (the enemies' large ones:
// stage 1's mid-boss, stage 3's segmented creature). Each frame's requests come before the
// driver starts them (in the next vertical blanking): their channels, from the sound table
// ($0F9F9C: the entry's first word, bits 0-9), are watched for a few frames.
void Sound::request(uint8_t id)
{
    static const struct { uint8_t id; double seconds; } kMoving[] = {
        {0x3E, 1.4},                                // the ship's death
        {0x3B, 1.1},                                // a big explosion
    };
    for (const auto& m : kMoving) {
        if (m.id != id)
            continue;
        const std::vector<uint8_t>& rom = bus.rom;
        auto word = [&](size_t a) { return a + 1 < rom.size() ? uint16_t(rom[a] << 8 | rom[a + 1]) : uint16_t(0); };
        const uint16_t entry = word(0xF9F9C + id * 2);
        if (!entry)
            return;
        pending_mask |= word(0xF9F9C + size_t(entry) * 2) & 0x3FF;
        pending_samples = sample_rate() / 15;      // (4 frames)
        pending_seconds = m.seconds;
    }
}

// Each sample, while Surround is on: an effect starting on one of the watched channels moves
// (and starts the sweep if none was moving); any other starting there takes the channel back.
void Sound::watch_moving()
{
    bool was_moving = false;
    for (int c = 0; c < 10; c++)
        was_moving |= moving[c] && was_playing[c];
    bool start = false;
    for (int c = 0; c < 10; c++) {
        const bool playing = effect_playing(c);
        const bool watched = pending_mask >> c & 1;
        if (playing && (!was_playing[c] || (watched && !moving[c]))) {
            moving[c] = watched;
            start |= watched;
        }
        was_playing[c] = playing;
    }
    if (start && !was_moving) {
        sweep_age = 0;
        sweep_length = pending_seconds * sample_rate();
    }
    sweep_age++;
    if (pending_samples > 0 && --pending_samples == 0)
        pending_mask = 0;
}

void Sound::run(double z80_cycles, std::vector<int16_t>& out)
{
    const double psg_steps_per_sample = (kZ80Clock / 16.0) / sample_rate();
    z80_budget += z80_cycles;
    const bool fx_busy = effect_chips_busy();
    while (z80_budget >= z80_cycles_per_sample) {
        z80_budget -= z80_cycles_per_sample;

        if (!reset_held && !bus_requested) {
            // cyc is 32 bits on Windows and wraps: compare the difference, not the values.
            unsigned long target = cpu.cyc + (unsigned long)z80_cycles_per_sample;
            while ((long)(cpu.cyc - target) < 0)
                z80_step(&cpu);
        }

        // Advance the YM2612 timers by one sample (144 clocks).
        for (int t = 0; t < 2; t++) {
            if (timer_clocks[t] < 0)
                continue;
            timer_clocks[t] -= kYmClocksPerSample;
            if (timer_clocks[t] <= 0) {
                int32_t overshoot = timer_clocks[t];
                timer_clocks[t] = -1;
                timer_expirations[t]++;
                m_engine->engine_timer_expired(t);  // sets the status flag and re-arms via ymfm_set_timer
                if (timer_clocks[t] > 0)
                    timer_clocks[t] += overshoot;
            }
        }

        ym.ladder = fx_ym.ladder = !clear_fm;
        // The effect chips' sample: effects panned left and right, and on both sides.
        double fx[4] = {};                          // (and the moving effect's part of them)
        if (apart)
            watch_moving();
        if (fx_busy) {
            static const bool kAll[6] = {true, true, true, true, true, true};
            double unused[2], psg_unused, psg_fx, fm_moved = 0, psg_moved = 0;
            if (apart) {
                fx_ym.generate_split(unused, fx, kAll, moving, fm_moved);
                fx_psg.sample_split(psg_steps_per_sample, kAll, moving + 6, clean_psg, psg_unused, psg_fx, psg_moved);
            } else {
                fx_ym.generate_split(unused, fx, kAll);
                fx_psg.sample_split(psg_steps_per_sample, kAll, clean_psg, psg_unused, psg_fx);
            }
            fx[2] += psg_fx;
            fx[3] = fm_moved + psg_moved;
            for (double& v : fx)
                v *= effects_gain;
            fx_quiet++;
        }

        double chips[2];
        double part[kParts];
        if (apart) {
            update_owners();
            bool fm_moving[6], psg_moving[4];
            for (int c = 0; c < 10; c++)
                (c < 6 ? fm_moving[c] : psg_moving[c - 6]) = moving[c] && (c < 6 ? fm_effect[c] : psg_effect[c - 6]);
            double fm_moved, psg_moved;
            ym.generate_split(part, part + 2, fm_effect, fm_moving, fm_moved);
            double music, effects;
            psg.sample_split(psg_steps_per_sample, psg_effect, psg_moving, clean_psg, music, effects, psg_moved);
            part[4] += effects;
            part[5] = fm_moved + psg_moved;
            for (int c = 0; c < 2; c++)
                part[c] = (part[c] + music) * music_gain;
            for (int c = 2; c < 6; c++)
                part[c] = part[c] * effects_gain + fx[c - 2];
            for (int c = 0; c < 2; c++)
                chips[c] = part[c] + part[2 + c] + part[4] + part[5];
            // (Not a sound: how far the moving effect has got, eased in and out.)
            const double t = std::min(sweep_age / sweep_length, 1.0);
            part[6] = t * t * (3 - 2 * t);
        } else if (music_gain == 1.0f && effects_gain == 1.0f) {
            ymfm::ym2612::output_data ym_out;
            ym.generate_sample(&ym_out);
            const int32_t psg_out = clean_psg ? psg.sample_clean(psg_steps_per_sample) : psg.sample(psg_steps_per_sample);
            for (int c = 0; c < 2; c++)
                chips[c] = ym_out.data[c] + psg_out + fx[c] + fx[2];
        } else {
            update_owners();
            double fm[6];
            float square[4];
            for (int c = 0; c < 6; c++)
                fm[c] = fm_effect[c] ? effects_gain : music_gain;
            for (int c = 0; c < 4; c++)
                square[c] = psg_effect[c] ? effects_gain : music_gain;
            ym.generate_sample(chips, fm);
            const double psg_out = psg.sample_gains(psg_steps_per_sample, square, clean_psg);
            for (int c = 0; c < 2; c++)
                chips[c] += psg_out + fx[c] + fx[2];
        }
        // Model 1 Low-Pass: first order at 3390 Hz (BlastEm's default for a Model 1), as CoI's.
        static const double kLowPass = 1.0 - std::exp(-2.0 * 3.14159265358979 * 3390.0 / (kYmClock / kYmClocksPerSample));
        for (int c = 0; c < 2; c++) {
            const double in = chips[c];             // high-pass at about 5 Hz
            dc_out[c] = in - dc_in[c] + 0.9994 * dc_out[c];
            dc_in[c] = in;
            lp[c] += kLowPass * (dc_out[c] - lp[c]);
            chips[c] = low_pass ? lp[c] : dc_out[c];
        }
        if (apart) {
            for (int p = 0; p < kParts; p++) {      // the same filter for each (sounds)
                if (p == 6) {
                    parts.push_back((float)part[p]);
                    continue;
                }
                Part& f = part_filters[p];
                if (part_filters_fresh)
                    f = {part[p], 0, 0};
                f.dc_out = part[p] - f.dc_in + 0.9994 * f.dc_out;
                f.dc_in = part[p];
                f.lp += kLowPass * (f.dc_out - f.lp);
                parts.push_back((float)(low_pass ? f.lp : f.dc_out));
            }
            part_filters_fresh = false;
        } else {
            part_filters_fresh = true;
        }
        // The effects on chips of their own could clip with the music: then the whole mix dips,
        // and comes back over 150 ms.
        if (fx_busy || limit != 1) {
            constexpr double kCeiling = 32000;
            static const double kRelease = 1.0 - std::exp(-1.0 / (0.150 * kYmClock / kYmClocksPerSample));
            limit += (1.0 - limit) * kRelease;
            if (limit > 0.9999)
                limit = 1;
            const double peak = std::max(std::abs(chips[0]), std::abs(chips[1]));
            if (peak * limit > kCeiling)
                limit = kCeiling / peak;
            lowest_limit = std::min(lowest_limit, limit);
        }
        for (int c = 0; c < 2; c++)
            out.push_back((int16_t)std::clamp((int)(chips[c] * limit), -32768, 32767));
    }
}

uint8_t Sound::z80_read(void* user, uint16_t address)
{
    Sound& s = *static_cast<Sound*>(user);
    if (address < 0x4000) {
        const uint16_t a = address & 0x1FFF;
        if (a >= 0x1D00)                            // reading the driver's queue: whose entry it is
            s.entry_routed = s.queue_routed[(a - 0x1D00) / 3];
        return s.bus.z80_ram[a];
    }
    if (address < 0x6000)
        return s.ym.read(address & 3);
    if (address < 0x8000)
        return 0xFF;
    s.bank_reads++;
    return s.bus.read8((uint32_t)s.bank << 15 | (address & 0x7FFF));
}

void Sound::z80_write(void* user, uint16_t address, uint8_t value)
{
    Sound& s = *static_cast<Sound*>(user);
    if (address < 0x4000) {
        s.bus.z80_ram[address & 0x1FFF] = value;
    } else if (address < 0x6000) {
        const int port = address & 3;
        if (!(port & 1)) {
            s.ym_address[port >> 1] = value;
            // An effect's channel registers and key on/off go to the effect chip; the chip-wide
            // ones (LFO, timers, DAC) and those the Z80 program writes itself stay here.
            s.fm_routed[port >> 1] = s.extra && s.entry_routed && (value >= 0x30 || (port == 0 && value == 0x28));
        } else if (port == 1 && s.ym_address[0] == 0x2A) {
            s.dac_writes++;
        }
        if (s.fm_routed[port >> 1]) {
            s.fx_ym.write(port, value);
            return;
        }
        s.ym.write(port, value);
        if (std::FILE* log = chip_log(); log && (port & 1)) {
            const uint8_t r = s.ym_address[port >> 1];
            if (r != 0x27 && r != 0x2A && r > 0x01)
                std::fprintf(log, "%d %02X %02X @%d\n", port, r, value, native::frame);
        }
        if (port == 1 && s.ym_address[0] == 0x28 && (value & 0xF0) && (value & 3) != 3) {
            // A key on: the channel is the music's again unless an effect is still playing there.
            s.fm_effect[(value & 3) + (value & 4 ? 3 : 0)] = false;
            s.update_owners();
        }
    } else if (address < 0x6100) {
        s.bank = ((s.bank >> 1) | ((value & 1) << 8)) & 0x1FF;   // one bit per write, LSB first
    } else if (address == 0x7F11) {
        s.psg.write(value);
    } else if (address >= 0x8000) {
        s.bus.write8((uint32_t)s.bank << 15 | (address & 0x7FFF), value);
    }
}
