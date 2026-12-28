.DEFAULT_GOAL := all
CC = x86_64-w64-mingw32-gcc
CC32 = i686-w64-mingw32-gcc
EXPERIMENTAL_GSP ?= 0
UNSAFE_GSP_PROBE ?= 0
NVX_ENABLE_GR_CHANNEL_PROBE ?= 0
NVX_ENABLE_GR_PROMOTE_PROBE ?= 0
NVX_ENABLE_GR_SUBMISSION_PROBE ?= 0
NVX_ENABLE_GR_UNPRIVILEGED_CONTEXT_PROBE ?= 0
NVX_TRACE_HOTPATH ?= 0
NVX_TRACE_ALLOCATIONS ?= 0
NVX_TRACE_FUNCTIONS ?= 0
NVX_ENABLE_EXPERIMENTAL_XP_D3D9_HEAP ?= 0
NVX_CAPTURE_NVC0_BATCHES ?= 0
NVX_NVC0_PERF_SAMPLE_INTERVAL ?= 16384
OPEN_GPU_DIR = ../submodules/open-gpu-kernel-modules
OPENRM_CONTAINERS = $(OPEN_GPU_DIR)/src/nvidia/src/libraries/containers/eheap/eheap_old.c $(OPEN_GPU_DIR)/src/nvidia/src/libraries/containers/btree/btree.c
OPENRM_NVPORT = nvx_openrm_memory.c nvx_openrm_usercopy.c $(OPEN_GPU_DIR)/src/nvidia/src/libraries/nvport/core/core.c $(OPEN_GPU_DIR)/src/nvidia/src/libraries/nvport/memory/memory_tracking.c $(OPEN_GPU_DIR)/src/nvidia/src/libraries/nvport/string/string_generic.c $(OPEN_GPU_DIR)/src/nvidia/src/libraries/nvport/cpu/cpu_common.c $(OPEN_GPU_DIR)/src/nvidia/src/libraries/nvport/crypto/crypto_random_xorshift.c
OPENRM_CONTAINER_HEADERS = $(wildcard openrm_xp/*.h openrm_xp/*/*.h) $(OPEN_GPU_DIR)/src/nvidia/inc/libraries/containers/eheap_old.h $(OPEN_GPU_DIR)/src/nvidia/inc/libraries/containers/btree.h
OPENRM_POLICY = nvx_openrm_policy.c nvx_openrm_policy_generated.c
NVKMS_INCLUDE_FLAGS = -I$(OPEN_GPU_DIR)/src/nvidia-modeset/os-interface/include -I$(OPEN_GPU_DIR)/src/nvidia-modeset/interface -I$(OPEN_GPU_DIR)/src/nvidia-modeset/include -I$(OPEN_GPU_DIR)/src/nvidia-modeset/kapi/interface -I$(OPEN_GPU_DIR)/src/common/modeset -I$(OPEN_GPU_DIR)/src/common/displayport/inc -I$(OPEN_GPU_DIR)/src/nvidia/arch/nvalloc/unix/include -I$(OPEN_GPU_DIR)/src/common/unix/common/inc
OPENRM_POLICY_INPUTS = $(OPEN_GPU_DIR)/src/nvidia/src/kernel/gpu/mmu/arch/turing/kern_gmmu_tu102.c $(OPEN_GPU_DIR)/src/nvidia/src/kernel/gpu/mmu/arch/ampere/kern_gmmu_ga100.c $(OPEN_GPU_DIR)/src/nvidia/generated/g_kernel_channel_nvoc.h tools/import_openrm_policy.py $(OPEN_GPU_DIR)/src/nvidia/src/kernel/gpu/fifo/arch/turing/kernel_fifo_tu102.c $(OPEN_GPU_DIR)/src/nvidia/src/kernel/gpu/gr/kernel_graphics_context.c
OPENRM_CONTAINER_FLAGS = -Iopenrm_xp -I$(OPEN_GPU_DIR)/src/nvidia/inc -I$(OPEN_GPU_DIR)/src/nvidia/inc/libraries
CFLAGS = -DNVX_ENABLE_EXPERIMENTAL_XP_D3D9_HEAP=$(NVX_ENABLE_EXPERIMENTAL_XP_D3D9_HEAP) -DNVX_ENABLE_EXPERIMENTAL_GSP=$(EXPERIMENTAL_GSP) -DNVX_ENABLE_UNSAFE_GSP_PROBE=$(UNSAFE_GSP_PROBE) -DNVX_ENABLE_GR_CHANNEL_PROBE=$(NVX_ENABLE_GR_CHANNEL_PROBE) -DNVX_ENABLE_GR_PROMOTE_PROBE=$(NVX_ENABLE_GR_PROMOTE_PROBE) -DNVX_ENABLE_GR_SUBMISSION_PROBE=$(NVX_ENABLE_GR_SUBMISSION_PROBE) -DNVX_ENABLE_GR_UNPRIVILEGED_CONTEXT_PROBE=$(NVX_ENABLE_GR_UNPRIVILEGED_CONTEXT_PROBE) -DNVX_TRACE_HOTPATH=$(NVX_TRACE_HOTPATH) -DNVX_TRACE_ALLOCATIONS=$(NVX_TRACE_ALLOCATIONS) -DNVX_TRACE_FUNCTIONS=$(NVX_TRACE_FUNCTIONS) -DNVX_CAPTURE_NVC0_BATCHES=$(NVX_CAPTURE_NVC0_BATCHES) -DNVX_NVC0_PERF_SAMPLE_INTERVAL=$(NVX_NVC0_PERF_SAMPLE_INTERVAL) -Wall -Wextra -O2 -nostdlib -m64 -fno-builtin -fno-stack-protector $(OPENRM_CONTAINER_FLAGS) -I. -Iinclude -I$(OPEN_GPU_DIR)/src/nvidia/inc/kernel -I$(OPEN_GPU_DIR)/src/nvidia/generated -I$(OPEN_GPU_DIR)/src/nvidia/interface -I$(OPEN_GPU_DIR)/src/common/sdk/nvidia/inc -I$(OPEN_GPU_DIR)/src/common/inc -I$(OPEN_GPU_DIR)/src/nvidia/arch/nvalloc/common/inc -I$(OPEN_GPU_DIR)/src/nvidia/arch/nvalloc/unix/include -I$(OPEN_GPU_DIR)/src/nvidia/inc/libraries
CFLAGS32 = -DNVX_ENABLE_EXPERIMENTAL_XP_D3D9_HEAP=$(NVX_ENABLE_EXPERIMENTAL_XP_D3D9_HEAP) -DNVX_ENABLE_EXPERIMENTAL_GSP=$(EXPERIMENTAL_GSP) -DNVX_ENABLE_UNSAFE_GSP_PROBE=$(UNSAFE_GSP_PROBE) -DNVX_ENABLE_GR_CHANNEL_PROBE=$(NVX_ENABLE_GR_CHANNEL_PROBE) -DNVX_ENABLE_GR_PROMOTE_PROBE=$(NVX_ENABLE_GR_PROMOTE_PROBE) -DNVX_ENABLE_GR_SUBMISSION_PROBE=$(NVX_ENABLE_GR_SUBMISSION_PROBE) -DNVX_ENABLE_GR_UNPRIVILEGED_CONTEXT_PROBE=$(NVX_ENABLE_GR_UNPRIVILEGED_CONTEXT_PROBE) -DNVX_TRACE_HOTPATH=$(NVX_TRACE_HOTPATH) -DNVX_TRACE_ALLOCATIONS=$(NVX_TRACE_ALLOCATIONS) -DNVX_TRACE_FUNCTIONS=$(NVX_TRACE_FUNCTIONS) -DNVX_CAPTURE_NVC0_BATCHES=$(NVX_CAPTURE_NVC0_BATCHES) -DNVX_NVC0_PERF_SAMPLE_INTERVAL=$(NVX_NVC0_PERF_SAMPLE_INTERVAL) -Wall -Wextra -O2 -nostdlib -m32 -mno-80387 -mno-mmx -mno-sse -fno-builtin -fno-stack-protector $(OPENRM_CONTAINER_FLAGS) -I. -Iinclude -I$(OPEN_GPU_DIR)/src/nvidia/inc/kernel -I$(OPEN_GPU_DIR)/src/nvidia/generated -I$(OPEN_GPU_DIR)/src/nvidia/interface -I$(OPEN_GPU_DIR)/src/common/sdk/nvidia/inc -I$(OPEN_GPU_DIR)/src/common/inc -I$(OPEN_GPU_DIR)/src/nvidia/arch/nvalloc/common/inc -I$(OPEN_GPU_DIR)/src/nvidia/arch/nvalloc/unix/include -I$(OPEN_GPU_DIR)/src/nvidia/inc/libraries
CFLAGS += -DNVX_OPENRM_USE_UPSTREAM_MEMTRACK=1 -I$(OPEN_GPU_DIR)/src/nvidia/src/libraries
CFLAGS32 += -DNVX_OPENRM_USE_UPSTREAM_MEMTRACK=1 -I$(OPEN_GPU_DIR)/src/nvidia/src/libraries
CFLAGS += -I$(OPEN_GPU_DIR)/src/common/nvlink/inband/interface
CFLAGS32 += -I$(OPEN_GPU_DIR)/src/common/nvlink/inband/interface
CFLAGS += $(NVKMS_INCLUDE_FLAGS)
CFLAGS32 += $(NVKMS_INCLUDE_FLAGS)
CFLAGS += -I$(OPEN_GPU_DIR)/src/common/inc/swref/published
CFLAGS32 += -I$(OPEN_GPU_DIR)/src/common/inc/swref/published
LDFLAGS = -shared -Wl,--entry=DriverEntry -Wl,--subsystem,native:5.2 -nostartfiles -Wl,--image-base,0x10000 -Wl,--file-alignment,0x200 -Wl,--section-alignment,0x1000 -L. -lvideoprt -lntoskrnl -lhal
LDFLAGS32 = -shared -Wl,--entry=_DriverEntry@8 -Wl,--subsystem,native:5.1 -nostartfiles -Wl,--image-base,0x10000 -Wl,--file-alignment,0x200 -Wl,--section-alignment,0x1000 -lvideoprt -lntoskrnl -lhal -lgcc

