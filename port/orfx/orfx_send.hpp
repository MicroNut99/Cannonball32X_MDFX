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
#endif
