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

# 3D runtime next to the UMD (names as nvx_wddm.inf copies them): the OpenGL ICDs
# and NVK from build/build_mesa.sh + build/build_nvk_win.sh, and the UMD's private
# WineD3D (Wine d3d9 renamed nvx_d3d9w.dll) from build/build_wine.sh --os xp.
# 32-bit files carry a 32 suffix; the INF renames them in SysWOW64 / System32.
WINE64_DIR ?= ../vm/wined3d_xp/x64
WINE32_DIR ?= ../vm/wined3d_xp/x86
define nvx_stage3d
	@set -e; d=$(1); miss=; \
	cp1() { if [ -s "$$1" ]; then cp -f "$$1" "$$d/$$2"; else miss="$$miss $$1"; fi; }; \
	if [ "$(2)" = x64 ]; then \
	  cp1 ../dist_full/nvxogl64.dll nvxogl64.dll; cp1 ../build/cache/nvx_nvk64.dll nvx_nvk.dll; \
	  cp1 $(WINE64_DIR)/d3d9.dll nvx_d3d9w.dll; cp1 $(WINE64_DIR)/wined3d.dll wined3d.dll; \
	  cp1 $(WINE64_DIR)/libwine.dll libwine.dll; \
	fi; \
	cp1 ../dist_full/nvxogl32.dll nvxogl32.dll; cp1 ../build/cache/nvx_nvk32.dll nvx_nvk32.dll; \
	cp1 $(WINE32_DIR)/wined9.dll nvx_d3d9w32.dll; cp1 $(WINE32_DIR)/wined3d.dll wined3d32.dll; \
	if [ -n "$$miss" ]; then echo "WARNING: WDDM 3D runtime incomplete, missing:$$miss" >&2; fi
endef

dist: all
	mkdir -p $(DIST_DIR)
	cp -f nvx_wddm.inf $(DIST_DIR)/
	cp -f $(OUT_DIR)/nvx_wddm64.sys $(OUT_DIR)/nvx_wddm32.sys $(OUT_DIR)/nvx_umd64.dll $(OUT_DIR)/nvx_umd32.dll $(DIST_DIR)/
	$(call nvx_stage3d,$(DIST_DIR),x64)

dist32: $(OUT_DIR)/nvx_wddm32.sys $(OUT_DIR)/nvx_umd32.dll
	mkdir -p $(DIST32_DIR)
	cp -f nvx_wddm.inf $(DIST32_DIR)/
	cp -f $(OUT_DIR)/nvx_wddm32.sys $(OUT_DIR)/nvx_umd32.dll $(DIST32_DIR)/
	$(call nvx_stage3d,$(DIST32_DIR),x86)
	@if [ -f nvx_test.cer ]; then cp -f nvx_test.cer $(DIST32_DIR)/; fi

# x86 package with the OpenRM-hosted KMD (build-only: no x86 Vista/7 guest has run it).
.PHONY: dist32-hosted
dist32-hosted: hosted32 $(OUT_DIR)/nvx_umd32.dll
	mkdir -p $(DIST32_DIR)
	cp -f nvx_wddm.inf $(DIST32_DIR)/
	cp -f $(HOST_OUT32)/nvxmp-openrm32.sys $(DIST32_DIR)/nvx_wddm32.sys
	cp -f $(OUT_DIR)/nvx_umd32.dll $(DIST32_DIR)/
	$(call nvx_stage3d,$(DIST32_DIR),x86)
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

# The UMD is built against the WDK d3dumddi.h (from the mesa9x submodule's
# include/winddk; only those headers are used from it). Its rendering back end is
# WineD3D (umd/nvx_wined3d_bridge.c): Wine's d3d9, shipped as nvx_d3d9w.dll,
# renders through wined3d -> opengl32 -> the NVX OpenGL ICD (Zink on NVK, nvc0
# fallback), and the ICD presents with NVX_ESC_PRESENT_GPU. Nothing from Mesa is
# linked into the UMD.
UMD_LIBS = -static-libgcc -lgdi32 -luser32 -luuid

