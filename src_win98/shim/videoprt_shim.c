#include <stdint.h>
#include <stddef.h>
#include "videoprt_shim.h"
#include "miniport.h"
#include "nvx_gsp.h"

/* VMM Service Call signatures */
extern void * __attribute__((stdcall)) _MapPhysToLinear(uint32_t physAddr, uint32_t nBytes, uint32_t flags);
extern void * __attribute__((stdcall)) _PageAllocate(uint32_t nPages, uint32_t pType, uint32_t VM, uint32_t AlignMask, uint32_t minPhys, uint32_t maxPhys, uint32_t *PhysAddr, uint32_t flags);
extern int    __attribute__((stdcall)) _PageFree(void *hMem, uint32_t flags);
extern uint32_t __attribute__((stdcall)) _CopyPageTable(uint32_t LinPgNum, uint32_t nPages, void *Buffer, uint32_t Flags);
extern void   __attribute__((stdcall)) Out_Debug_String(const char *str);

/* Device extensions for Primary and Secondary heads */
NVX_DEVICE_EXTENSION *g_pPrimaryDevExt;
#define g_PrimaryDevExt (*g_pPrimaryDevExt)
#if !NVX_WIN98_SINGLE_MONITOR
static NVX_DEVICE_EXTENSION *g_pSecondaryDevExt;
#define g_SecondaryDevExt (*g_pSecondaryDevExt)
#endif

static ULONG g_NvxShimCurrentProcessId = 1;
static PVIDEO_HW_START_IO g_NvxMiniportStartIo;
static volatile ULONG g_NvxMiniportDispatchBusy;
static ULONG64 g_NvxScanoutGpuVa;

typedef struct NVX_VXD_POOL_HEADER {
    uint32_t signature;
    uint32_t pages;
} NVX_VXD_POOL_HEADER;

#define NVX_VXD_POOL_SIGNATURE 0x504e584eU

/* I/O Port helpers */
static inline void outl(uint16_t port, uint32_t val) {
    __asm__ __volatile__("outl %0, %1" : : "a"(val), "Nd"(port));
}
static inline uint32_t inl(uint16_t port) {
    uint32_t val;
    __asm__ __volatile__("inl %1, %0" : "=a"(val) : "Nd"(port));
    return val;
}
static inline void outb(uint16_t port, uint8_t val) {
    __asm__ __volatile__("outb %0, %1" : : "a"(val), "Nd"(port));
}
static inline uint8_t inb(uint16_t port) {
    uint8_t val;
    __asm__ __volatile__("inb %1, %0" : "=a"(val) : "Nd"(port));
    return val;
}

/* COM1 Direct Serial Logging */
static void NvxShimLog(const char *str) {
    while (*str) {
        if (*str == '\n') {
            for (volatile uint32_t to = 0; (inb(0x3FD) & 0x20) == 0 && to < 100000; to++);
            outb(0x3F8, '\r');
        }
        for (volatile uint32_t to = 0; (inb(0x3FD) & 0x20) == 0 && to < 100000; to++);
        outb(0x3F8, (uint8_t)*str++);
    }
}

static void NvxShimLogHex(uint32_t val) {
    char buf[9];
    const char hex[] = "0123456789ABCDEF";
    for (int i = 7; i >= 0; i--) {
        buf[i] = hex[val & 0xF];
        val >>= 4;
    }
    buf[8] = '\0';
    NvxShimLog(buf);
}

/* VideoPort Register Access */
ULONG VPAPI VideoPortReadRegisterUlong(PULONG Register) {
    return *(volatile ULONG *)Register;
}

VOID VPAPI VideoPortWriteRegisterUlong(PULONG Register, ULONG Value) {
    *(volatile ULONG *)Register = Value;
}

UCHAR VPAPI VideoPortReadRegisterUchar(PUCHAR Register) {
    return *(volatile UCHAR *)Register;
}

VOID VPAPI VideoPortWriteRegisterUchar(PUCHAR Register, UCHAR Value) {
    *(volatile UCHAR *)Register = Value;
}

USHORT VPAPI VideoPortReadRegisterUshort(PUSHORT Register) {
    return *(volatile USHORT *)Register;
}

VOID VPAPI VideoPortWriteRegisterUshort(PUSHORT Register, USHORT Value) {
    *(volatile USHORT *)Register = Value;
}

/* VideoPort Memory / Device Base */
PVOID VPAPI VideoPortGetDeviceBase(PVOID HwDeviceExtension, PHYSICAL_ADDRESS IoAddress, ULONG NumberOfBytes, UCHAR InIoSpace) {
    (void)HwDeviceExtension; (void)InIoSpace;
    uint32_t phys = IoAddress.LowPart;
    void *virt = _MapPhysToLinear(phys, NumberOfBytes, 0);
    if (virt == (void *)0xFFFFFFFF) {
        NvxShimLog("NVX [SHIM]: _MapPhysToLinear failed for phys=0x");
        NvxShimLogHex(phys);
        NvxShimLog("\n");
        return NULL;
    }
    return virt;
}

VOID VPAPI VideoPortFreeDeviceBase(PVOID HwDeviceExtension, PVOID MappedAddress) {
    (void)HwDeviceExtension; (void)MappedAddress;
}

VP_STATUS VPAPI VideoPortMapMemory(PVOID HwDeviceExtension, PHYSICAL_ADDRESS PhysicalAddress, PULONG Length, PULONG InIoSpace, PVOID *VirtualAddress) {
    (void)HwDeviceExtension; (void)InIoSpace;
    if (!VirtualAddress || !Length) return ERROR_INVALID_PARAMETER;
    uint32_t phys = PhysicalAddress.LowPart;
    *VirtualAddress = _MapPhysToLinear(phys, *Length, 0);
    return (*VirtualAddress != (PVOID)-1 && *VirtualAddress != NULL) ? NO_ERROR : ERROR_INVALID_PARAMETER;
}

VP_STATUS VPAPI VideoPortUnmapMemory(PVOID HwDeviceExtension, PVOID VirtualAddress, HANDLE ProcessHandle) {
    (void)HwDeviceExtension; (void)VirtualAddress; (void)ProcessHandle;
    return NO_ERROR;
}

/* VideoPort DMA Common Buffer Allocation using VMM _PageAllocate */
PVOID VPAPI VideoPortAllocateCommonBuffer(PVOID HwDeviceExtension, PVOID DmaAdapter, ULONG DesiredLength, PPHYSICAL_ADDRESS LogicalAddress, BOOLEAN CacheEnabled, PVOID Reserved) {
    (void)HwDeviceExtension; (void)DmaAdapter; (void)CacheEnabled; (void)Reserved;
    uint32_t pages = (DesiredLength + 4095) / 4096;
    uint32_t phys = 0;

    /* VMM _PageAllocate flags:
     * PAGEZEROINIT (0x0001) | PAGEUSEALIGN (0x0002) | PAGECONTIG (0x0004) | PAGEFIXED (0x0008) = 0x000F
     * pType = 1 (PG_SYS: system global non-pageable memory)
     * minPhys = 0, maxPhys = 0x000FFFFF (pages up to 4GB)
     */
    void *virt = _PageAllocate(pages, 1 /* PG_SYS */, 0, 0, 0, 0x000FFFFF, &phys, 0x0000000F);
    if (!virt) {
        /* Fallback without zero-init */
        virt = _PageAllocate(pages, 1 /* PG_SYS */, 0, 0, 0, 0x000FFFFF, &phys, 0x0000000E);
    }
    if (!virt) {
        /* Fallback with unconstrained pages */
        virt = _PageAllocate(pages, 1 /* PG_SYS */, 0, 0, 0, 0x000FFFFF, &phys, 0x0000000B);
    }
    if (!virt) {
        NvxShimLog("NVX [SHIM]: _PageAllocate failed!\n");
        return NULL;
    }

    uint32_t physAddr = (phys != 0 && phys < 0x100000) ? (phys << 12) : phys;

    /* If phys is still 0, query PTE via _CopyPageTable */
    if (physAddr == 0) {
        uint32_t pte = 0;
        uint32_t ret = _CopyPageTable(((uint32_t)virt) >> 12, 1, &pte, 0);
        NvxShimLog("NVX [SHIM]: _CopyPageTable ret=0x");
        NvxShimLogHex(ret);
        NvxShimLog(" pte=0x");
        NvxShimLogHex(pte);
        NvxShimLog("\n");
        if (ret > 0 && (pte & 0xFFFFF000)) {
            physAddr = (pte & 0xFFFFF000);
        }
    }

    if (LogicalAddress) {
        LogicalAddress->LowPart = physAddr;
        LogicalAddress->HighPart = 0;
    }
    NvxShimLog("NVX [SHIM]: CommonBuffer Virt=0x");
    NvxShimLogHex((uint32_t)virt);
    NvxShimLog(" Phys=0x");
    NvxShimLogHex(physAddr);
    NvxShimLog("\n");
    return virt;
}

