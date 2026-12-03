# UNDERTALE DOS port runtime
#   make sdl     -> ./ut_sdl   (Linux test build, SDL2)
#   make dos     -> ../out/UNDERTAL.EXE + ../out/SAVECONV.EXE (DJGPP cross build)
#   make dos-nofpu -> UTNOFPU.EXE for PCs without a math co-processor; make sdl-portable -> ./ut_sdl_pm, its
#   Linux reference; make sdl-check -> ./ut_sdl_chk, the self-checking build (all three: see below)

CORE = value.c data.c code.c vm.c bvars.c inst.c room.c step.c collide.c gfx.c draw.c inflate.c audio.c input.c \
       bi_core.c bi_game.c bi_draw.c bi_ds.c bi_file.c bi_sys.c main.c setup.c options.c prof.c win200.c ffast.c natives.c \
       natives2.c dfile.c natives3.c dr.c ega.c

DJGPP_DIR ?= ../tools/djgpp/djgpp
DJCC = $(DJGPP_DIR)/bin/i586-pc-msdosdjgpp-gcc
DJSTRIP = $(DJGPP_DIR)/bin/i586-pc-msdosdjgpp-strip
OUT ?= ../out_fast

CFLAGS_COMMON = -std=gnu99 -Wall -Wno-unused-function -Wno-empty-body

sdl: ut_sdl
ut_sdl: $(CORE) plat_sdl.c *.h bvars.def opcodes.h
	gcc $(CFLAGS_COMMON) -O2 -g $(shell pkg-config --cflags sdl2) -o $@ $(CORE) plat_sdl.c $(shell pkg-config --libs sdl2) -lm

#   make sdl-check -> ./ut_sdl_chk: every integer shortcut of the VM, builtins and engine also
# computes the floating point way and compares ("SELFCHECK:" lines on stderr when they differ)
sdl-check: $(CORE) plat_sdl.c *.h
	gcc $(CFLAGS_COMMON) -O2 -g -DUT_SELFCHECK $(shell pkg-config --cflags sdl2) -o ut_sdl_chk $(CORE) plat_sdl.c $(shell pkg-config --libs sdl2) -lm

sdl-debug: $(CORE) plat_sdl.c *.h
	gcc $(CFLAGS_COMMON) -O0 -g -fsanitize=address,undefined $(shell pkg-config --cflags sdl2) -o ut_sdl_dbg $(CORE) plat_sdl.c $(shell pkg-config --libs sdl2) -lm

dos: $(OUT)/UNDERTAL.EXE $(OUT)/SAVECONV.EXE
$(OUT)/UNDERTAL.EXE: $(CORE) plat_dos.c *.h bvars.def opcodes.h
	mkdir -p build
	PATH=$(DJGPP_DIR)/bin:$$PATH $(DJCC) $(CFLAGS_COMMON) -O2 -march=i386 -mtune=i386 -mstringop-strategy=rep_4byte \
	    -fno-math-errno -fno-trapping-math -fomit-frame-pointer -Wl,--wrap=malloc,--wrap=calloc,--wrap=realloc,--wrap=free -o build/ut.exe $(CORE) plat_dos.c -lm
	cp build/ut.exe build/ut_syms.exe
	PATH=$(DJGPP_DIR)/bin:$$PATH $(DJSTRIP) build/ut.exe
	# embed CWSDPMI so the game runs from any directory without CWSDPMI.EXE on the PATH
	cd build && $(abspath $(DJGPP_DIR))/i586-pc-msdosdjgpp/bin/exe2coff ut.exe
	cat ../tools/cwsdpmi/bin/CWSDSTUB.EXE build/ut > $(OUT)/UNDERTAL.EXE
	# DJGPP passes every DOS read through its real-memory transfer buffer, 16 KB by default: a 64 KB read was four
	# DOS calls.  63.5 KB (the most): large reads ~13% faster on the PCem rig (386DX-40, MS-DOS, tests/iobench.c)
	$(DJGPP_DIR)/i586-pc-msdosdjgpp/bin/stubedit $(OUT)/UNDERTAL.EXE bufsize=63k

$(OUT)/SAVECONV.EXE: saveconv.c savename.h
	mkdir -p build
	PATH=$(DJGPP_DIR)/bin:$$PATH $(DJCC) $(CFLAGS_COMMON) -O2 -march=i386 -mtune=i386 -o build/sc.exe saveconv.c
	PATH=$(DJGPP_DIR)/bin:$$PATH $(DJSTRIP) build/sc.exe
	cd build && $(abspath $(DJGPP_DIR))/i586-pc-msdosdjgpp/bin/exe2coff sc.exe
	cat ../tools/cwsdpmi/bin/CWSDSTUB.EXE build/sc > $(OUT)/SAVECONV.EXE

