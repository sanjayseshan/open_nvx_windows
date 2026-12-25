.DEFAULT_GOAL := all

CC32 = i686-w64-mingw32-gcc
LD32 = i686-w64-mingw32-ld
DLLTOOL32 = i686-w64-mingw32-dlltool
WINDRES32 = i686-w64-mingw32-windres
PYTHON ?= python3
NT31_DIR = vendor/winvbe_nt
OUT_DIR = build
DIST_DIR = ../dist_nt31
NVX_OUT_DIR = $(OUT_DIR)/nvx/openrm
KFLAGS = -O2 -fno-common -fno-zero-initialized-in-bss -ffreestanding \
	-fno-stack-protector -fno-asynchronous-unwind-tables -fno-unwind-tables \
	-mno-sse -mno-mmx -mno-stack-arg-probe -fno-builtin -Wall \
	-Wno-unused-function -Wno-pointer-sign
X86FLAGS = -D_X86_=1 -march=i386 -mtune=i686

all: $(OUT_DIR)/WINVBE.SYS $(OUT_DIR)/WINVBE.DLL

$(OUT_DIR):
	mkdir -p $(OUT_DIR)/obj/stub $(OUT_DIR)/obj/lib

$(OUT_DIR)/nvx_nt31_timing_shim.o: nvx_nt31_shim.c ../src_driver/miniport.h | $(OUT_DIR)
	$(CC32) -Wall -Wextra -O2 -m32 -fno-builtin -fno-stack-protector \
		-D_X86_=1 -DNVX_NT31=1 -I../src_driver -c $< -o $@

$(OUT_DIR)/nvx_nt4_shim_nt31.o: ../src_nt4/nvx_nt4_shim.c nvx_nt31_shim.c | $(OUT_DIR)
	$(CC32) -Wall -Wextra -O2 -m32 -fno-builtin -fno-stack-protector \
		-DKeGetCurrentIrql=NvxNt31GetCurrentIrql \
		-DExAllocatePoolWithTag=NvxNt31AllocatePoolWithTag \
		-DKeClearEvent=NvxNt31ClearEvent \
		-DKfAcquireSpinLock=NvxNt31KfAcquireSpinLock \
		-DKfReleaseSpinLock=NvxNt31KfReleaseSpinLock \
		-DPsGetCurrentProcessId=NvxNt31GetCurrentProcessId \
		-DPsGetCurrentThreadId=NvxNt31GetCurrentThreadId \
		-DPsGetVersion=NvxNt31GetVersion \
		-DObfReferenceObject=NvxNt31ReferenceObject \
		-DObfDereferenceObject=NvxNt31DereferenceObject \
		-DKeQueryPerformanceCounter=NvxNt31QueryPerformanceCounter \
		-DKeQuerySystemTime=NvxNt31QuerySystemTime -c $< -o $@

$(OUT_DIR)/libnt31.a: ntoskrnl_nt31.def | $(OUT_DIR)
	$(DLLTOOL32) -k -d $< -l $@

nvx-shim: $(OUT_DIR)/nvx_nt31_timing_shim.o $(OUT_DIR)/nvx_nt4_shim_nt31.o $(OUT_DIR)/libnt31.a

$(OUT_DIR)/obj/i386.x: | $(OUT_DIR)
	$(PYTHON) tools/mkld.py $(LD32) $@

$(OUT_DIR)/obj/lib/libwinsrv.a: $(NT31_DIR)/nt/lib/winsrv31.def | $(OUT_DIR)
	$(DLLTOOL32) -k -d $< -l $@

$(OUT_DIR)/obj/disp3.o: $(NT31_DIR)/nt/disp/winvbe.c $(NT31_DIR)/nt/disp/glnt.c \
	$(NT31_DIR)/gl/wvbpf.h | $(OUT_DIR)
	: > $(OUT_DIR)/obj/stub/d3dnthal.h
	cp $(NT31_DIR)/nt/common/ddrawint.h $(NT31_DIR)/nt/common/dvp.h $(OUT_DIR)/obj/stub/
	$(CC32) $(KFLAGS) $(X86FLAGS) -DNT3X -DNT31_NO_OPENGL -I$(OUT_DIR)/obj/stub \
		-c $(NT31_DIR)/nt/disp/winvbe.c -o $@

