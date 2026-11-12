// ordbg_core.sv - OutRun CD32X's debug core: a recorder beside krikzz's SSF mapper (Mega EverDrive PRO).
//
// It never touches a memory. It watches the console's cart bus and the mapper's registers, keeps counters, a
// trail of the last 128 cart accesses and the last 32 codes the game posted, and answers two readers:
//   - the console (the SH2s), in the window cart 0x3E0000-0x3EFFFF once the key was read (off until then: every
//     output is krikzz's map_ssf). Answered from the address pins with no clock in between (README-FPGA-FINDINGS
//     section 2, rule 4): registers through a multiplexer, the two rings from block RAM addressed by the pins;
//   - the EverDrive's MCU over USB (krikzz's edlink: memrd --addr 0x1830000), always, even with the console hung.
//
// Window (byte offsets from cart 0x3E0000; the SH2 reads at 0x223E0000 + offset, cache-through):
//   0x0000-0x00FF  registers (ordbg.h ORDBG_R_*), 16-bit words
//   0x0400-0x04FF  the post ring: 32 entries x 8 bytes {code, frame, ms[31:16], ms[15:0]}
//   0x0800-0x0BFF  the trail: 128 entries x 8 bytes {flags:8 addr[23:16], addr[15:0], t[31:16], t[15:0]}
//   0x8000-0xFFFF  commands: a read is a command, its address the argument (the SH2 cannot write the cart);
//                  every such read returns the status word
//     0x9000 + 2k  the key: k = 0x123, 0x456, 0x789 in that order (any other k in 0x9000-0x9FFF starts again)
//     0xA000 + 2h  post, high byte h       0xA200 + 2l  post, low byte l: the code {h, l} is recorded
//     0xA400       a frame (the game reads it once a picture)   0xA402  clear the counters
//     0xA404       freeze the trail        0xA406  run the trail again (and clear it)
//     0xB000 + 0x200 s + 2h   value s (0-15), high byte     0xD000 + 0x200 s + 2l   value s, low byte: set
// The MCU's bytes (0x1830000 + b): b 0x000-0xFFF = the window's 0x0000-0x0FFF (high byte first).
//
// The trail freezes by itself when no frame was marked for STALL_MS (after the first frame), so a USB read after
// a hang shows the accesses at the hang; it runs again with the next frame (the stall counted).
//
// MIT (as krikzz's mega-ed-pub beside which it sits). OutRun CD32X (Cannonball), 2026. See fpga/ordbg/README.md.

module ordbg_core #(
    parameter CLK_HZ   = 50_000_000,
    parameter STALL_MS = 2000
)(
    input             clk,
    input             rst,          // map_rst | sys_rst: off, counters cleared
    input             map_rst,      // counted separately
    input             sys_rst,
    // the console's cart bus (krikzz's CpuBus): asynchronous to clk
    input      [23:0] addr,
    input             ce_lo_n,
    input             oe_n,
    input             we_lo_n,
    input             we_hi_n,
    input      [15:0] data,
    input      [39:0] banks,        // {bank7 .. bank0}, 5 bits each (map_ssf's, shadowed)
    input             regs_we,      // a mapper register write (map_ssf's own sync_edge)
    input      [3:0]  regs_a,       // its address bits 3:0
    input             wr_on,        // map_ssf's W bit (ssf_ctrl[2], shadowed)
    // the console's answer
    output            on,
    output            area_rd,      // the console reads the window now (pins)
    output reg [15:0] q,            // its word (valid with area_rd)
    // the MCU
    input      [255:0] fx_dbg,      // 16 words from the renderer core (fpga/orfx), registers 80-95 (0 without it)
    input      [15:0] pi_addr,
    output reg [7:0]  pi_q
);

