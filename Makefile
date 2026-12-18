# DOOM for Virtual Boy. V810 = toolchain prefix (default: v810-gcc in PATH)
V810 ?= v810-
CC = $(V810)gcc
AS = $(V810)as
LD = $(V810)gcc
OBJCOPY = $(V810)objcopy

ENGINE_SRCS := $(wildcard engine/*.c)
VB_SRCS := vb/vbsys.c vb/vbdraw.c vb/vbstubs.c vb/vbsave.c vb/vbhal.c vb/vbcoltab.c vb/vbsound.c vb/vbnet.c
DEFS = -DMARS -DVIRTUALBOY -DDISABLE_CDFS $(EXTRA)
INCS = -Ivb -Iengine
OPT ?= -O2
CFLAGS = -std=gnu11 $(OPT) -w -fno-delete-null-pointer-checks $(DEFS) $(INCS) -ffunction-sections -fdata-sections
# code that runs rarely (menus, intermission, finale, map info): smaller
# rather than faster
COLD_SRCS := engine/m_main.c engine/o_main.c engine/in_main.c engine/f_main.c engine/d_mapinfo.c
$(patsubst %.c,build/vb/%.o,$(COLD_SRCS)): OPT = -Os

WAD := build/vbdoom.wad
ROMSIZE ?= 0x200000

OBJS := $(patsubst %.c,build/vb/%.o,$(ENGINE_SRCS) $(VB_SRCS)) build/vb/crt0.o build/vb/wad.o

all: build/vbdoom.vb

# rebuild everything when EXTRA or ROMSIZE changes
FLAGHASH := $(shell echo "$(EXTRA) $(ROMSIZE)" | md5sum | cut -c1-8)
FLAGSTAMP := build/vb/flags.$(FLAGHASH)
HOSTSTAMP := build/host/flags.$(FLAGHASH)
$(FLAGSTAMP) $(HOSTSTAMP):
	@mkdir -p $(dir $@)
	@rm -f $(dir $@)flags.*
	@touch $@

build/vb/%.o: %.c $(FLAGSTAMP)
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -MMD -c $< -o $@

build/vb/crt0.o: vb/crt0.s
	@mkdir -p $(dir $@)
	$(AS) $< -o $@

build/vb/wad.o: vb/wad.s $(WAD)
	@mkdir -p $(dir $@)
	$(AS) -I build $< -o $@

build/vbdoom.elf: $(OBJS) vb/vb.ld $(FLAGSTAMP)
	$(LD) -nostartfiles -T vb/vb.ld -Wl,--defsym=ROMSIZE=$(ROMSIZE) $(foreach v,$(filter L_%,$(.VARIABLES)),-Wl,--defsym=$(v)=$($(v))) -Wl,--gc-sections -Wl,-Map=build/vbdoom.map $(OBJS) -lgcc -lc -lgcc -o $@

build/vbdoom.vb: build/vbdoom.elf
	$(OBJCOPY) -O binary --gap-fill 0xff $< $@
	@ls -la $@

# the ZX0 packer the WAD builder uses (tools/salvador)
SALVADOR_SRCS := $(wildcard tools/salvador/src/*.c tools/salvador/src/libdivsufsort/lib/*.c)
salvador: build/salvador
build/salvador: $(SALVADOR_SRCS)
	@mkdir -p build
	gcc -O3 -Itools/salvador/src/libdivsufsort/include -Itools/salvador/src $(SALVADOR_SRCS) -o $@

# host test build (32-bit x86)
HOST_OBJS := $(patsubst %.c,build/host/%.o,$(ENGINE_SRCS) vb/vbsys.c vb/vbdraw.c vb/vbstubs.c vb/vbsave.c vb/vbsound.c vb/vbnet.c host/hostmain.c)
build/host/%.o: %.c $(HOSTSTAMP)
	@mkdir -p $(dir $@)
	gcc -m32 -g -O1 -MMD -std=gnu11 -w $(DEFS) -DVBHOST $(INCS) -c $< -o $@
build/hostdoom: $(HOST_OBJS)
	gcc -m32 -g $(HOST_OBJS) -o $@

host: build/hostdoom

clean:
	rm -rf build/vb build/host build/vbdoom.elf build/vbdoom.vb build/hostdoom
-include $(shell find build -name "*.d" 2>/dev/null)