$(OUT_DIR)/nt3-res/nt3.rc: $(NT31_DIR)/nt/disp/winvbe3.rc | $(OUT_DIR)
	$(PYTHON) $(NT31_DIR)/tools/mkres.py $(OUT_DIR)/res
	$(PYTHON) $(NT31_DIR)/tools/stockres.py nt3 missing $(OUT_DIR)/res $(OUT_DIR)/nt3-res

$(OUT_DIR)/obj/disp3rc.o: $(NT31_DIR)/nt/disp/winvbe3.rc $(OUT_DIR)/nt3-res/nt3.rc | $(OUT_DIR)
	$(WINDRES32) -I$(OUT_DIR)/nt3-res -i $< -o $@

$(OUT_DIR)/WINVBE.DLL: $(OUT_DIR)/obj/i386.x $(OUT_DIR)/obj/lib/libwinsrv.a \
	$(OUT_DIR)/obj/disp3.o $(OUT_DIR)/obj/disp3rc.o
	$(LD32) -T $(OUT_DIR)/obj/i386.x --subsystem native \
		-e _DrvEnableDriver@12 -shared --image-base 0x6F000000 \
		--file-alignment 0x200 --section-alignment 0x1000 \
		--major-os-version 1 --minor-os-version 0 \
		--major-subsystem-version 1 --minor-subsystem-version 0 --kill-at \
		$(OUT_DIR)/obj/disp3.o $(OUT_DIR)/obj/disp3rc.o \
		-L$(OUT_DIR)/obj/lib -lwinsrv -lkernel32 -o $@
	$(PYTHON) tools/pefix_nt31.py $@ noentry

$(OUT_DIR)/obj/mini.o: $(NT31_DIR)/nt/mini/winvbe.c $(NT31_DIR)/nt/mini/emu10.c \
	$(NT31_DIR)/nt/mini/emu10.h | $(OUT_DIR)
	$(CC32) $(KFLAGS) $(X86FLAGS) -I$(OUT_DIR)/obj/stub \
		-c $(NT31_DIR)/nt/mini/winvbe.c -o $@

$(OUT_DIR)/obj/i915core.o: $(NT31_DIR)/patch/i915core.c | $(OUT_DIR)
	$(CC32) $(KFLAGS) $(X86FLAGS) -c $< -o $@

$(OUT_DIR)/obj/emu10.o: $(NT31_DIR)/nt/mini/emu10.c | $(OUT_DIR)
	$(CC32) $(KFLAGS) $(X86FLAGS) -DWINVBE \
		-I$(NT31_DIR)/nt/mini/x86emu/kinc \
		-I$(NT31_DIR)/nt/mini/x86emu/include -c $< -o $@

$(OUT_DIR)/obj/emu_%.o: $(NT31_DIR)/nt/mini/x86emu/%.c | $(OUT_DIR)
	$(CC32) $(KFLAGS) $(X86FLAGS) -DWINVBE \
		-I$(NT31_DIR)/nt/mini/x86emu/kinc \
		-I$(NT31_DIR)/nt/mini/x86emu/include -c $< -o $@

$(OUT_DIR)/obj/minirc.o: $(NT31_DIR)/nt/mini/winvbe.rc | $(OUT_DIR)
	$(WINDRES32) $< -o $@

$(OUT_DIR)/WINVBE.SYS: $(OUT_DIR)/obj/i386.x $(OUT_DIR)/obj/mini.o \
	$(OUT_DIR)/obj/i915core.o $(OUT_DIR)/obj/emu10.o \
	$(OUT_DIR)/obj/emu_api.o $(OUT_DIR)/obj/emu_decode.o $(OUT_DIR)/obj/emu_mem.o \
	$(OUT_DIR)/obj/emu_ops.o $(OUT_DIR)/obj/emu_ops2.o $(OUT_DIR)/obj/emu_prim_ops.o \
	$(OUT_DIR)/obj/minirc.o
	$(LD32) -T $(OUT_DIR)/obj/i386.x --subsystem native -e _DriverEntry@8 \
		-shared --exclude-all-symbols --image-base 0x10000 --file-alignment 0x200 \
		--section-alignment 0x200 --major-os-version 1 --minor-os-version 0 \
		--major-subsystem-version 1 --minor-subsystem-version 0 \
		$(filter %.o,$^) $(shell $(CC32) -print-libgcc-file-name) \
		-L/usr/i686-w64-mingw32/lib -lvideoprt -lntoskrnl -o $@
	$(PYTHON) tools/pefix_nt31.py $@ nonpaged
	$(PYTHON) tools/chkimp.py $@

