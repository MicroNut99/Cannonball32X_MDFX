/* CD32X: Cannonball's frame (video.cpp prepare_frame) drawn in horizontal bands, straight
   into 32X palette slots (8 bits per pixel).  port/render_cd32x.cpp */
#pragma once
#include "stdint.hpp"

class hwtiles;
class hwsprites;
class HWRoad;

/* One SH2's share of the 32X palette.  A System 16 colour (13 bits: 4096 colours + shadow)
   gets a slot the first time it is drawn.  The master's slots grow up from 1, the slave's
   down from 253; they may use all of 1..253 between them. */
struct Cd32xColours
{
    uint8_t  map[0x2000];       // System 16 colour -> slot, 0 = none yet this picture
    uint16_t used[256];         // slot -> System 16 colour
    uint16_t pal[256];          // slot -> 32X colour (BGR555)
    uint8_t  hash[512];         // 32X colour -> slot: palette entries with the same colour share one
    int32_t  first;             // first slot (master 1, slave 253)
    int32_t  next;              // next free slot (master: counts up, slave: down)
    int32_t  step;              // +1 or -1
    int32_t  overflow;          // colours that found no free slot (drawn with the last one)
    volatile int32_t* other;    // the other SH2's next free slot (cache-through)
};

class Cd32xRender
{
public:
    /* once per frame, after the game tick: tile scroll values and the visible tiles */
    static void begin_frame();

    /* start a picture for one SH2's colours (first slot, +1 or -1) */
    static void colours_begin(Cd32xColours* c, int32_t first, int32_t step, volatile int32_t* other);

    /* lines y0..y1-1 into buf (320 x (y1-y0) bytes = palette slots).  Same layers, order
       and pixel rules as upstream prepare_frame().  May run on both SH2s at once.
       profile: add each stage's time to cd32x_stage_time[] (master only). */
    static void render_band(Cd32xColours* c, uint8_t* buf, int y0, int y1, bool profile = false);

    static uint32_t slot_slow(Cd32xColours* c, uint32_t pix);

private:    /* upstream's drawing code, clipped to a band (friends of the hardware classes) */
    static void collect_tile_layer(hwtiles* t, int list, uint8_t page_index, uint8_t priority_draw);
    static void collect_text_layer(hwtiles* t, int list, uint8_t priority_draw);
    static void draw_tiles(Cd32xColours* c, const uint32_t* tiles, int list, uint8_t* buf, int y0, int y1);
    static void road_background(Cd32xColours* c, HWRoad& r, uint8_t* buf, int y0, int y1);
    static void road_foreground(Cd32xColours* c, HWRoad& r, uint8_t* buf, int y0, int y1);
    static void draw_sprites(Cd32xColours* c, hwsprites* s, uint8_t* buf, int y0, int y1, uint8_t priority);
};