$(OUT_DIR)/wined3d_bridge64.o: umd/nvx_wined3d_bridge.c umd/nvx_nine_bridge.h | $(OUT_DIR)
	$(CC64) -c -O2 -Wall -Wextra -Wno-cast-function-type -Iumd -o $@ umd/nvx_wined3d_bridge.c
$(OUT_DIR)/wined3d_bridge32.o: umd/nvx_wined3d_bridge.c umd/nvx_nine_bridge.h | $(OUT_DIR)
	$(CC32) -c -O2 -Wall -Wextra -Wno-cast-function-type -Iumd -o $@ umd/nvx_wined3d_bridge.c

$(OUT_DIR)/nvx_umd64.dll: umd/nvx_d3d9_umd.c umd/nvx_nine_bridge.h ../src_shared/nvx_nine_com.h include/wddm_sal.h $(OUT_DIR)/wined3d_bridge64.o | $(OUT_DIR)
	$(CC64) -shared -O2 -Wall -Wno-unknown-pragmas -D_AMD64_ $(WDK_INC) -o $@ umd/nvx_d3d9_umd.c $(OUT_DIR)/wined3d_bridge64.o $(UMD_LIBS)

# 32-bit UMD: Vista/7 x86, and WoW64 on x64 (32-bit Direct3D 9 / DirectDraw such as dxdiag).
$(OUT_DIR)/nvx_umd32.dll: umd/nvx_d3d9_umd.c umd/nvx_nine_bridge.h ../src_shared/nvx_nine_com.h include/wddm_sal.h $(OUT_DIR)/wined3d_bridge32.o | $(OUT_DIR)
	$(CC32) -shared -O2 -Wall -Wno-unknown-pragmas -D_X86_ $(WDK_INC) -o $@ umd/nvx_d3d9_umd.c $(OUT_DIR)/wined3d_bridge32.o \
		-Wl,--kill-at $(UMD_LIBS)

clean:
	rm -rf $(OUT_DIR)

.PHONY: all dist dist32 clean

# ---- OpenRM-hosted KMD (x64): the XP/OpenRM miniport linked in via the VideoPort shim ----
HOST_OUT ?= $(abspath ../build/cache/openrm-wddm-hosted)
$(OUT_DIR)/kmd64.o: kmd/nvx_wddm_kmd.c include/wddm_shim_abi.h | $(OUT_DIR)
	$(CC64) -c $(CFLAGS_KMD) -m64 -Ikmd -o $@ kmd/nvx_wddm_kmd.c
$(OUT_DIR)/vpshim64.o: kmd/dxgk_videoprt_shim.c | $(OUT_DIR)
	$(CC64) -c $(CFLAGS_KMD) -m64 -Ikmd -o $@ kmd/dxgk_videoprt_shim.c
$(OUT_DIR)/xddm3d64.o: kmd/nvx_wddm_3d.c include/nvx_escape.h ../src_driver/nvx_3d_abi.h | $(OUT_DIR)
	$(CC64) -c $(CFLAGS_KMD) -m64 -Ikmd -o $@ kmd/nvx_wddm_3d.c

.PHONY: hosted64
hosted64: $(OUT_DIR)/kmd64.o $(OUT_DIR)/vpshim64.o $(OUT_DIR)/vidpn64.o $(OUT_DIR)/caps64.o $(OUT_DIR)/xddm3d64.o
	$(MAKE) -C ../src_driver libvideoprt.a
	cd ../src_driver && NVX_WDDM_HOST=1 NVX_OPENRM_ARCHES=x64 \
	NVX_EXTRA_LINK_OBJECTS="$(abspath $(OUT_DIR)/kmd64.o) $(abspath $(OUT_DIR)/vpshim64.o) $(abspath $(OUT_DIR)/vidpn64.o) $(abspath $(OUT_DIR)/caps64.o) $(abspath $(OUT_DIR)/xddm3d64.o)" \
	NVX_OPENRM_INCLUDE_UNIX_OS=1 NVX_OPENRM_INCLUDE_OSINIT=1 NVX_OPENRM_INIT_SUPPORT=1 \
	NVX_OPENRM_BUILD_FULL_DRIVER=1 NVX_OPENRM_RELINK=0 NVX_OPENRM_KEEP_OUTPUT=1 \
	NVX_OPENRM_OUTPUT_DIR=$(HOST_OUT) ./tools/compile_openrm_manifest.sh

