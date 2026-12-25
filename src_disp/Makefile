CC = x86_64-w64-mingw32-gcc
CC32 = i686-w64-mingw32-gcc
DLLTOOL = x86_64-w64-mingw32-dlltool
XP32_WINNT ?= 0x0501
XP32_SUBSYSTEM ?= 5.1
CFLAGS = -Wall -Wextra -O2 -nostdlib -I. -I./include -D_WIN32_WINNT=0x0502
CFLAGS32 = -fno-builtin -Wall -Wextra -O2 -nostdlib -I. -I./include -D_WIN32_WINNT=$(XP32_WINNT) -m32
LDFLAGS = -shared -nostdlib -Wl,-e,DrvEnableDriver -Wl,--subsystem,native:5.2 -L. -lwin32k -lntoskrnl
LDFLAGS32 = -shared -nostdlib -Wl,-e,_DrvEnableDriver@12 -Wl,--subsystem,native:$(XP32_SUBSYSTEM) /usr/i686-w64-mingw32/lib/libwin32k.a /usr/i686-w64-mingw32/lib/libntoskrnl.a -lgcc
HOSTCC ?= cc
NVX_ENABLE_EXPERIMENTAL_OPENGL_DDI ?= 0
NVX_ENABLE_EXPERIMENTAL_XP_D3D9_DDI ?= 0
NVX_DISP_SERIAL_DIAGNOSTIC ?= 0
NVX_DISP_PROFILE_ESCAPE ?= 0

ifeq ($(NVX_ENABLE_EXPERIMENTAL_OPENGL_DDI),1)
CFLAGS += -DNVX_ENABLE_EXPERIMENTAL_OPENGL_DDI=1
CFLAGS32 += -DNVX_ENABLE_EXPERIMENTAL_OPENGL_DDI=1
endif

# Experimental Microsoft-runtime Windows 2000/XP D3D9 HAL. This is opt-in and
# is not used by package.sh or releases.sh; NT4 code remains guarded in xp_ddi.c.
ifeq ($(NVX_ENABLE_EXPERIMENTAL_XP_D3D9_DDI),1)
CFLAGS += -DNVX_ENABLE_EXPERIMENTAL_XP_D3D9_DDI=1
CFLAGS32 += -DNVX_ENABLE_EXPERIMENTAL_XP_D3D9_DDI=1
endif

ifeq ($(NVX_DISP_SERIAL_DIAGNOSTIC),1)
CFLAGS32 += -DNVX_DISP_SERIAL_DIAGNOSTIC=1
endif

ifeq ($(NVX_DISP_PROFILE_ESCAPE),1)
CFLAGS += -DNVX_DISP_PROFILE_ESCAPE=1
CFLAGS32 += -DNVX_DISP_PROFILE_ESCAPE=1
endif

OBJS = version.o enable.o screen.o blt.o text.o draw.o diagnostic.o opengl.o xddm_d3d9/xp_ddi.o
OBJS32 = version32.o runtime32.o enable32.o screen32.o blt32.o text32.o draw32.o diagnostic32.o opengl32.o xddm_d3d9/xp_ddi32.o
# NT 4.0 has no EngAlphaBlend/EngTransparentBlt/EngGradientFill/EngStretchBltROP
# in WIN32K.SYS, so its DLL is built without the NT 5.x-only hooks.
OBJS_NT4 = version32.o runtime32.o enable_nt4.o screen_nt4.o blt32.o text32.o draw_nt4.o diagnostic32.o opengl32.o xddm_d3d9/xp_ddi_nt4.o

all: nvxdisp.dll nvxdisp32.dll nvxdisp_nt4.dll

version.o: ../build/nvx_version.rc ../build/nvx_version.h
	x86_64-w64-mingw32-windres -I../build -DNVX_DISPLAY_RESOURCE=1 $< $@

version32.o: ../build/nvx_version.rc ../build/nvx_version.h
	i686-w64-mingw32-windres -I../build -DNVX_DISPLAY_RESOURCE=1 $< $@

libwin32k.a: win32k.def
	$(DLLTOOL) -d $< -l $@

libntoskrnl.a: ntoskrnl.def
	$(DLLTOOL) -d $< -l $@

nvxdisp.dll: $(OBJS) libwin32k.a libntoskrnl.a
	$(CC) $(OBJS) $(LDFLAGS) -o $@

nvxdisp32.dll: $(OBJS32) nvxdisp32.def tests/check_xp32_imports.py
	$(CC32) $(OBJS32) nvxdisp32.def -Wl,--kill-at $(LDFLAGS32) -o $@
	python3 tests/check_xp32_imports.py $@ $(if $(filter 0x0500,$(XP32_WINNT)),--win2000)

nvxdisp_nt4.dll: $(OBJS_NT4) nvxdisp32.def tests/check_xp32_imports.py tests/check_nt4_imports.py
	$(CC32) $(OBJS_NT4) nvxdisp32.def -Wl,--kill-at $(LDFLAGS32) -o $@
	python3 tests/check_xp32_imports.py $@ --nt4
	python3 tests/check_nt4_imports.py $@

%_nt4.o: %.c driver.h color.h ../src_driver/nvx_3d_abi.h
	$(CC32) $(CFLAGS32) -DNVX_DDI_NT4=1 -c $< -o $@

%.o: %.c driver.h color.h ../src_driver/nvx_3d_abi.h
	$(CC) $(CFLAGS) -c $< -o $@

xddm_d3d9/xp_ddi.o: xddm_d3d9/xp_ddi.c driver.h xddm_d3d9/nvx_xp_ddi_abi.h ../src_shared/nvx_d3d9_legacy_fvf.h
	$(CC) $(CFLAGS) -c $< -o $@

xddm_d3d9/xp_ddi32.o: xddm_d3d9/xp_ddi.c driver.h xddm_d3d9/nvx_xp_ddi_abi.h ../src_shared/nvx_d3d9_legacy_fvf.h
	$(CC32) $(CFLAGS32) -c $< -o $@

xddm_d3d9/xp_ddi_nt4.o: xddm_d3d9/xp_ddi.c driver.h xddm_d3d9/nvx_xp_ddi_abi.h ../src_shared/nvx_d3d9_legacy_fvf.h
	$(CC32) $(CFLAGS32) -DNVX_DDI_NT4=1 -c $< -o $@

%32.o: %.c driver.h color.h ../src_driver/nvx_3d_abi.h
	$(CC32) $(CFLAGS32) -c $< -o $@

clean:
	rm -f $(OBJS) $(OBJS32) enable_nt4.o screen_nt4.o draw_nt4.o xddm_d3d9/xp_ddi_nt4.o nvxdisp.dll nvxdisp32.dll nvxdisp_nt4.dll libwin32k.a libntoskrnl.a

check:
	$(HOSTCC) -std=c11 -Wall -Wextra -Werror -O2 -fno-builtin -DNVX_RUNTIME_HOSTED tests/runtime_test.c runtime.c -o /tmp/nvx-runtime-host-test
	/tmp/nvx-runtime-host-test
	$(HOSTCC) -std=c11 -Wall -Wextra -Werror -I. tests/color_test.c -o /tmp/nvx-color-test
	/tmp/nvx-color-test
	$(HOSTCC) -std=c11 -Wall -Wextra -Werror -I. tests/opengl_icd_test.c -o /tmp/nvx-opengl-icd-test
	/tmp/nvx-opengl-icd-test

.PHONY: all clean check
