// orfx_core.sv - OutRun CD32X's renderer core on the Mega EverDrive PRO's FPGA (beside krikzz's map_ssf).
//
// What it draws, to the bit: fpga/orfx/model/orfx.c (the definition; sim/ checks every picture byte against it).
// A frame, a line at a time, in Cannonball's order: the road's background, the two tile layers, the road, the
// sprites, the text; then each line's 13-bit pixels become 32X palette slots (the output unit, in parallel with the
// next line) and go into the SRAM as the picture.
//
//  - The console (the SH2s) talks to it by reads (README-FPGA-FINDINGS rules): the key (three reads at
//    0x3D3E00 + 2k), the command window 0x380000-0x3BFFFF (a read sends A16-A1 as a scrambled word; A17
//    alternates from word to word: a word read twice is dropped, a lost one seen as a gap; taken once its address
//    was steady 80 ns - the console's address bus passes through other addresses for 40 ns now and then), units
//    (SYNC 0x3D3C00, words, CHECK sum + count: their writes wait in pend until a right CHECK - a unit out of step
//    writes nothing - and the game reads the verdict back and resends; GO only straight after a right CHECK),
//    the picture 0x3C0000 (the SRAM), the slots' colours 0x3D2000, the line table 0x3D2400 (block RAM), the
//    status 0x3D3000 (a multiplexer). Every answer comes from one register (kit 12, "the console's answer"): it
//    changes 100 ns or more after the address did, never with it. Off until the key, and after a console reset:
//    every output is then map_ssf's.
//  - Its memories: the SRAM (map_ssf never uses it): the two pictures (words 0x00000, 0x10000) and the tile RAM
//    (0x20000); the second PSRAM (banks 16+, which the game never maps): the graphics, read only; block RAM: the
//    text, sprite and road RAM, the colours, the line buffers, the slot tables, the command queue, pend.
//  - Nothing asynchronous reaches a memory's pins (kit 12): the SRAM and the second PSRAM are the core's alone,
//    their address, data, OE and WE from registers. A picture word for the console is one more read of the SRAM
//    channel, the first in line, at the address the synchronised bus showed.
//  - Every block RAM's read address is combinational from the current state: its word is there in the next state.
//
// The clock is the EverDrive's 50 MHz. MIT (as krikzz's mega-ed-pub, which it sits beside). OutRun CD32X, 2026.

module orfx_ram #(parameter AW = 8, parameter DW = 16) (
    input           clk,
    input           we,
    input  [AW-1:0] wa,
    input  [DW-1:0] wd,
    input  [AW-1:0] ra,
    output [DW-1:0] rq
);
    (* ramstyle = "M9K, no_rw_check" *) reg [DW-1:0] mem [0:(1 << AW) - 1];
    reg [AW-1:0] ra_q;
    always @(posedge clk) begin
        if (we) mem[wa] <= wd;
        ra_q <= ra;
    end
    assign rq = mem[ra_q];
endmodule

module orfx_core (
    input             clk,
    input             rst,              // map_rst | sys_rst: off

    // the console's cart bus (the pins, asynchronous to clk)
    input      [23:0] addr,
    input             ce_lo_n,
    input             oe_n,
    input             we_lo_n,
    input             we_hi_n,
    input      [39:0] banks,            // {bank7 .. bank0}, 5 bits each (map_ssf's, shadowed)

    // the console's answer
    output            on,
    output            area_rd,          // the core answers now: q on the console's data pins (a register, gated by
                                        // the CE and OE pins only - never by the address)
    output reg [15:0] q,                // the answer: a register

    // the second PSRAM (the graphics; read only)
    output reg [22:0] r_addr,
    output reg        r_oe,
    input      [15:0] rom1_do,

    // the SRAM
    output reg [22:0] s_addr,
    output reg [15:0] s_di,
    output reg        s_oe,
    output reg        s_we_lo,
    output reg        s_we_hi,
    input      [15:0] sram_do,

    // kit 15: the FM effects (orfx_snd.sv): a frame a tick
    input             snd_tick,
    output signed [15:0] snd_l,
    output signed [15:0] snd_r,

    // for the debug core / the testbench
    output     [15:0] st_frames,
    output     [15:0] st_time,          // the last frame's time, 20 us units
    output            st_busy,
    input             mcu_mem,          // the MCU (USB) has the cart's memory now (krikzz pi_map ce_rom0/1, ce_sram):
                                        // its address and OE replace the console's and the core's (mem_ctrl dma_req)
    output    [255:0] dbg               // 16 words for the debug core (the MCU reads them over USB): see the end
);

//------------------------------------------------------------------------------------- the bus, synchronised
    reg [23:0] a1, a2, a3, a4, a5;
    reg [3:0]  ce_s, oe_s;
    always @(posedge clk) begin
        a1 <= addr; a2 <= a1; a3 <= a2; a4 <= a3; a5 <= a4;
        ce_s <= {ce_s[2:0], ce_lo_n};
        oe_s <= {oe_s[2:0], oe_n};
    end
    wire rd2    = !ce_s[1] & !oe_s[1];
    wire steady = a2 == a3;
    // a read: CE and OE down, the address the same two clocks; a new address with them still down is a new read
    // (the 32X holds /OE low across back-to-back reads)
    reg        held;
    reg [23:0] taken;
    wire rd_go = rd2 & steady & (!held | a2 != taken);
    always @(posedge clk)
        if (!rd2) held <= 1'b0;
        else if (rd_go) begin held <= 1'b1; taken <= a2; end
    // the same, the address steady 4 clocks (80 ns): the key and the commands
    wire rd4 = !ce_s[1] & !oe_s[1] & !ce_s[2] & !oe_s[2] & !ce_s[3] & !oe_s[3];
    wire steady4 = a2 == a3 & a3 == a4 & a4 == a5;
    reg        held4;
    reg [23:0] taken4;
    wire rd_go4 = rd4 & steady4 & (!held4 | a2 != taken4);
    always @(posedge clk)
        if (!rd2) held4 <= 1'b0;
        else if (rd_go4) begin held4 <= 1'b1; taken4 <= a2; end

