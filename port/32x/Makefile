# Cannonball CD32X - the SH2 program (engine + port layer) -> Cannonball.32x
#   make            (toolchain from $GENDEV, else /opt/toolchains/sega)
ifdef GENDEV
ROOTDIR = $(GENDEV)
else
ROOTDIR = /opt/toolchains/sega
endif

TARGET = Cannonball
BUILD  = build
TOP    = ../..
SRC    = $(TOP)/cannonball/src/main

SHPREFIX = $(ROOTDIR)/sh-elf/bin/sh-elf-
SHCC  = $(SHPREFIX)gcc
SHXX  = $(SHPREFIX)g++
SHAS  = $(SHPREFIX)as
SHOBJC = $(SHPREFIX)objcopy
CC_VER := $(shell $(SHCC) -dumpversion)

LIBPATH = -L$(ROOTDIR)/sh-elf/lib -L$(ROOTDIR)/sh-elf/lib/gcc/sh-elf/$(CC_VER) -L$(ROOTDIR)/sh-elf/sh-elf/lib
INCPATH = -I. -I$(TOP)/port -I$(TOP)/port/include -I$(SRC) -I$(ROOTDIR)/sh-elf/include -I$(ROOTDIR)/sh-elf/sh-elf/include

SHCCFLAGS = -D__32X__ -DCD32X -m2 -mb -O2 -g -c -include stddef.h -std=gnu++11 \
            -fno-rtti -fno-exceptions -fno-threadsafe-statics -fno-use-cxa-atexit \
            -fomit-frame-pointer -frandom-seed=0 -w
# EDCD-1: the Mega EverDrive PRO build (edcd/build_edcd.sh): CB_EDCD=1 the packed launcher's pack, CB_ORDBG=1 the
# debug core (fpga/ordbg). Unset, the program is the same as before.
ifdef CB_EDCD
SHCCFLAGS += -DCB_EDCD=$(CB_EDCD)
endif
ifdef CB_ORDBG
SHCCFLAGS += -DCB_ORDBG=$(CB_ORDBG)
endif
ifdef CB_MUSIC
SHCCFLAGS += -DCB_MUSIC=$(CB_MUSIC)
endif
ifdef CB_SFX
SHCCFLAGS += -DCB_SFX=$(CB_SFX)
endif
ifdef CB_SAVE
SHCCFLAGS += -DCB_SAVE=$(CB_SAVE)
endif
ifdef CB_MENU
SHCCFLAGS += -DCB_MENU=$(CB_MENU)
endif
ifeq ($(CB_SDSAVE),1)
SHCCFLAGS += -DCB_SDSAVE=1
endif
ifeq ($(CB_PWM),1)
SHCCFLAGS += -DCB_PWM=1
PWM_FILES = pwm_sound.cpp $(SRC)/engine/audio/osound.cpp
endif
ifeq ($(CB_FX),1)
SHCCFLAGS += -DCB_FX=1
FX_FILES = $(TOP)/port/orfx/orfx_send.cpp
endif
SHLDFLAGS = -T $(ROOTDIR)/ldscripts/mars.ld -Wl,-Map=$(BUILD)/output.map -nostdlib
SHASFLAGS = --big
LIBS = $(LIBPATH) -lm -lc -lgcc -lgcc-Os-4-200 -lnosys

FILES_XX = $(wildcard $(SRC)/engine/*.cpp) $(SRC)/trackloader.cpp \
           $(SRC)/hwvideo/hwtiles.cpp $(SRC)/hwvideo/hwsprites.cpp $(SRC)/hwvideo/hwroad.cpp \
           $(TOP)/port/cb_core.cpp $(TOP)/port/link.cpp $(TOP)/port/video_cd32x.cpp $(TOP)/port/render_cd32x.cpp main_32x.cpp heap_32x.cpp \
           $(FX_FILES) $(PWM_FILES)

# crt0 first (ROM header at 0)
OBJS = $(BUILD)/crt0.o $(addprefix $(BUILD)/, $(notdir $(FILES_XX:%.cpp=%.o)))
vpath %.cpp $(SRC)/engine $(SRC)/engine/audio $(SRC) $(SRC)/hwvideo $(TOP)/port $(TOP)/port/orfx .

.PHONY: all clean
# CB-M1c: the start-up is OpenLara's, unchanged: crt0.s (byte for byte, it includes
# src-md/m68k.bin) and src-md/ (built here exactly as in OpenLara's Makefile).
all: $(BUILD) m68k.bin $(TARGET).32x

m68k.bin:
	make -C src-md

$(BUILD):
	@mkdir -p $@

$(TARGET).32x: $(TARGET).elf
	$(SHOBJC) -O binary $< temp.bin
	dd if=temp.bin of=$@ bs=1024K conv=sync
	rm -f temp.bin

$(TARGET).elf: $(OBJS)
	$(SHCC) $(SHLDFLAGS) $(OBJS) $(LIBS) -o $@

$(BUILD)/crt0.o: crt0.s
	$(SHAS) $(SHASFLAGS) -o $@ $<

$(BUILD)/main_32x.o: main_32x.cpp ordbg.h $(wildcard $(TOP)/port/orfx/*.hpp $(TOP)/fpga/orfx/model/orfx.h)
	$(SHXX) $(SHCCFLAGS) $(INCPATH) -o $@ $<

# V26: the engine's hot code runs from SDRAM, not from the cart (a cart word is 8 SH2 clocks, on the bus the slave's
# picture copy is using): these objects' .text goes into .data.fast, which crt0 copies to SDRAM with .data.
FASTOBJS ?= oroad ospritesfast
$(BUILD)/%.o: %.cpp
	$(SHXX) $(SHCCFLAGS) $(INCPATH) -o $@ $<
	@case " $(FASTOBJS) " in *" $(basename $(notdir $@)) "*) $(SHPREFIX)objcopy --rename-section .text=.data.fast $@ ;; esac

clean:
	make clean -C src-md
	rm -rf $(BUILD) $(TARGET).32x $(TARGET).elf
