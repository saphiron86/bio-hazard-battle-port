#include "bus.h"

#include <algorithm>
#include <cstdio>
#include <iterator>

#include "sound.h"
#include "state_io.h"
#include "vdp.h"

// $000000-$3FFFFF  cartridge ROM (1 MB here)
// $A00000-$A0FFFF  Z80 address space (8 KB RAM, mirrored; YM2612 at $A04000)
// $A10000-$A1001F  I/O: version register, controller ports
// $A11100          Z80 bus request, $A11200 Z80 reset
// $C00000-$C0001F  VDP (and the PSG at $C00011)
// $E00000-$FFFFFF  64 KB work RAM, mirrored

uint8_t Bus::read8(uint32_t address)
{
    address &= 0xFFFFFF;
    if (address < 0x400000)
        return address < rom.size() ? rom[address] : 0xFF;
    if (address >= 0xE00000)
        return ram[address & 0xFFFF];
    if (address >= 0xA00000 && address < 0xA10000) {
        const uint32_t a = address & 0xFFFF;
        if (a < 0x4000)
            return z80_ram[a & 0x1FFF];
        if (a < 0x6000 && sound)
            return sound->ym_read(a);
        return 0xFF;
    }
    if (address >= 0xA10000 && address < 0xA10020)
        return io_read(address);
    if ((address & ~1u) == 0xA11100)
        return (address & 1) ? 0 : (z80_bus_requested ? 0x00 : 0x01);   // bit 0 clear = bus granted
    if (address >= 0xA130F1 && address <= 0xA130F7 && (address & 1) && sound)
        return sound->hook_read(address);           // Extra Sound Channels' patched driver (sound.h)
    if (((address >= 0xA130FB && address <= 0xA130FF) || (address >= 0xA130E1 && address <= 0xA130EB)) && (address & 1)
        && patch_read)
        return patch_read(address);                 // main.cpp's patches
    if (address >= 0xC00000 && address < 0xC00020) {
        uint16_t word = vdp->read_port(address & 0x1E);
        return (address & 1) ? word & 0xFF : word >> 8;
    }
    return 0xFF;
}

uint16_t Bus::read16(uint32_t address)
{
    address &= 0xFFFFFF;
    if (address < 0x400000) {
        if (address + 1 < rom.size())
            return rom[address] << 8 | rom[address + 1];
        return 0xFFFF;
    }
    if (address >= 0xE00000)
        return ram[address & 0xFFFF] << 8 | ram[(address + 1) & 0xFFFF];
    if (address >= 0xC00000 && address < 0xC00020)
        return vdp->read_port(address & 0x1E);
    if ((address & ~1u) == 0xA11100)
        return z80_bus_requested ? 0x0000 : 0x0100;
    return read8(address) << 8 | read8(address + 1);
}

void Bus::write8(uint32_t address, uint8_t value)
{
    address &= 0xFFFFFF;
    if (address >= 0xE00000) {
        ram[address & 0xFFFF] = value;
        if (!watches.empty())
            log_watch(address, value, 1);
        return;
    }
    if (address >= 0xA00000 && address < 0xA10000) {
        const uint32_t a = address & 0xFFFF;
        if (a < 0x4000) {
            z80_ram[a & 0x1FFF] = value;
            if (sound)
                sound->queue_written(a & 0x1FFF);
        } else if (a < 0x6000 && sound)
            sound->ym_write(a, value);
        return;
    }
    if (address >= 0xA10000 && address < 0xA10020) {
        io_write(address, value);
        return;
    }
    if (address == 0xA11100) {
        z80_bus_requested = value & 1;
        if (sound)
            sound->set_bus_requested(z80_bus_requested);
        return;
    }
    if (address == 0xA11200) {
        if (sound)
            sound->set_reset(!(value & 1));         // 0 holds the Z80 in reset
        return;
    }
    if (address >= 0xC00000 && address < 0xC00020) {
        if ((address & 0x1F) >= 0x10 && (address & 0x1F) < 0x18) {
            if ((address & 1) && sound)
                sound->psg_write(value);
            return;
        }
        vdp->write_port(address & 0x1E, value << 8 | value);   // byte writes reach the VDP doubled
        return;
    }
    if (address >= 0xA130F1 && address <= 0xA130F9 && (address & 1)) {
        if (sound)
            sound->hook_write(address, value);      // Extra Sound Channels' patched driver (sound.h)
        return;
    }
    if (((address >= 0xA130FB && address <= 0xA130FF) || (address >= 0xA130E1 && address <= 0xA130EB)) && (address & 1)) {
        if (patch_write)
            patch_write(address, value);            // main.cpp's patches
        return;
    }
    // $A14000 (TMSS) and unmapped addresses: ignored
}