VOID VPAPI VideoPortFreeCommonBuffer(PVOID HwDeviceExtension, ULONG Length, PVOID VirtualAddress, PHYSICAL_ADDRESS LogicalAddress, BOOLEAN CacheEnabled) {
    (void)HwDeviceExtension; (void)Length; (void)LogicalAddress; (void)CacheEnabled;
    if (VirtualAddress) {
        _PageFree(VirtualAddress, 0);
    }
}

PVOID VPAPI VideoPortGetDmaAdapter(PVOID HwDeviceExtension, PVP_DEVICE_DESCRIPTION DeviceDescription) {
    (void)HwDeviceExtension; (void)DeviceDescription;
    return (PVOID)1; /* non-NULL dummy handle */
}

VOID VPAPI VideoPortPutDmaAdapter(PVOID HwDeviceExtension, PVOID DmaAdapter) {
    (void)HwDeviceExtension; (void)DmaAdapter;
}

/* VideoPort PCI Bus Data via Port 0xCF8 / 0xCFC */
static uint32_t PciReadConfig32(uint8_t bus, uint8_t dev, uint8_t func, uint8_t offset) {
    uint32_t addr = 0x80000000UL | ((uint32_t)bus << 16) | ((uint32_t)dev << 11) | ((uint32_t)func << 8) | (offset & 0xFC);
    outl(0xCF8, addr);
    return inl(0xCFC);
}

static void PciWriteConfig32(uint8_t bus, uint8_t dev, uint8_t func, uint8_t offset, uint32_t val) {
    uint32_t addr = 0x80000000UL | ((uint32_t)bus << 16) | ((uint32_t)dev << 11) | ((uint32_t)func << 8) | (offset & 0xFC);
    outl(0xCF8, addr);
    outl(0xCFC, val);
}

ULONG VPAPI VideoPortGetBusData(PVOID HwDeviceExtension, BUS_DATA_TYPE BusDataType, ULONG SlotNumber, PVOID Buffer, ULONG Offset, ULONG Length) {
    (void)HwDeviceExtension; (void)BusDataType;
    uint8_t bus = 0;
    uint8_t dev = (SlotNumber >> 3) & 0x1F;
    uint8_t func = SlotNumber & 0x07;
    uint8_t *dest = (uint8_t *)Buffer;

    for (ULONG i = 0; i < Length; i++) {
        uint8_t curOff = (uint8_t)(Offset + i);
        uint32_t dwordVal = PciReadConfig32(bus, dev, func, curOff & ~3);
        dest[i] = (uint8_t)(dwordVal >> ((curOff & 3) * 8));
    }
    return Length;
}

ULONG VPAPI VideoPortSetBusData(PVOID HwDeviceExtension, BUS_DATA_TYPE BusDataType, ULONG SlotNumber, PVOID Buffer, ULONG Offset, ULONG Length) {
    (void)HwDeviceExtension; (void)BusDataType;
    uint8_t bus = 0;
    uint8_t dev = (SlotNumber >> 3) & 0x1F;
    uint8_t func = SlotNumber & 0x07;
    const uint8_t *src = (const uint8_t *)Buffer;

    for (ULONG i = 0; i < Length; i++) {
        uint8_t curOff = (uint8_t)(Offset + i);
        uint32_t regOff = curOff & ~3;
        uint32_t dwordVal = PciReadConfig32(bus, dev, func, regOff);
        uint32_t shift = (curOff & 3) * 8;
        dwordVal &= ~(0xFFUL << shift);
        dwordVal |= ((uint32_t)src[i] << shift);
        PciWriteConfig32(bus, dev, func, regOff, dwordVal);
    }
    return Length;
}

/* VideoPort Access Ranges */
VP_STATUS VPAPI VideoPortGetAccessRanges(
    PVOID HwDeviceExtension,
    ULONG NumPathRanges,
    PVOID PathRange,
    ULONG NumAccessRanges,
    PVIDEO_ACCESS_RANGE AccessRanges,
    PVOID VendorId,
    PVOID DeviceId,
    PULONG Slot
) {
    (void)HwDeviceExtension; (void)NumPathRanges; (void)PathRange;
    (void)VendorId; (void)DeviceId;
    if (!AccessRanges || NumAccessRanges < 4) return ERROR_INVALID_PARAMETER;

    /* The miniport is loaded for a PCI ID from NVX.INF. Locate its NVIDIA
       display-class function instead of assuming a particular slot or GPU. */
    uint8_t bus = 0, dev = 0, func = 0;
    uint8_t found = 0;
    for (uint8_t candidateDev = 0; candidateDev < 32 && !found;
         ++candidateDev) {
        for (uint8_t candidateFunc = 0; candidateFunc < 8; ++candidateFunc) {
            uint32_t id = PciReadConfig32(bus, candidateDev, candidateFunc, 0x00);
            uint32_t classCode = PciReadConfig32(bus, candidateDev,
                                                 candidateFunc, 0x08);
            if ((id & 0xffffU) == 0x10deU &&
                ((classCode >> 16) & 0xffffU) == 0x0300U) {
                dev = candidateDev;
                func = candidateFunc;
                found = 1;
                break;
            }
        }
    }
    if (!found)
        return ERROR_DEV_NOT_EXIST;

    uint32_t bar0 = PciReadConfig32(bus, dev, func, 0x10) & ~0xF;
    uint32_t bar1 = PciReadConfig32(bus, dev, func, 0x14) & ~0xF;
    uint32_t bar2 = PciReadConfig32(bus, dev, func, 0x1C) & ~0xF;
    uint32_t bar3 = PciReadConfig32(bus, dev, func, 0x24) & ~0x3;

    if (Slot) *Slot = (dev << 3) | func;

    AccessRanges[0].RangeStart.LowPart = bar0 ? bar0 : 0xFD000000;
    AccessRanges[0].RangeStart.HighPart = 0;
    AccessRanges[0].RangeLength = 0x01000000; /* 16 MB */
    AccessRanges[0].RangeInIoSpace = 0;

    AccessRanges[1].RangeStart.LowPart = bar1 ? bar1 : 0xE0000000;
    AccessRanges[1].RangeStart.HighPart = 0;
    AccessRanges[1].RangeLength = 0x10000000; /* 256 MB */
    AccessRanges[1].RangeInIoSpace = 0;

    AccessRanges[2].RangeStart.LowPart = bar2 ? bar2 : 0xF0000000;
    AccessRanges[2].RangeStart.HighPart = 0;
    AccessRanges[2].RangeLength = 0x02000000; /* 32 MB */
    AccessRanges[2].RangeInIoSpace = 0;

    AccessRanges[3].RangeStart.LowPart = bar3 ? bar3 : 0xC000;
    AccessRanges[3].RangeStart.HighPart = 0;
    AccessRanges[3].RangeLength = 0x80;
    AccessRanges[3].RangeInIoSpace = 1;

    return NO_ERROR;
}

