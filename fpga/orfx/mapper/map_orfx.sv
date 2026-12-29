// map_orfx.sv - OutRun CD32X's renderer core: krikzz's SSF mapper (map_ssf.sv, unchanged), the debug recorder
// (fpga/ordbg/rtl/ordbg_core.sv) and the renderer (fpga/orfx/rtl/orfx_core.sv) beside it.
//
// map_ssf runs as always (the .bat copies krikzz's own file in). This module only takes over:
//   - the console's reads of cart 0x3E0000-0x3EFFFF (the recorder, once its key was read) and of 0x380000-0x3DFFFF
//     (the renderer, once its key was read: its commands, the picture, its colours and status - every answer from
//     the renderer's one register, orfx_core.sv "the console's answer");
//   - the SRAM (map_ssf never uses it) and the second PSRAM (banks 16-30, which OutRun never maps): the renderer's
//     alone while it is on, their pins from its registers (kit 12: nothing asynchronous at a memory's pins);
//   - the MCU's bytes of the mapper (mout.pi_di; edlink memrd --addr 0x1830000): the recorder's.
// Off (power-on, the menu's reset, a console reset, until a key) every console output is map_ssf's, and the
// memories are map_ssf's. The banks and the W bit are shadowed from the same register writes map_ssf takes
// (Rayman CD32X's map_rayfx.sv does the same), so map_ssf.sv stays krikzz's byte for byte.
//
// MIT licence (as krikzz's mega-ed-pub, beside which it sits). OutRun CD32X, 2026. See fpga/orfx/README.md.

module map_orfx(

    input  MapIn mai,
    output MapOut mout
);

    wire clk = mai.clk;
    CpuBus cpu;
    assign cpu = mai.cpu;
    SSTBus sst;
    assign sst = mai.sst;

    MapOut mout_ssf;
    map_ssf ssf_inst(mai, mout_ssf);

