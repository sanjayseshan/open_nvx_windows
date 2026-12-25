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

# x86 package with the OpenRM-hosted KMD (build-only: no x86 Vista/7 guest has run it).
.PHONY: dist32-hosted
dist32-hosted: hosted32 $(OUT_DIR)/nvx_umd32.dll
	mkdir -p $(DIST32_DIR)
	cp -f nvx_wddm.inf $(DIST32_DIR)/
	cp -f $(HOST_OUT32)/nvxmp-openrm32.sys $(DIST32_DIR)/nvx_wddm32.sys
	cp -f $(OUT_DIR)/nvx_umd32.dll $(DIST32_DIR)/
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

# x64 UMD is built against the real WDK d3dumddi.h (the 32-bit one is still the old placeholder).
# Its rendering back end is Gallium Nine + nouveau (nvc0, GPU) from an x64 Mesa build (static libraries):
#   NINE64_SRC   = Mesa 25.1.6 source tree (exported copy of submodules/x64/mesa, XP x64 patch series applied)
#   NINE64_BUILD = its meson build dir (-Dgallium-nine=true -Dgallium-drivers=nouveau,softpipe -Ddefault_library=static;
#                  softpipe is built only to satisfy Nine's configure check and is not linked)
# nouveau talks to the KMD through the XP nvx winsys (MESA_PROJ below) over D3DKMTEscape.
# Both live in the gitignored ../build/cache (not /tmp, which does not survive a
# reboot) and are created by ../build/build_wddm_nine64.sh on first use.
NINE64_SRC ?= $(abspath ../build/cache/mesa64-nine-src)
NINE64_BUILD ?= $(abspath ../build/cache/mesa64-nine-build)
NINE64_STAMP = $(NINE64_BUILD)/.nvx-nine64-ready
NINE64_INC = -I$(NINE64_BUILD)/src/gallium/frontends/nine -I$(NINE64_SRC)/src/gallium/frontends/nine \
	-I$(NINE64_SRC)/include/D3D9 -I$(NINE64_SRC)/src/gallium/include -I$(NINE64_BUILD)/include -I$(NINE64_SRC)/include \
	-I$(NINE64_BUILD)/src -I$(NINE64_SRC)/src -I$(NINE64_BUILD)/src/gallium/auxiliary -I$(NINE64_SRC)/src/gallium/auxiliary \
	-I$(NINE64_SRC)/src/gallium/drivers -I$(NINE64_BUILD)/src/compiler/nir -I$(NINE64_SRC)/src/compiler/nir \
	-I$(NINE64_BUILD)/src/compiler -I$(NINE64_SRC)/src/compiler -I$(NINE64_BUILD)/src/util/format
# NVX winsys/nouveau shims and XP headers now live in the forked Mesa (src/nvx);
# nvx_winsys.h needs the driver ABI headers from src_driver(/include).
MESA_PROJ = $(abspath ../submodules/mesa/src/nvx)
NINE64_INC += -I$(MESA_PROJ) -I$(MESA_PROJ)/xp_include -I$(abspath ../src_driver) -I$(abspath ../src_driver/include) -I$(NINE64_SRC)/src/nouveau/winsys -I$(NINE64_SRC)/src/gallium/winsys/nouveau/drm
NINE64_DEFS = -DNDEBUG -std=c11 -DHAVE_NOUVEAU -DHAVE_WINDOWS_PLATFORM -D_WINDOWS -D_WIN32_WINNT=0x0502 \
	-DWINVER=0x0502 -DNVX_XP_FUTEX=1 -DNVX_XP_WIN32_SHIMS=1 -DPIPE_SUBSYSTEM_WINDOWS_USER -D_USE_MATH_DEFINES -D__MSVCRT_VERSION__=0x0700 -DUSE_GCC_ATOMIC_BUILTINS \
	-DHAVE_STRUCT_TIMESPEC -DWIN32_LEAN_AND_MEAN -DWINDOWS_NO_FUTEX -DHAVE___BUILTIN_EXPECT -DHAVE_FUNC_ATTRIBUTE_WEAK