VP_STATUS VPAPI VideoPortCreateSecondaryDisplay(PVOID HwDeviceExtension, PVOID *SecondaryDeviceExtension, ULONG Flag) {
    (void)HwDeviceExtension; (void)Flag;
    if (!SecondaryDeviceExtension) return ERROR_INVALID_PARAMETER;
#if NVX_WIN98_SINGLE_MONITOR
    *SecondaryDeviceExtension = NULL;
    return ERROR_NOT_SUPPORTED;
#else
    *SecondaryDeviceExtension = (PVOID)&g_SecondaryDevExt;
    return NO_ERROR;
#endif
}

VP_STATUS VPAPI VideoPortEnumerateChildren(PVOID HwDeviceExtension, PVOID Reserved) {
    (void)HwDeviceExtension; (void)Reserved;
    return NO_ERROR;
}

VOID VPAPI VideoPortStallExecution(ULONG Microseconds) {
    for (volatile ULONG i = 0; i < Microseconds * 20; i++) {
        __asm__ __volatile__("outb %%al, $0x80" : : : "memory");
    }
}

VOID VPAPI VideoPortZeroMemory(PVOID Destination, ULONG Length) {
    if (Destination && Length) {
        uint8_t *d = (uint8_t *)Destination;
        while (Length--) *d++ = 0;
    }
}

VOID VPAPI VideoPortMoveMemory(PVOID Destination, PVOID Source, ULONG Length) {
    if (Destination && Source && Length) {
        uint8_t *d = (uint8_t *)Destination;
        const uint8_t *s = (const uint8_t *)Source;
        if (d < s) {
            while (Length--) *d++ = *s++;
        } else {
            d += Length; s += Length;
            while (Length--) *--d = *--s;
        }
    }
}

VOID VideoPortDebugPrint(VIDEO_DEBUG_LEVEL DebugPrintLevel, PCSTR DebugMessage, ...) {
    (void)DebugPrintLevel;
    (void)DebugMessage;
}

/* Win98 / NT Shims */
UCHAR __attribute__((stdcall)) KeGetCurrentIrql(VOID) {
    return 0;
}

uint32_t __attribute__((stdcall)) ZwCreateFile(void *a, uint32_t b, void *c, void *d, void *e, uint32_t f, uint32_t g, uint32_t h, uint32_t i, void *j, uint32_t k) {
    (void)a;(void)b;(void)c;(void)d;(void)e;(void)f;(void)g;(void)h;(void)i;(void)j;(void)k;
    return 0xC0000002;
}

uint32_t __attribute__((stdcall)) ZwWriteFile(void *a, void *b, void *c, void *d, void *e, void *f, uint32_t g, void *h, void *i) {
    (void)a;(void)b;(void)c;(void)d;(void)e;(void)f;(void)g;(void)h;(void)i;
    return 0xC0000002;
}

/* Basic C runtime memory routines */
void *memset(void *s, int c, size_t n) {
    uint8_t *p = (uint8_t *)s;
    while (n--) *p++ = (uint8_t)c;
    return s;
}

void *memmove(void *dest, const void *src, size_t n) {
    VideoPortMoveMemory(dest, (PVOID)src, n);
    return dest;
}

void *memcpy(void *dest, const void *src, size_t n) {
    return memmove(dest, src, n);
}

size_t strlen(const char *s) {
    size_t len = 0;
    while (*s++) len++;
    return len;
}

int strcmp(const char *s1, const char *s2) {
    while (*s1 && (*s1 == *s2)) { s1++; s2++; }
    return *(const unsigned char *)s1 - *(const unsigned char *)s2;
}

int strncmp(const char *s1, const char *s2, size_t n) {
    while (n && *s1 && (*s1 == *s2)) { s1++; s2++; n--; }
    if (n == 0) return 0;
    return *(const unsigned char *)s1 - *(const unsigned char *)s2;
}

/* VideoPortInitialize for Windows 98 SE */
ULONG VPAPI VideoPortInitialize(PVOID Context1, PVOID Context2, PVIDEO_HW_INITIALIZATION_DATA HwInitData, PVOID HwContext) {
    (void)Context1; (void)Context2; (void)HwContext;
    NvxShimLog("NVX [SHIM]: VideoPortInitialize entered\n");
    if (!HwInitData || !HwInitData->HwFindAdapter ||
        !HwInitData->HwInitialize || !HwInitData->HwStartIO)
        return ERROR_INVALID_PARAMETER;
    g_NvxMiniportStartIo = HwInitData->HwStartIO;
    g_NvxScanoutGpuVa = 0;
    VIDEO_PORT_CONFIG_INFO configInfo;
    VideoPortZeroMemory(&configInfo, sizeof(configInfo));
    configInfo.Length = sizeof(configInfo);
    configInfo.SystemIoBusNumber = 0;

    VideoPortZeroMemory(&g_PrimaryDevExt, sizeof(g_PrimaryDevExt));
#if !NVX_WIN98_SINGLE_MONITOR
    VideoPortZeroMemory(&g_SecondaryDevExt, sizeof(g_SecondaryDevExt));
#endif

    /* 1. Find Primary Adapter */
    UCHAR again = 0;
    ULONG status = HwInitData->HwFindAdapter(&g_PrimaryDevExt, NULL, NULL, &configInfo, &again);
    if (status != NO_ERROR) {
        NvxShimLog("NVX [SHIM]: HwFindAdapter failed!\n");
        return status;
    }

    /* 2. Initialize Primary Head (Head 0, Dell 1080p) */
    if (!HwInitData->HwInitialize(&g_PrimaryDevExt)) {
        NvxShimLog("NVX [SHIM]: Primary HwInitialize failed!\n");
        return 1;
    }

    /* Secondary adapter support is deliberately disabled in the first Win98
       target. The second 16-bit display driver is not attached. */
#if !NVX_WIN98_SINGLE_MONITOR
    if (g_PrimaryDevExt.SecondaryDeviceExtension) {
        if (!HwInitData->HwInitialize(g_PrimaryDevExt.SecondaryDeviceExtension)) {
            NvxShimLog("NVX [SHIM]: Secondary HwInitialize failed!\n");
        }
    }
#endif

    return NO_ERROR;
}

PVOID NTAPI VideoPortAllocatePool(PVOID HwDeviceExtension,
                                  VP_POOL_TYPE PoolType,
                                  SIZE_T NumberOfBytes, ULONG Tag)
{
    uint32_t pages, physical = 0;
    NVX_VXD_POOL_HEADER *header;
    (void)HwDeviceExtension; (void)PoolType; (void)Tag;
    if (!NumberOfBytes || NumberOfBytes > 0xffffffffU - sizeof(*header))
        return NULL;
    pages = (uint32_t)((NumberOfBytes + sizeof(*header) + 4095U) >> 12);
    /* Pool allocations need contiguous virtual addresses, not contiguous
       physical pages. XP's nonpaged pool has the same distinction. Requiring
       PAGECONTIG here fragmented scarce Win98 low memory under Nine's many
       small metadata allocations, even though GART backing maps PFNs one by
       one. Keep pages fixed/nonpageable but allow physical scatter. */
    header = (NVX_VXD_POOL_HEADER *)_PageAllocate(pages, 1, 0, 0, 0,
        0xffffffffU, &physical, 0x0000000bU);
    if (!header)
        header = (NVX_VXD_POOL_HEADER *)_PageAllocate(pages, 1, 0, 0, 0,
            0xffffffffU, &physical, 0x00000009U);
    if (!header)
        return NULL;
    header->signature = NVX_VXD_POOL_SIGNATURE;
    header->pages = pages;
    return header + 1;
}

