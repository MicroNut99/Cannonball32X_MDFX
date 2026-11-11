/* ordbg.h - OutRun CD32X's side of the debug core on the Mega EverDrive PRO (fpga/ordbg/, CB_ORDBG=1).
 *
 * The core sits beside krikzz's SSF mapper (mega-pro.rbf next to the launcher, or sent over USB with edlink).
 * It records the cart bus, the mapper's banks, the frames and the codes the game posts, and shows them in a
 * window at cart 0x3E0000-0x3EFFFF once it got its key. The SH2 cannot write the cart, so every command is a
 * read whose address carries the argument. All reads go cache-through (0x22xxxxxx).
 * Without the core (no .rbf, a plain EverDrive, a RAM cart) the window is just memory: ordbg_init() sees no ID
 * and every other call does nothing.
 */
#ifndef ORDBG_H
#define ORDBG_H
#include <stdint.h>

#define ORDBG_BASE   0x223E0000u            /* cart 0x3E0000, cache-through */
#define ORDBG_ID0    0x4F52                 /* "OR" */
#define ORDBG_ID1    0x4442                 /* "DB" */

/* register words (ordbg_reg(n)): fpga/ordbg/rtl/ordbg_core.sv reg_word() */
enum {
    ORDBG_R_ID0 = 0, ORDBG_R_ID1, ORDBG_R_VERSION, ORDBG_R_STATUS,
    ORDBG_R_MS_HI, ORDBG_R_MS_LO, ORDBG_R_RD_HI, ORDBG_R_RD_LO,
    ORDBG_R_BANK0,                          /* 8-15: the banks of windows 0-7 */
    ORDBG_R_CTRL0 = 16, ORDBG_R_NREGS, ORDBG_R_RESETS, ORDBG_R_WRON,
    ORDBG_R_WR_HI, ORDBG_R_WR_LO, ORDBG_R_LWA_HI, ORDBG_R_LWA_LO, ORDBG_R_LWD, ORDBG_R_NAREA,
    ORDBG_R_FR_HI, ORDBG_R_FR_LO, ORDBG_R_F_LAST, ORDBG_R_F_MIN, ORDBG_R_F_MAX,     /* 20 us units */
    ORDBG_R_SINCE_FRAME, ORDBG_R_SINCE_RD, ORDBG_R_STALLS, ORDBG_R_STALL_MAX,
    ORDBG_R_NPOSTS, ORDBG_R_LAST_CODE, ORDBG_R_POST_I, ORDBG_R_TRAIL_I,
    ORDBG_R_GAP_HI, ORDBG_R_GAP_LO, ORDBG_R_SINCE_KEY,
    ORDBG_R_WIN0 = 48,                      /* 48-55: reads per window */
    ORDBG_R_VAL0 = 64                       /* 64-79: the values the game set */
};
/* the status word */
#define ORDBG_ST_ON      0x0001
#define ORDBG_ST_FROZEN  0x0002
#define ORDBG_ST_STALL   0x0004
#define ORDBG_ST_FRAMED  0x0008

/* the values the game keeps there (ordbg_val), read back over USB by fpga/ordbg/usb/or_dump.py */
enum {
    ORDBG_V_FPS = 0, ORDBG_V_LOGIC, ORDBG_V_DRAW, ORDBG_V_PR, ORDBG_V_BG, ORDBG_V_TL, ORDBG_V_RD,
    ORDBG_V_SP, ORDBG_V_TX, ORDBG_V_CP, ORDBG_V_WAIT, ORDBG_V_BANDS, ORDBG_V_FLAGS, ORDBG_V_COLOURS,
    ORDBG_V_PAD, ORDBG_V_STATE
};

static inline uint16_t ordbg_rd(uint32_t off) { return *(volatile uint16_t *)(ORDBG_BASE + off); }
static inline uint16_t ordbg_reg(int n)       { return ordbg_rd(2u * (uint32_t)n); }
static inline uint32_t ordbg_reg32(int n)     { return ((uint32_t)ordbg_reg(n) << 16) | ordbg_reg(n + 1); }

extern bool g_ordbg;                        /* the core answered its key */

static inline bool ordbg_init()
{
    ordbg_rd(0x9000 + 2 * 0x123);           /* the key: three reads in this order */
    ordbg_rd(0x9000 + 2 * 0x456);
    ordbg_rd(0x9000 + 2 * 0x789);
    g_ordbg = ordbg_reg(ORDBG_R_ID0) == ORDBG_ID0 && ordbg_reg(ORDBG_R_ID1) == ORDBG_ID1 &&
              (ordbg_reg(ORDBG_R_STATUS) & 0xF001) == 0xA001;
    return g_ordbg;
}
static inline void ordbg_post(uint16_t code)    /* recorded with the time and the frame: the post ring */
{
    if (!g_ordbg) return;
    ordbg_rd(0xA000 + 2u * (code >> 8));
    ordbg_rd(0xA200 + 2u * (code & 0xFF));
}
static inline void ordbg_frame()                /* once a picture: the frame time, the stall watch */
{
    if (g_ordbg) ordbg_rd(0xA400);
}
static inline void ordbg_val(int slot, uint16_t v)
{
    if (!g_ordbg) return;
    ordbg_rd(0xB000 + 0x200u * (uint32_t)slot + 2u * (v >> 8));
    ordbg_rd(0xD000 + 0x200u * (uint32_t)slot + 2u * (v & 0xFF));
}
static inline void ordbg_clear()  { if (g_ordbg) ordbg_rd(0xA402); }
static inline uint16_t ordbg_post_code(int slot) { return ordbg_rd(0x400 + 8u * (uint32_t)(slot & 31)); }
static inline uint32_t ordbg_post_ms(int slot)
{
    return ((uint32_t)ordbg_rd(0x400 + 8u * (uint32_t)(slot & 31) + 4) << 16) | ordbg_rd(0x400 + 8u * (uint32_t)(slot & 31) + 6);
}
static inline uint32_t ordbg_trail_addr(int slot, bool *wr)
{
    uint16_t w0 = ordbg_rd(0x800 + 8u * (uint32_t)(slot & 127));
    if (wr) *wr = (w0 & 0x8000) != 0;
    return ((uint32_t)(w0 & 0xFF) << 16) | ordbg_rd(0x800 + 8u * (uint32_t)(slot & 127) + 2);
}
#endif
