/* orfx_send.hpp - the SH2's side of OutRun CD32X's renderer core (fpga/orfx): what changed in the video memories
   since the last frame, as the core's command stream (fpga/orfx/model/orfx.h). The same code feeds the C model in
   the PC build (port/host_main.cpp) and the cart's command window on the 32X (main_32x.cpp, CB_FX=1). */
#ifndef ORFX_SEND_HPP
#define ORFX_SEND_HPP
#include <stdint.h>

/* dirty marks: tile RAM and text RAM in blocks of 32 bytes, the palette in blocks of 16 colours */
extern uint32_t orfx_dirty_tile[64], orfx_dirty_text[4], orfx_dirty_pal[8];
#define ORFX_MARK_TILE(a) (orfx_dirty_tile[((a) & 0xffff) >> 10] |= 1u << ((((a) & 0xffff) >> 5) & 31))
#define ORFX_MARK_TEXT(a) (orfx_dirty_text[((a) & 0xfff) >> 10] |= 1u << ((((a) & 0xfff) >> 5) & 31))
#define ORFX_MARK_PAL(i)  (orfx_dirty_pal[((i) & 0xfff) >> 9] |= 1u << ((((i) & 0xfff) >> 4) & 31))
void orfx_mark_all();

struct OrfxStats { uint32_t words, tile, text, pal, spr, road; };
extern OrfxStats orfx_stats;                       /* the last frame */

/* the core's status words 2, 3, 7, read once it is idle (no words queued, not drawing) */
struct OrfxState { uint16_t status, frames, checks; };

/* how to send a word (a read of the command window, or SYNC for ORFX_SYNC_WORD) and read the core's state (false:
   the core is gone); after the key and LOAD */
void orfx_bind(void (*put)(uint32_t), uint32_t (*putn)(const uint16_t*, uint32_t), bool (*state)(OrfxState*));
/* putn: n data words in a row, returning their sum - the platform's fast loop (0: put, word by word). On the console
   the word-by-word path cost 120 SH2 cycles a word (12 ms a frame: the race fell to 15 FPS, run 10). */

/* the frame: the memories that changed, in units of at most ORFX_PEND words - each SYNC, words, CHECK (sum, count),
   its verdict read back at once and the unit sent again until right (the core writes a unit only after its right
   CHECK: a unit out of step writes nothing); then the frame's own unit, SYNC, the registers, CHECK, GO into picture
   buffer `buf` (0/1; + 2: as a run-length picture, orfx.h). false: a unit wrong 32 times (the SH2s draw) */
bool orfx_send_frame(int buf);
/* once the core is idle after a frame: 1 drawn; 0 not drawn (its unit arrived wrong: the next frame comes anyway);
   -1 the core is lost */
int  orfx_frame_done();
extern uint32_t orfx_n_units, orfx_n_retry, orfx_n_skipped;   /* (for the reports) */

/* SUM (kit 13: the core's status bit 6; fpga/orfx/model/orfx.h): the core adds up one of the two memories nothing
   else checks, as it reads them itself - k 0-15 a page of tile RAM (in its SRAM), ORFX_SUM_GFX (16) the graphics (in
   its PSRAM). orfx_sum_ask sends the unit (SYNC, CHECK of nothing, SUM k), with the core idle; the core is busy
   0.3 ms for a page, 140 ms for the graphics. Then orfx_sum_done: 1 the unit arrived (the platform reads the sum,
   status words 16-17, and word 18: k in bits 15-11, the sums made so far in bits 10-0 - one more than before);
   0 it arrived wrong (ask again); -1 the core is lost. */
void     orfx_sum_ask(int k);
int      orfx_sum_done();
/* what the core must answer. A page of tile RAM, from the game's own: right when nothing waits to be sent - straight
   after orfx_send_frame returned true, before the game's next tick (the core's copy changes with a frame's units
   only). orfx_tile_again: the page goes with the next frame again, whole (its sum was wrong) */
uint32_t orfx_tile_sum(int k);
void     orfx_tile_again(int k);
/* the graphics, from OUTRUN.PAK's sections as they lie in the file (sprites 1 MB, tiles 256 KB, the road 512 x 512
   bytes: the core's copy has it packed, tools/or_sdpack.py) */
uint32_t orfx_gfx_sum(const uint8_t* sprites, const uint8_t* tiles, const uint8_t* road512);
#endif