VOID NTAPI VideoPortFreePool(PVOID HwDeviceExtension, PVOID Ptr)
{
    NVX_VXD_POOL_HEADER *header;
    (void)HwDeviceExtension;
    if (!Ptr) return;
    header = ((NVX_VXD_POOL_HEADER *)Ptr) - 1;
    if (header->signature != NVX_VXD_POOL_SIGNATURE) return;
    header->signature = 0;
    _PageFree(header, 0);
}

HANDLE NTAPI PsGetCurrentProcessId(VOID)
{
    return (HANDLE)(ULONG_PTR)g_NvxShimCurrentProcessId;
}

ULONG NTAPI RtlRandomEx(PULONG Seed)
{
    ULONG value;
    if (!Seed) return 0;
    value = *Seed * 214013U + 2531011U;
    *Seed = value;
    return (value >> 16) & 0x7fffU;
}

PVOID NTAPI ExAllocatePoolWithTag(ULONG PoolType, ULONG_PTR NumberOfBytes,
                                  ULONG Tag)
{
    return VideoPortAllocatePool(&g_PrimaryDevExt, (VP_POOL_TYPE)PoolType,
                                 (SIZE_T)NumberOfBytes, Tag);
}

VOID NTAPI ExFreePool(PVOID Pointer)
{
    VideoPortFreePool(&g_PrimaryDevExt, Pointer);
}

VP_STATUS VPAPI VideoPortInt10(PVOID HwDeviceExtension,
                               PVIDEO_X86_BIOS_ARGUMENTS BiosArguments)
{
    (void)HwDeviceExtension; (void)BiosArguments;
    return ERROR_NOT_SUPPORTED;
}

/* GSP Firmware Dynamic Pointers */
const unsigned char *g_pNvxFirmwareStart = NULL;
const unsigned char *g_pNvxFirmwareEnd = NULL;

extern int __attribute__((stdcall)) _R0_OpenFile(const char *path, uint32_t *phFile);
extern int __attribute__((stdcall)) _R0_ReadFileAt(uint32_t hFile, uint32_t count, void *buf, uint32_t fileOffset, uint32_t *pBytesRead);
extern int __attribute__((stdcall)) _R0_CloseFile(uint32_t hFile);

static int NvxLoadFirmwareIntoMemory(VOID) {
    if (g_pNvxFirmwareStart) return 1;

    const char *paths[] = {
        "C:\\WINDOWS\\SYSTEM\\GSPGA10X.BIN",
        "C:\\GSPGA10X.BIN"
    };

    uint32_t hFile = 0;
    int found = 0;
    for (int i = 0; i < (int)(sizeof(paths) / sizeof(paths[0])); i++) {
        NvxShimLog("NVX [FIRMWARE]: Probing for GSP container: ");
        NvxShimLog(paths[i]);
        NvxShimLog("\n");
        if (_R0_OpenFile(paths[i], &hFile) == 0 && hFile != 0) {
            found = 1;
            break;
        }
    }

    if (!found) {
        NvxShimLog("NVX [FIRMWARE]: GSP container not found on disk!\n");
        return 0;
    }

    uint32_t totalBytes = 38061600;
    uint32_t pages = (totalBytes + 4095) / 4096;
    uint32_t phys = 0;

    void *fwBuf = _PageAllocate(pages, 1 /* PG_SYS */, 0, 0, 0, 0x000FFFFF, &phys, 0x00000009);
    if (!fwBuf) {
        fwBuf = _PageAllocate(pages, 1 /* PG_SYS */, 0, 0, 0, 0x000FFFFF, &phys, 0x00000001);
    }
    if (!fwBuf) {
        NvxShimLog("NVX [FIRMWARE]: _PageAllocate failed for firmware staging buffer!\n");
        _R0_CloseFile(hFile);
        return 0;
    }

    NvxShimLog("NVX [FIRMWARE]: Staging buffer allocated at 0x");
    NvxShimLogHex((uint32_t)fwBuf);
    NvxShimLog(", reading firmware payload...\n");
    uint8_t *dst = (uint8_t *)fwBuf;
    uint32_t bytesRemaining = totalBytes;
    uint32_t totalRead = 0;
    uint32_t lastDot = 0;

    while (bytesRemaining > 0) {
        uint32_t chunk = (bytesRemaining > 32768) ? 32768 : bytesRemaining;
        uint32_t bytesRead = 0;
        int err = _R0_ReadFileAt(hFile, chunk, dst + totalRead, totalRead, &bytesRead);
        if (err != 0 || bytesRead == 0) {
            NvxShimLog("\nNVX [FIRMWARE]: ReadFile failed! err=0x");
            NvxShimLogHex((uint32_t)err);
            NvxShimLog(" bytesRead=0x");
            NvxShimLogHex(bytesRead);
            NvxShimLog(" at totalRead=0x");
            NvxShimLogHex(totalRead);
            NvxShimLog("\n");
            break;
        }
        totalRead += bytesRead;
        bytesRemaining -= bytesRead;
        if (totalRead - lastDot >= 4 * 1024 * 1024) {
            NvxShimLog(".");
            lastDot = totalRead;
        }
    }
    NvxShimLog("\n");

    _R0_CloseFile(hFile);

    if (totalRead < 38000000) {
        NvxShimLog("NVX [FIRMWARE]: Incomplete firmware read!\n");
        _PageFree(fwBuf, 0);
        return 0;
    }

    NvxShimLog("NVX [FIRMWARE]: Authentic GSP container loaded (36.28MB)!\n");
    g_pNvxFirmwareStart = (const unsigned char *)fwBuf;
    g_pNvxFirmwareEnd = (const unsigned char *)fwBuf + totalRead;
    return 1;
}

/* VxD Device Init Entry Point (called from vxd_entry.asm) */
extern ULONG NTAPI DriverEntry(PVOID Context1, PVOID Context2);

static void NvxEnableWriteCombining(uint32_t base, uint32_t size) {
    if (!base || !size) return;
    uint32_t cap_lo = 0, cap_hi = 0;
    __asm__ __volatile__("rdmsr" : "=a"(cap_lo), "=d"(cap_hi) : "c"(0xFE));
    if (!(cap_lo & 0x400)) {
        NvxShimLog("NVX [MTRR]: WC not supported by CPU MTRRcap\n");
        return;
    }
    uint32_t vcnt = cap_lo & 0xFF;
    for (uint32_t i = 0; i < vcnt && i < 16; i++) {
        uint32_t mask_lo = 0, mask_hi = 0;
        __asm__ __volatile__("rdmsr" : "=a"(mask_lo), "=d"(mask_hi) : "c"(0x201 + 2 * i));
        if (!(mask_lo & 0x800)) { /* Found an unallocated variable MTRR */
            uint32_t base_val = (base & 0xFFFFF000) | 1; /* Type 1 = Write Combining */
            uint32_t mask_val = (~(size - 1) & 0xFFFFF000) | 0x800; /* Valid bit 11 */
            __asm__ __volatile__("wrmsr" : : "a"(base_val), "d"(0), "c"(0x200 + 2 * i));
            __asm__ __volatile__("wrmsr" : : "a"(mask_val), "d"(0x0F), "c"(0x201 + 2 * i));
            NvxShimLog("NVX [MTRR]: Hardware Write Combining enabled for 0x");
            NvxShimLogHex(base);
            NvxShimLog(" (size 0x");
            NvxShimLogHex(size);
            NvxShimLog(") in MTRR ");
            NvxShimLogHex(i);
            NvxShimLog("\n");
            return;
        }
    }
}