nvx_openrm_policy_generated.c nvx_openrm_channel_flags_generated.h &: $(OPENRM_POLICY_INPUTS)
	python3 tools/import_openrm_policy.py $(OPEN_GPU_DIR) nvx_openrm_policy_generated.c

all: full full32

.PHONY: FORCE
FORCE:

nvxmp.sys: FORCE
nvxmp32.sys: FORCE

gsp_blob.o: ../dist_full/gsp_ga10x.bin
	cd .. && x86_64-w64-mingw32-objcopy -I binary -O pe-x86-64 -B i386:x86-64 dist_full/gsp_ga10x.bin src_driver/gsp_blob.o

gsp_blob32.o: ../dist_full/gsp_ga10x.bin
	cd .. && i686-w64-mingw32-objcopy -I binary -O pe-i386 -B i386 dist_full/gsp_ga10x.bin src_driver/gsp_blob32.o
	i686-w64-mingw32-objcopy --redefine-sym _binary_dist_full_gsp_ga10x_bin_start=__binary_dist_full_gsp_ga10x_bin_start --redefine-sym _binary_dist_full_gsp_ga10x_bin_end=__binary_dist_full_gsp_ga10x_bin_end gsp_blob32.o

gsp_tu10x_blob.o: ../dist_full/gsp_tu10x.bin
	cd .. && x86_64-w64-mingw32-objcopy -I binary -O pe-x86-64 -B i386:x86-64 dist_full/gsp_tu10x.bin src_driver/gsp_tu10x_blob.o