NINE64_LIBS = $(NINE64_BUILD)/src/gallium/frontends/nine/libnine_st.a $(NINE64_BUILD)/src/gallium/winsys/nouveau/drm/libnouveauwinsys.a \
	$(NINE64_BUILD)/src/gallium/drivers/nouveau/libnouveau.a $(NINE64_BUILD)/src/nouveau/codegen/libnouveau_codegen.a \
	$(NINE64_BUILD)/src/nouveau/headers/libnvidia_headers_c.a \
	$(NINE64_BUILD)/src/gallium/auxiliary/libgallium.a $(NINE64_BUILD)/src/gallium/auxiliary/libgalliumvl_stub.a \
	$(NINE64_BUILD)/src/compiler/nir/libnir.a $(NINE64_BUILD)/src/compiler/libcompiler.a $(NINE64_BUILD)/src/util/libmesa_util.a \
	$(NINE64_BUILD)/src/util/libmesa_util_sse41.a $(NINE64_BUILD)/src/util/libxmlconfig.a $(NINE64_BUILD)/src/util/blake3/libblake3.a \
	$(NINE64_BUILD)/src/c11/impl/libmesa_util_c11.a $(NINE64_BUILD)/subprojects/zlib-1.3.1/libz.a

# Always ask the script; it rebuilds (and touches the stamp) only when the Mesa
# submodule commit or the script changed, so the UMD relinks only then.
.PHONY: nine64-libs
nine64-libs:
	NINE64_SRC=$(NINE64_SRC) NINE64_BUILD=$(NINE64_BUILD) ../build/build_wddm_nine64.sh
$(NINE64_STAMP): nine64-libs

$(OUT_DIR)/nine_bridge64.o: umd/nvx_nine_bridge.c umd/nvx_nine_bridge.h $(NINE64_STAMP) | $(OUT_DIR)
	$(CC64) -c -O2 -Wall $(NINE64_INC) $(NINE64_DEFS) -Iumd -o $@ umd/nvx_nine_bridge.c

# The XP nvx winsys (escape client, BO pool) shared with the XP ICD, and no-op
# stand-ins for the XP WGL bridge's trace hooks that the patched nouveau calls.
NVXWS64_OBJS = $(OUT_DIR)/nvx_winsys64.o $(OUT_DIR)/nvx_nouveau_bo64.o $(OUT_DIR)/nvx_umd_trace64.o
$(OUT_DIR)/nvx_winsys64.o: $(MESA_PROJ)/nvx_winsys.c $(MESA_PROJ)/nvx_winsys.h $(NINE64_STAMP) | $(OUT_DIR)
	$(CC64) -c -O2 -Wall $(NINE64_INC) $(NINE64_DEFS) -o $@ $<
$(OUT_DIR)/nvx_nouveau_bo64.o: $(MESA_PROJ)/nvx_nouveau_bo.c $(MESA_PROJ)/nvx_nouveau_bo.h $(NINE64_STAMP) | $(OUT_DIR)
	$(CC64) -c -O2 -Wall $(NINE64_INC) $(NINE64_DEFS) -o $@ $<
$(OUT_DIR)/nvx_umd_trace64.o: umd/nvx_umd_trace.c | $(OUT_DIR)
	$(CC64) -c -O2 -Wall -o $@ $<

$(OUT_DIR)/nvx_umd64.dll: umd/nvx_d3d9_umd.c umd/nvx_nine_bridge.h ../src_shared/nvx_nine_com.h include/wddm_sal.h $(OUT_DIR)/nine_bridge64.o $(NVXWS64_OBJS) $(NINE64_STAMP) | $(OUT_DIR)
	$(CC64) -shared -O2 -Wall -Wno-unknown-pragmas -D_AMD64_ $(WDK_INC) -o $@ umd/nvx_d3d9_umd.c $(OUT_DIR)/nine_bridge64.o $(NVXWS64_OBJS) \
		-Wl,--start-group $(NINE64_LIBS) -Wl,--end-group -static -lstdc++ -lws2_32 -lgdi32 -luser32 -ldbghelp -luuid -lshlwapi -lpthread