VOID NvxVxDDeviceInit(VOID) {
    NvxShimLog("\n========================================\n");
    NvxShimLog(" NVX Miniport Driver (Win98 Ring 0 GSP)\n");
    NvxShimLog("========================================\n");
    /* Keep the LE image small and allocate large adapter state through VMM.
       Win9x locks preloaded VxD objects; embedding the full BO/session tables
       there made the loader reject the module before this entry point ran. */
    g_pPrimaryDevExt = (NVX_DEVICE_EXTENSION *)VideoPortAllocatePool(NULL,
        (VP_POOL_TYPE)0, sizeof(*g_pPrimaryDevExt), 0x58564E50U);
    if (!g_pPrimaryDevExt) {
        NvxShimLog("NVX [SHIM]: Primary device-extension allocation failed\n");
        return;
    }
#if !NVX_WIN98_SINGLE_MONITOR
    g_pSecondaryDevExt = (NVX_DEVICE_EXTENSION *)VideoPortAllocatePool(NULL,
        (VP_POOL_TYPE)0, sizeof(*g_pSecondaryDevExt), 0x58564E53U);
    if (!g_pSecondaryDevExt) {
        NvxShimLog("NVX [SHIM]: Secondary device-extension allocation failed\n");
        VideoPortFreePool(NULL, g_pPrimaryDevExt);
        g_pPrimaryDevExt = NULL;
        return;
    }
#endif
    NvxShimLog("NVX [SHIM]: Calling DriverEntry...\n");
    ULONG st = DriverEntry(NULL, NULL);
    NvxShimLog("NVX [SHIM]: DriverEntry returned: 0x");
    NvxShimLogHex(st);
    NvxShimLog("\n");
    /* MTRR manipulation via rdmsr/wrmsr deferred to avoid hypervisor #GP faults */
    /* if (g_PrimaryDevExt.PhysicalBar1.LowPart) {
        NvxEnableWriteCombining(g_PrimaryDevExt.PhysicalBar1.LowPart, 0x10000000);
    } */
}

VOID NvxBootstrapGsp(VOID) {
    if (g_PrimaryDevExt.GspInitialized) return;

    NvxShimLog("\nNVX [GSP]: Starting deferred GSP bootstrap (post-Init_Complete)...\n");
    if (!NvxLoadFirmwareIntoMemory()) {
        NvxShimLog("NVX [GSP]: Firmware loading failed or deferred.\n");
        return;
    }

    PUCHAR bar0 = (PUCHAR)g_PrimaryDevExt.Bar0MmioVirtual;
    ULONG vbiosBar1Block = 0;
    if (bar0) {
        vbiosBar1Block = VideoPortReadRegisterUlong((PULONG)(bar0 + 0x1704));
        NvxShimLog("NVX [BAR1]: VBIOS 0x1704 (NV_PBUS_BAR1_BLOCK) = 0x");
        NvxShimLogHex(vbiosBar1Block);
        NvxShimLog("\n");
        NvxProbeFwsecRom(&g_PrimaryDevExt, bar0);
    }

    BOOLEAN ok = NvxGspInitSubsystem(&g_PrimaryDevExt);
    NvxShimLog("NVX [GSP]: NvxGspInitSubsystem returned: ");
    NvxShimLogHex(ok);
    NvxShimLog("\n");

#if !NVX_WIN98_SINGLE_MONITOR
    if (g_PrimaryDevExt.GspCopyVerified) {
        NvxShimLog("NVX [NATIVE]: Win98 GSP copy verified! Training secondary DP link...\n");
        NvxGspTrainSecondaryDpLink(&g_PrimaryDevExt);
    }
#endif

    if (bar0) {
        ULONG gspBar1Block = VideoPortReadRegisterUlong((PULONG)(bar0 + 0x1704));
        NvxShimLog("NVX [BAR1]: GSP 0x1704 = 0x");
        NvxShimLogHex(gspBar1Block);
        NvxShimLog(" -> Restoring VBIOS 0x1704: 0x");
        NvxShimLogHex(vbiosBar1Block);
        NvxShimLog("\n");
        VideoPortWriteRegisterUlong((PULONG)(bar0 + 0x1704), vbiosBar1Block);
        ULONG restoredBar1Block = VideoPortReadRegisterUlong((PULONG)(bar0 + 0x1704));
        NvxShimLog("NVX [BAR1]: Verified 0x1704 after restore = 0x");
        NvxShimLogHex(restoredBar1Block);
        NvxShimLog("\n");
    }

    if (g_pNvxFirmwareStart) {
        _PageFree((void *)g_pNvxFirmwareStart, 0);
        g_pNvxFirmwareStart = NULL;
        g_pNvxFirmwareEnd = NULL;
    }
}

VOID NvxVxDInitComplete(VOID) {
    NvxShimLog("NVX: Init_Complete message received!\n");
    NvxBootstrapGsp();
}

/* VxD DeviceIOControl Entry Point (called from vxd_entry.asm) */
#define IOCTL_NVX_GET_HEAD0_INFO  0x0001
#define IOCTL_NVX_GET_HEAD1_INFO  0x0002
#define IOCTL_NVX_GPU_COPY        0x0003
#define IOCTL_NVX_INIT_GSP        0x0004
#define IOCTL_NVX_TRAIN_DP        0x0005
#define IOCTL_NVX_SET_SECONDARY_SCANOUT 0x0006

typedef struct _NVX_HEAD_INFO {
    uint32_t PhysLfb;
    uint32_t Width;
    uint32_t Height;
    uint32_t Pitch;
    uint32_t Bpp;
} NVX_HEAD_INFO;

/* Win9x ABI adapter: pass the shared request unchanged to the same miniport
 * handler used by the XP XDDM path. Keep policy, validation, and GPU packet
 * construction in nvxmp.c / NvxGspSubmit* rather than cloning them here. */
static int NvxShimDispatchMiniportIoctlForProcess(uint32_t ioctlCode,
                                void *inBuffer, uint32_t inBytes,
                                void *outBuffer, uint32_t outBytes,
                                uint32_t *bytesReturned,
                                ULONG processId) {
    VIDEO_REQUEST_PACKET request;
    STATUS_BLOCK statusBlock;
    BOOLEAN started;

    if (!g_NvxMiniportStartIo || (inBytes && !inBuffer) ||
        (outBytes && !outBuffer))
        return -1;

    /* The miniport's client/BO tables are keyed by the current process
       context. Win9x DIOC calls can arrive from different applications, so
       keep the process tag and synchronous HwStartIO request atomic. */
    while (__sync_lock_test_and_set(&g_NvxMiniportDispatchBusy, 1U)) { }
    g_NvxShimCurrentProcessId = processId ? processId : 1U;

    VideoPortZeroMemory(&request, sizeof(request));
    VideoPortZeroMemory(&statusBlock, sizeof(statusBlock));
    request.IoControlCode = ioctlCode;
    request.StatusBlock = &statusBlock;
    request.InputBuffer = inBuffer;
    request.InputBufferLength = inBytes;
    request.OutputBuffer = outBuffer;
    request.OutputBufferLength = outBytes;

    started = g_NvxMiniportStartIo(&g_PrimaryDevExt, &request);
    if (bytesReturned)
        *bytesReturned = (uint32_t)statusBlock.Information;
    __sync_lock_release(&g_NvxMiniportDispatchBusy);
    return started && statusBlock.Status == NO_ERROR ? 0 : -1;
}