gsp_tu10x_blob32.o: ../dist_full/gsp_tu10x.bin
	cd .. && i686-w64-mingw32-objcopy -I binary -O pe-i386 -B i386 dist_full/gsp_tu10x.bin src_driver/gsp_tu10x_blob32.o
	i686-w64-mingw32-objcopy --redefine-sym _binary_dist_full_gsp_tu10x_bin_start=__binary_dist_full_gsp_tu10x_bin_start --redefine-sym _binary_dist_full_gsp_tu10x_bin_end=__binary_dist_full_gsp_tu10x_bin_end gsp_tu10x_blob32.o

nvxmp.sys: nvxmp.c nvx_gsp.c nvx_gr_clients.c nvx_gr_context.c nvx_gr_context.h nvx_mdl.c nvx_mdl.h nvx_mmu.c nvx_mmu.h nvx_vbe.c nvx_vbe.h nvx_fw.c nvx_fw.h nvx_vbios.c nvx_vbios.h nvx_gsp.h nvx_openrm_shim.c nvx_openrm_port.c nvx_openrm_os.c nvx_openrm_timer.c nvx_openrm_disabled.c nvx_openrm_lifecycle.c nvx_openrm_rmapi.c nvx_nvkms_rm.c nvx_nvkms_os.c nvx_openrm_containers.c $(OPENRM_POLICY) $(OPENRM_CONTAINERS) $(OPENRM_NVPORT) $(OPENRM_CONTAINER_HEADERS) nvx_openrm_channel_flags_generated.h nvx_openrm_policy_view.h nvx_openrm_shim.h miniport.h gsp_blob.o gsp_tu10x_blob.o nvxmp.def libvideoprt.a $(OPEN_GPU_DIR)/src/nvidia/src/libraries/msgq/msgq.c
	$(CC) $(CFLAGS) -o $@ nvxmp.c nvx_gsp.c nvx_gr_context.c nvx_mdl.c nvx_mmu.c nvx_vbe.c nvx_fw.c nvx_vbios.c nvx_rpc.c nvx_seq.c nvx_openrm_shim.c nvx_openrm_port.c nvx_openrm_os.c nvx_openrm_timer.c nvx_openrm_disabled.c nvx_openrm_lifecycle.c nvx_openrm_rmapi.c nvx_nvkms_rm.c nvx_nvkms_os.c nvx_openrm_containers.c $(OPENRM_POLICY) $(OPENRM_CONTAINERS) $(OPENRM_NVPORT) $(OPEN_GPU_DIR)/src/nvidia/src/libraries/msgq/msgq.c gsp_blob.o gsp_tu10x_blob.o nvxmp.def $(LDFLAGS)