dist: all
	rm -rf $(DIST_DIR)
	mkdir -p $(DIST_DIR)
	cp -f $(OUT_DIR)/WINVBE.SYS $(DIST_DIR)/WINVBE.SYS
	cp -f $(OUT_DIR)/WINVBE.DLL $(DIST_DIR)/WINVBE.DLL
	$(PYTHON) tools/nt31_inf.py vendor/winvbe_nt3x_dist/OEMSETUP.INF $(DIST_DIR)/OEMSETUP.INF
	cp -f vendor/WINVBE_LICENSE $(DIST_DIR)/LICENSE
	cp -f README.md $(DIST_DIR)/README.txt
	cp -a vendor/winvbe_nt $(DIST_DIR)/SOURCE
	cp -a tools $(DIST_DIR)/BUILD-TOOLS
	cp -f Makefile $(DIST_DIR)/BUILD-MAKEFILE
	printf 'WINVBE 1.3, ages2001, commit aca0a2c602f393c73e80c328ceea1a1f67ceda41\nNT 3.1 native VBE miniport and CSRSS display driver.\nBuilt locally from the included GPL-3.0 source.\n' > $(DIST_DIR)/BUILD-INFO.txt

# Experimental NVX miniport build. Its CSRSS DDI is the NT3X WINVBE display
# driver; the NVX miniport uses the same VideoPortInt10/VBE framebuffer path.
.PHONY: nvx dist-nvx
nvx:
	$(MAKE) -C ../src_driver openrm-nt31-nvx-driver \
		OPENRM_NT31_NVX_OUT="$(abspath $(NVX_OUT_DIR))"

dist-nvx: dist nvx
	mkdir -p $(DIST_DIR)/NVX
	$(PYTHON) tools/nt31_nvxpkg.py $(DIST_DIR)/OEMSETUP.INF $(DIST_DIR)/NVX/OEMSETUP.INF
	cp -f $(NVX_OUT_DIR)/nvxmp-openrm32.sys $(DIST_DIR)/NVX/WINVBE.SYS
	cp -f $(OUT_DIR)/WINVBE.DLL $(DIST_DIR)/NVX/WINVBE.DLL
	cp -f ../dist_full/gsp_ga10x.bin $(DIST_DIR)/NVX/GSP_GA10X.BIN
	cp -f ../dist_full/gsp_tu10x.bin $(DIST_DIR)/NVX/GSP_TU10X.BIN
	cp -f ../dist_full/ucodes_ga10x.bin $(DIST_DIR)/NVX/UC_GA10X.BIN
	cp -f ../dist_full/ucodes_tu10x.bin $(DIST_DIR)/NVX/UC_TU10X.BIN
	cp -f vendor/WINVBE_LICENSE $(DIST_DIR)/NVX/LICENSE
	printf 'Experimental NVX NT 3.1 miniport using the WINVBE NT3X display DDI.\nOffers VBE 8/15/16/24/32-bpp modes; 8-bpp palettes use VBE 4F09. Scans NVIDIA display functions and matches the VBE linear framebuffer to the active NVIDIA BAR1. Reads existing PCI BAR bases without resizing them. The approximately 10 MiB miniport PE loads matching Turing or Ampere GSP firmware from the installed GSP_*.BIN and UC_*.BIN files, then attempts OpenRM attach after VBE selects the active adapter. VBE remains the scanout fallback when OpenRM attach fails.\nNT 3.1 imports were audited; OpenRM runtime attach is experimental. Install this folder using NT Setup Display > Other to try the NVX shim miniport.\n' > $(DIST_DIR)/NVX/README.txt
	printf 'Experimental NVX VBE/OpenRM miniport is included under NVX/; OpenRM attach is attempted after NT 3.1 VBE adapter selection, runtime is experimental.\n' >> $(DIST_DIR)/BUILD-INFO.txt

clean:
	rm -rf $(OUT_DIR) $(DIST_DIR)

.PHONY: all dist clean nvx-shim