//------------------------------------------------------------------------------------- the key, on
    reg on_r;
    reg [1:0] kstep;
    assign on = on_r;
    wire key_rd = rd_go4 & a2[21:9] == 13'h1E9F;               // 0x3D3E00-0x3D3FFF
    wire [7:0] kk = a2[8:1];
    always @(posedge clk)
        if (rst) begin on_r <= 1'b0; kstep <= 2'd0; end
        else if (key_rd) begin
            if (kstep == 2'd0 & kk == 8'h0F) kstep <= 2'd1;
            else if (kstep == 2'd1 & kk == 8'h58) kstep <= 2'd2;
            else if (kstep == 2'd2 & kk == 8'hE1) begin kstep <= 2'd0; on_r <= 1'b1; end
            else kstep <= (kk == 8'h0F) ? 2'd1 : 2'd0;
        end

//------------------------------------------------------------------------------------- the console's answer
    // Until kit 11 the answer followed the pins: the picture's word straight from the SRAM at the console's address,
    // the rest from a multiplexer on the address - 20-30 ns from an address to its data, and the same 20-30 ns from
    // the address LEAVING to the data being gone.
    //
    // What the console showed (run 11, kit 10; the owner's close-up videos read pixel by pixel - FINDINGS "Run 11:
    // blinking pixels"): single 16-bit words of the picture wrong in the 32X frame buffer for one frame - in a still
    // scene, in a few fixed places 1,024 words apart (5 of them in the part of the screen filmed), the same word
    // of each place in one frame, another of five words in another frame, about every second frame; everything else
    // right. Words, not pixels and not cache lines: something at the cart bus, where the slave SH2's copy and the
    // master's own cart reads (its program) take turns - both SH2s are on one bus.
    //
    // What is taken from that (not measured: the console cannot be probed): at such a turn the address moves on to
    // the other SH2's read at about the moment the first one's data is taken. A cartridge ROM keeps its old data
    // tens of ns after an address change; this core's answer did not. The bench has that bus now (tb_orfx.cpp: the
    // address moves on 40-60 ns before the data is taken; TRAP HOLD): kit 11's core gives another word in 3 reads of
    // 4, this one in none.
    //
    // Now (kit 12) the answer is a register, q:
    //  - the picture: when the synchronised address has been the same 2 clocks (rd_go) the SRAM channel reads the
    //    word (first in line; a core read under way is given up and asked again, a core write finishes first) and
    //    q takes it: 140-200 ns after the address came (the 32X's cart read is 8 clocks of the SH2, 348 ns: its
    //    hardware manual, 1.12), and it stays until the next word is there;
    //  - the colours, the line table, the status: q takes the multiplexer's value every clock once the address has
    //    been the same 4 clocks (so a status bit still shows as it changes);
    //  - area_rd (the core drives the data pins): on once an address in the area has been the same 4 clocks, off
    //    only after an address outside it has been the same 4 clocks (or CE/OE went up: the pins gate at once). So
    //    the data on the pins never changes less than 80 ns after the address did, whatever the address does, and
    //    an address passing through the area for 40 ns (the console's bus does that) never makes the core drive.
    // The SRAM is never given to the pins any more: its address, data, OE and WE come from registers (the SRAM
    // channel) - the core also draws a third faster while the slave copies, the SRAM being its own between the
    // console's words - and the block RAMs are read at the synchronised address (an M9K's contents can be damaged
    // by an address that changes at its clock edge).
    // The game checks what it gets all the same (V9): the picture's sum (the output unit), status words read twice.
    reg        shown;                                           // the picture buffer the console reads
    reg        show_p, show_pd;                                 // a SHOW was taken (a clock); the clock after
    reg [15:0] status, frames, time20, slots_last, ovf_last;
    wire       s_cmd  = a2[21:18] == 4'hE;                      // 0x380000-0x3BFFFF (not window 6: FINDINGS)
    wire       s_hi   = a2[21:17] == 5'h1E;                     // 0x3C0000-0x3DFFFF
    wire       s_area = on_r & (s_cmd | s_hi);
    wire       s_pic  = on_r & s_hi & a2[16:0] < 17'h11800;     // the picture: 71,680 bytes
    wire       pic_go = rd_go & s_pic;                          // a picture word is wanted (a clock)
    wire       ans_live = rd4 & steady4 & s_area & !s_pic;      // the multiplexer's value is the answer
    reg        ans_on;
    always @(posedge clk)
        if (rst | !on_r | !rd2) ans_on <= 1'b0;
        else if (rd4 & steady4 & s_area) ans_on <= 1'b1;        // (4 clocks, both ways: an address that passes
        else if (steady4 & !s_area) ans_on <= 1'b0;             //  through for 40 ns changes nothing)
    assign area_rd = ans_on & !ce_lo_n & !oe_n;
    wire [14:0] cpal_q;
    // (the multiplexer q_s and q itself: the SRAM channel takes the picture's word; the rest at the end of this file)
    reg [15:0] q_s;

//------------------------------------------------------------------------------------- the command queue
    // A word: a read at 0x380000 + T*0x20000 + 2*a. T (A17) alternates word to word, 1 first after the key or a
    // SYNC; a = the word ^ k, k += 0x9E37 before each word (0 after the key or a SYNC), so equal words never give
    // equal addresses. The same T as the last word taken: the same a is the read seen twice (dropped); another a
    // means a word was lost before it (queued with the gap flag: the executor ignores all to the next SYNC).
    wire        cmd_rd = rd_go4 & on_r & a2[21:18] == 4'hE;
    reg         q_tog;                                          // A17 of the last word taken
    reg  [15:0] q_last, q_key;                                  // its address (A16-A1); the scramble
    reg  [15:0] n_dup, n_bad, n_taken;
    wire        seq_same = a2[17] == q_tog;
    wire        seq_dup = seq_same & a2[16:1] == q_last;
    wire        cmd_go = cmd_rd & !seq_dup;                     // (a word read twice: dropped)
    wire [15:0] key_nx = q_key + 16'h9E37;
    wire        sync_rd = rd_go4 & on_r & a2[21:9] == 13'h1E9E;  // 0x3D3C00-0x3D3DFF: SYNC, in the queue in order
    reg  [10:0] q_wr, q_rd;
    wire [10:0] q_n = q_wr - q_rd;
    reg         q_lost;
    wire [17:0] qq;                                             // {gap, SYNC, the word}
    orfx_ram #(.AW(10), .DW(18)) cq (.clk(clk), .we((cmd_go | sync_rd) & q_n != 11'd1024), .wa(q_wr[9:0]),
                                     .wd({cmd_go & seq_same, sync_rd, a2[16:1] ^ key_nx}), .ra(q_rd[9:0]), .rq(qq));
    always @(posedge clk)
        if (rst) begin q_wr <= 11'd0; q_lost <= 1'b0; q_tog <= 1'b0; q_last <= 16'd0; q_key <= 16'd0; n_dup <= 16'd0; n_taken <= 16'd0; end
        else begin
            if (key_rd & kstep == 2'd2 & kk == 8'hE1) begin q_tog <= 1'b0; q_key <= 16'd0; end   // the key
            else if (sync_rd) begin
                q_tog <= 1'b0; q_key <= 16'd0;
                if (q_n != 11'd1024) q_wr <= q_wr + 11'd1; else q_lost <= 1'b1;
            end
            else if (cmd_rd) begin
                if (seq_dup) n_dup <= n_dup + 16'd1;
                else begin
                    q_tog <= a2[17]; q_last <= a2[16:1]; q_key <= key_nx;
                    n_taken <= n_taken + 16'd1;
                    if (q_n != 11'd1024) q_wr <= q_wr + 11'd1;
                    else q_lost <= 1'b1;
                end
            end
        end

//------------------------------------------------------------------------------------- the PSRAM channel
    // p_req (a clock, when p_idle): read the word at p_a (a byte address in the second PSRAM).
    // p_vld (a clock): p_q is it. 7 clocks with the address and OE, the data taken at the 7th (140 ns: 70 ns parts).
    // Until kit 11 it was 5 clocks (100 ns), then 2 of watching for the console, which got the chip from the pins.
    // The second PSRAM is the core's alone while it is on (map_orfx.sv; the game never maps banks 16-30, and ares
    // traps a read of them: ROM1_READ): nothing asynchronous at its pins, nothing watched, and a read takes the same
    // 7 clocks as before with 40 ns more for the data (this core's pins are not constrained in the fit).
    reg        p_req, p_vld, p_busy, p_pend;
    reg [22:0] p_a, p_pa;
    reg [15:0] p_q;
    reg  [2:0] p_cnt;
    wire       p_idle = !p_busy & !p_req & !p_pend;
    // kit 15: a word for the sound (snd_req held until snd_vld), only when the renderer asks for none; its own data and
    // valid, so the renderer sees a sound's read as the channel being busy, nothing else
    wire        snd_req;
    wire [22:0] snd_a;
    reg         snd_vld, p_snd;
    reg  [15:0] snd_q;
    always @(posedge clk) begin
        p_vld <= 1'b0; snd_vld <= 1'b0;
        if (rst) begin p_snd <= 1'b0; p_busy <= 1'b0; p_pend <= 1'b0; r_oe <= 1'b0; end
        else if (!p_busy) begin
            if (p_req) begin p_snd <= 1'b0; p_busy <= 1'b1; p_cnt <= 3'd0; r_addr <= p_a; r_oe <= 1'b1; end
            else if (p_pend) begin p_snd <= 1'b0; p_busy <= 1'b1; p_pend <= 1'b0; p_cnt <= 3'd0; r_addr <= p_pa; r_oe <= 1'b1; end
            else if (snd_req & !snd_vld) begin p_snd <= 1'b1; p_busy <= 1'b1; p_cnt <= 3'd0; r_addr <= snd_a; r_oe <= 1'b1; end
        end else begin
            if (p_req) begin p_pend <= 1'b1; p_pa <= p_a; end   // (a request while busy is kept, never lost)
            p_cnt <= p_cnt + 3'd1;
            if (p_cnt == 3'd6) begin
                r_oe <= 1'b0; p_busy <= 1'b0;
                if (p_snd) begin snd_q <= rom1_do; snd_vld <= 1'b1; end
                else begin p_q <= rom1_do; p_vld <= 1'b1; end
            end
        end
    end

//------------------------------------------------------------------------------------- kit 15: the FM effects
    wire [15:0] snd_stat;
    orfx_snd snd (
        .clk(clk), .rst(rst | !on_r), .tick(snd_tick),
        .cmd(rd_go4 & on_r & a2[21:9] == 13'h1E9D), .cmd_c(a2[8:1]),        // 0x3D3A00-0x3D3BFF
        .req(snd_req), .a(snd_a), .vld(snd_vld), .d(snd_q),
        .stat(snd_stat), .snd_l(snd_l), .snd_r(snd_r)
    );

//------------------------------------------------------------------------------------- the SRAM channel
    // The SRAM is the core's alone: every access is this channel's, its pins from these registers.
    //  - A picture word for the console (pic_go: the synchronised address, the same 2 clocks) goes first: a read
    //    under way is given up (the core's own is asked again afterwards), a write under way finishes (its WE is off
    //    60 ns after it began). Address and OE 3 clocks, the data into q at the 3rd.
    //  - The core's reads (sr_req a clock when sr_idle; sr_vld a clock with sr_q) go before its writes (a 32-entry
    //    queue: one push a clock when !wq_full, from the commands or the output unit). A read: address and OE 3
    //    clocks, the data at the 3rd; a write: address and data a clock, WE 2, and the address stays a clock more.
    reg        sr_req, sr_vld;
    reg [17:0] sr_a;
    reg [15:0] sr_q;
    reg        e_push, o_push;
    reg [17:0] e_wa, o_wa;
    reg [15:0] e_wd, o_wd;
    wire       wq_push = e_push | o_push;
    wire [33:0] wq_in  = o_push ? {o_wa, o_wd} : {e_wa, e_wd};
    reg  [5:0] wq_wr, wq_rd, wq_wr_d1, wq_wr_d2, wq_rd_prev;
    wire [5:0] wq_n = wq_wr - wq_rd;
    wire       wq_full  = wq_n >= 6'd28;
    wire       wq_empty = wq_n == 6'd0;
    wire       wq_take_ok = wq_wr_d2 != wq_rd & wq_rd_prev == wq_rd;   // written 2 clocks ago; its address read
    wire [33:0] wq_q;
    orfx_ram #(.AW(5), .DW(34)) wqm (.clk(clk), .we(wq_push), .wa(wq_wr[4:0]), .wd(wq_in), .ra(wq_rd[4:0]), .rq(wq_q));
    reg        sc_busy, sc_wr, sc_con, sc_pend, pr_pend;
    reg  [2:0] sc_cnt;
    reg [16:0] pr_a;                                            // the console's word: {the buffer shown, A16-A1}
    wire       pr_now = pic_go | pr_pend;
    wire [16:0] pr_na = pic_go ? {shown, a2[16:1]} : pr_a;
    wire       sr_idle = !sc_busy & !sr_req & !sc_pend;
    always @(posedge clk) show_pd <= show_p;
    // Kit 14: the next picture word is read ahead. The console's V24/V25 runs (22 Nov) had about one picture word
    // in 10,000 wrong at the slave, sound or no sound: a word was in q 140-200 ns after its address, and that is
    // not always in time. The slave copies in order, so after a console word the channel reads the word after it
    // (before the core's own reads) into pf_q; when that address comes, q takes pf_q the clock the address has
    // been the same 2 clocks - 80 ns sooner, no SRAM read in between - and the word after that is read ahead.
    // Any other address: the read as before. A new SHOW (another buffer, or the same one drawn again) drops pf_q.
    // One word that is not the one read ahead (the bus passing through another picture address, the other SH2's
    // turn) leaves pf_q as it is (pf_keep); the second such word in a row moves the read-ahead to follow it.
    reg        pf_vld, pf_pend, sc_pf, pf_miss, pf_keep, pf_drop;
    reg [16:0] pf_a, cr_a;
    reg [15:0] pf_q;
    wire       pf_hit = pf_vld & pr_na == pf_a;
    always @(posedge clk) begin
        sr_vld <= 1'b0;
        wq_wr_d1 <= wq_wr; wq_wr_d2 <= wq_wr_d1; wq_rd_prev <= wq_rd;
        if (rst) begin
            wq_wr <= 6'd0; wq_rd <= 6'd0; sc_busy <= 1'b0; sc_pend <= 1'b0; pr_pend <= 1'b0; sc_con <= 1'b0;
            s_oe <= 1'b0; s_we_lo <= 1'b0; s_we_hi <= 1'b0; q <= 16'h0000;
            pf_vld <= 1'b0; pf_pend <= 1'b0; sc_pf <= 1'b0; pf_miss <= 1'b0; pf_keep <= 1'b0; pf_drop <= 1'b0;
        end else begin
            if (wq_push) wq_wr <= wq_wr + 6'd1;
            if (sr_req) sc_pend <= 1'b1;
            if (pic_go) begin pr_pend <= 1'b1; pr_a <= {shown, a2[16:1]}; end
            if (!sc_busy) begin
                if (pr_now & pf_hit) begin                      // the console's word: read ahead already
                    pr_pend <= 1'b0; q <= pf_q; pf_miss <= 1'b0;
                    pf_vld <= 1'b0; pf_pend <= 1'b1; pf_a <= pr_na + 17'd1;
                end else if (pr_now) begin                      // the console's word first
                    pr_pend <= 1'b0; sc_busy <= 1'b1; sc_wr <= 1'b0; sc_con <= 1'b1; sc_pf <= 1'b0; sc_cnt <= 3'd0;
                    s_addr <= {5'd0, pr_na, 1'b0}; s_oe <= 1'b1; cr_a <= pr_na;
                    pf_miss <= pf_vld & !pf_miss; pf_keep <= pf_vld & !pf_miss;   // (see pf_keep)
                    if (!(pf_vld & !pf_miss)) begin pf_vld <= 1'b0; pf_pend <= 1'b0; end
                end else if (pf_pend) begin                     // then the word after it, ahead
                    pf_pend <= 1'b0; sc_busy <= 1'b1; sc_wr <= 1'b0; sc_con <= 1'b0; sc_pf <= 1'b1; sc_cnt <= 3'd0;
                    s_addr <= {5'd0, pf_a, 1'b0}; s_oe <= 1'b1;
                end else if (sc_pend | sr_req) begin            // then a read of the core's
                    sc_pend <= 1'b0; sc_busy <= 1'b1; sc_wr <= 1'b0; sc_con <= 1'b0; sc_pf <= 1'b0; sc_cnt <= 3'd0;
                    s_addr <= {4'd0, sr_a, 1'b0}; s_oe <= 1'b1;
                end else if (wq_take_ok) begin
                    sc_busy <= 1'b1; sc_wr <= 1'b1; sc_con <= 1'b0; sc_cnt <= 3'd0;
                    s_addr <= {4'd0, wq_q[33:16], 1'b0}; s_di <= wq_q[15:0];
                    wq_rd <= wq_rd + 6'd1;
                    if (wq_q[33:16] == {1'b0, pf_a}) begin pf_vld <= 1'b0; pf_pend <= 1'b0; end   // (the word read ahead is written anew)
                end
            end else begin
                sc_cnt <= sc_cnt + 3'd1;
                if (sc_wr) begin
                    s_we_lo <= sc_cnt == 3'd0 | sc_cnt == 3'd1;
                    s_we_hi <= sc_cnt == 3'd0 | sc_cnt == 3'd1;
                    if (sc_cnt == 3'd2) sc_busy <= 1'b0;        // (WE is off from this clock; the address moves at the next)
                end else if (pr_now & pf_hit) begin             // (a core read under way goes on: the word is here)
                    pr_pend <= 1'b0; q <= pf_q; pf_miss <= 1'b0;
                    if (sc_con) begin sc_busy <= 1'b0; s_oe <= 1'b0; sc_con <= 1'b0; end   // (an older console word's read: given up, q is this word's)
                    pf_vld <= 1'b0; pf_pend <= 1'b1; pf_a <= pr_na + 17'd1;
                end else if (pr_now) begin                      // a read under way, and the console wants a word (or
                    if (!sc_con & !sc_pf) sc_pend <= 1'b1;      // another): that one instead; the core's is asked again
                    pr_pend <= 1'b0; sc_con <= 1'b1; sc_pf <= 1'b0; sc_cnt <= 3'd0;
                    s_addr <= {5'd0, pr_na, 1'b0}; cr_a <= pr_na;
                    if (sc_pf) begin pf_keep <= 1'b0; pf_miss <= 1'b0; pf_vld <= 1'b0; pf_pend <= 1'b0; end   // (the word ahead was not read yet)
                    else begin
                        pf_miss <= pf_vld & !pf_miss; pf_keep <= pf_vld & !pf_miss;
                        if (!(pf_vld & !pf_miss)) begin pf_vld <= 1'b0; pf_pend <= 1'b0; end
                    end
                end else if (sc_cnt == 3'd2) begin
                    s_oe <= 1'b0; sc_busy <= 1'b0;
                    if (sc_con) begin
                        q <= sram_do;
                        if (!pf_keep) begin pf_a <= cr_a + 17'd1; pf_pend <= 1'b1; pf_vld <= 1'b0; end
                    end
                    else if (sc_pf) begin pf_q <= sram_do; pf_vld <= !pf_drop; pf_drop <= 1'b0; sc_pf <= 1'b0; end
                    else begin sr_q <= sram_do; sr_vld <= 1'b1; end
                end
            end
            if (ans_live) q <= q_s;                             // (the rest of the area: the multiplexer, every clock)
            if (show_pd) begin pf_vld <= 1'b0; pf_pend <= 1'b0; pf_miss <= 1'b0; pf_drop <= sc_busy & sc_pf; end    // a SHOW: what was read ahead is the old picture's
        end
    end

//------------------------------------------------------------------------------------- the memories
    reg         m_we;
    reg  [2:0]  m_m;
    reg  [15:0] m_a, m_d;
    reg  [10:0] text_ra;  wire [15:0] text_q;
    reg  [9:0]  spr_ra;   wire [15:0] spr_q;
    reg  [10:0] road_ra;  wire [15:0] road_q;
    reg  [11:0] pal_ra;   wire [14:0] pal_q;
    orfx_ram #(.AW(11), .DW(16)) mtext (.clk(clk), .we(m_we & m_m == 3'd1), .wa(m_a[10:0]), .wd(m_d), .ra(text_ra), .rq(text_q));
    orfx_ram #(.AW(10), .DW(16)) mspr  (.clk(clk), .we(m_we & m_m == 3'd2), .wa(m_a[9:0]),  .wd(m_d), .ra(spr_ra),  .rq(spr_q));
    orfx_ram #(.AW(11), .DW(16)) mroad (.clk(clk), .we(m_we & m_m == 3'd3), .wa(m_a[10:0]), .wd(m_d), .ra(road_ra), .rq(road_q));
    orfx_ram #(.AW(12), .DW(15)) mpal  (.clk(clk), .we(m_we & m_m == 3'd4), .wa(m_a[11:0]), .wd(m_d[14:0]), .ra(pal_ra), .rq(pal_q));
    reg [15:0] reg_roadctl, reg_bank0, reg_bank1, reg_flags, reg_xclamp;

    // the line buffers (13-bit pixels): the renderer's (line y) and the output unit's (line y - 1)
    reg         r_lb_we;  reg  [8:0] r_lb_wa;  reg [12:0] r_lb_wd;
    reg         lb_wsel;                                        // the renderer's buffer
    reg  [8:0]  lbr_ra, lbo_ra;
    reg         lbo_sel;                                        // the output unit's buffer
    wire        lb_we;    wire [8:0] lb_wa;   wire [12:0] lb_wd;
    wire [12:0] lb0_q, lb1_q;
    orfx_ram #(.AW(9), .DW(13)) mlb0 (.clk(clk), .we(lb_we & !lb_wsel), .wa(lb_wa), .wd(lb_wd),
                                      .ra(lbo_sel == 1'b0 ? lbo_ra : lbr_ra), .rq(lb0_q));
    orfx_ram #(.AW(9), .DW(13)) mlb1 (.clk(clk), .we(lb_we & lb_wsel), .wa(lb_wa), .wd(lb_wd),
                                      .ra(lbo_sel == 1'b1 ? lbo_ra : lbr_ra), .rq(lb1_q));
    wire [12:0] lbr_q = lb_wsel ? lb1_q : lb0_q;
    wire [12:0] lbo_q = lbo_sel ? lb1_q : lb0_q;

    // the output unit's tables: colour hash -> slot (this frame), the slots' colours (x 2: the output unit's copy,
    // and the console's, read at the synchronised address). (No pixel -> slot table: it would not fit; every pixel's colour is
    // looked up in the hash, which gives the same slot.)
    reg         hash_we;  reg  [8:0] hash_wa; reg [7:0] hash_wd; reg  [8:0] hash_ra; wire [7:0] hash_q;
    reg         sp_we;    reg  [8:0] sp_wa;   reg [14:0] sp_wd;  reg  [8:0] sp_ra;   wire [14:0] sp_q;
    orfx_ram #(.AW(9),  .DW(8))  mhash (.clk(clk), .we(hash_we), .wa(hash_wa), .wd(hash_wd), .ra(hash_ra), .rq(hash_q));
    orfx_ram #(.AW(9),  .DW(15)) msp   (.clk(clk), .we(sp_we),   .wa(sp_wa),   .wd(sp_wd),   .ra(sp_ra),   .rq(sp_q));
    orfx_ram #(.AW(9),  .DW(15)) mcp   (.clk(clk), .we(sp_we),   .wa(sp_wa),   .wd(sp_wd),   .ra({shown, a2[8:1]}), .rq(cpal_q));

//------------------------------------------------------------------------------------- the commands
    // A unit: SYNC, words, CHECK (sum, count of the SELECT/DATA words and their words), [GO]. The writes wait in
    // pend (256) and go to the memories only after a right CHECK in a unit that has not failed (a gap, a wrong
    // CHECK, a refused GO, too many writes): a unit out of step never writes anything.
    localparam E_IDLE = 2'd0, E_WORD = 2'd1, E_RUN = 2'd2, E_COMMIT = 2'd3;
    reg  [1:0] e_st;
    reg  [2:0] sel_m;
    reg        sel_pend;
    reg [15:0] sel_a;
    reg [11:0] data_left;
    reg        go_req, go_buf, go_rle, rendering;
    // SUM (kit 13; op 0x7000 | k, like GO only straight after a right CHECK): the core adds up one of its two
    // memories nothing else checks, as it reads them itself - k 0-15 a page of tile RAM in the SRAM (2,048 words,
    // 0.3 ms with the console's reads between), k 16 the graphics in the second PSRAM (688,128 words at 10 clocks:
    // 138 ms). The same sum as a picture's (two words a 32-bit number, the first the high half; modulo 2^32);
    // status words 16-17 hold it, word 18 says which (bits 15-11) and how many were made (bits 10-0). The game
    // compares with its own copy (main_32x.cpp fx_sum).
    reg        sum_req, summing;
    reg  [4:0] sum_k, sum_kq;
    reg [31:0] sum_q;
    reg [10:0] n_sum;
    reg [15:0] e_w;
    reg        e_sync, e_gap, go_ok;
    reg        unit_bad, gap_seen, poison, fresh, chk_sok;
    reg  [1:0] chk_ph;                                          // CHECK: 2 its sum next, 1 its count next
    reg [15:0] e_sum, e_cnt, n_chk;
    reg  [8:0] p_n;                                             // writes waiting
    reg  [7:0] c_i;                                             // the commit: the entry
    reg        c_ph;
    wire       e_cmdpos = data_left == 12'd0 & !sel_pend;
    wire       e_op1 = e_w[15:12] == 4'h1, e_op2 = e_w[15:12] == 4'h2;
    wire       e_summed = !e_sync & !e_gap & !poison & chk_ph == 2'd0 & (!e_cmdpos | e_op1 | e_op2);
    wire       e_data = !e_sync & !e_gap & !poison & chk_ph == 2'd0 & data_left != 12'd0;
    wire       p_we = e_st == E_RUN & e_data & p_n != 9'd256;
    wire [34:0] pd_q;
    orfx_ram #(.AW(8), .DW(35)) pend (.clk(clk), .we(p_we), .wa(p_n[7:0]), .wd({sel_m, sel_a, e_w}),
                                      .ra(c_i), .rq(pd_q));
    wire [2:0]  c_m = pd_q[34:32];
    wire [15:0] c_a = pd_q[31:16], c_d = pd_q[15:0];
    always @(posedge clk) begin
        m_we <= 1'b0;
        e_push <= 1'b0;
        go_req <= 1'b0;
        sum_req <= 1'b0;
        show_p <= 1'b0;
        if (rst) begin
            e_st <= E_IDLE; q_rd <= 11'd0; data_left <= 12'd0; sel_pend <= 1'b0; sel_m <= 3'd7; shown <= 1'b0;
            chk_ph <= 2'd0; chk_sok <= 1'b0; e_sum <= 16'd0; e_cnt <= 16'd0; n_bad <= 16'd0; n_chk <= 16'd0;
            go_ok <= 1'b0; e_sync <= 1'b0; e_gap <= 1'b0; unit_bad <= 1'b0; gap_seen <= 1'b0; poison <= 1'b0;
            fresh <= 1'b0; p_n <= 9'd0; c_i <= 8'd0; c_ph <= 1'b0;
            reg_xclamp <= 16'd192; reg_flags <= 16'd0; reg_roadctl <= 16'd0; reg_bank0 <= 16'd0; reg_bank1 <= 16'd0;
        end else case (e_st)
            E_IDLE: if (q_n != 11'd0 & !rendering & !go_req & !summing & !sum_req) begin q_rd <= q_rd + 11'd1; e_st <= E_WORD; end
            E_WORD: begin e_w <= qq[15:0]; e_sync <= qq[16]; e_gap <= qq[17]; e_st <= E_RUN; end
            E_RUN: begin
                e_st <= E_IDLE;
                if (!e_sync) fresh <= 1'b0;
                if (e_summed) begin e_sum <= e_sum + e_w; e_cnt <= e_cnt + 16'd1; go_ok <= 1'b0; end
                if (e_sync) begin                               // SYNC: a new unit
                    data_left <= 12'd0; sel_pend <= 1'b0; chk_ph <= 2'd0; e_sum <= 16'd0; e_cnt <= 16'd0;
                    go_ok <= 1'b0; unit_bad <= 1'b0; gap_seen <= 1'b0; poison <= 1'b0; fresh <= 1'b1; p_n <= 9'd0;
                end
                else if (e_gap) begin                           // a word lost: nothing more of this unit
                    poison <= 1'b1; gap_seen <= 1'b1;
                    if (!unit_bad) n_bad <= n_bad + 16'd1;
                    unit_bad <= 1'b1; go_ok <= 1'b0; p_n <= 9'd0;
                end
                else if (poison) ;
                else if (chk_ph == 2'd2) begin chk_sok <= e_w == e_sum; chk_ph <= 2'd1; end
                else if (chk_ph == 2'd1) begin
                    chk_ph <= 2'd0; n_chk <= n_chk + 16'd1; e_sum <= 16'd0; e_cnt <= 16'd0;
                    if (chk_sok & e_w == e_cnt & !unit_bad) begin
                        go_ok <= 1'b1;
                        if (p_n != 9'd0) begin e_st <= E_COMMIT; c_i <= 8'd0; c_ph <= 1'b0; end
                    end else begin
                        if (!unit_bad) n_bad <= n_bad + 16'd1;
                        unit_bad <= 1'b1; go_ok <= 1'b0; p_n <= 9'd0;
                    end
                end
                else if (data_left != 12'd0) begin              // a write: into pend
                    if (p_n == 9'd256) begin                    // (more than a unit holds: out of step)
                        poison <= 1'b1;
                        if (!unit_bad) n_bad <= n_bad + 16'd1;
                        unit_bad <= 1'b1; go_ok <= 1'b0; p_n <= 9'd0;
                    end else begin
                        p_n <= p_n + 9'd1; sel_a <= sel_a + 16'd1; data_left <= data_left - 12'd1;
                    end
                end
                else if (sel_pend) begin sel_a <= e_w; sel_pend <= 1'b0; end
                else case (e_w[15:12])
                    4'h1: begin sel_m <= e_w[2:0]; sel_pend <= 1'b1; end
                    4'h2: data_left <= e_w[11:0];
                    4'h3: begin                                 // only straight after a right CHECK
                        if (go_ok) begin go_req <= 1'b1; go_buf <= e_w[0]; go_rle <= e_w[1]; end
                        else begin
                            if (!unit_bad) n_bad <= n_bad + 16'd1;
                            unit_bad <= 1'b1; p_n <= 9'd0;
                        end
                        go_ok <= 1'b0;
                    end
                    4'h7: begin                                 // SUM: only straight after a right CHECK
                        if (go_ok) begin sum_req <= 1'b1; sum_k <= e_w[4:0]; end
                        else begin
                            if (!unit_bad) n_bad <= n_bad + 16'd1;
                            unit_bad <= 1'b1; p_n <= 9'd0;
                        end
                        go_ok <= 1'b0;
                    end
                    4'h6: chk_ph <= 2'd2;
                    4'h4: if (fresh) begin shown <= e_w[0]; show_p <= 1'b1; end   // (first after a SYNC only)
                    default: ;                      // LOAD (the graphics are in the PSRAM already), NOP
                endcase
            end
            E_COMMIT: begin                                     // the unit's writes, entry c_i (read last clock)
                if (!c_ph) c_ph <= 1'b1;
                else begin
                    if (c_m == 3'd0 & (wq_full | e_push)) ;     // tile RAM: the SRAM (wait for room)
                    else begin
                        if (c_m == 3'd0) begin e_push <= 1'b1; e_wa <= {3'b100, c_a[14:0]}; e_wd <= c_d; end
                        else if (c_m == 3'd5)
                            case (c_a[2:0])
                                3'd0: reg_roadctl <= c_d;
                                3'd1: reg_bank0 <= c_d;
                                3'd2: reg_bank1 <= c_d;
                                3'd3: reg_flags <= c_d;
                                3'd4: reg_xclamp <= c_d;
                                default: ;
                            endcase
                        else if (c_m != 3'd6 & c_m != 3'd7) begin m_we <= 1'b1; m_m <= c_m; m_a <= c_a; m_d <= c_d; end
                        c_ph <= 1'b0;
                        if ({1'b0, c_i} + 9'd1 == p_n) begin e_st <= E_IDLE; p_n <= 9'd0; end
                        else c_i <= c_i + 8'd1;
                    end
                end
            end
        endcase
    end

//------------------------------------------------------------------------------------- the draw unit (8 pixels)
    // d_go (a clock, when !d_busy): write the non-zero nibbles of d_pix (pixel 0 in bits 31:28) at d_x .. d_x + 7
    // (those in 0-319) as d_pal + nibble into the renderer's line buffer: 8 clocks
    reg        d_go, d_busy;
    reg [10:0] d_x, d_cx;                                       // signed
    reg [31:0] d_pix, d_sh;
    reg [12:0] d_pal, d_cpal;
    reg  [2:0] d_i;
    always @(posedge clk) begin
        if (rst) d_busy <= 1'b0;
        else if (!d_busy) begin
            if (d_go) begin d_busy <= 1'b1; d_i <= 3'd0; d_cx <= d_x; d_sh <= d_pix; d_cpal <= d_pal; end
        end else begin
            d_i <= d_i + 3'd1;
            d_cx <= d_cx + 11'd1;
            d_sh <= {d_sh[27:0], 4'd0};
            if (d_i == 3'd7) d_busy <= 1'b0;
        end
    end
    wire d_wr = d_busy & d_sh[31:28] != 4'd0 & !d_cx[10] & d_cx < 11'd320;
    assign lb_we = r_lb_we | d_wr;
    assign lb_wa = d_wr ? d_cx[8:0] : r_lb_wa;
    assign lb_wd = d_wr ? d_cpal + {9'd0, d_sh[31:28]} : r_lb_wd;

//------------------------------------------------------------------------------------- the output unit
    // o_go (a clock, when !o_busy): line o_y of picture buffer o_b, from line buffer o_lb: each pixel -> its slot (a
    // new colour: the next free slot, or the slot of an equal 32X colour), two pixels a word into the SRAM.
    // o_clear: the frame's start, the map and the hash to zero.
    // o_m: a run-length picture (the 32X's run length mode: a word is (pixels - 1) << 8 | slot; a run ends where the
    // slot changes, at 256 pixels and at the line's end): the words one after the other from the buffer's start
    // (o_rp), each line's first word into the line table lt (the console reads it at 0x3D2400), after the last line
    // the words in all (entry 224) and the flags (225: bit 0 run-length, bit 1 it did not fit in 35,840 words).
    // The picture's sum (kit 12; either kind of picture): its words taken two at a time as 32-bit numbers (the first
    // the high half; an odd last word: the high half alone), added up modulo 2^32, in entries 226 (high) and 227;
    // flags bit 2 says it is there. The slave SH2 adds up what it read and compares: a wrong word on the way to the
    // console is counted (and the picture read again) instead of shown.
    reg        o_go, o_clear, o_busy, o_cleared;
    reg  [7:0] o_y;
    reg        o_b, o_lb, o_m;
    reg [15:0] o_rp;                                            // the next word of the run-length picture
    reg        o_rovf;
    reg  [7:0] rl_s;                                            // the run: its slot, its pixels so far
    reg  [8:0] rl_n;
    reg        lt_we;
    reg  [8:0] lt_wa;
    reg [15:0] lt_wd;
    wire [15:0] lt_q;
    orfx_ram #(.AW(9), .DW(16)) mlt (.clk(clk), .we(lt_we), .wa(lt_wa), .wd(lt_wd), .ra({shown, a2[8:1]}), .rq(lt_q));
    reg  [8:0] o_x;
    reg [12:0] o_p;
    reg [14:0] o_c;
    reg  [8:0] o_h;
    reg  [7:0] o_s, o_hv, o_pair;
    reg  [8:0] o_next;                                          // the next free slot (1-253; 254: full)
    reg [15:0] o_ovf;
    reg [15:0] o_row;                                           // y * 160
    reg  [3:0] o_st;
    reg [12:0] o_ccnt;
    localparam O_IDLE = 4'd0, O_RD = 4'd1, O_MAP = 4'd2, O_CHK = 4'd3, O_COL = 4'd4, O_H = 4'd5, O_HC = 4'd6,
               O_EMIT = 4'd7, O_CLR = 4'd8, O_FL = 4'd9, O_E1 = 4'd10, O_E2 = 4'd11, O_E3 = 4'd12, O_E4 = 4'd13;
    reg [31:0] o_sum;                                           // the picture's sum (above)
    reg        o_par;
    always @(posedge clk)
        if (rst | (o_st == O_IDLE & o_clear)) begin o_sum <= 32'd0; o_par <= 1'b0; end
        else if (o_push) begin o_sum <= o_sum + (o_par ? {16'd0, o_wd} : {o_wd, 16'd0}); o_par <= !o_par; end
    wire       o_room = !wq_full & !o_push & !e_push;
    function [14:0] p_shadow(input [14:0] c, input s);
        reg [14:0] t;
        t = s ? ({1'b0, c[14:1]} & 15'h3DEF) : c;
        p_shadow = t == 15'd0 ? 15'h0400 : t;
    endfunction
    wire [14:0] o_shd = p_shadow(pal_q, o_p[12]);
    wire [31:0] o_mul = {17'd0, o_shd} * 32'd40503;
    wire [7:0]  o_new = o_next <= 9'd253 ? o_next[7:0] : 8'd253;
    always_comb begin                                           // the reads: there in the next state
        lbo_ra = o_x;
        pal_ra = lbo_q[11:0];
        hash_ra = o_st == O_HC ? o_h + 9'd1 : o_mul[24:16];
        sp_ra = {o_b, hash_q};
    end
    always @(posedge clk) begin
        hash_we <= 1'b0; sp_we <= 1'b0; o_push <= 1'b0; lt_we <= 1'b0;
        if (rst) begin o_busy <= 1'b0; o_st <= O_IDLE; o_cleared <= 1'b0; lbo_sel <= 1'b0; o_x <= 9'd0; o_rp <= 16'd0; o_rovf <= 1'b0; end
        else case (o_st)
            O_IDLE: begin
                if (o_clear) begin
                    o_st <= O_CLR; o_ccnt <= 13'd0; o_busy <= 1'b1; o_cleared <= 1'b0;
                    o_rp <= 16'd0; o_rovf <= 1'b0;
                end
                else if (o_go) begin
                    o_busy <= 1'b1; o_x <= 9'd0; lbo_sel <= o_lb;
                    o_row <= {1'b0, o_y, 7'd0} + {3'd0, o_y, 5'd0};
                    if (o_m) begin lt_we <= 1'b1; lt_wa <= {o_b, o_y}; lt_wd <= o_rp; end   // the line's first word
                    o_st <= O_RD;
                end
            end
            O_CLR: begin
                hash_we <= 1'b1; hash_wa <= o_ccnt[8:0]; hash_wd <= 8'd0;
                o_ccnt <= o_ccnt + 13'd1;
                if (o_ccnt == 13'h01FF) begin
                    o_st <= O_IDLE; o_busy <= 1'b0; o_cleared <= 1'b1; o_next <= 9'd1; o_ovf <= 16'd0;
                end
            end
            O_RD:  o_st <= O_MAP;                               // lbo_ra = o_x
            O_MAP: begin o_p <= lbo_q; o_st <= O_COL; end       // pal_ra = the pixel
            O_COL: begin o_c <= o_shd; o_h <= o_mul[24:16]; o_st <= O_H; end   // hash_ra = its hash
            O_H: begin
                if (hash_q == 8'd0) begin                       // a colour not seen yet this frame
                    if (o_next <= 9'd253) begin
                        hash_we <= 1'b1; hash_wa <= o_h; hash_wd <= o_next[7:0];
                        sp_we <= 1'b1; sp_wa <= {o_b, o_next[7:0]}; sp_wd <= o_c;
                        o_next <= o_next + 9'd1;
                    end else o_ovf <= o_ovf + 16'd1;
                    o_s <= o_new;
                    o_st <= O_EMIT;
                end else begin o_hv <= hash_q; o_st <= O_HC; end    // sp_ra = that slot
            end
            O_HC: begin
                if (sp_q == o_c) begin
                    o_s <= o_hv; o_st <= O_EMIT;
                end else begin o_h <= o_h + 9'd1; o_st <= O_H; end  // hash_ra = the next
            end
            O_EMIT: begin
                if (o_m) begin                                  // run-length: this pixel into the run, or the run out
                    if (o_x != 9'd0 & (o_s != rl_s | rl_n == 9'd256)) begin
                        if (o_rp == 16'h8C00 | o_room) begin    // (no room left in the picture: counted, not written)
                            if (o_rp == 16'h8C00) o_rovf <= 1'b1;
                            else begin
                                o_push <= 1'b1; o_wa <= {1'b0, o_b, o_rp}; o_wd <= {rl_n[7:0] - 8'd1, rl_s};
                                o_rp <= o_rp + 16'd1;
                            end
                            rl_s <= o_s; rl_n <= 9'd1;
                            if (o_x == 9'd319) o_st <= O_FL;
                            else begin o_x <= o_x + 9'd1; o_st <= O_RD; end
                        end
                    end else begin
                        if (o_x == 9'd0) begin rl_s <= o_s; rl_n <= 9'd1; end
                        else rl_n <= rl_n + 9'd1;
                        if (o_x == 9'd319) o_st <= O_FL;
                        else begin o_x <= o_x + 9'd1; o_st <= O_RD; end
                    end
                end
                else if (!o_x[0]) begin o_pair <= o_s; o_x <= o_x + 9'd1; o_st <= O_RD; end
                else if (o_room) begin
                    o_push <= 1'b1;
                    o_wa <= {1'b0, o_b, o_row + {8'd0, o_x[8:1]}};
                    o_wd <= {o_pair, o_s};
                    o_x <= o_x + 9'd1;
                    if (o_x != 9'd319) o_st <= O_RD;
                    else if (o_y == 8'd223) o_st <= O_E1;
                    else begin o_st <= O_IDLE; o_busy <= 1'b0; end
                end
            end
            O_FL: if (o_rp == 16'h8C00 | o_room) begin          // the line's last run
                if (o_rp == 16'h8C00) o_rovf <= 1'b1;
                else begin
                    o_push <= 1'b1; o_wa <= {1'b0, o_b, o_rp}; o_wd <= {rl_n[7:0] - 8'd1, rl_s};
                    o_rp <= o_rp + 16'd1;
                end
                if (o_y == 8'd223) o_st <= O_E1;
                else begin o_st <= O_IDLE; o_busy <= 1'b0; end
            end
            O_E1: begin                                         // after the last line: the words in all, the flags
                lt_we <= 1'b1; lt_wa <= {o_b, 8'd224}; lt_wd <= o_m ? o_rp : 16'h8C00;
                o_st <= O_E2;
            end
            O_E2: begin
                lt_we <= 1'b1; lt_wa <= {o_b, 8'd225}; lt_wd <= {13'd0, 1'b1, o_rovf, o_m};
                o_st <= O_E3;
            end
            O_E3: begin                                         // (the last word was pushed 2 clocks ago: the sum has it)
                lt_we <= 1'b1; lt_wa <= {o_b, 8'd226}; lt_wd <= o_sum[31:16];
                o_st <= O_E4;
            end
            O_E4: begin
                lt_we <= 1'b1; lt_wa <= {o_b, 8'd227}; lt_wd <= o_sum[15:0];
                o_st <= O_IDLE; o_busy <= 1'b0;
            end
            default: o_st <= O_IDLE;
        endcase
    end

//------------------------------------------------------------------------------------- the renderer
    localparam [6:0]
        R_IDLE = 6'd0,  R_DRAIN = 6'd1, R_CLR = 6'd2,  R_LINE = 6'd3,  R_BG1 = 6'd4,  R_BG2 = 6'd5,  R_BG3 = 6'd6,
        R_FILL = 6'd7,  R_T0 = 6'd8,    R_T1 = 6'd9,   R_T2 = 6'd10,   R_T3 = 6'd11,  R_T4 = 6'd12,  R_T5 = 6'd13,
        R_TM = 6'd14,   R_TMW = 6'd15,  R_TC = 6'd16,  R_TG0 = 6'd17,  R_TG1 = 6'd18, R_TD = 6'd19,  R_TEND = 6'd20,
        R_F0 = 6'd21,   R_F1 = 6'd22,   R_F2 = 6'd23,  R_F3 = 6'd24,   R_F4 = 6'd25,  R_F5 = 6'd26,  R_F6 = 6'd27,
        R_F7 = 6'd28,   R_F8 = 6'd29,   R_FX = 6'd30,  R_FW0 = 6'd31,  R_FW1 = 6'd32, R_S0 = 6'd33,  R_S1 = 6'd34,
        R_S2 = 6'd35,   R_S3 = 6'd36,   R_S4 = 6'd37,  R_S5 = 6'd38,   R_S6 = 6'd39,  R_S7 = 6'd40,  R_S8 = 6'd41,
        R_SW = 6'd42,   R_SW0 = 6'd43,  R_SW1 = 6'd44, R_SN = 6'd45,   R_SSH = 6'd46, R_SE = 6'd47,  R_SNX = 6'd48,
        R_X0 = 6'd49,   R_X1 = 6'd50,   R_X2 = 6'd51,  R_XG0 = 6'd52,  R_XG1 = 6'd53, R_XD = 6'd54,  R_XEND = 6'd55,
        R_HAND = 6'd56, R_FIN = 6'd57, R_TCH = 6'd58, R_P0 = 6'd59, R_P1 = 6'd60, R_P2 = 6'd61, R_P3 = 6'd62,
        R_P4 = 6'd63, R_PX = 7'd64, R_SL0 = 7'd65, R_SL1 = 7'd66, R_SL2 = 7'd67,
        R_SMD = 7'd68, R_SM0 = 7'd69, R_SM1 = 7'd70, R_SM2 = 7'd71;
    reg [19:0] sm_i;                                            // SUM: the word
    reg [31:0] sm_acc;
    wire       sm_gfx = sum_kq[4];
    wire       sm_last = sm_i == (sm_gfx ? 20'd688127 : 20'd2047);
    // (the sprite list's own states: the per-line walk of the frame's list)
    reg [1:0] sl_st;
    reg  [6:0] r_st;
    reg  [7:0] y;
    reg        r_buf, r_rle;
    reg  [9:0] r_div;
    reg [15:0] r_t20;
    reg  [8:0] fx;
    reg [12:0] bgc;
    reg        layer;                                           // the tile layer (1 first, then 0)

    // tiles and text
    reg [15:0] t_eff, t_xs, t_ys, t_data, t_hi;
    reg  [5:0] t_my;
    reg  [2:0] t_r;
    reg  [6:0] t_mx;
    reg [10:0] t_x;                                             // signed
    reg  [5:0] t_k;
    reg  [5:0] x_mx;
    wire [9:0] t_sy = {2'd0, y} + {1'b0, t_ys[8:0]};
    wire [9:0] t_o  = reg_xclamp[9:0] - t_xs[9:0];
    wire [3:0] t_act = t_my[5] ? (t_mx[6] ? t_eff[15:12] : t_eff[11:8]) : (t_mx[6] ? t_eff[7:4] : t_eff[3:0]);
    wire [12:0] t_code = {t_data[12] ? reg_bank1[0] : reg_bank0[0], t_data[11:0]};
    wire [12:0] x_code = {reg_bank0[0], 3'd0, t_data[8:0]};
    wire [10:0] x_x = {2'd0, x_mx, 3'd0} - 11'd192;
    // the tile maps' words of the row a layer is in (the same for its 8 lines): a cache, per frame
    reg        tc_valid0, tc_valid1, t_hit;
    reg  [5:0] tc_my0, tc_my1;
    reg        tc_we;
    reg  [6:0] tc_wa;
    reg [15:0] tc_wd;
    wire [15:0] tc_q;
    orfx_ram #(.AW(7), .DW(16)) mtc (.clk(clk), .we(tc_we), .wa(tc_wa), .wd(tc_wd), .ra({layer, t_k}), .rq(tc_q));

    // road
    reg [15:0] f_d0, f_d1, f_c0, f_c1, f_w0, f_w1;
    reg [11:0] f_h0, f_h1;
    reg  [8:0] f_i0, f_i1;
    reg  [5:0] f_wi0, f_wi1;
    reg        f_v0, f_v1;
    wire [1:0] f_ctl   = reg_roadctl[1:0];
    wire       f_s0 = f_d0[11], f_s1 = f_d1[11];
    wire       f_fetch0 = f_ctl != 2'd3 & !f_s0 & f_h0 < 12'h200 & (!f_v0 | f_wi0 != f_h0[8:3]);
    wire       f_fetch1 = f_ctl != 2'd0 & !f_s1 & f_h1 < 12'h200 & (!f_v1 | f_wi1 != f_h1[8:3]);
    function [2:0] road_px(input s, input [11:0] h, input [15:0] w);
        reg [1:0] v;
        begin
            v = w[15 - 2 * h[2:0] -: 2];
            if (s | h >= 12'h200) road_px = 3'd3;
            else road_px = (v == 2'd3 & h >= 12'd248 & h < 12'd256) ? 3'd7 : {1'b0, v};
        end
    endfunction
    wire [2:0] f_p0 = road_px(f_s0, f_h0, f_w0), f_p1 = road_px(f_s1, f_h1, f_w1);
    function [12:0] road_ct(input [2:0] p, input [15:0] c, input [15:0] d, input r1);  // a road's 5 colours
        case (p)
            3'd0: road_ct = 13'h400 ^ (r1 ? 13'h08 : 13'h00) ^ {12'd0, r1 ? c[4] : c[0]};
            3'd1: road_ct = 13'h400 ^ (r1 ? 13'h0A : 13'h02) ^ {12'd0, r1 ? c[5] : c[1]};
            3'd2: road_ct = 13'h400 ^ (r1 ? 13'h0C : 13'h04) ^ {12'd0, r1 ? c[6] : c[2]};
            3'd7: road_ct = 13'h400 ^ (r1 ? 13'h0E : 13'h06) ^ {12'd0, r1 ? c[7] : c[3]};
            default: road_ct = d[9] ? (13'h400 ^ (r1 ? 13'h08 : 13'h00) ^ {12'd0, r1 ? c[4] : c[0]})
                                    : (13'h420 ^ (r1 ? 13'h10 : 13'h00) ^ {9'd0, c[11:8]});
        endcase
    endfunction
    function road1_wins(input [1:0] ctl, input [2:0] p0, input [2:0] p1);
        reg [7:0] m;
        begin
            if (ctl == 2'd1) case (p0) 3'd0: m = 8'h80; 3'd1, 3'd2: m = 8'h81; 3'd3: m = 8'h87; default: m = 8'h00; endcase
            else             case (p0) 3'd0, 3'd1, 3'd2: m = 8'h81; 3'd3: m = 8'h8F; 3'd7: m = 8'h80; default: m = 8'h00; endcase
            road1_wins = m[p1];
        end
    endfunction
    wire [12:0] f_pix = f_ctl == 2'd0 ? road_ct(f_p0, f_c0, f_d0, 1'b0) :
                        f_ctl == 2'd3 ? road_ct(f_p1, f_c1, f_d1, 1'b1) :
                        road1_wins(f_ctl, f_p0, f_p1) ? road_ct(f_p1, f_c1, f_d1, 1'b1) : road_ct(f_p0, f_c0, f_d0, 1'b0);

    // sprites
    reg  [6:0] s_d;
    reg [15:0] s_w0, s_w1, s_w2, s_w3, s_w4, s_w5, s_w6;
    reg  [8:0] s_k;
    reg [15:0] s_x;                                             // signed
    reg [15:0] s_cur;
    reg [11:0] s_xacc;
    reg [10:0] s_hz;
    reg [31:0] s_px;
    reg  [2:0] s_i;
    reg [12:0] s_col;
    reg  [1:0] s_bank;
    reg        s_flip, s_xd, s_shadow;
    wire signed [10:0] s_top = $signed({2'b0, s_w0[8:0]}) - 11'sd256;
    wire signed [10:0] s_y   = $signed({3'b0, y});
    wire        [8:0]  s_height = {1'b0, s_w5[15:8]} + 9'd1;
    wire signed [10:0] s_kk = s_w4[15] ? (s_y - s_top) : (s_top - s_y);
    wire s_vis = s_w3[13:12] == 2'd3 & (s_w0 & 16'h5000) == 16'd0 & s_kk >= 11'sd0 & s_kk < $signed({2'b0, s_height});
    wire [10:0] s_vz = s_w3[10:0] < 11'h40 ? 11'h40 : s_w3[10:0];
    wire [19:0] s_kv = {11'd0, s_k} * {9'd0, s_vz};
    wire [7:0]  s_pitch = {s_w4[12], s_w2[15:9]};               // ((w2 >> 1) | ((w4 & 0x1000) << 3)) >> 8
    wire [18:0] s_padd = {11'd0, s_pitch} * {8'd0, s_kv[19:9]};
    wire [15:0] s_laddr = s_w1 + s_padd[15:0];
    wire [15:0] s_xpos0 = (s_w6 < 16'h80 & !s_w4[13]) ? s_w6 + 16'h200 : s_w6;
    wire [3:0]  s_pix = s_flip ? s_px[4 * s_i +: 4] : s_px[31 - 4 * s_i -: 4];
    wire        s_cond = s_xd ? (!s_x[15] & s_x < 16'd320) : !s_x[15];
    wire        s_in = !s_x[15] & s_x < 16'd320;
    wire [15:0] s_ncur = s_flip ? s_cur - 16'd1 : s_cur + 16'd1;
    wire [15:0] s_nx = s_xd ? s_x + 16'd1 : s_x - 16'd1;
    wire [11:0] s_xacc_n = s_xacc + {1'b0, s_hz};
    // the frame's sprite list: the entries that can show (priority 3, not hidden, on screen), with their lines
    reg  [6:0] pl_n, pl_i;
    reg        pl_we;
    reg  [6:0] pl_wa;
    reg [22:0] pl_wd;                                           // {entry, first line, last line}
    wire [22:0] pl_q;
    orfx_ram #(.AW(7), .DW(23)) mpl (.clk(clk), .we(pl_we), .wa(pl_wa), .wd(pl_wd), .ra(pl_i), .rq(pl_q));
    wire signed [10:0] p_lo = s_w4[15] ? s_top : s_top - $signed({2'b0, s_height}) + 11'sd1;
    wire signed [10:0] p_hi = s_w4[15] ? s_top + $signed({2'b0, s_height}) - 11'sd1 : s_top;
    wire p_show = s_w3[13:12] == 2'd3 & (s_w0 & 16'h5000) == 16'd0 & p_hi >= 11'sd0 & p_lo <= 11'sd223;
    wire [7:0] p_lo8 = p_lo < 11'sd0 ? 8'd0 : p_lo[7:0];
    wire [7:0] p_hi8 = p_hi > 11'sd223 ? 8'd223 : p_hi[7:0];
    // the sprite word fetcher: two PSRAM reads for a 32-bit word, started by the walk, the next word fetched
    // while the current one is drawn (sf_go: start at sf_go_a; sf_rdy: sf_px is the word at sf_a for sprite sf_gen)
    reg        sf_go, sf_rdy;
    reg  [3:0] n_heal, n_wd;                                    // requests asked again; watchdog bites (saturating)
    reg [20:0] wd_cnt;
    reg  [6:0] wd_st0;
    reg  [7:0] wd_y0;
    reg [15:0] wd_st;                                           // {state, line} at the first bite
    reg [15:0] sf_go_a, sf_a;
    reg  [1:0] sf_ph;
    reg [31:0] sf_px;
    reg  [7:0] s_gen, sf_gen;
    wire       sf_have = sf_rdy & sf_gen == s_gen & sf_a == s_ncur;
    wire       sf_wait = sf_ph != 2'd0 & sf_gen == s_gen & sf_a == s_ncur;

    always_comb begin                                           // the reads: there in the next state
        text_ra = 11'h000; road_ra = 11'h000; spr_ra = 10'h000; lbr_ra = s_x[8:0];
        case (r_st)
            R_T0: text_ra = 11'h740 + {10'd0, layer};
            R_T1: text_ra = 11'h74C + {10'd0, layer};
            R_T2: text_ra = 11'h748 + {10'd0, layer};
            R_T3: text_ra = 11'h7C0 + {5'd0, layer, 5'd0};
            R_T4: text_ra = 11'h78B + {5'd0, layer, 5'd0};
            R_X1: text_ra = {y[7:3], x_mx};
            R_LINE, R_F0: road_ra = {3'd0, y};
            R_BG1, R_F1:  road_ra = {3'd1, y};
            R_F4: road_ra = 11'h200 + {2'd0, f_i0};
            R_F5: road_ra = 11'h600 + {2'd0, f_i0};
            R_F6: road_ra = 11'h400 + {2'd0, f_i1};
            R_F7: road_ra = 11'h600 + {2'd0, f_i1};
            R_P0: spr_ra = {s_d, 3'd0};
            R_P1: spr_ra = {s_d, 3'd3};
            R_P2: spr_ra = {s_d, 3'd5};
            R_P3: spr_ra = {s_d, 3'd4};
            R_S0: spr_ra = {s_d, 3'd0};
            R_S1: spr_ra = {s_d, 3'd3};
            R_S2: spr_ra = {s_d, 3'd5};
            R_S3: spr_ra = {s_d, 3'd4};
            R_S4: spr_ra = {s_d, 3'd1};
            R_S5: spr_ra = {s_d, 3'd2};
            R_S6: spr_ra = {s_d, 3'd6};
            default: ;
        endcase
    end

    assign st_busy = rendering | summing | sum_req | q_n != 11'd0 | e_st != E_IDLE;
    always @(posedge clk) status <= {4'd0, 1'b1, gap_seen, unit_bad, q_lost, 1'b1, 1'b1, 1'b1, shown, 1'b1, 1'b1, 1'b0, st_busy};   // bit 3: run-length pictures; bit 5: kit 12 (held answers, the picture's sum); bit 6: kit 13 (SUM); bit 7: kit 14 (the picture read ahead); bit 11: kit 15 (the FM effects)
    assign st_frames = frames;
    assign st_time = time20;

    always @(posedge clk) begin
        r_lb_we <= 1'b0;
        d_go <= 1'b0;
        p_req <= 1'b0;
        sr_req <= 1'b0;
        o_go <= 1'b0;
        o_clear <= 1'b0;
        tc_we <= 1'b0;
        pl_we <= 1'b0;
        sf_go <= 1'b0;
        if (rendering) begin
            r_div <= r_div == 10'd999 ? 10'd0 : r_div + 10'd1;
            if (r_div == 10'd999) r_t20 <= r_t20 + 16'd1;
        end
        if (rst) begin
            r_st <= R_IDLE; rendering <= 1'b0; frames <= 16'd0; time20 <= 16'd0; slots_last <= 16'd0;
            ovf_last <= 16'd0; lb_wsel <= 1'b0;
            summing <= 1'b0; sum_q <= 32'd0; sum_kq <= 5'd0; n_sum <= 11'd0;
        end else case (r_st)
            R_IDLE: if (go_req) begin rendering <= 1'b1; r_buf <= go_buf; r_rle <= go_rle; r_div <= 10'd0; r_t20 <= 16'd0; r_st <= R_DRAIN; end
                    else if (sum_req) begin summing <= 1'b1; sum_kq <= sum_k; sm_i <= 20'd0; sm_acc <= 32'd0; r_st <= R_SMD; end
            //----------------------------------------------------------------------- SUM
            R_SMD: if (wq_empty & !sc_busy & !e_push & !o_push) r_st <= R_SM0;      // (the writes before it: in the SRAM)
            R_SM0: if (sm_gfx) begin if (p_idle) begin p_req <= 1'b1; p_a <= {2'd0, sm_i, 1'b0}; r_st <= R_SM1; end end
                   else if (sr_idle) begin sr_req <= 1'b1; sr_a <= {3'b100, sum_kq[3:0], sm_i[10:0]}; r_st <= R_SM1; end
            R_SM1: if (sm_gfx ? p_vld : sr_vld) begin
                       sm_acc <= sm_acc + (sm_i[0] ? {16'd0, sm_gfx ? p_q : sr_q} : {sm_gfx ? p_q : sr_q, 16'd0});
                       sm_i <= sm_i + 20'd1;
                       r_st <= sm_last ? R_SM2 : R_SM0;
                   end
                   else if (sm_gfx ? p_idle : sr_idle) r_st <= R_SM0;               // (nothing on the way: ask again)
            R_SM2: begin sum_q <= sm_acc; n_sum <= n_sum + 11'd1; summing <= 1'b0; r_st <= R_IDLE; end
            R_DRAIN: if (wq_empty & !sc_busy & !o_busy & !e_push) begin
                o_clear <= 1'b1; tc_valid0 <= 1'b0; tc_valid1 <= 1'b0; s_d <= 7'd0; pl_n <= 7'd0;
                r_st <= R_P0;
            end
            // the frame's sprite list (while the output unit clears its tables)
            R_P0: r_st <= R_P1;                                                     // w0
            R_P1: begin s_w0 <= spr_q; r_st <= R_P2; end                           // w3
            R_P2: begin
                if (s_w0[15]) r_st <= R_CLR;
                else begin s_w3 <= spr_q; r_st <= R_P3; end                         // w5
            end
            R_P3: begin s_w5 <= spr_q; r_st <= R_P4; end                           // w4
            R_P4: begin
                s_w4 <= spr_q; r_st <= R_PX;
            end
            R_PX: begin
                if (p_show) begin pl_we <= 1'b1; pl_wa <= pl_n; pl_wd <= {s_d, p_lo8, p_hi8}; pl_n <= pl_n + 7'd1; end
                if (s_d == 7'd127) r_st <= R_CLR;
                else begin s_d <= s_d + 7'd1; r_st <= R_P0; end
            end
            R_CLR: if (o_cleared & !o_busy & !o_clear) begin y <= 8'd0; r_st <= R_LINE; end
            //----------------------------------------------------------------------- a line: the background
            R_LINE: begin lb_wsel <= y[0]; s_d <= 7'd0; r_st <= R_BG1; end          // road_ra = road[y]
            R_BG1:  begin f_d0 <= road_q; r_st <= R_BG2; end                        // road_ra = road[0x100 + y]
            R_BG2:  begin f_d1 <= road_q; r_st <= R_BG3; end
            R_BG3: begin
                bgc <= 13'h0000;
                if (reg_flags[0])
                    case (reg_roadctl[1:0])
                        2'd0: if (f_s0) bgc <= {6'd0, f_d0[6:0]} | 13'h780;
                        2'd1: if (f_s0) bgc <= {6'd0, f_d0[6:0]} | 13'h780; else if (f_s1) bgc <= {6'd0, f_d1[6:0]} | 13'h780;
                        2'd2: if (f_s1) bgc <= {6'd0, f_d1[6:0]} | 13'h780; else if (f_s0) bgc <= {6'd0, f_d0[6:0]} | 13'h780;
                        2'd3: if (f_s1) bgc <= {6'd0, f_d1[6:0]} | 13'h780;
                    endcase
                fx <= 9'd0;
                r_st <= R_FILL;
            end
            R_FILL: begin
                r_lb_we <= 1'b1; r_lb_wa <= fx; r_lb_wd <= bgc;
                fx <= fx + 9'd1;
                if (fx == 9'd319) begin layer <= 1'b1; r_st <= reg_flags[0] ? R_T0 : R_HAND; end
            end
            //----------------------------------------------------------------------- a tile layer
            R_T0: r_st <= R_T1;
            R_T1: begin t_eff <= text_q; r_st <= R_T2; end
            R_T2: begin t_xs <= text_q; r_st <= R_T3; end
            R_T3: begin t_ys <= text_q; r_st <= R_T4; end
            R_T4: begin if (t_xs[15]) t_xs <= text_q; r_st <= R_T5; end
            R_T5: begin if (t_ys[15]) t_ys <= text_q; t_k <= 6'd0; r_st <= R_TM; end
            R_TM: begin                                         // (the scroll is final)
                t_my <= t_sy[8:3]; t_r <= t_sy[2:0]; t_mx <= t_o[9:3]; t_x <= 11'd0 - {8'd0, t_o[2:0]};
                t_hit <= layer ? (tc_valid1 & tc_my1 == t_sy[8:3]) : (tc_valid0 & tc_my0 == t_sy[8:3]);
                r_st <= R_TMW;
            end
            R_TMW: begin                                        // the map word: the row's cache, or the SRAM
                if (t_hit) r_st <= R_TCH;                       // (mtc's address is {layer, k})
                else if (sr_idle) begin
                    sr_req <= 1'b1; sr_a <= {3'b100, t_act, t_my[4:0], t_mx[5:0]};
                    r_st <= R_TC;
                end
            end
            R_TCH: begin t_data <= tc_q; r_st <= R_TG0; end
            R_TC: if (sr_vld) begin
                t_data <= sr_q;
                tc_we <= 1'b1; tc_wa <= {layer, t_k}; tc_wd <= sr_q;
                r_st <= R_TG0;
            end
            R_TG0: begin
                if (t_data[15] | t_code == 13'd0 | (!t_x[10] & t_x >= 11'd320)) r_st <= R_TEND;
                else if (p_idle) begin
                    p_req <= 1'b1; p_a <= 23'h100000 | {5'd0, t_code, t_r, 2'b00};
                    r_st <= R_TG1;
                end
            end
            R_TG1: if (p_vld) begin
                t_hi <= p_q;
                p_req <= 1'b1; p_a <= 23'h100000 | {5'd0, t_code, t_r, 2'b10};
                r_st <= R_TD;
            end
            R_TD: if (p_vld) begin                              // (the draw unit is free: 14+ clocks a tile)
                d_go <= 1'b1; d_x <= t_x; d_pix <= {t_hi, p_q}; d_pal <= {3'd0, t_data[12:6], 3'd0};
                r_st <= R_TEND;
            end
            R_TEND: begin
                if (t_k == 6'd40) begin
                    if (!d_busy & !d_go) begin
                        r_st <= layer ? R_T0 : R_F0;
                        layer <= 1'b0;
                        if (!t_hit) begin                       // the row is in the cache now
                            if (layer) begin tc_valid1 <= 1'b1; tc_my1 <= t_my; end
                            else begin tc_valid0 <= 1'b1; tc_my0 <= t_my; end
                        end
                    end
                end else begin
                    t_k <= t_k + 6'd1; t_x <= t_x + 11'd8; t_mx <= t_mx + 7'd1;
                    r_st <= R_TMW;
                end
            end
            //----------------------------------------------------------------------- the road
            R_F0: begin pl_i <= 7'd0; r_st <= reg_flags[1] ? R_F1 : R_SL0; end   // road_ra = road[y]
            R_F1: begin f_d0 <= road_q; r_st <= R_F2; end       // road_ra = road[0x100 + y]
            R_F2: begin f_d1 <= road_q; r_st <= R_F3; end
            R_F3: begin
                if (f_s0 & f_s1) r_st <= R_SL0;
                else begin
                    f_i0 <= reg_roadctl[2] ? {1'b0, y} : f_d0[8:0];
                    f_i1 <= reg_roadctl[2] ? {1'b1, y} : f_d1[8:0];
                    r_st <= R_F4;
                end
            end
            R_F4: r_st <= R_F5;                                 // road_ra = hpos 0
            R_F5: begin f_h0 <= road_q[11:0] - 12'h5F8; r_st <= R_F6; end         // colour 0
            R_F6: begin f_c0 <= road_q; r_st <= R_F7; end                         // hpos 1
            R_F7: begin f_h1 <= road_q[11:0] - 12'h5F8; r_st <= R_F8; end         // colour 1
            R_F8: begin
                f_c1 <= road_q;
                fx <= 9'd0; f_v0 <= 1'b0; f_v1 <= 1'b0;
                r_st <= ((f_ctl == 2'd0 & f_s0) | (f_ctl == 2'd3 & f_s1)) ? R_SL0 : R_FX;
            end
            R_FX: begin
                if (f_fetch0) begin
                    if (p_idle) begin p_req <= 1'b1; p_a <= 23'h140000 | {7'd0, 1'b0, f_d0[8:1], f_h0[8:3], 1'b0}; r_st <= R_FW0; end
                end else if (f_fetch1) begin
                    if (p_idle) begin p_req <= 1'b1; p_a <= 23'h140000 | {7'd0, 1'b1, f_d1[8:1], f_h1[8:3], 1'b0}; r_st <= R_FW1; end
                end else begin
                    r_lb_we <= 1'b1; r_lb_wa <= fx; r_lb_wd <= f_pix;
                    f_h0 <= f_h0 + 12'd1; f_h1 <= f_h1 + 12'd1;
                    fx <= fx + 9'd1;
                    if (fx == 9'd319) r_st <= R_SL0;
                end
            end
            R_FW0: if (p_vld) begin f_w0 <= p_q; f_wi0 <= f_h0[8:3]; f_v0 <= 1'b1; r_st <= R_FX; end
            R_FW1: if (p_vld) begin f_w1 <= p_q; f_wi1 <= f_h1[8:3]; f_v1 <= 1'b1; r_st <= R_FX; end
            //----------------------------------------------------------------------- the sprites
            R_SL0: begin                                        // the frame's list, entry pl_i (pl_q next clock)
                if (pl_i == pl_n) r_st <= R_X0;
                else r_st <= R_SL1;
            end
            R_SL1: begin
                if (y >= pl_q[15:8] & y <= pl_q[7:0]) begin s_d <= pl_q[22:16]; r_st <= R_S0; end
                else begin pl_i <= pl_i + 7'd1; r_st <= R_SL0; end
            end
            R_S0: r_st <= R_S1;                                                     // w0
            R_S1: begin s_w0 <= spr_q; r_st <= R_S2; end                           // w3
            R_S2: begin
                if (s_w0[15]) r_st <= R_X0;                     // the end of the list
                else begin s_w3 <= spr_q; r_st <= R_S3; end                         // w5
            end
            R_S3: begin s_w5 <= spr_q; r_st <= R_S4; end                           // w4
            R_S4: begin s_w4 <= spr_q; r_st <= R_S5; end                           // w1
            R_S5: begin
                if (!s_vis) r_st <= R_SNX;
                else begin s_w1 <= spr_q; s_k <= s_kk[8:0]; r_st <= R_S6; end       // w2
            end
            R_S6: begin s_w2 <= spr_q; r_st <= R_S7; end                           // w6
            R_S7: begin s_w6 <= spr_q; r_st <= R_S8; end
            R_S8: begin
                s_bank <= s_w0[10:9];
                s_flip <= !s_w4[14];
                s_xd <= s_w4[13];
                s_shadow <= s_w3[14];
                s_hz <= s_w4[10:0] < 11'h40 ? 11'h40 : s_w4[10:0];
                s_col <= 13'h800 + {2'd0, s_w5[6:0], 4'd0};
                s_x <= s_xpos0 - 16'hBE;
                s_cur <= !s_w4[14] ? s_laddr + 16'd1 : s_laddr - 16'd1;
                s_xacc <= 12'd0;
                s_gen <= s_gen + 8'd1;
                r_st <= R_SW;
            end
            R_SW: begin
                if (!s_cond) r_st <= R_SNX;
                else if (sf_have) begin                         // the word is here: draw it, fetch the next
                    s_cur <= s_ncur; s_px <= sf_px; s_i <= 3'd0;
                    sf_go <= 1'b1; sf_go_a <= s_flip ? s_ncur - 16'd1 : s_ncur + 16'd1;
                    r_st <= R_SN;
                end else if (!sf_wait & sf_ph == 2'd0 & !sf_go) begin
                    sf_go <= 1'b1; sf_go_a <= s_ncur;           // (nothing useful on the way: fetch it)
                end
            end
            R_SN: begin
                if (s_xacc < 12'h200) begin
                    if (s_in & s_pix != 4'd0 & s_pix != 4'hF & s_shadow & s_pix == 4'hA)
                        r_st <= R_SSH;                          // lbr_ra = x: the pixel under the shadow
                    else begin
                        if (s_in & s_pix != 4'd0 & s_pix != 4'hF) begin
                            r_lb_we <= 1'b1; r_lb_wa <= s_x[8:0]; r_lb_wd <= s_col + {9'd0, s_pix};
                        end
                        s_x <= s_nx;
                        if (s_xacc_n >= 12'h200) begin          // the nibble ends with this pixel: the next one
                            s_xacc <= s_xacc_n - 12'h200;       // (Cannonball's loop: the same result)
                            if (s_i == 3'd7) r_st <= R_SE;
                            s_i <= s_i + 3'd1;
                        end else s_xacc <= s_xacc_n;
                    end
                end else begin
                    s_xacc <= s_xacc - 12'h200;
                    if (s_i == 3'd7) r_st <= R_SE;
                    s_i <= s_i + 3'd1;
                end
            end
            R_SSH: begin
                r_lb_we <= 1'b1; r_lb_wa <= s_x[8:0]; r_lb_wd <= {1'b1, lbr_q[11:0]};
                s_x <= s_nx;
                r_st <= R_SN;
                if (s_xacc_n >= 12'h200) begin
                    s_xacc <= s_xacc_n - 12'h200;
                    if (s_i == 3'd7) r_st <= R_SE;
                    s_i <= s_i + 3'd1;
                end else s_xacc <= s_xacc_n;
            end
            R_SE: r_st <= (s_flip ? s_px[27:24] == 4'hF : s_px[7:4] == 4'hF) ? R_SNX : R_SW;
            R_SNX: begin pl_i <= pl_i + 7'd1; r_st <= R_SL0; end
            //----------------------------------------------------------------------- the text
            R_X0: if (sf_ph == 2'd0 & !sf_go & !p_busy & !p_req) begin x_mx <= 6'd24; r_st <= R_X1; end
            R_X1: r_st <= R_X2;                                 // text_ra = text[my * 64 + mx]
            R_X2: begin t_data <= text_q; r_st <= R_XG0; end
            R_XG0: begin
                if (!t_data[15] | x_code == 13'd0) r_st <= R_XEND;
                else if (p_idle) begin
                    p_req <= 1'b1; p_a <= 23'h100000 | {5'd0, x_code, y[2:0], 2'b00};
                    r_st <= R_XG1;
                end
            end
            R_XG1: if (p_vld) begin
                t_hi <= p_q;
                p_req <= 1'b1; p_a <= 23'h100000 | {5'd0, x_code, y[2:0], 2'b10};
                r_st <= R_XD;
            end
            R_XD: if (p_vld) begin
                d_go <= 1'b1; d_x <= x_x; d_pix <= {t_hi, p_q}; d_pal <= {7'd0, t_data[11:9], 3'd0};
                r_st <= R_XEND;
            end
            R_XEND: begin
                if (x_mx == 6'd63) r_st <= R_HAND;
                else begin x_mx <= x_mx + 6'd1; r_st <= R_X1; end
            end
            //----------------------------------------------------------------------- the line to the output unit
            R_HAND: if (!o_busy & !o_go & !d_busy & !d_go & !r_lb_we) begin
                o_go <= 1'b1; o_y <= y; o_b <= r_buf; o_lb <= y[0]; o_m <= r_rle;
                s_d <= 7'd0;
                if (y == 8'd223) r_st <= R_FIN;
                else begin y <= y + 8'd1; r_st <= R_LINE; end
            end
            R_FIN: if (!o_busy & !o_go & wq_empty & !o_push & !sc_busy) begin
                frames <= frames + 16'd1;
                time20 <= r_t20;
                slots_last <= {7'd0, o_next} - 16'd1;
                ovf_last <= o_ovf;
                rendering <= 1'b0;
                r_st <= R_IDLE;
            end
            default: r_st <= R_IDLE;
        endcase
        // the sprite word fetcher (its PSRAM requests: only while the renderer is in its sprite states)
        if (rst) begin sf_ph <= 2'd0; sf_rdy <= 1'b0; end
        else begin
            if (sf_go) begin sf_ph <= 2'd1; sf_a <= sf_go_a; sf_gen <= s_gen; sf_rdy <= 1'b0; end
            else case (sf_ph)
                2'd1: if (p_idle) begin p_req <= 1'b1; p_a <= {3'd0, s_bank, sf_a, 2'b00}; sf_ph <= 2'd2; end
                2'd2: if (p_vld) begin sf_px[31:16] <= p_q; p_req <= 1'b1; p_a <= {3'd0, s_bank, sf_a, 2'b10}; sf_ph <= 2'd3; end
                      else if (p_idle) begin                    // waiting, and nothing on the way: ask again
                          p_req <= 1'b1; p_a <= {3'd0, s_bank, sf_a, 2'b00};
                          if (n_heal != 4'hF) n_heal <= n_heal + 4'd1;
                      end
                2'd3: if (p_vld) begin sf_px[15:0] <= p_q; sf_ph <= 2'd0; sf_rdy <= 1'b1; end
                      else if (p_idle) begin
                          p_req <= 1'b1; p_a <= {3'd0, s_bank, sf_a, 2'b10};
                          if (n_heal != 4'hF) n_heal <= n_heal + 4'd1;
                      end
                default: ;
            endcase
            if (r_st == R_SW & sf_have) sf_rdy <= 1'b0;
        end
        // the watchdog: the renderer in one state at one line for 21 ms (2^20 clocks) is stuck, whatever the cause.
        // Its state is kept for the report (wd_st), the line is handed on as it is and the frame goes on: a bad
        // line, not a game without its renderer.
        wd_st0 <= r_st; wd_y0 <= y;
        if (rst | !rendering | wd_st0 != r_st | wd_y0 != y) wd_cnt <= 21'd0;
        else if (!wd_cnt[20]) wd_cnt <= wd_cnt + 21'd1;
        else begin
            wd_cnt <= 21'd0;
            if (n_wd != 4'hF) n_wd <= n_wd + 4'd1;
            if (n_wd == 4'd0) wd_st <= {1'b0, r_st, y};
            sf_ph <= 2'd0; sf_rdy <= 1'b0;
            r_st <= r_st == R_FIN ? R_IDLE : (r_st == R_HAND ? R_FIN : R_HAND);
            if (r_st == R_FIN) rendering <= 1'b0;
        end
        if (rst) begin n_heal <= 4'd0; n_wd <= 4'd0; wd_st <= 16'd0; end
    end
//------------------------------------------------------------------------------------- the console's answer: the rest
    // The multiplexer for all but the picture, on the synchronised address of a clock ago (a3: the block RAMs were
    // given a2 then, their word is here now). The SRAM channel's block puts it into q every clock while ans_live.
    wire c_hi = a3[21:17] == 5'h1E;
    always_comb begin
        q_s = 16'h0000;
        if (c_hi & a3[16:9] == 8'h90) q_s = {1'b0, cpal_q};                // 0x3D2000-0x3D21FF
        else if (c_hi & a3[16:9] == 8'h92) q_s = lt_q;                     // 0x3D2400-0x3D25FF: the line table
        else if (c_hi & a3[16:4] == 13'h1300)                              // 0x3D3000-0x3D300F
            case (a3[3:1])
                3'd0: q_s = 16'h4F52;
                3'd1: q_s = 16'h4658;
                3'd2: q_s = status;
                3'd3: q_s = frames;
                3'd4: q_s = time20;
                3'd5: q_s = slots_last;
                3'd6: q_s = ovf_last;
                default: q_s = n_chk;                                      // 7: CHECKs done
            endcase
        else if (c_hi & a3[16:4] == 13'h1301)                              // 0x3D3010-0x3D301F: the state
            case (a3[3:1])
                3'd0: q_s = {1'b0, r_st, y};
                3'd1: q_s = {e_st, o_st, sf_ph, p_busy, sc_busy, sc_pend, wq_full, rendering, d_busy, o_busy, go_req};
                3'd2: q_s = {5'd0, q_n};
                3'd3: q_s = n_dup;
                3'd4: q_s = n_bad;
                3'd5: q_s = n_taken;
                3'd6: q_s = {1'b0, sel_m, data_left};
                default: q_s = {10'd0, wq_n};
            endcase
        else if (c_hi & a3[16:4] == 13'h1302)                              // 0x3D3020-0x3D302F: SUM (kit 13)
            case (a3[3:1])
                3'd0: q_s = sum_q[31:16];
                3'd1: q_s = sum_q[15:0];
                3'd2: q_s = {sum_kq, n_sum};
                default: q_s = snd_stat;                                   // 19: the effects (kit 15)
            endcase
    end
//------------------------------------------------------------------------------------- the MCU's view (debug core
// registers 80-95, edlink memrd 0x1830000 + 0xA0): what the console's reads cannot show when they are what fails
    reg [15:0] n_go, n_show, n_picrd, n_swr, n_srd, n_prd, n_lines;
    reg [11:0] n_mcu;   // (bits 3-0 shown)                       // the MCU's accesses of the cart's memory while the core is on (saturates):
                                            // any is a fault - it takes the memory from the console and the core
                                            // (DraculaX CD32X docs/177-178: what froze v14-v25)
    reg        mcu_d;
    always @(posedge clk) begin
        mcu_d <= mcu_mem;
        if (rst) begin n_go <= 16'd0; n_show <= 16'd0; n_picrd <= 16'd0; n_swr <= 16'd0; n_srd <= 16'd0; n_prd <= 16'd0; n_lines <= 16'd0; n_mcu <= 12'd0; end
        else begin
            if (on_r & mcu_mem & !mcu_d & n_mcu != 12'h00F) n_mcu <= n_mcu + 12'd1;
            if (go_req) n_go <= n_go + 16'd1;
            if (show_p) n_show <= n_show + 16'd1;
            if (pic_go) n_picrd <= n_picrd + 16'd1;
            if (sc_busy & sc_wr & sc_cnt == 3'd2) n_swr <= n_swr + 16'd1;
            if (sr_vld) n_srd <= n_srd + 16'd1;
            if (p_vld) n_prd <= n_prd + 16'd1;
            if (o_go) n_lines <= n_lines + 16'd1;
        end
    end
    assign dbg = {
        {on_r, shown, kstep, n_mcu[3:0], n_wd, n_heal},                                 // 15: MCU memory accesses (0-15),
                                                                                        //     watchdog bites, requests asked again
        n_lines,                                                                        // 14
        n_prd,                                                                          // 13: PSRAM words read
        n_wd != 4'd0 ? wd_st : n_srd,                                                   // 12: SRAM words read; after a
                                                                                        //     watchdog bite its {state, line}
        n_swr,                                                                          // 11: SRAM words written
        n_picrd,                                                                        // 10: picture words the console asked for
        n_show,                                                                         // 9
        n_go,                                                                           // 8
        {5'd0, q_n},                                                                    // 7
        {e_st, o_st, sf_ph, p_busy, sc_busy, sc_pend, wq_full, rendering, d_busy, o_busy, go_req},                // 6 (16 bits)
        {1'b0, r_st, y},                                                                // 5
        n_bad,                                                                          // 4: units wrong
        n_dup,                                                                          // 3
        n_taken,                                                                        // 2
        frames,                                                                         // 1
        status                                                                          // 0
    };
endmodule