nvxmp32.sys: nvxmp.c nvx_gsp.c nvx_gr_clients.c nvx_gr_context.c nvx_gr_context.h nvx_mdl.c nvx_mdl.h nvx_mmu.c nvx_mmu.h nvx_vbe.c nvx_vbe.h nvx_fw.c nvx_fw.h nvx_vbios.c nvx_gsp.h nvx_openrm_shim.c nvx_openrm_port.c nvx_openrm_os.c nvx_openrm_timer.c nvx_openrm_disabled.c nvx_openrm_lifecycle.c nvx_openrm_rmapi.c nvx_nvkms_rm.c nvx_nvkms_os.c nvx_openrm_containers.c $(OPENRM_POLICY) $(OPENRM_CONTAINERS) $(OPENRM_NVPORT) $(OPENRM_CONTAINER_HEADERS) nvx_openrm_channel_flags_generated.h nvx_openrm_policy_view.h nvx_openrm_shim.h miniport.h gsp_blob32.o gsp_tu10x_blob32.o $(OPEN_GPU_DIR)/src/nvidia/src/libraries/msgq/msgq.c
	$(CC32) $(CFLAGS32) -o $@ nvxmp.c nvx_gsp.c nvx_gr_context.c nvx_mdl.c nvx_mmu.c nvx_vbe.c nvx_fw.c nvx_vbios.c nvx_rpc.c nvx_seq.c nvx_openrm_shim.c nvx_openrm_port.c nvx_openrm_os.c nvx_openrm_timer.c nvx_openrm_disabled.c nvx_openrm_lifecycle.c nvx_openrm_rmapi.c nvx_nvkms_rm.c nvx_nvkms_os.c nvx_openrm_containers.c $(OPENRM_POLICY) $(OPENRM_CONTAINERS) $(OPENRM_NVPORT) $(OPEN_GPU_DIR)/src/nvidia/src/libraries/msgq/msgq.c gsp_blob32.o gsp_tu10x_blob32.o $(LDFLAGS32)

libvideoprt.a: videoprt.def
	x86_64-w64-mingw32-dlltool -d videoprt.def -l libvideoprt.a

clean:
	rm -f nvxmp.sys nvxmp32.sys libvideoprt.a gsp_blob.o gsp_blob32.o gsp_tu10x_blob.o gsp_tu10x_blob32.o

# Forked Mesa (NVX winsys/libdrm shims live in src/nvx and the nouveau winsys).
NVX_MESA ?= ../submodules/mesa

