#pragma once

#include "stdint.hpp"

class video;

class hwsprites
{
public:
    uint16_t* back() { return ram; }        // CD32X: the half the engine writes (engine/ospritesfast.cpp)
#ifdef CD32X
    friend class Cd32xRender;   // CD32X: the band renderer (port/render_cd32x.cpp)
    friend struct OrfxAccess;   // CD32X: the FPGA renderer's sender (port/orfx/orfx_send.cpp)
#endif
    hwsprites();
    ~hwsprites();
    void init(const uint8_t*);
    void reset();
    void set_x_clip(bool);
    void swap();
    uint8_t read(const uint16_t adr);
    void write(const uint16_t adr, const uint16_t data);
    void render(const uint8_t);

private:
    // Clip values.
    uint16_t x1, x2;

    // 128 sprites, 16 bytes each (0x400)
    static const uint16_t SPRITE_RAM_SIZE = 128 * 8;
    static const uint32_t SPRITES_LENGTH = 0x100000 >> 2;
    static const uint16_t COLOR_BASE = 0x800;

#ifdef CD32X
    uint32_t* sprites;                // CD32X: converted on the PC, in the RAM cart (1 MB)
#else
    uint32_t sprites[SPRITES_LENGTH]; // Converted sprites
#endif
    
    // Two halves of RAM
#ifdef CD32X
    // CD32X: the halves change places by their pointers (swap), not word by word (0.7 ms of every tick on the SH2)
    uint16_t ram_a[SPRITE_RAM_SIZE];
    uint16_t ram_b[SPRITE_RAM_SIZE];
    uint16_t* ram;
    uint16_t* ramBuff;
#else
    uint16_t ram[SPRITE_RAM_SIZE];
    uint16_t ramBuff[SPRITE_RAM_SIZE];
#endif
};

