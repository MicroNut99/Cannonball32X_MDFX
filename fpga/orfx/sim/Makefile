# Verilator bench of the renderer core against the C model.
#   make            build obj/Vorfx_core
#   make run        the stream in $(DATA) (port/orfx/fx_host OUTRUN.PAK <frames> $(DATA)), the data taken at 13, 15 and 16 clocks of a 17-clock read
DATA ?= /tmp/orfx_data
FRAMES ?= 120
obj/Vorfx_core: ../rtl/orfx_core.sv ../rtl/orfx_snd.sv ../model/orfx_snd.c tb_orfx.cpp ../model/orfx.c ../model/orfx.h
	verilator --cc --exe --build -O3 --public-flat-rw -j 8 --Mdir obj --top-module orfx_core -Wno-fatal -Wno-WIDTH \
	  -CFLAGS "-O2" ../rtl/orfx_core.sv ../rtl/orfx_snd.sv tb_orfx.cpp ../model/orfx.c ../model/orfx_snd.c > obj_build.log 2>&1 || (tail -30 obj_build.log; false)
run: obj/Vorfx_core
	for s in 13 15 16; do ./obj/Vorfx_core $(DATA) $(FRAMES) $$s $$s | tail -3; done
.PHONY: run