.PHONY: check
check:
	python3 ../test/audit_ampere_vertex_shader.py
	python3 ../test/generate_nvc0_address_pairs.py $(NVX_MESA) nvx_nvc0_address_pairs.h --check
	$(HOSTCC) -std=c11 -Wall -Wextra -Werror -fsanitize=address,undefined -g -I. -o /tmp/nvx-3d-abi-test tests/3d_abi_test.c
	ASAN_OPTIONS=detect_leaks=0 /tmp/nvx-3d-abi-test
	$(HOSTCC) -std=c11 -Wall -Wextra -Werror -fsanitize=address,undefined -g -I. -Iinclude -I$(NVX_MESA)/src/nvx -o /tmp/nvx-winsys-test $(NVX_MESA)/src/nvx/nvx_winsys.c $(NVX_MESA)/src/nvx/nvx_nouveau_device.c $(NVX_MESA)/src/nvx/nvx_nouveau_bo.c $(NVX_MESA)/src/nvx/nvx_nouveau_pushbuf.c $(NVX_MESA)/src/nvx/nvx_nouveau_screen.c ../test/nvx_winsys_test.c
	ASAN_OPTIONS=detect_leaks=0 /tmp/nvx-winsys-test
	$(HOSTCC) -std=c11 -Wall -Wextra -Werror -fsanitize=address,undefined -g -I. -Iinclude -I$(NVX_MESA)/src/nvx -I$(NVX_MESA)/src/nvx/xp_include -I$(NVX_MESA)/include -I$(NVX_MESA)/src/nouveau/drm -o /tmp/nvx-xf86drm-test $(NVX_MESA)/src/gallium/winsys/nouveau/drm/nvx_xf86drm.c $(NVX_MESA)/src/nvx/nvx_nouveau_bo.c $(NVX_MESA)/src/nvx/nvx_winsys.c ../test/xf86drm_shim_test.c
	ASAN_OPTIONS=detect_leaks=0 /tmp/nvx-xf86drm-test
	i686-w64-mingw32-gcc -std=c11 -Wall -Wextra -Werror -c -I. -Iinclude -I$(NVX_MESA)/src/nvx/xp_include -I$(NVX_MESA)/include -I$(NVX_MESA)/src/nouveau/drm -o /tmp/nvx-xf86drm-x86.o $(NVX_MESA)/src/gallium/winsys/nouveau/drm/nvx_xf86drm.c
	x86_64-w64-mingw32-gcc -std=c11 -Wall -Wextra -Werror -c -I. -Iinclude -I$(NVX_MESA)/src/nvx/xp_include -I$(NVX_MESA)/include -I$(NVX_MESA)/src/nouveau/drm -o /tmp/nvx-xf86drm-x64.o $(NVX_MESA)/src/gallium/winsys/nouveau/drm/nvx_xf86drm.c
	i686-w64-mingw32-gcc -std=c11 -Wall -Wextra -Werror -c -I. -Iinclude -I$(NVX_MESA)/src/nvx -o /tmp/nvx-nouveau-pushbuf-x86.o $(NVX_MESA)/src/nvx/nvx_nouveau_pushbuf.c
	x86_64-w64-mingw32-gcc -std=c11 -Wall -Wextra -Werror -c -I. -Iinclude -I$(NVX_MESA)/src/nvx -o /tmp/nvx-nouveau-pushbuf-x64.o $(NVX_MESA)/src/nvx/nvx_nouveau_pushbuf.c
	i686-w64-mingw32-gcc -std=c11 -Wall -Wextra -Werror -c -I. -Iinclude -I$(NVX_MESA)/src/nvx -o /tmp/nvx-nouveau-screen-x86.o $(NVX_MESA)/src/nvx/nvx_nouveau_screen.c
	x86_64-w64-mingw32-gcc -std=c11 -Wall -Wextra -Werror -c -I. -Iinclude -I$(NVX_MESA)/src/nvx -o /tmp/nvx-nouveau-screen-x64.o $(NVX_MESA)/src/nvx/nvx_nouveau_screen.c
	i686-w64-mingw32-gcc -std=c11 -Wall -Wextra -Werror -c -I. -Iinclude -I$(NVX_MESA)/src/nvx -o /tmp/nvx-nouveau-device-x86.o $(NVX_MESA)/src/nvx/nvx_nouveau_device.c
	x86_64-w64-mingw32-gcc -std=c11 -Wall -Wextra -Werror -c -I. -Iinclude -I$(NVX_MESA)/src/nvx -o /tmp/nvx-nouveau-device-x64.o $(NVX_MESA)/src/nvx/nvx_nouveau_device.c
	i686-w64-mingw32-gcc -std=c11 -Wall -Wextra -Werror -c -I. -Iinclude -I$(NVX_MESA)/src/nvx -o /tmp/nvx-nouveau-bo-x86.o $(NVX_MESA)/src/nvx/nvx_nouveau_bo.c
	x86_64-w64-mingw32-gcc -std=c11 -Wall -Wextra -Werror -c -I. -Iinclude -I$(NVX_MESA)/src/nvx -o /tmp/nvx-nouveau-bo-x64.o $(NVX_MESA)/src/nvx/nvx_nouveau_bo.c
	i686-w64-mingw32-gcc -std=c11 -Wall -Wextra -Werror -c -I. -o /tmp/nvx-3d-abi-x86.o tests/3d_abi_test.c
	x86_64-w64-mingw32-gcc -std=c11 -Wall -Wextra -Werror -c -I. -o /tmp/nvx-3d-abi-x64.o tests/3d_abi_test.c
	$(HOSTCC) -std=c11 -Wall -Wextra -Werror -fsanitize=address,undefined -g -I. -o /tmp/nvx-gr-context-test tests/gr_context_test.c nvx_gr_context.c
	ASAN_OPTIONS=detect_leaks=0 /tmp/nvx-gr-context-test
	$(HOSTCC) -std=c11 -Wall -Wextra -Werror -fsanitize=address,undefined -g -I. -o /tmp/nvx-display-test tests/display_test.c
	ASAN_OPTIONS=detect_leaks=0 /tmp/nvx-display-test
	$(HOSTCC) -std=c11 -Wall -Wextra -Werror -fsanitize=address,undefined -g -I. -o /tmp/nvx-mmu-test tests/mmu_test.c nvx_mmu.c
	ASAN_OPTIONS=detect_leaks=0 /tmp/nvx-mmu-test
	$(HOSTCC) -std=c11 -Wall -Wextra -Werror -fsanitize=address,undefined -g -I. -o /tmp/nvx-seq-test tests/seq_test.c nvx_seq.c
	ASAN_OPTIONS=detect_leaks=0 /tmp/nvx-seq-test
	$(HOSTCC) -std=c11 -Wall -Wextra -Werror -fsanitize=address,undefined -g -I. -o /tmp/nvx-rpc-test tests/rpc_test.c nvx_rpc.c
	ASAN_OPTIONS=detect_leaks=0 /tmp/nvx-rpc-test
	$(HOSTCC) -std=c11 -Wall -Wextra -Werror -fsanitize=address,undefined -g -I. -o /tmp/nvx-firmware-test tests/firmware_test.c nvx_fw.c
	ASAN_OPTIONS=detect_leaks=0 /tmp/nvx-firmware-test
	sh tests/run_vbe_host_test.sh
	sh tests/run_openrm_shim_test.sh
	sh tests/run_openrm_port_test.sh
	$(HOSTCC) -std=c11 -Wall -Wextra -Werror -fsanitize=address,undefined -g -I. -Iinclude -I$(OPEN_GPU_DIR)/src/common/sdk/nvidia/inc -I$(OPEN_GPU_DIR)/src/common/inc -I$(OPEN_GPU_DIR)/src/nvidia/arch/nvalloc/common/inc -I$(OPEN_GPU_DIR)/src/nvidia/inc/libraries -o /tmp/nvx-vbios-test tests/vbios_test.c nvx_vbios.c
	ASAN_OPTIONS=detect_leaks=0 /tmp/nvx-vbios-test

