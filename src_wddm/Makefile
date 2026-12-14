.DEFAULT_GOAL := all

CC64 = x86_64-w64-mingw32-gcc
CC32 = i686-w64-mingw32-gcc

CFLAGS_COMMON = -Wall -Wextra -O2 -Iinclude
CFLAGS_KMD = $(CFLAGS_COMMON) -nostdlib -fno-builtin -fno-stack-protector
CFLAGS_UMD = $(CFLAGS_COMMON) -shared

OUT_DIR = build
DIST_DIR = ../dist_wddm
DIST32_DIR = ../dist_wddm32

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

$(OUT_DIR)/nvx_wddm64.sys: kmd/nvx_wddm_kmd.c kmd/dxgk_videoprt_shim.c include/wddm_shim_abi.h | $(OUT_DIR)
	$(CC64) $(CFLAGS_KMD) -m64 -shared -nostartfiles -Wl,--subsystem,native:6.0 -Wl,--image-base,0x10000 -Wl,--file-alignment,0x200 -Wl,--section-alignment,0x1000 -Wl,--entry,DriverEntry -o $@ kmd/nvx_wddm_kmd.c kmd/dxgk_videoprt_shim.c -lntoskrnl -lhal

$(OUT_DIR)/nvx_wddm32.sys: kmd/nvx_wddm_kmd.c kmd/dxgk_videoprt_shim.c include/wddm_shim_abi.h | $(OUT_DIR)
	$(CC32) $(CFLAGS_KMD) -m32 -shared -nostartfiles -Wl,--subsystem,native:6.0 -Wl,--image-base,0x10000 -Wl,--file-alignment,0x200 -Wl,--section-alignment,0x1000 -Wl,--entry,_DriverEntry@8 -o $@ kmd/nvx_wddm_kmd.c kmd/dxgk_videoprt_shim.c -lntoskrnl -lhal

$(OUT_DIR)/nvx_umd64.dll: umd/nvx_wddm_umd.c umd/wddm_nine_winsys.c include/wddm_shim_abi.h | $(OUT_DIR)
	$(CC64) $(CFLAGS_UMD) -m64 -o $@ umd/nvx_wddm_umd.c umd/wddm_nine_winsys.c

$(OUT_DIR)/nvx_umd32.dll: umd/nvx_wddm_umd.c umd/wddm_nine_winsys.c include/wddm_shim_abi.h | $(OUT_DIR)
	$(CC32) $(CFLAGS_UMD) -m32 -Wl,--kill-at -o $@ umd/nvx_wddm_umd.c umd/wddm_nine_winsys.c

clean:
	rm -rf $(OUT_DIR)

.PHONY: all dist dist32 clean
