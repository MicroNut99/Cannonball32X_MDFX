/* CD32X: Cannonball's frame (video.cpp prepare_frame) drawn in horizontal bands, so no
   full 320x224 16-bit pixel buffer (143 KB) is needed.  port/render_cd32x.cpp */
#pragma once
#include "stdint.hpp"

class hwtiles;
class hwsprites;
class HWRoad;

class Cd32xRender
{
public:
    /* once per frame, after the game tick: tile scroll values and the lists of visible
       tiles (so a band does not scan the whole 128x64 tile map again) */
    static void begin_frame();

    /* draws lines y0..y1-1 into buf (320 x (y1-y0) pixels, 13-bit System 16 colour
       numbers: bit 12 = shadow).  Same layers and order as upstream prepare_frame(). */
    static void render_band(uint16_t* buf, int y0, int y1, bool profile = false);
    /* profile: add the time of each stage to cd32x_stage_time[] (master SH2 only).
       render_band may run on both SH2s at once: it writes only buf. */

private:    /* upstream's drawing code, clipped to a band (friends of the hardware classes) */
    static void collect_tile_layer(hwtiles* t, int list, uint8_t page_index, uint8_t priority_draw);
    static void collect_text_layer(hwtiles* t, int list, uint8_t priority_draw);
    static void draw_tiles(const uint32_t* tiles, int list, uint16_t* buf, int y0, int y1);
    static void road_background(HWRoad& r, uint16_t* buf, int y0, int y1);
    static void road_foreground(HWRoad& r, uint16_t* buf, int y0, int y1);
    static void draw_sprites(hwsprites* s, uint16_t* buf, int y0, int y1, uint8_t priority);
};