# Compile a representative OpenRM initialization/FIFO core slice for both XP
# architectures. This validates headers and ABI assumptions only; it does not
# link or run RM and does not stand in for the NT NvPort backend.
.PHONY: openrm-core-compile
openrm-core-compile:
	./tools/compile_openrm_core.sh

# Compile the shared OpenRM 535 source manifest against XP OS/NvPort headers.
# This is diagnostic only; it does not link or run an RM instance.
.PHONY: openrm-manifest-compile
openrm-manifest-compile:
	./tools/compile_openrm_manifest.sh

# Link the complete OpenRM manifest with the XP miniport entry, XP OS adapters,
# existing display support, and family firmware into production miniport PEs.
OPENRM_FULL_DRIVER_OUT ?= /tmp/nvx-openrm-production-driver
OPENRM_RELINK ?= 0
.PHONY: openrm-full-driver
openrm-full-driver: libvideoprt.a nvx_openrm_policy_generated.c nvx_openrm_channel_flags_generated.h
	NVX_OPENRM_INCLUDE_UNIX_OS=1 NVX_OPENRM_INCLUDE_OSINIT=1 \
	NVX_OPENRM_INIT_SUPPORT=1 NVX_OPENRM_BUILD_FULL_DRIVER=1 \
	NVX_OPENRM_RELINK=1 \
	NVX_OPENRM_KEEP_OUTPUT=1 NVX_OPENRM_OUTPUT_DIR=$(OPENRM_FULL_DRIVER_OUT) \
	./tools/compile_openrm_manifest.sh