# ---- builds with the project's own math library and number formatting (pmath.c, pfmt.c: integer
# code, the same bits everywhere) in place of the C library's
PORTABLE = pmath.c pfmt.c
PFLAGS = -include portable.h -DUT_PORTABLE -ffp-contract=off

#   make sdl-portable -> ./ut_sdl_pm: the Linux build UTNOFPU.EXE is compared with, bit for bit
sdl-portable: ut_sdl_pm
ut_sdl_pm: $(CORE) $(PORTABLE) plat_sdl.c *.h bvars.def opcodes.h
	gcc $(CFLAGS_COMMON) -O2 -g $(PFLAGS) $(shell pkg-config --cflags sdl2) -o $@ $(CORE) $(PORTABLE) plat_sdl.c $(shell pkg-config --libs sdl2)

#   make dos-nofpu -> ../out/UTNOFPU.EXE: for PCs without a math co-processor (386SX/DX, 486SX).
# No 387 instruction is generated (-mno-80387), linked (softfp*, pmath, pfmt, nofpu_dos replace
# what DJGPP's libgcc, libm and libc would bring) or run; tests/nofpu/x87scan.sh checks that.
NF_SRC = $(CORE) $(PORTABLE) softfp.c nofpu_dos.c plat_dos.c
NF_OBJ = $(addprefix build/nf/,$(NF_SRC:.c=.o)) build/nf/softfp_386.o
# -mstringop-strategy=rep_4byte: with -mtune=i386 the compiler copies and fills memory a byte at a
# time (rep movsb / rep stosb: 4-5 clocks a byte on a 386, a cycle a byte in DOSBox); a cleared
# 320x240 frame alone was 9.6 ms on the 386DX-40 setting.  This makes them rep movsl / rep stosl.
NF_CFLAGS = $(CFLAGS_COMMON) -O2 -march=i386 -mtune=i386 -mstringop-strategy=rep_4byte -fomit-frame-pointer \
            -mpreferred-stack-boundary=2 -mno-80387 -mno-fp-ret-in-387 -fno-fast-math -DUT_NOFPU -DSOFTFP_ASM $(PFLAGS)
build/nf/%.o: %.c *.h bvars.def
	@mkdir -p build/nf
	PATH=$(DJGPP_DIR)/bin:$$PATH $(DJCC) $(NF_CFLAGS) -c -o $@ $<
build/nf/%.o: %.S
	@mkdir -p build/nf
	PATH=$(DJGPP_DIR)/bin:$$PATH $(DJCC) -c -o $@ $<
# the compiler's assembly output of every source file of UTNOFPU.EXE (for tests/nofpu/x87scan.sh)
build/nf/s/%.s: %.c *.h bvars.def
	@mkdir -p build/nf/s
	PATH=$(DJGPP_DIR)/bin:$$PATH $(DJCC) $(NF_CFLAGS) -S -o $@ $<
nofpu-asm: $(addprefix build/nf/s/,$(NF_SRC:.c=.s))
dos-nofpu: $(OUT)/UTNOFPU.EXE
$(OUT)/UTNOFPU.EXE: $(NF_OBJ)
	PATH=$(DJGPP_DIR)/bin:$$PATH $(DJCC) $(NF_CFLAGS) -Wl,--wrap=malloc,--wrap=calloc,--wrap=realloc,--wrap=free -Wl,-Map,build/nf/utnofpu.map -o build/nf/utnf.exe $(NF_OBJ)
	cp build/nf/utnf.exe build/nf/utnf_syms.exe
	PATH=$(DJGPP_DIR)/bin:$$PATH $(DJSTRIP) build/nf/utnf.exe
	cd build/nf && $(abspath $(DJGPP_DIR))/i586-pc-msdosdjgpp/bin/exe2coff utnf.exe
	cat ../tools/cwsdpmi/bin/CWSDSTUB.EXE build/nf/utnf > $(OUT)/UTNOFPU.EXE
	$(DJGPP_DIR)/i586-pc-msdosdjgpp/bin/stubedit $(OUT)/UTNOFPU.EXE bufsize=63k

clean:
	rm -rf ut_sdl ut_sdl_dbg ut_sdl_chk ut_sdl_pm build

.PHONY: sdl dos clean sdl-debug sdl-check sdl-portable dos-nofpu nofpu-asm
