.DEFAULT_GOAL := all

CC32 = i686-w64-mingw32-gcc
CFLAGS = -Wall -Wextra -O2 -m32 -fno-builtin -fno-stack-protector
OUT_DIR = build
DIST_DIR = ../dist_nt4

all: $(OUT_DIR)/nvx_nt4_shim.o

$(OUT_DIR):
	mkdir -p $(OUT_DIR)

$(OUT_DIR)/nvx_nt4_shim.o: nvx_nt4_shim.c | $(OUT_DIR)
	$(CC32) $(CFLAGS) -c -o $@ nvx_nt4_shim.c

dist: all
	mkdir -p $(DIST_DIR)
	cp -f nvx_nt4.inf $(DIST_DIR)/
	cp -f $(OUT_DIR)/nvx_nt4_shim.o $(DIST_DIR)/
	@if [ -f ../src_driver/nvxmp32.sys ]; then cp -f ../src_driver/nvxmp32.sys $(DIST_DIR)/nvxmp.sys; elif [ -f ../dist32/nvxmp.sys ]; then cp -f ../dist32/nvxmp.sys $(DIST_DIR)/nvxmp.sys; fi
	@if [ -f ../dist32/nvxdisp.dll ]; then cp -f ../dist32/nvxdisp.dll $(DIST_DIR)/nvxdisp.dll; fi

clean:
	rm -rf $(OUT_DIR)

.PHONY: all dist clean