.PHONY: openrm-production-driver
openrm-production-driver: libvideoprt.a nvx_openrm_policy_generated.c nvx_openrm_channel_flags_generated.h
	NVX_OPENRM_INCLUDE_UNIX_OS=1 NVX_OPENRM_INCLUDE_OSINIT=1 \
	NVX_OPENRM_INIT_SUPPORT=1 NVX_OPENRM_BUILD_FULL_DRIVER=1 \
	NVX_OPENRM_RELINK=$(OPENRM_RELINK) \
	NVX_OPENRM_KEEP_OUTPUT=1 \
	NVX_ENABLE_EXPERIMENTAL_XP_D3D9_HEAP=$(NVX_ENABLE_EXPERIMENTAL_XP_D3D9_HEAP) \
	NVX_OPENRM_OUTPUT_DIR=$(OPENRM_FULL_DRIVER_OUT) \
	./tools/compile_openrm_manifest.sh
	cp $(OPENRM_FULL_DRIVER_OUT)/nvxmp-openrm.sys nvxmp.sys
	cp $(OPENRM_FULL_DRIVER_OUT)/nvxmp-openrm32.sys nvxmp32.sys

# Windows NT 4.0 x86 miniport: the production link plus the NT4 import shim
# (src_nt4/nvx_nt4_shim.o) and a 4.0 subsystem stamp. src_nt4's `dist`
# applies the NT4 PE version/checksum fixup.
OPENRM_NT4_OUT ?= /tmp/nvx-openrm-nt4
.PHONY: openrm-nt4-driver
openrm-nt4-driver: libvideoprt.a nvx_openrm_policy_generated.c nvx_openrm_channel_flags_generated.h
	$(MAKE) -C ../src_nt4 all
	NVX_OPENRM_ARCHES=x86 NVX_SUBSYSTEM_VERSION=4.0 NVX_FW_EXTERNAL=1 \
	NVX_SYSMEM_ALWAYS_COHERENT=1 \
	NVX_EXTRA_LINK_OBJECTS=$(abspath ../src_nt4/build/nvx_nt4_shim.o) \
	NVX_OPENRM_UNLOAD_STALE_WPR2=1 \
	NVX_OPENRM_INCLUDE_UNIX_OS=1 NVX_OPENRM_INCLUDE_OSINIT=1 \
	NVX_OPENRM_INIT_SUPPORT=1 NVX_OPENRM_BUILD_FULL_DRIVER=1 \
	NVX_OPENRM_RELINK=$(OPENRM_RELINK) \
	NVX_OPENRM_KEEP_OUTPUT=1 \
	NVX_OPENRM_OUTPUT_DIR=$(OPENRM_NT4_OUT) \
	./tools/compile_openrm_manifest.sh

# Diagnostic x86 NVX/OpenRM link through NT 3.1 compatibility shims.
OPENRM_NT31_NVX_OUT ?= /tmp/nvx-openrm-nt31-nvx
.PHONY: openrm-nt31-nvx-driver
openrm-nt31-nvx-driver: libvideoprt.a nvx_openrm_policy_generated.c nvx_openrm_channel_flags_generated.h
	$(MAKE) -C ../src_nt31 nvx-shim
	NVX_SYSMEM_ALWAYS_COHERENT=1 NVX_OPENRM_ARCHES=x86 NVX_SUBSYSTEM_VERSION=3.10 NVX_NT31=1 \
	NVX_EXTRA_LINK_OBJECTS="$(abspath ../src_nt31/build/nvx_nt4_shim_nt31.o) $(abspath ../src_nt31/build/nvx_nt31_timing_shim.o)" \
	NVX_EXTRA_IMPORT_LIBRARIES="$(abspath ../src_nt31/build/libnt31.a)" \
	NVX_OPENRM_UNLOAD_STALE_WPR2=1 \
	NVX_OPENRM_INCLUDE_UNIX_OS=1 NVX_OPENRM_INCLUDE_OSINIT=1 \
	NVX_OPENRM_INIT_SUPPORT=1 NVX_OPENRM_BUILD_FULL_DRIVER=1 \
	NVX_OPENRM_RELINK=$(OPENRM_RELINK) \
	NVX_OPENRM_KEEP_OUTPUT=1 \
	NVX_OPENRM_OUTPUT_DIR=$(OPENRM_NT31_NVX_OUT) \
	./tools/compile_openrm_manifest.sh
	python3 ../src_nt31/tools/pefix_nt31.py $(OPENRM_NT31_NVX_OUT)/nvxmp-openrm32.sys nonpaged
	python3 ../src_nt31/tools/chkimp.py $(OPENRM_NT31_NVX_OUT)/nvxmp-openrm32.sys