int NvxShimDispatchMiniportIoctl(uint32_t ioctlCode,
                                void *inBuffer, uint32_t inBytes,
                                void *outBuffer, uint32_t outBytes,
                                uint32_t *bytesReturned) {
    return NvxShimDispatchMiniportIoctlForProcess(ioctlCode, inBuffer,
        inBytes, outBuffer, outBytes, bytesReturned,
        g_NvxShimCurrentProcessId);
}

/* The VxD DIOC boundary is not an I/O-manager METHOD_BUFFERED boundary.
 * Accept only known fixed ABI packets and bound all variable payloads before
 * exposing caller buffers to HwStartIO. BO mapping stays disabled until a
 * real Win9x per-process mapping implementation exists. */
static int NvxVxDValidate3dDio(uint32_t code, uint32_t inBytes,
                               uint32_t outBytes) {
    switch (code) {
    case IOCTL_NVX_3D_QUERY_CAPS:
        return inBytes == 0 && outBytes >= sizeof(NVX_3D_QUERY_CAPS);
    case IOCTL_NVX_3D_ALLOC_BUFFER:
        return inBytes == sizeof(NVX_3D_ALLOC_BUFFER) &&
               outBytes >= sizeof(NVX_3D_ALLOC_BUFFER);
    case IOCTL_NVX_3D_SUBMIT:
        return inBytes == sizeof(NVX_3D_SUBMIT) &&
               outBytes >= sizeof(NVX_3D_SUBMIT);
    case IOCTL_NVX_3D_WAIT_FENCE:
        return inBytes == sizeof(NVX_3D_WAIT_FENCE) &&
               outBytes >= sizeof(NVX_3D_WAIT_FENCE);
    case IOCTL_NVX_3D_FREE_BUFFER:
        return inBytes == sizeof(NVX_3D_FREE_BUFFER) && outBytes == 0;
    case IOCTL_NVX_3D_UPLOAD_BUFFER:
        return inBytes >= sizeof(NVX_3D_UPLOAD_BUFFER) &&
               inBytes <= sizeof(NVX_3D_UPLOAD_BUFFER) + NVX_3D_MAX_UPLOAD_BYTES &&
               outBytes == 0;
    case IOCTL_NVX_3D_READBACK_BUFFER:
        return inBytes == sizeof(NVX_3D_READBACK) &&
               outBytes >= NVX_3D_READBACK_BYTES &&
               outBytes <= NVX_3D_MAX_DOWNLOAD_BYTES;
    case IOCTL_NVX_3D_NVC0_CLEAR:
    case IOCTL_NVX_3D_NVC0_NATIVE_CLEAR:
        return inBytes == sizeof(NVX_3D_NVC0_CLEAR) &&
               outBytes >= sizeof(NVX_3D_NVC0_CLEAR);
    case IOCTL_NVX_3D_DOWNLOAD_BUFFER:
        return inBytes == sizeof(NVX_3D_DOWNLOAD_BUFFER) &&
               outBytes > 0 && outBytes <= NVX_3D_MAX_DOWNLOAD_BYTES;
    case IOCTL_NVX_3D_VALIDATE_BATCH:
        return inBytes >= sizeof(NVX_3D_BATCH_HEADER) &&
               inBytes <= NVX_3D_MAX_BATCH_BYTES && outBytes == 0;
    case IOCTL_NVX_3D_CLIENT_OPEN:
        return inBytes == sizeof(NVX_3D_CLIENT_SESSION) &&
               outBytes >= sizeof(NVX_3D_CLIENT_SESSION);
    case IOCTL_NVX_3D_CLIENT_CLOSE:
        return inBytes == sizeof(NVX_3D_CLIENT_SESSION) && outBytes == 0;
    case IOCTL_NVX_3D_CHANNEL_LEASE:
        return inBytes == sizeof(NVX_3D_CHANNEL_LEASE) &&
               outBytes >= sizeof(NVX_3D_CHANNEL_LEASE);
    case IOCTL_NVX_3D_SUBMIT_BATCH:
        return inBytes >= sizeof(NVX_3D_BATCH_HEADER) &&
               inBytes <= NVX_3D_MAX_BATCH_BYTES &&
               outBytes >= sizeof(NVX_3D_BATCH_RESULT);
    case IOCTL_NVX_3D_PRESENT_COPY:
        return inBytes == sizeof(NVX_3D_PRESENT_COPY) && outBytes == 0;
    case IOCTL_NVX_3D_UPLOAD_SPANS:
        return inBytes >= sizeof(NVX_3D_UPLOAD_SPANS) &&
               inBytes <= sizeof(NVX_3D_UPLOAD_SPANS) + NVX_3D_MAX_UPLOAD_BYTES &&
               outBytes == 0;
    case IOCTL_NVX_3D_PRESENT_BATCH:
        return inBytes == sizeof(NVX_3D_PRESENT_BATCH) && outBytes == 0;
    default:
        return 0;
    }
}

/* Shared GPU path for the narrow Win98 PM API: validate screen-space values,
 * query the shared miniport's current scanout VA, then forward a standard
 * miniport rectangle-fill request. No caller-supplied GPU pointer is trusted. */
static int NvxVxDSubmitSolidRect(uint32_t x, uint32_t y,
                                uint32_t width, uint32_t height,
                                uint32_t color) {
    PVIDEO_MODE_INFORMATION mode;
    ULONG64 scanoutGpuVa;
    uint32_t bytesReturned = 0;
    NVX_ACCEL_FILL_RECT_PARAMS params;

    if (!g_pPrimaryDevExt ||
        g_PrimaryDevExt.CurrentModeIndex >= g_PrimaryDevExt.NumModes ||
        !width || !height || x > 0xffffU || y > 0xffffU ||
        width > 0xffffU || height > 0xffffU)
        return -1;
    mode = &g_PrimaryDevExt.Modes[g_PrimaryDevExt.CurrentModeIndex];
    if (mode->BitsPerPlane * mode->NumberOfPlanes != 32U ||
        x >= mode->VisScreenWidth || y >= mode->VisScreenHeight ||
        width > mode->VisScreenWidth - x ||
        height > mode->VisScreenHeight - y ||
        width > 0x3fffffffU || mode->ScreenStride < width * 4U)
        return -1;

    /* The GSP VA is stable across Win98 mode changes. Query it once, and
       invalidate if the miniport's initialized scanout base changes. */
    if (g_NvxScanoutGpuVa != g_PrimaryDevExt.GspVramGpuVa)
        g_NvxScanoutGpuVa = 0;
    if (!g_NvxScanoutGpuVa) {
        scanoutGpuVa = 0;
        if (NvxShimDispatchMiniportIoctl(IOCTL_NVX_SCANOUT_GPU_VA,
                                         NULL, 0, &scanoutGpuVa,
                                         sizeof(scanoutGpuVa), &bytesReturned) ||
            bytesReturned != sizeof(scanoutGpuVa) || !scanoutGpuVa)
            return -1;
        g_NvxScanoutGpuVa = scanoutGpuVa;
    }
    scanoutGpuVa = g_NvxScanoutGpuVa;

    params.DstGpuVa = scanoutGpuVa + (ULONG64)y * mode->ScreenStride +
                      (ULONG64)x * 4ULL;
    params.Color = color;
    params.Pitch = mode->ScreenStride;
    params.BytesPerLine = width * 4U;
    params.LineCount = height;
    return NvxShimDispatchMiniportIoctl(IOCTL_NVX_ACCEL_FILL_RECT,
                                        &params, sizeof(params), NULL, 0,
                                        NULL);
}