void Bus::write16(uint32_t address, uint16_t value)
{
    address &= 0xFFFFFF;
    if (address >= 0xE00000) {
        ram[address & 0xFFFF] = value >> 8;
        ram[(address + 1) & 0xFFFF] = value & 0xFF;
        if (!watches.empty())
            log_watch(address, value, 2);
        return;
    }
    if (address >= 0xC00000 && address < 0xC00020) {
        if ((address & 0x1F) >= 0x10 && (address & 0x1F) < 0x18) {
            if (sound)
                sound->psg_write(value & 0xFF);
            return;
        }
        vdp->write_port(address & 0x1E, value);
        return;
    }
    if (address >= 0xA00000 && address < 0xA10000) {
        write8(address, value >> 8);                // word writes to Z80 space reach it as the high byte
        return;
    }
    if (address == 0xA11100 || address == 0xA11200) {
        write8(address, value >> 8);
        return;
    }
    write8(address, value >> 8);
    write8(address + 1, value & 0xFF);
}

void Bus::log_watch(uint32_t address, uint16_t value, int size)
{
    for (uint16_t w : watches)
        if ((address & 0xFFFF) == w || (size == 1 && (address & 0xFFFF) == w + 1))
            std::printf("[watch] PC=%06X write%s $%06X = $%0*X\n", current_pc(),
                        size == 1 ? ".b" : ".w", address, size * 2, value);
}

void Bus::power_on()
{
    std::fill(std::begin(ram), std::end(ram), 0);
    std::fill(std::begin(z80_ram), std::end(z80_ram), 0);
    z80_bus_requested = false;
    pad_data[0] = pad_data[1] = 0x40;
    std::fill(std::begin(port_ctrl), std::end(port_ctrl), 0);
}

void Bus::save_state(StateWriter& w) const
{
    w.bytes(ram, sizeof(ram));
    w.bytes(z80_ram, sizeof(z80_ram));
    w.put(z80_bus_requested);
    w.put_array(pad_data);
    w.put_array(port_ctrl);
}

bool Bus::load_state(StateReader& r)
{
    r.bytes(ram, sizeof(ram));
    r.bytes(z80_ram, sizeof(z80_ram));
    r.get(z80_bus_requested);
    r.get_array(pad_data);
    r.get_array(port_ctrl);
    return r.ok();
}

// A 3-button pad. The game selects one of two button groups by writing TH (bit 6) to the
// data register; buttons read as 0 when pressed.
uint8_t Bus::pad_read(int port) const
{
    const uint8_t b = buttons[port];
    uint8_t pressed;
    if (pad_data[port] & 0x40)                      // TH high: C B R L D U
        pressed = (b & (BTN_UP | BTN_DOWN | BTN_LEFT | BTN_RIGHT))
                | ((b & BTN_B) ? 0x10 : 0) | ((b & BTN_C) ? 0x20 : 0);
    else                                            // TH low: Start A 0 0 D U
        pressed = (b & (BTN_UP | BTN_DOWN)) | 0x0C
                | ((b & BTN_A) ? 0x10 : 0) | ((b & BTN_START) ? 0x20 : 0);
    return (pad_data[port] & 0x40) | (~pressed & 0x3F);
}

uint8_t Bus::io_read(uint32_t address)
{
    switch (address & 0x1F) {
    case 0x00:
    case 0x01:
        return pal ? 0xE0 : 0xA0;                   // overseas, PAL/NTSC, no expansion unit, no TMSS
    case 0x02:
    case 0x03:
        return pad_read(0);
    case 0x04:
    case 0x05:
        return pad_read(1);
    case 0x06:
    case 0x07:
        return 0x7F;                                // expansion port: nothing connected
    case 0x08: case 0x09:
    case 0x0A: case 0x0B:
    case 0x0C: case 0x0D:
        // Control registers read back as written and are 0 after power-on (the boot code
        // tests them to tell a cold boot from a reset).
        return port_ctrl[((address & 0x1F) - 0x08) / 2];
    default:
        return 0;
    }
}

void Bus::io_write(uint32_t address, uint8_t value)
{
    switch (address & 0x1F) {
    case 0x03: pad_data[0] = value; break;
    case 0x05: pad_data[1] = value; break;
    case 0x09:
    case 0x0B:
    case 0x0D: port_ctrl[((address & 0x1F) - 0x09) / 2] = value; break;
    default: break;
    }
}