//------------------------------------------------------------------------------------- time
    localparam MS_DIV = CLK_HZ / 1000;
    localparam US20   = CLK_HZ / 50000;           // 20 us
    reg [31:0] clk_n;                              // clocks (the trail's time)
    reg [31:0] ms;                                 // uptime in ms
    reg [15:0] div_ms;
    wire tick_ms = div_ms == MS_DIV - 1;
    always @(posedge clk) begin
        clk_n <= clk_n + 32'd1;
        div_ms <= tick_ms ? 16'd0 : div_ms + 16'd1;
        if (rst) ms <= 32'd0; else if (tick_ms) ms <= ms + 32'd1;
    end

//------------------------------------------------------------------------------------- the bus, synchronised
    reg [23:0] a1, a2, a3;
    reg [3:0]  ce_s, oe_s, wl_s, wh_s;
    reg [15:0] d1, d2;
    always @(posedge clk) begin
        a1 <= addr; a2 <= a1; a3 <= a2;
        d1 <= data; d2 <= d1;
        ce_s <= {ce_s[2:0], ce_lo_n};
        oe_s <= {oe_s[2:0], oe_n};
        wl_s <= {wl_s[2:0], we_lo_n};
        wh_s <= {wh_s[2:0], we_hi_n};
    end
    wire rd2  = !ce_s[1] & !oe_s[1];
    wire wr2  = !ce_s[1] & (!wl_s[1] | !wh_s[1]);
    wire acc2 = rd2 | wr2;
    wire steady = a2 == a3;
    // an access: CE and OE (or WE) down, the address the same two clocks; a new address with them still down is a
    // new access (the 32X holds /OE low across back-to-back reads: U-R-R v3.2, Metal Slug's key)
    reg        held;                                // this access already taken
    reg [23:0] taken;
    wire acc_go = acc2 & steady & (!held | a2 != taken);
    always @(posedge clk)
        if (!acc2) held <= 1'b0;
        else if (acc_go) begin held <= 1'b1; taken <= a2; end
    wire        in_win  = a2[21:16] == 6'h3E;
    wire [2:0]  win     = a2[21:19];
    wire [4:0]  bank_of = banks[5 * win +: 5];
    wire [23:0] phys    = {bank_of, a2[18:0]};
    wire        is_wr   = wr2;
    wire        cmd_go  = acc_go & rd2 & in_win & a2[15];

