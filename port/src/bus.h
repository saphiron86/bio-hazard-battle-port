// Genesis memory map as seen from the 68000 (Bio-Hazard Battle: 1 MB ROM, two pads).
#pragma once

#include <cstdint>
#include <vector>

// The address of the instruction the 68000 is running.
uint32_t current_pc();

class Vdp;
class Sound;
class StateWriter;
class StateReader;

// Controller buttons, as bits of Bus::buttons[n] (1 = pressed).
enum Button : uint8_t {
    BTN_UP = 1 << 0, BTN_DOWN = 1 << 1, BTN_LEFT = 1 << 2, BTN_RIGHT = 1 << 3,
    BTN_B = 1 << 4, BTN_C = 1 << 5, BTN_A = 1 << 6, BTN_START = 1 << 7,
};

class Bus {
public:
    std::vector<uint8_t> rom;
    uint8_t ram[0x10000] = {};
    uint8_t z80_ram[0x2000] = {};
    uint8_t buttons[2] = {};        // controllers 1 and 2
    bool pal = false;               // the version register's PAL bit (the US/EU cartridge runs on both)
    std::vector<uint16_t> watches;  // RAM words (low 16 bits of the address) whose writes are logged
    Vdp* vdp = nullptr;
    Sound* sound = nullptr;
    // main.cpp's patches (Twin-Stick's steering, Surround's sound requests): reads and writes of
    // $A130FB, $A130FD and $A130FF, and $A130E1-$A130EB (the game's menus).
    uint8_t (*patch_read)(uint32_t address) = nullptr;
    void (*patch_write)(uint32_t address, uint8_t value) = nullptr;

    uint8_t read8(uint32_t address);
    uint16_t read16(uint32_t address);
    void write8(uint32_t address, uint8_t value);
    void write16(uint32_t address, uint16_t value);

    void power_on();

    void save_state(StateWriter& w) const;
    bool load_state(StateReader& r);

private:
    void log_watch(uint32_t address, uint16_t value, int size);
    uint8_t io_read(uint32_t address);
    void io_write(uint32_t address, uint8_t value);
    uint8_t pad_read(int port) const;

    bool z80_bus_requested = false;
    uint8_t pad_data[2] = {0x40, 0x40}; // last value written to each port's data register (TH in bit 6)
    uint8_t port_ctrl[3] = {};      // control registers of ports 1-3; 0 after power-on
};
