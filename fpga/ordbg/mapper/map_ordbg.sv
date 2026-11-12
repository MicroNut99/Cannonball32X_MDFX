// map_ordbg.sv - OutRun CD32X's debug core: krikzz's SSF mapper (map_ssf.sv, unchanged) with a recorder beside it
//
// map_ssf runs as always (the .bat copies krikzz's own file in). This module only takes over:
//   - the console's reads of cart 0x3E0000-0x3EFFFF, once the key was read (ordbg_core.sv);
//   - the MCU's bytes of the mapper (mout.pi_di; edlink memrd --addr 0x1830000), which map_ssf does not use.
// It never drives a memory: the PSRAMs, the SRAM and the battery RAM stay map_ssf's at all times.
// Off (power-on, the menu's reset, a console reset, until the key) every console output is map_ssf's.
// The banks and the W bit are shadowed here from the same register writes map_ssf takes (Rayman CD32X's
// map_rayfx.sv does the same), so map_ssf.sv stays krikzz's byte for byte.
//
// MIT licence (as krikzz's mega-ed-pub, beside which it sits). OutRun CD32X, 2026. See fpga/ordbg/README.md.

module map_ordbg(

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

//************************************************************************************* the recorder
    wire        dbg_on, dbg_rd;
    wire [15:0] dbg_q;
    wire [7:0]  dbg_pi;

    ordbg_core core(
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
        .banks({bank[7], bank[6], bank[5], bank[4], bank[3], bank[2], bank[1], bank[0]}),
        .regs_we(ssf_regs_we),
        .regs_a(cpu.addr[3:0]),
        .wr_on(wr_on),
        .on(dbg_on),
        .area_rd(dbg_rd),
        .q(dbg_q),
        .fx_dbg(256'd0),
        .pi_addr(mai.pi.addr[15:0]),
        .pi_q(dbg_pi)
    );

//************************************************************************************* the outputs
    always_comb begin
        mout = mout_ssf;
        mout.pi_di = dbg_pi;                    // the MCU's view (map_ssf leaves it unused)
        if (dbg_rd) begin                       // the window, once on: the recorder answers
            mout.map_oe = 1;
            mout.map_do = dbg_q;
        end
    end

endmodule