/* Screen copies use the same verified CE engine as the XP miniport. The
 * miniport stages intersecting rectangles through reserved scratch memory,
 * retaining BitBlt's overlap/memmove behavior without CPU reads from VRAM. */
static int NvxVxDSubmitCopyRect(uint32_t sx, uint32_t sy,
                                uint32_t dx, uint32_t dy,
                                uint32_t width, uint32_t height) {
    PVIDEO_MODE_INFORMATION mode;
    NVX_ACCEL_COPY_PARAMS params;
    ULONG64 scanoutGpuVa, srcOffset, dstOffset, srcSpan, dstSpan, rowBytes;
    uint32_t bytesReturned = 0;
    if (!g_pPrimaryDevExt ||
        g_PrimaryDevExt.CurrentModeIndex >= g_PrimaryDevExt.NumModes ||
        !g_PrimaryDevExt.GspInitialized || !g_PrimaryDevExt.GspCopyVerified ||
        g_PrimaryDevExt.GspChannelFaulted || !width || !height ||
        width > 4096U || height > 4096U)
        return -1;
    mode = &g_PrimaryDevExt.Modes[g_PrimaryDevExt.CurrentModeIndex];
    if (mode->BitsPerPlane * mode->NumberOfPlanes != 32U ||
        sx > mode->VisScreenWidth || dx > mode->VisScreenWidth ||
        sy > mode->VisScreenHeight || dy > mode->VisScreenHeight ||
        width > mode->VisScreenWidth - sx ||
        width > mode->VisScreenWidth - dx ||
        height > mode->VisScreenHeight - sy ||
        height > mode->VisScreenHeight - dy ||
        mode->ScreenStride < mode->VisScreenWidth * 4U)
        return -1;
    rowBytes = (ULONG64)width * 4ULL;
    srcOffset = (ULONG64)sy * mode->ScreenStride + (ULONG64)sx * 4ULL;
    dstOffset = (ULONG64)dy * mode->ScreenStride + (ULONG64)dx * 4ULL;
    srcSpan = (ULONG64)(height - 1U) * mode->ScreenStride + rowBytes;
    dstSpan = srcSpan;
    if (rowBytes * height < 4096ULL || srcSpan > 0x01000000ULL ||
        dstSpan > 0x01000000ULL)
        return -1;

    if (g_NvxScanoutGpuVa != g_PrimaryDevExt.GspVramGpuVa)
        g_NvxScanoutGpuVa = 0;
    if (!g_NvxScanoutGpuVa) {
        ULONG64 queried = 0;
        if (NvxShimDispatchMiniportIoctl(IOCTL_NVX_SCANOUT_GPU_VA,
                                         NULL, 0, &queried, sizeof(queried),
                                         &bytesReturned) ||
            bytesReturned != sizeof(queried) || !queried)
            return -1;
        g_NvxScanoutGpuVa = queried;
    }
    scanoutGpuVa = g_NvxScanoutGpuVa;
    params.SrcGpuVa = scanoutGpuVa + srcOffset;
    params.DstGpuVa = scanoutGpuVa + dstOffset;
    params.BytesPerLine = (ULONG)rowBytes;
    params.SrcPitch = mode->ScreenStride;
    params.DstPitch = mode->ScreenStride;
    params.LineCount = height;
    return NvxShimDispatchMiniportIoctl(IOCTL_NVX_ACCEL_COPY,
                                        &params, sizeof(params), NULL, 0,
                                        NULL);
}

/* Primary mode changes arrive from WINVBE's protected-mode VxD API. Keep
 * mode discovery/validation in the shared miniport state, and submit the
 * same native EVO scanout transaction used by the XP path. */
static int NvxVxDSetPrimaryNativeMode(uint32_t width, uint32_t height,
                                      uint32_t bpp) {
    PNVX_DEVICE_EXTENSION dev = &g_PrimaryDevExt;
    ULONG index, oldIndex, oldWidth, oldHeight, oldBpp, oldFreq;
    PVOID oldMapping;

    if (!g_pPrimaryDevExt) {
        NvxShimLog("NVX [MODE]: native modeset rejected: primary extension unavailable\n");
        return -1;
    }
    if (bpp != 32 || width < 640 || height < 480 || width > 4096 || height > 4096) {
        NvxShimLog("NVX [MODE]: native modeset rejected: invalid request\n");
        return -1;
    }
    if (!dev->GspInitialized || dev->NativeDisplayFaulted || !dev->MonitorCount) {
        NvxShimLog("NVX [MODE]: native modeset rejected: GSP/display state unavailable\n");
        return -1;
    }
    if (dev->MonitorTiming[0].hActive != width ||
        dev->MonitorTiming[0].vActive != height) {
        NvxShimLog("NVX [MODE]: native modeset rejected: timing mismatch requested=");
        NvxShimLogHex(width); NvxShimLog("x"); NvxShimLogHex(height);
        NvxShimLog(" monitor="); NvxShimLogHex(dev->MonitorTiming[0].hActive);
        NvxShimLog("x"); NvxShimLogHex(dev->MonitorTiming[0].vActive);
        NvxShimLog("\n");
        return -1;
    }

    for (index = 0; index < dev->NumModes; ++index) {
        if (dev->Modes[index].VisScreenWidth == width &&
            dev->Modes[index].VisScreenHeight == height &&
            dev->Modes[index].BitsPerPlane == bpp)
            break;
    }
    if (index == dev->NumModes) {
        NvxShimLog("NVX [MODE]: native modeset rejected: no exact framebuffer mode\n");
        return -1;
    }

    oldIndex = dev->CurrentModeIndex;
    oldWidth = dev->ActiveWidth;
    oldHeight = dev->ActiveHeight;
    oldBpp = dev->ActiveBpp;
    oldFreq = dev->ActiveFreq;
    oldMapping = dev->FramebufferVirtual;

    if (!dev->FramebufferVirtual && dev->PhysicalBar1.LowPart) {
        /* QHD 32bpp is 14.1 MiB; leave margin for the mapped LFB window. */
        dev->FramebufferVirtual = _MapPhysToLinear(
            dev->PhysicalBar1.LowPart, 0x01000000, 0);
    }
    if (!dev->FramebufferVirtual) {
        NvxShimLog("NVX [MODE]: native modeset rejected: framebuffer mapping failed\n");
        return -1;
    }

    dev->CurrentModeIndex = index;
    dev->ActiveWidth = width;
    dev->ActiveHeight = height;
    dev->ActiveBpp = bpp;
    dev->ActiveFreq = dev->Modes[index].Frequency;

    if (!NvxNativeSetSecondaryScanout(dev)) {
        dev->CurrentModeIndex = oldIndex;
        dev->ActiveWidth = oldWidth;
        dev->ActiveHeight = oldHeight;
        dev->ActiveBpp = oldBpp;
        dev->ActiveFreq = oldFreq;
        dev->FramebufferVirtual = oldMapping;
        NvxShimLog("NVX [MODE]: native primary mode commit failed\n");
        return -1;
    }

    NvxShimLog("NVX [MODE]: native primary mode active ");
    NvxShimLogHex(width);
    NvxShimLog("x");
    NvxShimLogHex(height);
    NvxShimLog("x32\n");
    return 0;
}