//************************************************************************************* the banks, as map_ssf has them
    reg [4:0] bank[8];
    reg       wr_on;
    wire ssf_regs_ce = !cpu.tim & {cpu.addr[7:4], 4'd0} == 8'hF0;
    wire ssf_regs_we;
    sync_edge sync_inst(.clk(clk), .ce(ssf_regs_ce & !cpu.we_lo), .sync(ssf_regs_we));

    always @(posedge clk)
    if (mai.map_rst) begin
        bank[0] <= 0; bank[1] <= 1; bank[2] <= 2; bank[3] <= 3;
        bank[4] <= 4; bank[5] <= 5; bank[6] <= 6; bank[7] <= 7;
        wr_on <= 1'b0;
    end else if (sst.act) begin
        if (sst.we_map & sst.addr < 8) bank[sst.addr[2:0]] <= sst.dato;
        if (sst.we_map & sst.addr == 8) wr_on <= sst.dato[2];
    end else if (ssf_regs_we) begin
        if (cpu.addr[3:0] == 0 & cpu.data[15]) begin bank[0][4:0] <= cpu.data[4:0]; wr_on <= cpu.data[13]; end
        if (cpu.addr[3:0] != 0) bank[cpu.addr[3:1]][4:0] <= cpu.data[4:0];
    end
    wire [39:0] banks = {bank[7], bank[6], bank[5], bank[4], bank[3], bank[2], bank[1], bank[0]};

//************************************************************************************* the recorder
    wire [255:0] fx_dbg;                    // the renderer's 16 state words, for the MCU (registers 80-95)
    wire        dbg_on, dbg_rd;
    wire [15:0] dbg_q;
    wire [7:0]  dbg_pi;
    ordbg_core dbg(
        .clk(clk),
        .rst(mai.map_rst | mai.sys_rst),
        .map_rst(mai.map_rst),
        .sys_rst(mai.sys_rst),
        .addr(cpu.addr),
        .ce_lo_n(cpu.ce_lo),
        .oe_n(cpu.oe),
        .we_lo_n(cpu.we_lo),
        .we_hi_n(cpu.we_hi),
        .data(cpu.data),
        .banks(banks),
        .regs_we(ssf_regs_we),
        .regs_a(cpu.addr[3:0]),
        .wr_on(wr_on),
        .on(dbg_on),
        .area_rd(dbg_rd),
        .q(dbg_q),
        .fx_dbg(fx_dbg),
        .pi_addr(mai.pi.addr[15:0]),
        .pi_q(dbg_pi)
    );

//************************************************************************************* the renderer
    wire        fx_on, fx_rd;
    wire [22:0] fx_r_addr, fx_s_addr;
    wire [15:0] fx_q, fx_s_di;
    wire        fx_r_oe, fx_s_oe, fx_s_we_lo, fx_s_we_hi;
    wire [15:0] fx_frames, fx_time;
    wire        fx_busy;
    // kit 15: the FM effects, through the cart's sound at 44,100 Hz. With MD+ playing, krikzz's everdrive.sv took MD+'s
    // sound alone; ours (quartus/everdrive_mix.py: his file with one line changed) adds the mapper's to it
    DacBus dac;
    wire signed [15:0] snd_l, snd_r;
    dac_controller dac_inst(
        .clk(clk),
        .rst(mai.map_rst),
        .snd_on(fx_on),
        .rate(16'd44100),
        .snd_l(snd_l),
        .snd_r(snd_r),
        .dac(dac)
    );
    orfx_core fx(
        .clk(clk),
        .rst(mai.map_rst | mai.sys_rst),
        .addr(cpu.addr),
        .ce_lo_n(cpu.ce_lo),
        .oe_n(cpu.oe),
        .we_lo_n(cpu.we_lo),
        .we_hi_n(cpu.we_hi),
        .banks(banks),
        .on(fx_on),
        .area_rd(fx_rd),
        .q(fx_q),
        .r_addr(fx_r_addr),
        .r_oe(fx_r_oe),
        .rom1_do(mai.rom1_do),
        .s_addr(fx_s_addr),
        .s_di(fx_s_di),
        .s_oe(fx_s_oe),
        .s_we_lo(fx_s_we_lo),
        .s_we_hi(fx_s_we_hi),
        .sram_do(mai.sram_do),
        .snd_tick(dac.next_sample),
        .snd_l(snd_l),
        .snd_r(snd_r),
        .st_frames(fx_frames),
        .st_time(fx_time),
        .st_busy(fx_busy),
        .mcu_mem(mai.pi.map.ce_rom0 | mai.pi.map.ce_rom1 | mai.pi.map.ce_sram),   // (USB reads of memory: a fault)
        .dbg(fx_dbg)
    );

//************************************************************************************* the outputs
    always_comb begin
        mout = mout_ssf;
        mout.dac = dac;                         // the effects (silence while the renderer is off)
        mout.pi_di = dbg_pi;                    // the MCU's view (map_ssf leaves it unused)
        if (fx_on) begin                        // the renderer's memories: its registers at their pins, nothing else
            mout.rom1.addr  = fx_r_addr;
            mout.rom1.dati  = 16'h0000;
            mout.rom1.oe    = fx_r_oe;
            mout.rom1.we_lo = 1'b0;
            mout.rom1.we_hi = 1'b0;
            mout.sram.addr  = fx_s_addr;
            mout.sram.dati  = fx_s_di;
            mout.sram.oe    = fx_s_oe;
            mout.sram.we_lo = fx_s_we_lo;
            mout.sram.we_hi = fx_s_we_hi;
        end
        if (dbg_rd) begin                       // the recorder's window, once on
            mout.map_oe = 1'b1;
            mout.map_do = dbg_q;
        end
        if (fx_rd) begin                        // the renderer answers: its register (held 80 ns past any address
            mout.map_oe = 1'b1;                 // change; CE and OE gate it at once)
            mout.map_do = fx_q;
        end
    end

endmodule
