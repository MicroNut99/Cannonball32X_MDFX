# Verilator bench of the renderer core against the C model.
#   make            build obj/Vorfx_core
#   make run        the stream in $(DATA) (port/orfx/fx_host OUTRUN.PAK <frames> $(DATA)), sampled at 2, 3, 4 clocks
DATA ?= /tmp/orfx_data
FRAMES ?= 120
obj/Vorfx_core: ../rtl/orfx_core.sv tb_orfx.cpp ../model/orfx.c ../model/orfx.h
	verilator --cc --exe --build -O3 --public-flat-rw -j 8 --Mdir obj --top-module orfx_core -Wno-fatal -Wno-WIDTH \
	  -CFLAGS "-O2" ../rtl/orfx_core.sv tb_orfx.cpp ../model/orfx.c > obj_build.log 2>&1 || (tail -30 obj_build.log; false)
run: obj/Vorfx_core
	for s in 2 3 4; do ./obj/Vorfx_core $(DATA) $(FRAMES) $$s $$s | tail -3; done
.PHONY: run
