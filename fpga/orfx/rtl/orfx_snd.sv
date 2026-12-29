// orfx_snd.sv - kit 15: OutRun's FM effects from the second PSRAM, four voices, 16-bit stereo, a frame a `tick` (44,100 Hz).
// The definition is model/orfx_snd.c: every sample the same (sim/tb_orfx_snd.cpp). One command or one tick at a time;
// its words come through orfx_core's PSRAM channel, after the renderer's own (req is held until vld).
//
// Kit 16: every element of the voices' registers is written whole and cleared by reset, and none may become a RAM. Kit 15 on the
// console (29 Dec 2026) played the graphics: it wrote v_at's upper 7 bits and lower 16 in two goes; Quartus took v_at for a
// RAM, gave it up for its size, and the second write cleared the upper bits (FINDINGS "Kit 15 on the console").
// MIT licence. OutRun CD32X, 2026.

module orfx_snd (
    input             clk,
    input             rst,          // the core off: silence
    input             tick,         // a clock: the next frame
    input             cmd,          // a clock: a command
    input       [7:0] cmd_c,        // {volume, effect}
    output reg        req,          // a word of the PSRAM at a, until vld
    output reg [22:0] a,
    input             vld,
    input      [15:0] d,
    output     [15:0] stat,
    output reg signed [15:0] snd_l,
    output reg signed [15:0] snd_r
);
    (* ramstyle = "logic" *) reg  [22:0] v_at [0:3];
    (* ramstyle = "logic" *) reg  [17:0] v_left [0:3];
    (* ramstyle = "logic" *) reg  [4:0]  v_vol [0:3];
    reg  [6:0]  t_hi;                                           // the table's words, until the effect's entry is whole
    reg  [15:0] t_lo;
    reg  [1:0]  t_fr;
    reg  [1:0]  nv, v, nw;
    reg  [7:0]  n_cmd;
    (* ramstyle = "logic" *) reg  [7:0]  cq [0:3];                                       // commands waiting (the game sends at most a few a frame)
    reg  [2:0]  cq_w, cq_r;
    reg         t_due;
    reg  [3:0]  on;
    assign stat = {4'hB, on, n_cmd};                            // (kit 15: 4'hA)
    localparam S_IDLE = 3'd0, S_TAB = 3'd1, S_V = 3'd2, S_L = 3'd3, S_R = 3'd4, S_M = 3'd5, S_ADD = 3'd6, S_OUT = 3'd7;
    reg  [2:0]  st;
    reg         side;
    reg  signed [15:0] sm;
    reg  signed [21:0] pr;
    reg  signed [23:0] al, ar;
    wire [7:0]  c = cq[cq_r[1:0]];
    wire signed [19:0] ol = al[23:4], orr = ar[23:4];
    function signed [15:0] sat(input signed [19:0] x);
        sat = x > 20'sd32767 ? 16'h7FFF : x < -20'sd32768 ? 16'h8000 : x[15:0];
    endfunction
    integer i;
    always @(posedge clk)
        if (rst) begin
            st <= S_IDLE; req <= 1'b0; t_due <= 1'b0; cq_w <= 3'd0; cq_r <= 3'd0; nv <= 2'd0; n_cmd <= 8'd0; on <= 4'd0;
            snd_l <= 16'd0; snd_r <= 16'd0;
            t_hi <= 7'd0; t_lo <= 16'd0; t_fr <= 2'd0; nw <= 2'd0; v <= 2'd0;
            for (i = 0; i < 4; i = i + 1) begin v_left[i] <= 18'd0; v_at[i] <= 23'd0; v_vol[i] <= 5'd0; cq[i] <= 8'd0; end
        end else begin
            if (tick) t_due <= 1'b1;
            if (cmd & cq_w - cq_r != 3'd4) begin cq[cq_w[1:0]] <= cmd_c; cq_w <= cq_w + 3'd1; end
            for (i = 0; i < 4; i = i + 1) on[i] <= v_left[i] != 18'd0;
            case (st)
                S_IDLE:
                    if (t_due) begin t_due <= 1'b0; v <= 2'd0; al <= 24'd0; ar <= 24'd0; st <= S_V; end
                    else if (cq_w != cq_r) begin
                        n_cmd <= n_cmd + 8'd1;
                        if (c[2:0] == 3'd0) cq_r <= cq_r + 3'd1;
                        else if (c[2:0] == 3'd7) begin
                            cq_r <= cq_r + 3'd1;
                            for (i = 0; i < 4; i = i + 1) v_left[i] <= 18'd0;
                        end else begin req <= 1'b1; a <= {17'h05400, c[2:0], 3'd0}; nw <= 2'd0; st <= S_TAB; end
                    end
                S_TAB:                                          // the effect's four words: its place, its frames
                    if (vld) begin
                        case (nw)
                            2'd0: t_hi <= d[6:0];
                            2'd1: t_lo <= {d[15:2], 2'b00};
                            2'd2: t_fr <= d[1:0];
                            default: ;
                        endcase
                        a <= a + 23'd2; nw <= nw + 2'd1;
                        if (nw == 2'd3) begin
                            req <= 1'b0; v_at[nv] <= {t_hi, t_lo}; v_left[nv] <= {t_fr, d}; v_vol[nv] <= c[7:3]; nv <= nv + 2'd1; cq_r <= cq_r + 3'd1; st <= S_IDLE;
                        end
                    end
                S_V:
                    if (v_left[v] != 18'd0) begin req <= 1'b1; a <= v_at[v]; side <= 1'b0; st <= S_L; end
                    else if (v == 2'd3) st <= S_OUT;
                    else v <= v + 2'd1;
                S_L, S_R: if (vld) begin req <= 1'b0; sm <= $signed(d); st <= S_M; end
                S_M: begin pr <= sm * $signed({1'b0, v_vol[v]}); st <= S_ADD; end
                S_ADD: begin
                    if (!side) begin al <= al + pr; req <= 1'b1; a <= {v_at[v][22:2], 2'b10}; side <= 1'b1; st <= S_R; end
                    else begin
                        ar <= ar + pr; v_at[v] <= v_at[v] + 23'd4; v_left[v] <= v_left[v] - 18'd1;
                        if (v == 2'd3) st <= S_OUT; else begin v <= v + 2'd1; st <= S_V; end
                    end
                end
                S_OUT: begin snd_l <= sat(ol); snd_r <= sat(orr); st <= S_IDLE; end
            endcase
        end
endmodule
