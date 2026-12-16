.DEFAULT_GOAL := all

CC64 = x86_64-w64-mingw32-gcc
CC32 = i686-w64-mingw32-gcc

CFLAGS_COMMON = -Wall -Wextra -O2 -Iinclude
CFLAGS_KMD = $(CFLAGS_COMMON) -nostdlib -fno-builtin -fno-stack-protector -Wno-multichar
CFLAGS_UMD = $(CFLAGS_COMMON) -shared

OUT_DIR = build
DIST_DIR = ../dist_wddm
DIST32_DIR = ../dist_wddm32

WDK_INC = -include include/wddm_sal.h -I../submodules/mesa9x/include/winddk -I/usr/x86_64-w64-mingw32/include/ddk -Ikmd
VIDPN_FLAGS = -O2 -Wall -Wno-unknown-pragmas -fno-builtin -fno-stack-protector

$(OUT_DIR)/vidpn64.o: kmd/nvx_wddm_vidpn.c kmd/nvx_wddm_vidpn.h | $(OUT_DIR)
	$(CC64) -c $(VIDPN_FLAGS) -D_AMD64_ $(WDK_INC) -o $@ kmd/nvx_wddm_vidpn.c

$(OUT_DIR)/caps64.o: kmd/nvx_wddm_caps.c | $(OUT_DIR)
	$(CC64) -c $(VIDPN_FLAGS) -D_AMD64_ -DDXGKDDI_INTERFACE_VERSION=0x1052 $(WDK_INC) -o $@ kmd/nvx_wddm_caps.c

$(OUT_DIR)/caps32.o: kmd/nvx_wddm_caps.c | $(OUT_DIR)
	$(CC32) -c $(VIDPN_FLAGS) -D_X86_ $(WDK_INC) -o $@ kmd/nvx_wddm_caps.c

$(OUT_DIR)/vidpn32.o: kmd/nvx_wddm_vidpn.c kmd/nvx_wddm_vidpn.h | $(OUT_DIR)
	$(CC32) -c $(VIDPN_FLAGS) -D_X86_ $(WDK_INC) -o $@ kmd/nvx_wddm_vidpn.c

all: $(OUT_DIR)/nvx_wddm64.sys $(OUT_DIR)/nvx_wddm32.sys $(OUT_DIR)/nvx_umd64.dll $(OUT_DIR)/nvx_umd32.dll

dist: all
	mkdir -p $(DIST_DIR)
	cp -f nvx_wddm.inf $(DIST_DIR)/
	cp -f $(OUT_DIR)/nvx_wddm64.sys $(OUT_DIR)/nvx_wddm32.sys $(OUT_DIR)/nvx_umd64.dll $(OUT_DIR)/nvx_umd32.dll $(DIST_DIR)/

dist32: $(OUT_DIR)/nvx_wddm32.sys $(OUT_DIR)/nvx_umd32.dll
	mkdir -p $(DIST32_DIR)
	cp -f nvx_wddm.inf $(DIST32_DIR)/
	cp -f $(OUT_DIR)/nvx_wddm32.sys $(OUT_DIR)/nvx_umd32.dll $(DIST32_DIR)/
	@if [ -f nvx_test.cer ]; then cp -f nvx_test.cer $(DIST32_DIR)/; fi

$(OUT_DIR):
	mkdir -p $(OUT_DIR)

$(OUT_DIR)/libdxgkrnl64.a: kmd/dxgkrnl.def | $(OUT_DIR)
	x86_64-w64-mingw32-dlltool -d kmd/dxgkrnl.def -l $@

$(OUT_DIR)/libdxgkrnl32.a: kmd/dxgkrnl32.def | $(OUT_DIR)
	i686-w64-mingw32-dlltool -d kmd/dxgkrnl32.def -l $@

