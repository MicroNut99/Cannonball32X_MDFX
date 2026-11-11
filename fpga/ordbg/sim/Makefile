# sim/Makefile - ordbg_core through the console's pins (Verilator 5)
#   make && ./obj_dir/Vordbg_core [seed]        make run   (seeds 1-8, sample at 60 and 80 ns)
VFLAGS = -Wno-fatal -Wno-WIDTH -Wno-DECLFILENAME -Wno-UNUSED -GCLK_HZ=50000 -GSTALL_MS=20
all: obj_dir/Vordbg_core
obj_dir/Vordbg_core: ../rtl/ordbg_core.sv tb_ordbg.cpp
	verilator --cc --exe --build -O2 $(VFLAGS) --top-module ordbg_core ../rtl/ordbg_core.sv tb_ordbg.cpp -o Vordbg_core > build.log
run: all
	@for s in 1 2 3 4 5 6 7 8; do for c in 2 3 4; do ./obj_dir/Vordbg_core $$s $$c | tail -1; done; done
clean:
	rm -rf obj_dir build.log