# Zink variant (nvx_umd64_zink.dll): same UMD plus Gallium Zink, selected with NVX_RENDERER=zink|auto. Zink drives the
# NVK ICD (nvx_nvk.dll, from build/build_nvk_win.sh) loaded at run time; without that DLL, or when Zink screen creation
# fails, the UMD falls back to nvc0. Built from a separate Mesa tree so the default build is untouched.
ZINK64_SRC ?= $(abspath ../build/cache/mesa64-nine-zink-src)
ZINK64_BUILD ?= $(abspath ../build/cache/mesa64-nine-zink-build)
ZINK64_STAMP = $(ZINK64_BUILD)/.nvx-nine64-ready
ZINK64_INC = $(subst $(NINE64_BUILD),$(ZINK64_BUILD),$(subst $(NINE64_SRC),$(ZINK64_SRC),$(NINE64_INC))) -I$(ZINK64_SRC)/src/gallium/drivers/zink
ZINK64_EXTRA_LIBS = $(ZINK64_BUILD)/src/vulkan/runtime/libvulkan_lite_runtime.a $(ZINK64_BUILD)/src/vulkan/runtime/libvulkan_lite_instance.a $(ZINK64_BUILD)/src/vulkan/util/libvulkan_util.a
ZINK64_LIBS = $(subst $(NINE64_BUILD),$(ZINK64_BUILD),$(NINE64_LIBS)) $(ZINK64_BUILD)/src/gallium/drivers/zink/libzink.a $(ZINK64_EXTRA_LIBS)
.PHONY: nine64-zink-libs
nine64-zink-libs:
	NVX_NINE_ZINK=1 NINE64_SRC=$(ZINK64_SRC) NINE64_BUILD=$(ZINK64_BUILD) ../build/build_wddm_nine64.sh
$(ZINK64_STAMP): nine64-zink-libs
$(OUT_DIR)/nine_bridge64z.o: umd/nvx_nine_bridge.c umd/nvx_nine_bridge.h $(ZINK64_STAMP) | $(OUT_DIR)
	$(CC64) -c -O2 -Wall $(ZINK64_INC) $(NINE64_DEFS) -DNVX_ENABLE_ZINK -Iumd -o $@ umd/nvx_nine_bridge.c
$(OUT_DIR)/nvx_umd64_zink.dll: umd/nvx_d3d9_umd.c umd/nvx_nine_bridge.h ../src_shared/nvx_nine_com.h include/wddm_sal.h $(OUT_DIR)/nine_bridge64z.o $(NVXWS64_OBJS) $(ZINK64_STAMP) | $(OUT_DIR)
	$(CC64) -shared -O2 -Wall -Wno-unknown-pragmas -D_AMD64_ $(WDK_INC) -o $@ umd/nvx_d3d9_umd.c $(OUT_DIR)/nine_bridge64z.o $(NVXWS64_OBJS) \
		-Wl,--start-group $(ZINK64_LIBS) -Wl,--end-group -static -lstdc++ -lws2_32 -lgdi32 -luser32 -ldbghelp -luuid -lshlwapi -lpthread

# 32-bit (WoW64) UMD: the same Nine + nouveau (nvc0) UMD as nvx_umd64.dll, built against the x86 Mesa libraries
# produced by NVX_NINE_ARCH=x86 ../build/build_wddm_nine64.sh. 32-bit Direct3D9/DirectDraw (dxdiag, games) loads it.
NINE32_SRC ?= $(abspath ../build/cache/mesa32-nine-src)
NINE32_BUILD ?= $(abspath ../build/cache/mesa32-nine-build)
NINE32_STAMP = $(NINE32_BUILD)/.nvx-nine64-ready
NINE32_INC = $(subst $(NINE64_BUILD),$(NINE32_BUILD),$(subst $(NINE64_SRC),$(NINE32_SRC),$(NINE64_INC)))
NINE32_LIBS = $(subst $(NINE64_BUILD),$(NINE32_BUILD),$(NINE64_LIBS))
.PHONY: nine32-libs
nine32-libs:
	NVX_NINE_ARCH=x86 NINE32_SRC=$(NINE32_SRC) NINE32_BUILD=$(NINE32_BUILD) ../build/build_wddm_nine64.sh
$(NINE32_STAMP): nine32-libs

NVXWS32_OBJS = $(OUT_DIR)/nvx_winsys32.o $(OUT_DIR)/nvx_nouveau_bo32.o $(OUT_DIR)/nvx_umd_trace32.o
$(OUT_DIR)/nvx_winsys32.o: $(MESA_PROJ)/nvx_winsys.c $(MESA_PROJ)/nvx_winsys.h $(NINE32_STAMP) | $(OUT_DIR)
	$(CC32) -c -O2 -Wall $(NINE32_INC) $(NINE64_DEFS) -o $@ $<
$(OUT_DIR)/nvx_nouveau_bo32.o: $(MESA_PROJ)/nvx_nouveau_bo.c $(MESA_PROJ)/nvx_nouveau_bo.h $(NINE32_STAMP) | $(OUT_DIR)
	$(CC32) -c -O2 -Wall $(NINE32_INC) $(NINE64_DEFS) -o $@ $<