//------------------------------------------------------------------------------------- the key
    reg on_r;
    reg [1:0] kstep;
    assign on = on_r;
    wire [10:0] k = a2[11:1];
    always @(posedge clk)
        if (rst) begin on_r <= 1'b0; kstep <= 2'd0; end
        else if (cmd_go & a2[15:12] == 4'h9) begin
            if (kstep == 2'd0 & k == 11'h123) kstep <= 2'd1;
            else if (kstep == 2'd1 & k == 11'h456) kstep <= 2'd2;
            else if (kstep == 2'd2 & k == 11'h789) begin kstep <= 2'd0; on_r <= 1'b1; end
            else kstep <= (k == 11'h123) ? 2'd1 : 2'd0;
        end
    wire cmd = cmd_go & on_r;

//------------------------------------------------------------------------------------- counters
    reg [31:0] n_rd, n_wr, gap, gap_max, n_frames, since_frame_clk;
    reg [15:0] n_win [8];
    reg [15:0] n_area, n_regs, ctrl0, last_wd, f_last, f_min, f_max, since_frame, since_rd, stalls, stall_max;
    reg [15:0] since_key, last_code, n_posts, cur_stall;
    reg [7:0]  n_maprst, n_sysrst;
    reg [23:0] last_wa;
    reg [4:0]  post_i;
    reg [6:0]  trail_i;
    reg        frozen, auto_frozen, framed;
    reg [7:0]  post_hi;
    reg [7:0]  val_hi [16];
    reg [15:0] val [16];
    reg [15:0] f_div;                               // clocks in the current 20 us
    reg [15:0] f_cur;                               // 20 us units since the last frame
    reg        mr_d, sr_d;
    wire clear = cmd & a2[15:0] == 16'hA402;
    integer i;
    always @(posedge clk) begin
        mr_d <= map_rst; sr_d <= sys_rst;
        if (map_rst & !mr_d) n_maprst <= n_maprst + 8'd1;
        if (sys_rst & !sr_d) n_sysrst <= n_sysrst + 8'd1;
        if (rst | clear) begin
            n_rd <= 0; n_wr <= 0; n_area <= 0; n_regs <= 0; n_frames <= 0; f_last <= 0;
            f_min <= 16'hFFFF; f_max <= 0; stalls <= 0; stall_max <= 0; n_posts <= 0; last_code <= 0;
            framed <= 1'b0; auto_frozen <= 1'b0;
            for (i = 0; i < 8; i = i + 1) n_win[i] <= 0;
            if (rst) begin
                last_wa <= 0; last_wd <= 0; ctrl0 <= 0; post_i <= 0; frozen <= 1'b0; since_key <= 0;
                for (i = 0; i < 16; i = i + 1) begin val[i] <= 0; val_hi[i] <= 0; end
            end
        end else begin
            // every access
            if (acc_go) begin
                if (is_wr) begin n_wr <= n_wr + 1; last_wa <= phys; last_wd <= d2; end
                else n_rd <= n_rd + 1;
                if (in_win) n_area <= n_area + 1; else n_win[win] <= n_win[win] + 1;
            end
            if (regs_we) begin
                n_regs <= n_regs + 1;
                if (regs_a == 4'd0) ctrl0 <= d2;
            end
            // the frame mark: the time since the last one, in 20 us units
            if (cmd & a2[15:0] == 16'hA400) begin
                n_frames <= n_frames + 1;
                if (framed) begin
                    f_last <= f_cur;
                    if (f_cur < f_min) f_min <= f_cur;
                    if (f_cur > f_max) f_max <= f_cur;
                end
                framed <= 1'b1;
                if (auto_frozen) begin
                    auto_frozen <= 1'b0; stalls <= stalls + 1;
                    if (cur_stall > stall_max) stall_max <= cur_stall;
                end
            end else if (framed & since_frame >= STALL_MS & !auto_frozen) auto_frozen <= 1'b1;
            if (cmd & a2[15:0] == 16'hA404) frozen <= 1'b1;
            if (cmd & a2[15:0] == 16'hA406) frozen <= 1'b0;
            // posts and values
            if (cmd & a2[15:9] == 7'b1010_000) post_hi <= a2[8:1];                 // 0xA000-0xA1FF
            if (cmd & a2[15:9] == 7'b1010_001) begin                                // 0xA200-0xA3FF
                last_code <= {post_hi, a2[8:1]}; n_posts <= n_posts + 1; post_i <= post_i + 5'd1;
            end
            if (cmd & a2[15:12] >= 4'hB & a2[15:12] <= 4'hC) val_hi[a2[12:9] ^ 4'h8] <= a2[8:1];   // 0xB000-0xCFFF: slot (a - 0xB000) >> 9
            if (cmd & a2[15:12] >= 4'hD & a2[15:12] <= 4'hE) val[a2[12:9] ^ 4'h8] <= {val_hi[a2[12:9] ^ 4'h8], a2[8:1]};   // 0xD000-0xEFFF
            if (on_r & tick_ms & since_key != 16'hFFFF) since_key <= since_key + 1;
        end
    end
    // gaps between console accesses (clocks, saturating) and the times since (ms, saturating)
    always @(posedge clk) begin
        if (rst | clear) begin gap <= 0; gap_max <= 0; since_rd <= 0; since_frame <= 0; f_div <= 0; f_cur <= 0; cur_stall <= 0; end
        else begin
            if (acc_go) begin
                if (gap > gap_max) gap_max <= gap;
                gap <= 0; since_rd <= 0;
            end else begin
                if (gap != 32'hFFFFFFFF) gap <= gap + 1;
                if (tick_ms & since_rd != 16'hFFFF) since_rd <= since_rd + 1;
            end
            if (cmd & a2[15:0] == 16'hA400) begin since_frame <= 0; f_div <= 0; f_cur <= 0; cur_stall <= 0; end
            else begin
                if (tick_ms & since_frame != 16'hFFFF) since_frame <= since_frame + 1;
                if (tick_ms & auto_frozen & cur_stall != 16'hFFFF) cur_stall <= cur_stall + 1;
                if (f_div == US20 - 1) begin f_div <= 0; if (f_cur != 16'hFFFF) f_cur <= f_cur + 1; end
                else f_div <= f_div + 1;
            end
        end
    end

//------------------------------------------------------------------------------------- the rings (block RAM)
    // written from the synchronised bus; read by the console (address from its pins) and by the MCU (a register)
    wire trail_we = acc_go & !in_win & !frozen & !auto_frozen;
    wire [63:0] trail_d = {is_wr, 4'd0, win, phys[23:16], phys[15:0], clk_n};
    always @(posedge clk) if (rst) trail_i <= 0; else if (cmd & a2[15:0] == 16'hA406) trail_i <= 0; else if (trail_we) trail_i <= trail_i + 7'd1;
    wire post_we = cmd & a2[15:9] == 7'b1010_001;
    wire [63:0] post_d = {post_hi, a2[8:1], n_frames[15:0], ms};

    reg [15:0] pa;                                  // the MCU's address, through a flip-flop
    always @(posedge clk) pa <= pi_addr;

    wire [63:0] trail_cq, trail_pq, post_cq, post_pq;
    ordbg_ram #(.AW(7)) tr_c (.clk(clk), .we(trail_we), .wa(trail_i), .wd(trail_d), .ra(addr[9:3]),  .rq(trail_cq));
    ordbg_ram #(.AW(7)) tr_p (.clk(clk), .we(trail_we), .wa(trail_i), .wd(trail_d), .ra(pa[9:3]),    .rq(trail_pq));
    ordbg_ram #(.AW(5)) po_c (.clk(clk), .we(post_we),  .wa(post_i),  .wd(post_d),  .ra(addr[7:3]),  .rq(post_cq));
    ordbg_ram #(.AW(5)) po_p (.clk(clk), .we(post_we),  .wa(post_i),  .wd(post_d),  .ra(pa[7:3]),    .rq(post_pq));

//------------------------------------------------------------------------------------- the registers
    wire [15:0] status = {4'hA, 2'd0, kstep, 4'd0, framed, auto_frozen, frozen, on_r};
    function [15:0] reg_word(input [6:0] w);
        case (w)
            7'd0:  reg_word = 16'h4F52;                       // "OR"
            7'd1:  reg_word = 16'h4442;                       // "DB"
            7'd2:  reg_word = 16'h0001;                       // version
            7'd3:  reg_word = status;
            7'd4:  reg_word = ms[31:16];
            7'd5:  reg_word = ms[15:0];
            7'd6:  reg_word = n_rd[31:16];
            7'd7:  reg_word = n_rd[15:0];
            7'd8:  reg_word = {11'd0, banks[4:0]};
            7'd9:  reg_word = {11'd0, banks[9:5]};
            7'd10: reg_word = {11'd0, banks[14:10]};
            7'd11: reg_word = {11'd0, banks[19:15]};
            7'd12: reg_word = {11'd0, banks[24:20]};
            7'd13: reg_word = {11'd0, banks[29:25]};
            7'd14: reg_word = {11'd0, banks[34:30]};
            7'd15: reg_word = {11'd0, banks[39:35]};
            7'd16: reg_word = ctrl0;
            7'd17: reg_word = n_regs;
            7'd18: reg_word = {n_maprst, n_sysrst};
            7'd19: reg_word = {15'd0, wr_on};
            7'd20: reg_word = n_wr[31:16];
            7'd21: reg_word = n_wr[15:0];
            7'd22: reg_word = {8'd0, last_wa[23:16]};
            7'd23: reg_word = last_wa[15:0];
            7'd24: reg_word = last_wd;
            7'd25: reg_word = n_area;
            7'd26: reg_word = n_frames[31:16];
            7'd27: reg_word = n_frames[15:0];
            7'd28: reg_word = f_last;
            7'd29: reg_word = f_min;
            7'd30: reg_word = f_max;
            7'd31: reg_word = since_frame;
            7'd32: reg_word = since_rd;
            7'd33: reg_word = stalls;
            7'd34: reg_word = stall_max;
            7'd35: reg_word = n_posts;
            7'd36: reg_word = last_code;
            7'd37: reg_word = {11'd0, post_i};
            7'd38: reg_word = {9'd0, trail_i};
            7'd39: reg_word = gap_max[31:16];
            7'd40: reg_word = gap_max[15:0];
            7'd41: reg_word = since_key;
            7'd48: reg_word = n_win[0];
            7'd49: reg_word = n_win[1];
            7'd50: reg_word = n_win[2];
            7'd51: reg_word = n_win[3];
            7'd52: reg_word = n_win[4];
            7'd53: reg_word = n_win[5];
            7'd54: reg_word = n_win[6];
            7'd55: reg_word = n_win[7];
            7'd64, 7'd65, 7'd66, 7'd67, 7'd68, 7'd69, 7'd70, 7'd71,
            7'd72, 7'd73, 7'd74, 7'd75, 7'd76, 7'd77, 7'd78, 7'd79: reg_word = val[w[3:0]];
            7'd80, 7'd81, 7'd82, 7'd83, 7'd84, 7'd85, 7'd86, 7'd87,
            7'd88, 7'd89, 7'd90, 7'd91, 7'd92, 7'd93, 7'd94, 7'd95: reg_word = fx_dbg[16 * w[3:0] +: 16];
            default: reg_word = 16'h0000;
        endcase
    endfunction
    function [15:0] pick(input [63:0] e, input [1:0] wsel);
        pick = e[16 * (3 - wsel) +: 16];
    endfunction
    function [15:0] window_word(input [15:0] o, input [63:0] tq, input [63:0] pq);
        if (o[15])                window_word = status;
        else if (o[11:10] == 2'b10) window_word = pick(tq, o[2:1]);            // 0x0800-0x0BFF
        else if (o[11:8] == 4'h4)   window_word = pick(pq, o[2:1]);            // 0x0400-0x04FF
        else if (o[11:8] == 4'h0)   window_word = reg_word(o[7:1]);            // 0x0000-0x00FF
        else                        window_word = 16'h0000;
    endfunction

    // the console: from its pins, no clock (the rings' RAM read a clock after the address)
    assign area_rd = on_r & addr[21:16] == 6'h3E & !ce_lo_n & !oe_n;
    always_comb q = window_word(addr[15:0], trail_cq, post_cq);

    // the MCU: its byte, high byte first
    wire [15:0] pw = window_word({4'd0, pa[11:0]}, trail_pq, post_pq);
    always @(posedge clk) pi_q <= pa[0] ? pw[7:0] : pw[15:8];

endmodule

// a block RAM: one write port, one read port. Quartus's simple-dual-port template (the read address registered,
// the read from it), and ramstyle "M9K" so it is never built from logic cells: the first build (11 Nov 2026) made
// three of the four from registers (13,824 registers, 115 % of the chip)
module ordbg_ram #(parameter AW = 7) (
    input             clk,
    input             we,
    input  [AW-1:0]   wa,
    input  [63:0]     wd,
    input  [AW-1:0]   ra,
    output [63:0]     rq
);
    (* ramstyle = "M9K, no_rw_check" *) reg [63:0] mem [0:(1 << AW) - 1];
    reg [AW-1:0] ra_q;
    always @(posedge clk) begin
        if (we) mem[wa] <= wd;
        ra_q <= ra;
    end
    assign rq = mem[ra_q];
endmodule