# ---- OpenRM-hosted KMD (x86 Vista/7): same sources, 32-bit OpenRM miniport ----
HOST_OUT32 ?= $(abspath ../build/cache/openrm-wddm-hosted32)
$(OUT_DIR)/kmd32.o: kmd/nvx_wddm_kmd.c include/wddm_shim_abi.h | $(OUT_DIR)
	$(CC32) -c $(CFLAGS_KMD) -m32 -D_X86_ -Ikmd -o $@ kmd/nvx_wddm_kmd.c
$(OUT_DIR)/vpshim32.o: kmd/dxgk_videoprt_shim.c | $(OUT_DIR)
	$(CC32) -c $(CFLAGS_KMD) -m32 -D_X86_ -Ikmd -o $@ kmd/dxgk_videoprt_shim.c
$(OUT_DIR)/xddm3d32.o: kmd/nvx_wddm_3d.c include/nvx_escape.h ../src_driver/nvx_3d_abi.h | $(OUT_DIR)
	$(CC32) -c $(CFLAGS_KMD) -m32 -D_X86_ -Ikmd -o $@ kmd/nvx_wddm_3d.c

.PHONY: hosted32
hosted32: $(OUT_DIR)/kmd32.o $(OUT_DIR)/vpshim32.o $(OUT_DIR)/vidpn32.o $(OUT_DIR)/caps32.o $(OUT_DIR)/xddm3d32.o
	$(MAKE) -C ../src_driver libvideoprt.a
	cd ../src_driver && NVX_WDDM_HOST=1 NVX_OPENRM_ARCHES=x86 \
	NVX_EXTRA_LINK_OBJECTS="$(abspath $(OUT_DIR)/kmd32.o) $(abspath $(OUT_DIR)/vpshim32.o) $(abspath $(OUT_DIR)/vidpn32.o) $(abspath $(OUT_DIR)/caps32.o) $(abspath $(OUT_DIR)/xddm3d32.o)" \
	NVX_OPENRM_INCLUDE_UNIX_OS=1 NVX_OPENRM_INCLUDE_OSINIT=1 NVX_OPENRM_INIT_SUPPORT=1 \
	NVX_OPENRM_BUILD_FULL_DRIVER=1 NVX_OPENRM_RELINK=0 NVX_OPENRM_KEEP_OUTPUT=1 \
	NVX_OPENRM_OUTPUT_DIR=$(HOST_OUT32) ./tools/compile_openrm_manifest.sh

# Host-side check of the x64 UMD's GetCaps output against the Win7 d3d9.dll
# HAL-enable rules (format table and caps), run under Wine. No VM or GPU needed.
$(OUT_DIR)/nvx_umd_caps_check.exe: test/nvx_umd_caps_check.c include/wddm_sal.h | $(OUT_DIR)
	$(CC64) -O1 -Wall -Wno-unknown-pragmas -D_AMD64_ $(WDK_INC) -o $@ test/nvx_umd_caps_check.c

.PHONY: check-umd
check-umd: $(OUT_DIR)/nvx_umd_caps_check.exe $(OUT_DIR)/nvx_umd64.dll
	cd $(OUT_DIR) && WINEDEBUG=-all wine nvx_umd_caps_check.exe nvx_umd64.dll

# Stage only the 3D runtime (package.sh copies the hosted KMDs itself).
.PHONY: stage3d64 stage3d32
stage3d64:
	mkdir -p $(DIST_DIR)
	$(call nvx_stage3d,$(DIST_DIR),x64)
stage3d32:
	mkdir -p $(DIST32_DIR)
	$(call nvx_stage3d,$(DIST32_DIR),x86)