$(OUT_DIR)/nvx_umd_trace32.o: umd/nvx_umd_trace.c | $(OUT_DIR)
	$(CC32) -c -O2 -Wall -o $@ $<
$(OUT_DIR)/nine_bridge32.o: umd/nvx_nine_bridge.c umd/nvx_nine_bridge.h $(NINE32_STAMP) | $(OUT_DIR)
	$(CC32) -c -O2 -Wall $(NINE32_INC) $(NINE64_DEFS) -Iumd -o $@ umd/nvx_nine_bridge.c

$(OUT_DIR)/nvx_umd32.dll: umd/nvx_d3d9_umd.c umd/nvx_nine_bridge.h ../src_shared/nvx_nine_com.h include/wddm_sal.h $(OUT_DIR)/nine_bridge32.o $(NVXWS32_OBJS) $(NINE32_STAMP) | $(OUT_DIR)
	i686-w64-mingw32-gcc-posix -shared -O2 -Wall -Wno-unknown-pragmas -D_X86_ $(WDK_INC) -o $@ umd/nvx_d3d9_umd.c $(OUT_DIR)/nine_bridge32.o $(NVXWS32_OBJS) \
		-Wl,--start-group $(NINE32_LIBS) -Wl,--end-group -Wl,--kill-at -static-libgcc -static -lstdc++ -lws2_32 -lgdi32 -luser32 -ldbghelp -luuid -lshlwapi -lpthread

# 32-bit (WoW64) Zink variant of nvx_umd32.dll; see the x64 Zink variant above.
ZINK32_SRC ?= $(abspath ../build/cache/mesa32-nine-zink-src)
ZINK32_BUILD ?= $(abspath ../build/cache/mesa32-nine-zink-build)
ZINK32_STAMP = $(ZINK32_BUILD)/.nvx-nine64-ready
ZINK32_INC = $(subst $(NINE32_BUILD),$(ZINK32_BUILD),$(subst $(NINE32_SRC),$(ZINK32_SRC),$(NINE32_INC))) -I$(ZINK32_SRC)/src/gallium/drivers/zink
ZINK32_LIBS = $(subst $(NINE32_BUILD),$(ZINK32_BUILD),$(NINE32_LIBS)) $(ZINK32_BUILD)/src/gallium/drivers/zink/libzink.a \
	$(ZINK32_BUILD)/src/vulkan/runtime/libvulkan_lite_runtime.a $(ZINK32_BUILD)/src/vulkan/runtime/libvulkan_lite_instance.a $(ZINK32_BUILD)/src/vulkan/util/libvulkan_util.a
.PHONY: nine32-zink-libs
nine32-zink-libs:
	NVX_NINE_ZINK=1 NVX_NINE_ARCH=x86 NINE32_SRC=$(ZINK32_SRC) NINE32_BUILD=$(ZINK32_BUILD) ../build/build_wddm_nine64.sh
$(ZINK32_STAMP): nine32-zink-libs
$(OUT_DIR)/nine_bridge32z.o: umd/nvx_nine_bridge.c umd/nvx_nine_bridge.h $(ZINK32_STAMP) | $(OUT_DIR)
	$(CC32) -c -O2 -Wall $(ZINK32_INC) $(NINE64_DEFS) -DNVX_ENABLE_ZINK -Iumd -o $@ umd/nvx_nine_bridge.c
$(OUT_DIR)/nvx_umd32_zink.dll: umd/nvx_d3d9_umd.c umd/nvx_nine_bridge.h ../src_shared/nvx_nine_com.h include/wddm_sal.h $(OUT_DIR)/nine_bridge32z.o $(NVXWS32_OBJS) $(ZINK32_STAMP) | $(OUT_DIR)
	i686-w64-mingw32-gcc-posix -shared -O2 -Wall -Wno-unknown-pragmas -D_X86_ $(WDK_INC) -o $@ umd/nvx_d3d9_umd.c $(OUT_DIR)/nine_bridge32z.o $(NVXWS32_OBJS) \
		-Wl,--start-group $(ZINK32_LIBS) -Wl,--end-group -Wl,--kill-at -static-libgcc -static -lstdc++ -lws2_32 -lgdi32 -luser32 -ldbghelp -luuid -lshlwapi -lpthread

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
