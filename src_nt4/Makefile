.DEFAULT_GOAL := all

CC32 = i686-w64-mingw32-gcc
CFLAGS = -Wall -Wextra -O2 -m32 -fno-builtin -fno-stack-protector
OUT_DIR = build
DIST_DIR = ../dist_nt4
# NT4 miniport: the OpenRM link with nvx_nt4_shim.o (see package.sh), never
# the XP x86 miniport.
NT4_MINIPORT ?= $(OUT_DIR)/openrm/nvxmp-openrm32.sys
NT4_DISPLAY ?= ../src_disp/nvxdisp_nt4.dll
NT4_3D_DIR ?= ../dist_nt4_3d

all: $(OUT_DIR)/nvx_nt4_shim.o

$(OUT_DIR):
	mkdir -p $(OUT_DIR)

$(OUT_DIR)/nvx_nt4_shim.o: nvx_nt4_shim.c | $(OUT_DIR)
	$(CC32) $(CFLAGS) -c -o $@ nvx_nt4_shim.c

# NT4 refuses system images whose PE checksum is stale, so the 4.0 version
# stamp is applied to copies and the checksum recomputed.
dist: all
	@test -s $(NT4_MINIPORT) || { echo "missing NT4 miniport $(NT4_MINIPORT)" >&2; exit 1; }
	@test -s $(NT4_DISPLAY) || { echo "missing display DLL $(NT4_DISPLAY)" >&2; exit 1; }
	mkdir -p $(DIST_DIR)
	cp -f nvx_nt4.inf install.bat nvx_nt4_driver.reg $(DIST_DIR)/
	cp -f $(NT4_MINIPORT) $(DIST_DIR)/nvxmp.sys
	cp -f $(NT4_DISPLAY) $(DIST_DIR)/nvxdisp.dll
	python3 tools/pe_nt4.py $(DIST_DIR)/nvxmp.sys
	cp -f ../dist_full/gsp_ga10x.bin $(DIST_DIR)/GSP_GA10X.BIN
	cp -f ../dist_full/gsp_tu10x.bin $(DIST_DIR)/GSP_TU10X.BIN
	cp -f ../dist_full/ucodes_ga10x.bin $(DIST_DIR)/UC_GA10X.BIN
	cp -f ../dist_full/ucodes_tu10x.bin $(DIST_DIR)/UC_TU10X.BIN
	python3 tools/pe_nt4.py $(DIST_DIR)/nvxdisp.dll
	rm -rf $(DIST_DIR)/3d
	@if [ -s $(NT4_3D_DIR)/nvxogl32.dll ] && [ -s $(NT4_3D_DIR)/nvx_nvk.dll ] && \
	    [ -s $(NT4_3D_DIR)/wined3d.dll ] && [ -s $(NT4_3D_DIR)/wined9.dll ]; then \
	    mkdir -p $(DIST_DIR)/3d && \
	    cp -f $(NT4_3D_DIR)/nvxogl32.dll $(NT4_3D_DIR)/nvx_nvk.dll \
	          $(NT4_3D_DIR)/wined3d.dll $(NT4_3D_DIR)/wined9.dll \
	          $(NT4_3D_DIR)/wined8.dll $(NT4_3D_DIR)/winedd.dll \
	          nvx_nt4_3d.reg $(DIST_DIR)/3d/ ; \
	else echo "NT4 3D DLLs not found in $(NT4_3D_DIR); staging 2D only"; fi

clean:
	rm -rf $(OUT_DIR)/nvx_nt4_shim.o

.PHONY: all dist clean