# Compile the upstream NVKMS and DPLib sources with both XP toolchains. This
# validates source compatibility; linking/runtime still require XP OS shims.
NVKMS_XP_OUT ?= /tmp/nvx-nvkms-xp
.PHONY: nvkms-xp-compile
nvkms-xp-compile:
	NVX_NVKMS_OUTPUT_DIR=$(NVKMS_XP_OUT) ./tools/compile_nvkms_manifest.sh

.PHONY: nvkms-rm-shim-compile
nvkms-rm-shim-compile:
	$(CC) $(CFLAGS) $(NVX_NVKMS_SHIM_FLAGS) -DNVRM -DNVX_OPENRM_FULL_RM=1 -c nvx_nvkms_rm.c -o /tmp/nvx_nvkms_rm_x64.o
	$(CC32) $(CFLAGS32) $(NVX_NVKMS_SHIM_FLAGS) -DNVRM -DNVX_OPENRM_FULL_RM=1 -c nvx_nvkms_rm.c -o /tmp/nvx_nvkms_rm_x86.o
	$(CC) $(CFLAGS) -I../submodules/open-gpu-kernel-modules/src/common/unix/common/inc -DNVX_OPENRM_FULL_RM=1 -c nvx_nvkms_os.c -o /tmp/nvx_nvkms_os_x64.o
	$(CC32) $(CFLAGS32) -I../submodules/open-gpu-kernel-modules/src/common/unix/common/inc -DNVX_OPENRM_FULL_RM=1 -c nvx_nvkms_os.c -o /tmp/nvx_nvkms_os_x86.o

NVX_NVKMS_SHIM_FLAGS = -I$(OPEN_GPU_DIR)/src/nvidia/arch/nvalloc/unix/include -I$(OPEN_GPU_DIR)/src/nvidia/inc/os -I$(OPEN_GPU_DIR)/src/common/shared/inc -I$(OPEN_GPU_DIR)/src/nvidia/inc/libraries -I$(OPEN_GPU_DIR)/src/common/inc -I$(OPEN_GPU_DIR)/src/common/inc/swref -I$(OPEN_GPU_DIR)/src/common/inc/swref/published

HOSTCC ?= cc

.PHONY: package package-full package-probe full full-gr-probe probe
package: all
	cp nvxmp.sys ../dist/nvxmp.sys
	genisoimage -quiet -J -R -o ../nvx_driver.iso ../dist

# XP release builds use the upstream OpenRM lifecycle for device initialization.
# The handwritten GSP path remains available only through explicit diagnostic
# targets and is not selected by `all`, `full`, or `full32`.
full full32: openrm-production-driver

package-full: EXPERIMENTAL_GSP=1
package-full: all
	[ ! -f ../dist/nvxdisp.dll ] || cp ../dist/nvxdisp.dll ../dist_full/nvxdisp.dll
	cp nvxmp.sys ../dist_full/nvxmp.sys
	mkdir -p ../vm/disks
	genisoimage -quiet -J -R -o ../vm/disks/nvx_driver_full.iso ../dist_full

# This deliberately unsafe diagnostic reproduces the SEC2 0x91 result without
# being confused with the boot-safe full-development package.
probe: EXPERIMENTAL_GSP=1
probe: UNSAFE_GSP_PROBE=1
probe: nvxmp.sys

# The RM-managed GR channel setup is included in normal full builds. The
# dedicated target remains useful for isolating it from other probe options.
full-gr-probe: EXPERIMENTAL_GSP=1
full-gr-probe: NVX_ENABLE_GR_CHANNEL_PROBE=1
full-gr-probe: nvxmp.sys

package-probe: EXPERIMENTAL_GSP=1
package-probe: UNSAFE_GSP_PROBE=1
package-probe: all
	mkdir -p ../dist_probe
	cp ../dist_full/nvx.inf ../dist_full/gsp_ga10x.bin ../dist_probe/
	cp ../dist/nvxdisp.dll ../dist_probe/nvxdisp.dll
	cp nvxmp.sys ../dist_probe/nvxmp.sys
	genisoimage -quiet -J -R -o ../nvx_driver_probe.iso ../dist_probe

# Strict upstream RM link diagnostic. Unlike the legacy full/full32 builds,
# this enables the actual RM lifecycle and fails on missing OS contracts.
.PHONY: openrm-link-check
openrm-link-check: libvideoprt.a
	NVX_OPENRM_KEEP_OUTPUT=1 NVX_OPENRM_DIRECT_LINK=1 NVX_OPENRM_FINAL_LINK=1 NVX_OPENRM_INCLUDE_OSINIT=1 NVX_OPENRM_INCLUDE_UNIX_OS=1 ./tools/compile_openrm_manifest.sh
