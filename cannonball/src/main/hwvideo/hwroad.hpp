#pragma once

#include "stdint.hpp"

class HWRoad
{
public:
#ifdef CD32X
    friend class Cd32xRender;   // CD32X: the band renderer (port/render_cd32x.cpp)
    friend struct OrfxAccess;   // CD32X: the FPGA renderer's sender (port/orfx/orfx_send.cpp)
#endif
    HWRoad();
    ~HWRoad();

    void init(const uint8_t*, const bool hires);
    void write16(uint32_t adr, const uint16_t data);
    void write16(uint32_t* adr, const uint16_t data);
    void write32(uint32_t* adr, const uint32_t data);
    uint16_t read_road_control();
    void write_road_control(const uint8_t);
    void (HWRoad::*render_background)(uint16_t*);
    void (HWRoad::*render_foreground)(uint16_t*);
  
private:
    uint8_t road_control;
    uint16_t color_offset1;
    uint16_t color_offset2;
    uint16_t color_offset3;
    int32_t x_offset;

    static const uint16_t ROAD_RAM_SIZE = 0x1000;
    static const uint16_t rom_size = 0x8000;

    // Decoded road graphics
#ifdef CD32X
    uint8_t* roads;                 // CD32X: decoded on the PC, in the RAM cart (257 KB)
#else
    uint8_t roads[0x40200];
#endif

    // Two halves of RAM
#ifdef CD32X
    // CD32X: the halves change places by their pointers (read_road_control), not word by word: the swap was
    // 0.9 ms of every tick on the SH2 (2,048 words there and back)
    uint16_t ram_a[ROAD_RAM_SIZE / 2];
    uint16_t ram_b[ROAD_RAM_SIZE / 2];
    uint16_t* ram;
    uint16_t* ramBuff;
#else
    uint16_t ram[ROAD_RAM_SIZE / 2];
    uint16_t ramBuff[ROAD_RAM_SIZE / 2];
#endif

    void decode_road(const uint8_t*);
    void render_background_lores(uint16_t*);
    void render_foreground_lores(uint16_t*);
    void render_background_hires(uint16_t*);
    void render_foreground_hires(uint16_t*);
};

extern HWRoad hwroad;