$(OUT_DIR)/nvx_wddm64.sys: kmd/nvx_wddm_kmd.c kmd/dxgk_videoprt_shim.c include/wddm_shim_abi.h $(OUT_DIR)/vidpn64.o $(OUT_DIR)/caps64.o | $(OUT_DIR)
	$(CC64) $(CFLAGS_KMD) -m64 -shared -nostartfiles -Wl,--subsystem,native:6.0 -Wl,--image-base,0x10000 -Wl,--file-alignment,0x200 -Wl,--section-alignment,0x1000 -Wl,--entry,DriverEntry -Ikmd -o $@ kmd/nvx_wddm_kmd.c kmd/dxgk_videoprt_shim.c $(OUT_DIR)/vidpn64.o $(OUT_DIR)/caps64.o -lntoskrnl -lhal

$(OUT_DIR)/nvx_wddm32.sys: kmd/nvx_wddm_kmd.c kmd/dxgk_videoprt_shim.c include/wddm_shim_abi.h $(OUT_DIR)/vidpn32.o $(OUT_DIR)/caps32.o | $(OUT_DIR)
	$(CC32) $(CFLAGS_KMD) -m32 -shared -nostartfiles -Wl,--subsystem,native:6.0 -Wl,--image-base,0x10000 -Wl,--file-alignment,0x200 -Wl,--section-alignment,0x1000 -Wl,--entry,_DriverEntry@8 -Ikmd -o $@ kmd/nvx_wddm_kmd.c kmd/dxgk_videoprt_shim.c $(OUT_DIR)/vidpn32.o $(OUT_DIR)/caps32.o -lntoskrnl -lhal

$(OUT_DIR)/nvx_umd64.dll: umd/nvx_wddm_umd.c umd/wddm_nine_winsys.c include/wddm_shim_abi.h | $(OUT_DIR)
	$(CC64) $(CFLAGS_UMD) -m64 -o $@ umd/nvx_wddm_umd.c umd/wddm_nine_winsys.c

$(OUT_DIR)/nvx_umd32.dll: umd/nvx_wddm_umd.c umd/wddm_nine_winsys.c include/wddm_shim_abi.h | $(OUT_DIR)
	$(CC32) $(CFLAGS_UMD) -m32 -Wl,--kill-at -o $@ umd/nvx_wddm_umd.c umd/wddm_nine_winsys.c

clean:
	rm -rf $(OUT_DIR)

.PHONY: all dist dist32 clean

# ---- OpenRM-hosted KMD (x64): the XP/OpenRM miniport linked in via the VideoPort shim ----
HOST_OUT ?= /tmp/nvx-openrm-wddm-hosted
$(OUT_DIR)/kmd64.o: kmd/nvx_wddm_kmd.c include/wddm_shim_abi.h | $(OUT_DIR)
	$(CC64) -c $(CFLAGS_KMD) -m64 -Ikmd -o $@ kmd/nvx_wddm_kmd.c
$(OUT_DIR)/vpshim64.o: kmd/dxgk_videoprt_shim.c | $(OUT_DIR)
	$(CC64) -c $(CFLAGS_KMD) -m64 -Ikmd -o $@ kmd/dxgk_videoprt_shim.c

.PHONY: hosted64
hosted64: $(OUT_DIR)/kmd64.o $(OUT_DIR)/vpshim64.o $(OUT_DIR)/vidpn64.o $(OUT_DIR)/caps64.o
	$(MAKE) -C ../src_driver libvideoprt.a
	cd ../src_driver && NVX_WDDM_HOST=1 NVX_OPENRM_ARCHES=x64 \
	NVX_EXTRA_LINK_OBJECTS="$(abspath $(OUT_DIR)/kmd64.o) $(abspath $(OUT_DIR)/vpshim64.o) $(abspath $(OUT_DIR)/vidpn64.o) $(abspath $(OUT_DIR)/caps64.o)" \
	NVX_OPENRM_INCLUDE_UNIX_OS=1 NVX_OPENRM_INCLUDE_OSINIT=1 NVX_OPENRM_INIT_SUPPORT=1 \
	NVX_OPENRM_BUILD_FULL_DRIVER=1 NVX_OPENRM_RELINK=0 NVX_OPENRM_KEEP_OUTPUT=1 \
	NVX_OPENRM_OUTPUT_DIR=$(HOST_OUT) ./tools/compile_openrm_manifest.sh