void NvxVxDPMDispatch(uint32_t vmHandle, NVX_CLIENT_REGS32 *clientRegs) {
    uint32_t result = 1U;
    (void)vmHandle;
    if (clientRegs && clientRegs->ebx == 1U) {
        result = NvxVxDSubmitSolidRect(
            clientRegs->ecx, clientRegs->edx,
            clientRegs->esi, clientRegs->edi, clientRegs->eax) == 0 ? 0U : 1U;
        clientRegs->eax = result;
    } else if (clientRegs && clientRegs->ebx == 2U) {
        result = NvxVxDSetPrimaryNativeMode(clientRegs->ecx,
                                            clientRegs->edx,
                                            clientRegs->esi) == 0 ? 0U : 1U;
        clientRegs->eax = result;
    } else if (clientRegs && clientRegs->ebx == 3U) {
        PNVX_DEVICE_EXTENSION dev = &g_PrimaryDevExt;
        if (g_pPrimaryDevExt && dev->GspInitialized && dev->MonitorCount &&
            dev->MonitorTiming[0].hActive >= 640 &&
            dev->MonitorTiming[0].vActive >= 480 &&
            dev->MonitorTiming[0].hActive <= 4096 &&
            dev->MonitorTiming[0].vActive <= 4096) {
            clientRegs->eax = (dev->MonitorTiming[0].hActive << 16) |
                               (dev->MonitorTiming[0].vActive & 0xffffU);
        } else {
            clientRegs->eax = 0;
        }
    } else if (clientRegs && clientRegs->ebx == 4U) {
        result = NvxVxDSubmitCopyRect(
            clientRegs->ecx & 0xffffU, clientRegs->ecx >> 16,
            clientRegs->edx & 0xffffU, clientRegs->edx >> 16,
            clientRegs->esi & 0xffffU, clientRegs->esi >> 16) == 0 ? 0U : 1U;
        clientRegs->eax = result;
    } else if (clientRegs) {
        clientRegs->eax = result;
    }
}

int NvxVxDDeviceIoControl(DIOCParams *params) {
    static uint32_t g_diocOpenTraceCount;
    if (!params) return -1;
    /* CreateFile probes DIOC_OPEN/DIOC_GETVERSION synchronously. Some Win9x
       builds populate the overlapped slot even for that handshake; do not
       reject the VxD open before we can acknowledge the required probe. */
    if ((params->dwIoControlCode == 0 ||
         params->dwIoControlCode == 0xFFFFFFFFUL) &&
        g_diocOpenTraceCount < 8) {
        ++g_diocOpenTraceCount;
        NvxShimLog("NVX [DIOC]: open/close code=");
        NvxShimLogHex(params->dwIoControlCode);
        NvxShimLog(" overlapped=");
        NvxShimLogHex((uint32_t)(uintptr_t)params->lpoOverlapped);
        NvxShimLog(" input=");
        NvxShimLogHex(params->cbInBuffer);
        NvxShimLog(" output=");
        NvxShimLogHex(params->cbOutBuffer);
        NvxShimLog("\n");
    }
    if (params->lpoOverlapped && params->dwIoControlCode != 0 &&
        params->dwIoControlCode != 0xFFFFFFFFUL) return -1;
    switch (params->dwIoControlCode) {
        case 0: /* DIOC_OPEN */
        case -1: /* DIOC_CLOSEHANDLE */
            return 0;

        case IOCTL_NVX_GET_HEAD0_INFO: {
            if (params->lpvOutBuffer && params->cbOutBuffer >= sizeof(NVX_HEAD_INFO)) {
                NVX_HEAD_INFO *info = (NVX_HEAD_INFO *)params->lpvOutBuffer;
                info->PhysLfb = g_PrimaryDevExt.PhysicalBar1.LowPart;
                info->Width = g_PrimaryDevExt.ActiveWidth ? g_PrimaryDevExt.ActiveWidth : 1920;
                info->Height = g_PrimaryDevExt.ActiveHeight ? g_PrimaryDevExt.ActiveHeight : 1080;
                info->Pitch = info->Width * 4;
                info->Bpp = 32;
                if (params->lpcbBytesReturned) *params->lpcbBytesReturned = sizeof(NVX_HEAD_INFO);
                return 0;
            }
            return -1;
        }

        case IOCTL_NVX_GET_HEAD1_INFO: {
#if NVX_WIN98_SINGLE_MONITOR
            return -1;
#else
            if (params->lpvOutBuffer && params->cbOutBuffer >= sizeof(NVX_HEAD_INFO)) {
                NVX_HEAD_INFO *info = (NVX_HEAD_INFO *)params->lpvOutBuffer;
                info->PhysLfb = g_SecondaryDevExt.PhysicalBar1.LowPart;
                info->Width = g_SecondaryDevExt.ActiveWidth ? g_SecondaryDevExt.ActiveWidth : 2560;
                info->Height = g_SecondaryDevExt.ActiveHeight ? g_SecondaryDevExt.ActiveHeight : 1440;
                info->Pitch = info->Width * 4;
                info->Bpp = 32;
                if (params->lpcbBytesReturned) *params->lpcbBytesReturned = sizeof(NVX_HEAD_INFO);
                return 0;
            }
            return -1;
#endif
        }

        case IOCTL_NVX_GPU_COPY:
        case IOCTL_NVX_INIT_GSP:
            NvxBootstrapGsp();
            return 0;

        case IOCTL_NVX_TRAIN_DP:
#if NVX_WIN98_SINGLE_MONITOR
            return -1;
#else
            if (g_PrimaryDevExt.GspInitialized && g_PrimaryDevExt.SecondaryDpTrainReady) {
                NvxShimLog("NVX [DP]: Secondary DP link training requested via IOCTL.\n");
                NvxGspTrainSecondaryDpLink(&g_PrimaryDevExt);
                return 0;
            }
            return -1;
#endif

        case IOCTL_NVX_SET_SECONDARY_SCANOUT:
#if NVX_WIN98_SINGLE_MONITOR
            return -1;
#else
            NvxShimLog("NVX [IOCTL]: Triggering dual hardware scanout...\n");
            if (!g_PrimaryDevExt.FramebufferVirtual && g_PrimaryDevExt.PhysicalBar1.LowPart) {
                g_PrimaryDevExt.FramebufferVirtual = _MapPhysToLinear(g_PrimaryDevExt.PhysicalBar1.LowPart, 0x01000000, 0);
            }
            BOOLEAN scanOk = NvxNativeSetSecondaryScanout(&g_PrimaryDevExt);
            NvxShimLog("NVX [IOCTL]: NvxNativeSetSecondaryScanout returned: ");
            NvxShimLogHex(scanOk);
            NvxShimLog("\n");
            return scanOk ? 0 : -1;
#endif

        default:
            /* Windows 9x's VxD DIOC is the transport for the shared miniport
               ABI. Keep the existing narrow 2D route and add bounded 3D
               packets for a future user-mode Nine winsys adapter. */
            if (params->dwIoControlCode >= IOCTL_NVX_ACCEL_COPY &&
                params->dwIoControlCode <= IOCTL_NVX_ACCEL_FILL_RECT &&
                (params->dwIoControlCode & 3U) == 0U) {
                ULONG processId = params->tagProcess ? params->tagProcess :
                                  (params->VMHandle ? params->VMHandle : 1U);
                return NvxShimDispatchMiniportIoctlForProcess(
                    params->dwIoControlCode,
                    params->lpvInBuffer, params->cbInBuffer,
                    params->lpvOutBuffer, params->cbOutBuffer,
                    params->lpcbBytesReturned, processId);
            }
            if (NvxVxDValidate3dDio(params->dwIoControlCode,
                                    params->cbInBuffer,
                                    params->cbOutBuffer)) {
                ULONG processId = params->tagProcess ? params->tagProcess :
                                  (params->VMHandle ? params->VMHandle : 1U);
                return NvxShimDispatchMiniportIoctlForProcess(
                    params->dwIoControlCode,
                    params->lpvInBuffer, params->cbInBuffer,
                    params->lpvOutBuffer, params->cbOutBuffer,
                    params->lpcbBytesReturned, processId);
            }
            return -1;
    }
}
