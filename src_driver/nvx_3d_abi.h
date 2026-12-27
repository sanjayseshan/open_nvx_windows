#ifndef NVX_3D_ABI_H
#define NVX_3D_ABI_H

#include <stdint.h>
#include <stddef.h>
#include <string.h>

/* Kernel builds disable implicit compiler builtins. These small, fixed-size
 * ABI reads still need inline copies: the validator performs them for every
 * reference/address and must also accept unaligned byte buffers. Explicit
 * builtin memcpy preserves those semantics without a runtime call per read. */
#if defined(__GNUC__) || defined(__clang__)
#define NVX_3D_COPY_BYTES(destination, source, bytes) \
    __builtin_memcpy((destination), (source), (bytes))
#else
#define NVX_3D_COPY_BYTES(destination, source, bytes) \
    memcpy((destination), (source), (bytes))
#endif

/* Fixed-width ABI shared by XP x64/x86 clients and the miniport.  GPU VAs are
 * always 64-bit; no kernel pointers or RM handles cross this boundary. */
#define NVX_3D_ABI_VERSION 23U
#define NVX_3D_MAX_PUSH_DWORDS 16384U
#define NVX_3D_MAX_BATCH_RELOCATIONS 256U
/* 3DMark05 pushbufs in the .271 hardware trace carry 94 BO entries. Leave
 * room for XP bridge-discovered direct-address BOs and its staging BO. */
#define NVX_3D_MAX_BATCH_BUFFERS 128U
#define NVX_3D_MAX_BATCH_BYTES \
    (sizeof(NVX_3D_BATCH_HEADER) + \
     NVX_3D_MAX_BATCH_BUFFERS * sizeof(NVX_3D_BUFFER_REFERENCE) + \
     NVX_3D_MAX_PUSH_DWORDS * sizeof(uint32_t) + \
     NVX_3D_MAX_BATCH_RELOCATIONS * sizeof(NVX_3D_RELOCATION))
#define NVX_3D_NVC0_CLEAR_DWORDS 28U
#define NVX_3D_PAGE_BYTES 4096U
#define NVX_3D_VRAM_ALLOCATION_ALIGNMENT 0x20000U
#define NVX_3D_VRAM_PTE_ALIGNMENT        0x10000U
#define NVX_3D_MAX_BUFFER_BYTES (128U * 1024U * 1024U)
#define NVX_3D_MAX_UPLOAD_BYTES 0x0000F000U
#define NVX_3D_MAX_DOWNLOAD_BYTES 0x00400000U
#define NVX_3D_TRIANGLE_TARGET_BYTES 65536U
#define NVX_3D_TRIANGLE_WIDTH 64U
#define NVX_3D_TRIANGLE_HEIGHT 16U
#define NVX_3D_MAX_SURFACE_DIMENSION 4096U
#define NVX_3D_GOB_WIDTH_BYTES 64U
#define NVX_3D_GOB_HEIGHT_ROWS 8U
#define NVX_3D_SURFACE_ALIGNMENT 65536U
#define NVX_3D_READBACK_PIXELS (NVX_3D_TRIANGLE_WIDTH * NVX_3D_TRIANGLE_HEIGHT)

/* Bounded cross-mapping check for a GDI-written primary-surface span. */
typedef struct NVX_SCANOUT_READBACK {
    uint64_t Offset;
    uint32_t Bytes;
    uint32_t ExpectedHash;
    uint32_t ActualHash;
    uint32_t Reserved;
} NVX_SCANOUT_READBACK;

/* CPU presentation fallback for an RM BAR1 scanout mapping while no RM copy
 * channel is available. The miniport checks bounds and performs the copy. */
typedef struct NVX_SCANOUT_UPLOAD {
    uint64_t Offset;
    uint32_t Bytes;
    uint32_t Reserved;
    uint8_t Data[1];
} NVX_SCANOUT_UPLOAD;
#define NVX_SCANOUT_UPLOAD_MAX_BYTES 0x0000F000U

/* IOCTL_NVX_SCANOUT_UPLOAD_SPANS: several (offset, bytes) runs in one request,
 * so a window-sized update costs one user/kernel transition instead of one per
 * scanline. Only the listed bytes are written; the pixels between runs are left
 * alone (GPU-rendered pixels live there). The payload is packed in Span order
 * starting at Data; the request length is FIELD_OFFSET(Data) + DataBytes. */
#define NVX_SCANOUT_UPLOAD_SPANS_MAX 128U
typedef struct NVX_SCANOUT_UPLOAD_SPANS {
    uint32_t Count;
    uint32_t DataBytes;
    struct {
        uint32_t Offset;
        uint32_t Bytes;
    } Span[NVX_SCANOUT_UPLOAD_SPANS_MAX];
    uint8_t Data[1];
} NVX_SCANOUT_UPLOAD_SPANS;
/* IOCTL_NVX_WDDM_SEGMENT: allocate (once) the WDDM VRAM segment under the OpenRM client. In: Bytes. */
typedef struct NVX_WDDM_SEGMENT {
    uint64_t Bytes;
    uint64_t CpuVa;       /* out: kernel BAR1 mapping */
    uint64_t GpuVa;       /* out: segment base in the GSP graphics VA space */
    uint64_t BarOffset;   /* out: offset of the segment inside BAR1 */
    uint32_t Client;      /* out: RM client owning Memory (share/dup source for NVKMS) */
    uint32_t Memory;      /* out: RM memory handle */
} NVX_WDDM_SEGMENT;

/* IOCTL_NVX_WDDM_SEGCOPY: pitch-linear rectangle copy, offsets from the segment base. */
typedef struct NVX_WDDM_SEGCOPY {
    uint64_t DstOffset;
    uint64_t SrcOffset;
    uint32_t Pitch;        /* both surfaces */
    uint32_t BytesPerLine;
    uint32_t Lines;
    uint32_t Reserved;
} NVX_WDDM_SEGCOPY;


/* IOCTL_NVX_WDDM_FLIP input: scan out Width x Height at Offset/Pitch of the RM memory object RmMemory (owned by RmClient). */
typedef struct NVX_WDDM_FLIP {
    uint32_t RmClient;
    uint32_t RmMemory;
    uint64_t MemoryBytes;
    uint64_t Offset;
    uint32_t Pitch;
    uint32_t Width;
    uint32_t Height;
    uint32_t Display;
} NVX_WDDM_FLIP;
#define NVX_3D_READBACK_BYTES (NVX_3D_READBACK_PIXELS * sizeof(uint32_t))

#define NVX_3D_FEATURE_GR_CHANNEL       0x00000001U
#define NVX_3D_FEATURE_I2M_VERIFIED     0x00000002U
#define NVX_3D_FEATURE_CLEAR_VERIFIED   0x00000004U
#define NVX_3D_FEATURE_FIXED_PROFILE_SUBMIT 0x00000008U
#define NVX_3D_FEATURE_USER_ALLOC       0x00000010U
#define NVX_3D_FEATURE_TEST_TRIANGLE    0x00000020U
#define NVX_3D_FEATURE_UPLOAD           0x00000040U
#define NVX_3D_FEATURE_CLIENT_TRIANGLE   0x00000080U
#define NVX_3D_FEATURE_DOWNLOAD          0x00000100U
/* Validated NVC0 batch path using channel-owned RM objects and BO tracking. */
#define NVX_3D_FEATURE_NVC0_BATCH_SUBMIT 0x00000200U
#define NVX_3D_FEATURE_NVC0_M2MF_OBJECT  0x00000400U
#define NVX_3D_FEATURE_NVC0_COPY_OBJECT  0x00000800U
#define NVX_3D_FEATURE_NVC0_2D_OBJECT    0x00001000U

#define NVX_3D_OP_QUERY_CAPS  1U
#define NVX_3D_OP_ALLOC       2U
#define NVX_3D_OP_SUBMIT      3U
#define NVX_3D_OP_WAIT        4U
#define NVX_3D_OP_FREE        5U
#define NVX_3D_OP_READBACK    6U
#define NVX_3D_OP_DOWNLOAD    7U
#define NVX_3D_SUBMIT_CLEAR_SURFACE 1U
#define NVX_3D_SUBMIT_TEST_TRIANGLE 2U
#define NVX_3D_SUBMIT_DRAW_TRIANGLE 3U
#define NVX_3D_SUBMIT_DRAW_TRIANGLE_PRESERVE 4U
#define NVX_3D_SUBMIT_CLEAR_DEPTH 5U
#define NVX_3D_SUBMIT_DRAW_TRIANGLE_DEPTH 6U
#define NVX_3D_SUBMIT_DRAW_TRIANGLES 7U
#define NVX_3D_SUBMIT_CLEAR_COLOR_TARGET 8U
#define NVX_3D_SUBMIT_DRAW_COLOR_TARGET 9U
#define NVX_3D_SUBMIT_VERIFY_COLOR_TARGET_DRAW 10U
#define NVX_3D_SUBMIT_DRAW_COLOR_TARGET_DEPTH 11U
#define NVX_3D_SUBMIT_CLEAR_COLOR_TARGET_DEPTH 12U
#define NVX_3D_SUBMIT_DRAW_COLOR_TARGET_DEPTH_ATTACH 13U
#define NVX_3D_SUBMIT_DRAW_COLOR_TARGET_DEPTH_TEST_ONLY 14U
#define NVX_3D_MAX_BATCH_VERTICES 36U
#define NVX_3D_USAGE_DEPTH_TARGET 2U
#define NVX_3D_USAGE_DEPTH_S8Z24 4U
#define NVX_3D_USAGE_DEPTH_METHOD_S8Z24 8U
#define NVX_3D_USAGE_DEPTH_ZF32 16U
#define NVX_3D_USAGE_COLOR_TARGET 32U
#define NVX_3D_USAGE_GART_BUFFER 64U
#define NVX_3D_ZT_FORMAT_Z24S8 0U
#define NVX_3D_ZT_FORMAT_X8Z24 1U
#define NVX_3D_ZT_FORMAT_S8Z24 2U
#define NVX_3D_ZT_FORMAT_ZF32 3U

static inline int
Nvx3dIsDynamicDepthDraw(uint32_t operation)
{
    return operation==NVX_3D_SUBMIT_DRAW_COLOR_TARGET_DEPTH ||
        operation==NVX_3D_SUBMIT_DRAW_COLOR_TARGET_DEPTH_ATTACH ||
        operation==NVX_3D_SUBMIT_DRAW_COLOR_TARGET_DEPTH_TEST_ONLY;
}

static inline uint32_t
Nvx3dDepthModeForOperation(uint32_t operation)
{
    if(operation==NVX_3D_SUBMIT_DRAW_COLOR_TARGET_DEPTH_ATTACH) return 2U;
    if(operation==NVX_3D_SUBMIT_DRAW_COLOR_TARGET_DEPTH_TEST_ONLY) return 3U;
    return operation==NVX_3D_SUBMIT_DRAW_COLOR_TARGET_DEPTH?5U:0U;
}
#define NVX_3D_DEPTH_TARGET_OFFSET NVX_3D_TRIANGLE_TARGET_BYTES
#define NVX_3D_DEPTH_TARGET_BYTES 65536U
#define NVX_3D_DEPTH_TARGET_TOTAL_BYTES \
    (NVX_3D_DEPTH_TARGET_OFFSET + NVX_3D_DEPTH_TARGET_BYTES)
#define NVX_ESCAPE_3D_QUERY_CAPS  0x8001U
#define NVX_ESCAPE_3D_ALLOC       0x8002U
#define NVX_ESCAPE_3D_SUBMIT      0x8003U
#define NVX_ESCAPE_3D_WAIT        0x8004U
#define NVX_ESCAPE_3D_FREE        0x8005U
#define NVX_ESCAPE_3D_UPLOAD      0x8006U
#define NVX_ESCAPE_3D_READBACK    0x8007U
#define NVX_ESCAPE_3D_NVC0_CLEAR  0x8008U
#define NVX_ESCAPE_3D_DOWNLOAD    0x8009U
#define NVX_ESCAPE_3D_VALIDATE_BATCH 0x800aU
#define NVX_ESCAPE_3D_NVC0_NATIVE_CLEAR 0x800bU
#define NVX_ESCAPE_3D_CLIENT_OPEN 0x800cU
#define NVX_ESCAPE_3D_CLIENT_CLOSE 0x800dU
#define NVX_ESCAPE_3D_CHANNEL_LEASE 0x800eU
#define NVX_ESCAPE_3D_SUBMIT_BATCH  0x800fU
#define NVX_ESCAPE_3D_PRESENT_COPY  0x8010U
#define NVX_ESCAPE_3D_UPLOAD_SPANS  0x8011U
#define NVX_ESCAPE_3D_PRESENT_BATCH 0x8012U
#define NVX_ESCAPE_3D_MAP_BUFFER    0x8013U
#define NVX_ESCAPE_OPENRM_RMAPI     0x8014U
#define NVX_3D_FEATURE_UPLOAD_SPANS 0x00002000U
#define NVX_3D_FEATURE_PRESENT_BATCH 0x00004000U
#define NVX_3D_FEATURE_DIRECT_MAP   0x00008000U
#define NVX_3D_FEATURE_OPENRM_CLIENT 0x00010000U
/* NVK-style raw submit: the client builds pushbuffers in its own GPU VA space
 * (bound through the OpenRM MapMemoryDma escapes) and the miniport only
 * appends GPFIFO entries for them and kicks the channel. Independent of, and
 * does not weaken, the validated NVC0 batch path. */
#define NVX_3D_FEATURE_NVK_EXEC      0x00020000U
/* Escape codes 0x8015..0x801a belong to the XPDM D3D9 broker. */
#define NVX_ESCAPE_3D_NVK_EXEC       0x8020U
#define NVX_ESCAPE_3D_NVK_WAIT       0x8021U
/* Register an RM memory object of the caller's own session (e.g. an NVK
 * VkDeviceMemory) as a linear GART BO so PRESENT_BATCH can copy from it.
 * The miniport never frees the imported RM object; FREE drops the entry. */
#define NVX_ESCAPE_3D_IMPORT_RM      0x8022U
#define NVX_ESCAPE_3D_SHARED_COPY    0x8023U
#define NVX_3D_MAX_COPY_RECTS 64U
#define NVX_3D_MAX_UPLOAD_SPANS 64U
#define NVX_3D_STATUS_SUCCESS            0U
#define NVX_3D_STATUS_INVALID_PARAMETER 87U
#define NVX_3D_STATUS_NOT_SUPPORTED     50U
#define NVX_3D_STATUS_BUFFER_TOO_SMALL 122U

/* Checked block-linear RGBA8 layout for a 2D Ampere color target. This mirrors
 * the NVC0/NIL 64x8-byte GOB tiling and height-based block-height selection;
 * allocation remains 64 KiB aligned for the current VRAM page-table mapping.
 * TileMode is the NVC797_SET_COLOR_TARGET_MEMORY encoding (Y in bits 6:4). */
typedef struct NVX_3D_COLOR_SURFACE_LAYOUT {
    uint32_t Width;
    uint32_t Height;
    uint32_t PitchBytes;
    uint32_t TileMode;
    uint32_t Bytes;
    uint32_t Reserved;
} NVX_3D_COLOR_SURFACE_LAYOUT;

typedef struct NVX_3D_DEPTH_SURFACE_LAYOUT {
    uint32_t Width;
    uint32_t Height;
    uint32_t PitchBytes;
    uint32_t Bytes;
    uint32_t Reserved[2];
} NVX_3D_DEPTH_SURFACE_LAYOUT;

static inline uint32_t
Nvx3dAlignU32(uint32_t value, uint32_t alignment)
{
    return (value + alignment - 1U) & ~(alignment - 1U);
}

static inline int
Nvx3dComputeColorSurfaceLayout(uint32_t width, uint32_t height,
                               NVX_3D_COLOR_SURFACE_LAYOUT *layout)
{
    uint32_t yLog2, blockRows, alignedHeight, pitch, bytes;
    uint64_t rawBytes;

    if (!layout || !width || !height ||
        width > NVX_3D_MAX_SURFACE_DIMENSION ||
        height > NVX_3D_MAX_SURFACE_DIMENSION)
        return 0;

    /* NIL's proprietary-driver heuristic for 2D image height. */
    yLog2 = height >= 86U ? 4U : height >= 43U ? 3U :
            height >= 22U ? 2U : height >= 11U ? 1U : 0U;
    blockRows = (height + NVX_3D_GOB_HEIGHT_ROWS - 1U) /
                NVX_3D_GOB_HEIGHT_ROWS;
    while(yLog2 && (1U << yLog2) > blockRows) yLog2--;

    if ((uint64_t)width * 4U > 0xffffffffULL)
        return 0;
    pitch = Nvx3dAlignU32(width * 4U, NVX_3D_GOB_WIDTH_BYTES);
    alignedHeight = Nvx3dAlignU32(height,
                                  NVX_3D_GOB_HEIGHT_ROWS << yLog2);
    rawBytes = (uint64_t)pitch * alignedHeight;
    if (rawBytes > NVX_3D_MAX_BUFFER_BYTES)
        return 0;
    bytes = Nvx3dAlignU32((uint32_t)rawBytes, NVX_3D_SURFACE_ALIGNMENT);
    if (bytes > NVX_3D_MAX_BUFFER_BYTES)
        return 0;

    layout->Width = width;
    layout->Height = height;
    layout->PitchBytes = pitch;
    layout->TileMode = yLog2 << 4;
    layout->Bytes = bytes;
    layout->Reserved = 0;
    return 1;
}

/* Ampere zeta targets use one-GOB block height. Keep rows 64-byte aligned,
 * pad to the 8-row GOB height, and align the allocation to the driver's
 * 64-KiB VRAM PTE granularity. */
static inline int
Nvx3dComputeDepthSurfaceLayout(uint32_t width, uint32_t height,
                               NVX_3D_DEPTH_SURFACE_LAYOUT *layout)
{
    uint32_t pitch, alignedHeight, bytes;
    uint64_t rawBytes;
    if(!layout || !width || !height ||
       width>NVX_3D_MAX_SURFACE_DIMENSION ||
       height>NVX_3D_MAX_SURFACE_DIMENSION ||
       (uint64_t)width*4U>0xffffffffULL) return 0;
    pitch=Nvx3dAlignU32(width*4U,NVX_3D_GOB_WIDTH_BYTES);
    alignedHeight=Nvx3dAlignU32(height,NVX_3D_GOB_HEIGHT_ROWS);
    rawBytes=(uint64_t)pitch*alignedHeight;
    if(rawBytes>NVX_3D_MAX_BUFFER_BYTES) return 0;
    bytes=Nvx3dAlignU32((uint32_t)rawBytes,NVX_3D_SURFACE_ALIGNMENT);
    if(bytes>NVX_3D_MAX_BUFFER_BYTES-NVX_3D_DEPTH_TARGET_OFFSET) return 0;
    layout->Width=width;
    layout->Height=height;
    layout->PitchBytes=pitch;
    layout->Bytes=bytes;
    layout->Reserved[0]=layout->Reserved[1]=0;
    return 1;
}

/* Byte address for an RGBA8 texel in Ampere's TuringColor2D GOB ordering. */
static inline uint32_t
Nvx3dTuringColorPixelOffset(uint32_t x, uint32_t y, uint32_t width,
                            uint32_t tileMode)
{
    uint32_t xBytes=x*4U;
    uint32_t blockHeight=1U<<((tileMode>>4)&7U);
    uint32_t gobY=y/8U;
    uint32_t gobsPerRow=(width+15U)/16U;
    uint32_t gob=((gobY/blockHeight)*gobsPerRow+(xBytes/64U))*blockHeight+
                 (gobY%blockHeight);
    uint32_t inGobX=xBytes&63U,inGobY=y&7U;
    uint32_t inGob=(inGobX/32U)*256U+((inGobX&31U)/16U)*64U+
                   (inGobY&3U)*16U+((inGobY&4U)?128U:0U)+(inGobX&15U);
    return gob*512U+inGob;
}

typedef struct NVX_3D_QUERY_CAPS {
    uint32_t Size;
    uint32_t Version;
    uint32_t Features;
    uint32_t GraphicsClass;
    uint32_t MaxPushDwords;
    uint32_t PageBytes;
    uint32_t MaxBufferBytes;
    /* Valid bit 31; bus in bits 0..7; PCI_SLOT_NUMBER in bits 8..15. */
    uint32_t PciLocation;
    uint32_t Chipset;
    uint32_t DeviceId;
    uint64_t VramApertureBytes;
    uint64_t GartBytes;
} NVX_3D_QUERY_CAPS;

#define NVX_3D_CLIENT_OPEN  1U
#define NVX_3D_CLIENT_CLOSE 2U
#define NVX_3D_CHANNEL_OPEN  1U
#define NVX_3D_CHANNEL_CLOSE 2U
typedef struct NVX_3D_CLIENT_SESSION {
    uint32_t Size;
    uint32_t Version;
    uint32_t Operation;
    uint32_t Reserved;
    uint64_t ClientToken;
} NVX_3D_CLIENT_SESSION;

typedef struct NVX_3D_CHANNEL_LEASE {
    uint32_t Size;
    uint32_t Version;
    uint32_t Operation;
    uint32_t Reserved;
    uint64_t ClientToken;
    uint32_t ChannelHandle;
    uint32_t GraphicsObjectHandle;
    uint32_t ComputeObjectHandle;
    uint32_t GraphicsClassEngineId;
    uint32_t ComputeClassEngineId;
    uint32_t M2mfClassEngineId;
    uint32_t CopyClassEngineId;
    uint32_t TwoDClassEngineId;
    uint32_t GraphicsClassId;
    uint32_t ComputeClassId;
    uint32_t M2mfClassId;
    uint32_t TwoDClassId;
    uint32_t CopyClassId;
    /* RM-derived queue metadata for the process bridge. Offsets are relative
     * to the returned channel memory object; handles remain kernel-private. */
    uint32_t UserdOffset;
    uint32_t UserdAperture;
    uint32_t UserdAttribute;
    uint32_t GpfifoEntries;
    /* Explicitly occupy the tail padding of the 64-bit build so the wire
     * size is identical for x86 clients and x86/x64 miniports. */
    uint32_t Reserved2;
} NVX_3D_CHANNEL_LEASE;

#ifdef __cplusplus
static_assert(sizeof(NVX_3D_CHANNEL_LEASE) == 96,
              "channel lease must have a fixed cross-architecture size");
#else
_Static_assert(sizeof(NVX_3D_CHANNEL_LEASE) == 96,
               "channel lease must have a fixed cross-architecture size");
#endif

static inline int
Nvx3dValidateChannelLease(const NVX_3D_CHANNEL_LEASE *request,
                          uint32_t operation)
{
    if(!request||request->Size!=sizeof(*request)||
       request->Version!=NVX_3D_ABI_VERSION||
       request->Operation!=operation||request->Reserved||request->Reserved2||
       !request->ClientToken)
        return 0;
    if(operation==NVX_3D_CHANNEL_OPEN)
        return !request->ChannelHandle&&!request->GraphicsObjectHandle&&
            !request->ComputeObjectHandle&&!request->GraphicsClassEngineId&&
            !request->ComputeClassEngineId&&!request->M2mfClassEngineId&&
            !request->CopyClassEngineId&&
            !request->TwoDClassEngineId&&!request->GraphicsClassId&&
            !request->ComputeClassId&&!request->M2mfClassId&&
            !request->TwoDClassId&&!request->CopyClassId&&
            !request->UserdOffset&&
            !request->UserdAperture&&!request->UserdAttribute&&
            !request->GpfifoEntries;
    if(operation==NVX_3D_CHANNEL_CLOSE)
        return request->ChannelHandle&&request->GraphicsObjectHandle&&
            request->ComputeObjectHandle&&request->GraphicsClassEngineId&&
            request->ComputeClassEngineId&&request->M2mfClassEngineId&&
            request->TwoDClassEngineId&&request->CopyClassEngineId&&
            request->GraphicsClassId&&request->ComputeClassId&&
            request->M2mfClassId&&request->TwoDClassId&&request->CopyClassId&&
            request->UserdOffset&&request->GpfifoEntries&&
            request->UserdAperture<=1U&&request->UserdAttribute<=2U;
    return 0;
}

static inline int
Nvx3dValidateClientSession(const NVX_3D_CLIENT_SESSION *request,
                           uint32_t operation)
{
    return request && request->Size==sizeof(*request) &&
        request->Version==NVX_3D_ABI_VERSION &&
        request->Operation==operation && !request->Reserved &&
        (operation==NVX_3D_CLIENT_OPEN ||
         (operation==NVX_3D_CLIENT_CLOSE && request->ClientToken!=0));
}

#define NVX_3D_PCI_LOCATION_VALID 0x80000000U
#define NVX_3D_PCI_LOCATION_BUS_MASK 0x000000ffU
#define NVX_3D_PCI_LOCATION_SLOT_SHIFT 8U

static inline uint32_t
Nvx3dPackPciLocation(uint32_t bus, uint32_t slot)
{
    return NVX_3D_PCI_LOCATION_VALID |
           (bus & NVX_3D_PCI_LOCATION_BUS_MASK) |
           ((slot & 0xffU) << NVX_3D_PCI_LOCATION_SLOT_SHIFT);
}

/* Nouveau/OpenRM chipset identifier is PMC_BOOT_0[28:20], not the PCI
 * product ID. Keep capability reporting valid across board SKUs. */
static inline uint32_t
Nvx3dChipsetFromBoot0(uint32_t boot0)
{
    if (boot0 == 0xffffffffU) return 0;
    return (boot0 & 0x1ff00000U) >> 20;
}

typedef struct NVX_3D_ALLOC_BUFFER {
    uint32_t Size;
    uint32_t Version;
    uint32_t Usage;
    uint32_t Bytes;
    uint64_t BufferId;
    uint64_t GpuVa;
    uint32_t Width;
    uint32_t Height;
    uint32_t PitchBytes;
    uint32_t TileMode;
    uint64_t ClientToken;
    uint64_t AllocationToken;
    uint32_t Alignment;
    /* Nouveau DRM GEM_NEW PTE memory kind from tile_flags[15:8]. */
    uint32_t MemoryKind;
} NVX_3D_ALLOC_BUFFER;

/* Resource-relative address patch for a future validated NVC0 batch. This is
 * metadata only: the miniport must verify the buffer ID, range, access, and
 * packet-word index before resolving or submitting it. */
typedef struct NVX_3D_RELOCATION {
    uint32_t CommandWord;
    uint32_t Access;
    uint64_t BufferId;
    uint64_t BufferOffset;
    uint64_t Bytes;
    uint32_t Reserved[2];
} NVX_3D_RELOCATION;

/* BO residency/access reference for a copied NVC0 command batch. Addresses
 * remain in the NVC0 stream and must be checked against these referenced,
 * client-owned allocations by a method-aware kernel validator. */
typedef struct NVX_3D_BUFFER_REFERENCE {
    uint64_t BufferId;
    uint32_t Access;
    uint32_t Reserved;
} NVX_3D_BUFFER_REFERENCE;

typedef struct NVX_3D_BATCH_HEADER {
    uint32_t Size;
    uint32_t Version;
    uint32_t DwordCount;
    uint32_t BufferReferenceCount;
    uint32_t RelocationCount;
    uint32_t Reserved0;
    uint64_t ClientToken;
    uint32_t Reserved[2];
} NVX_3D_BATCH_HEADER;

typedef struct NVX_3D_BATCH_RESULT {
    uint32_t Size;
    uint32_t Version;
    uint64_t FenceValue;
    uint64_t CompletedFence;
} NVX_3D_BATCH_RESULT;

static inline int
Nvx3dBatchRequiredBytes(const NVX_3D_BATCH_HEADER *header,
                        uint32_t *requiredBytes)
{
    uint64_t required;
    if(!header||!requiredBytes||header->Size!=sizeof(*header)||
       header->Version!=NVX_3D_ABI_VERSION||!header->DwordCount||
       header->DwordCount>NVX_3D_MAX_PUSH_DWORDS||
       header->BufferReferenceCount>NVX_3D_MAX_BATCH_BUFFERS||
       header->RelocationCount>NVX_3D_MAX_BATCH_RELOCATIONS)
        return 0;
    required=(uint64_t)sizeof(*header)+
             (uint64_t)header->BufferReferenceCount*
                         sizeof(NVX_3D_BUFFER_REFERENCE)+
             (uint64_t)header->DwordCount*sizeof(uint32_t)+
             (uint64_t)header->RelocationCount*sizeof(NVX_3D_RELOCATION);
    if(required>NVX_3D_MAX_BATCH_BYTES||required>0xffffffffULL)
        return 0;
    *requiredBytes=(uint32_t)required;
    return 1;
}

#define NVX_3D_RELOC_READ  0x01U
#define NVX_3D_RELOC_WRITE 0x02U

/* Generated metadata is maintained outside the Mesa submodule. */
#include "nvx_nvc0_address_pairs.h"

static inline int
Nvx3dValidateRelocation(const NVX_3D_RELOCATION *relocation,
                        uint32_t commandDwords,
                        const NVX_3D_ALLOC_BUFFER *allocation)
{
    uint32_t i;
    uint64_t address;

    if(!relocation || !allocation || !commandDwords ||
       relocation->CommandWord>=commandDwords ||
       !(relocation->Access&(NVX_3D_RELOC_READ|NVX_3D_RELOC_WRITE)) ||
       (relocation->Access&~(NVX_3D_RELOC_READ|NVX_3D_RELOC_WRITE)) ||
       !relocation->BufferId || relocation->BufferId!=allocation->BufferId ||
       !relocation->Bytes || !allocation->GpuVa ||
       relocation->BufferOffset>allocation->Bytes ||
       relocation->Bytes>(uint64_t)allocation->Bytes-
                         relocation->BufferOffset ||
       allocation->GpuVa>UINT64_MAX-relocation->BufferOffset)
        return 0;

    address=allocation->GpuVa+relocation->BufferOffset;
    if(address>UINT64_MAX-relocation->Bytes)
        return 0;
    for(i=0;i<sizeof(relocation->Reserved)/sizeof(relocation->Reserved[0]);i++)
        if(relocation->Reserved[i]) return 0;
    return 1;
}

static inline uint32_t
Nvx3dBatchReadDword(const uint8_t *dwords, uint32_t index)
{
    uint32_t value;
    NVX_3D_COPY_BYTES(&value, dwords + (uint64_t)index * sizeof(value), sizeof(value));
    return value;
}

typedef struct NVX_3D_NVC0_OBJECT_BINDING {
    uint32_t Subchannel;
    uint32_t UserClass;
    uint32_t ClassEngineId;
} NVX_3D_NVC0_OBJECT_BINDING;

/* Replace Nouveau's class-number SET_OBJECT payloads with the opaque RM
 * classEngineID values required by the kernel-owned C56F channel. Accept only
 * a one-value method-zero packet and a caller-provided class/subchannel pair. */
static inline int
Nvx3dTranslateNvc0ObjectBindings(uint8_t *dwords, uint32_t dwordCount,
                                const NVX_3D_NVC0_OBJECT_BINDING *bindings,
                                uint32_t bindingCount)
{
    uint32_t cursor=0;
    if(!dwords||!dwordCount||!bindings||!bindingCount) return 0;
    while(cursor<dwordCount) {
        uint32_t header=Nvx3dBatchReadDword(dwords,cursor);
        uint32_t packetType=header&0xe0000000U;
        if(packetType==0x80000000U) {
            cursor++;
            continue;
        }
        if(packetType!=0x20000000U&&packetType!=0x60000000U&&
           packetType!=0xa0000000U) return 0;
        {
            uint32_t count=(header>>16)&0x1fffU;
            uint32_t method=header&0x1fffU;
            uint32_t subchannel=(header>>13)&7U;
            if(!count||count>dwordCount-cursor-1U) return 0;
            if((packetType==0x20000000U&&count>0x2000U-method)||
               (packetType==0xa0000000U&&count>1U&&method==0x1fffU))
                return 0;
            if(method==0U) {
                uint32_t userClass,binding;
                if(packetType!=0x20000000U||count!=1U) return 0;
                userClass=Nvx3dBatchReadDword(dwords,cursor+1U);
                for(binding=0;binding<bindingCount;binding++)
                    if(bindings[binding].Subchannel==subchannel&&
                       bindings[binding].UserClass==userClass&&
                       bindings[binding].ClassEngineId)
                        break;
                if(binding==bindingCount) return 0;
                NVX_3D_COPY_BYTES(dwords+(uint64_t)(cursor+1U)*sizeof(uint32_t),
                       &bindings[binding].ClassEngineId,sizeof(uint32_t));
            }
            cursor+=count+1U;
        }
    }
    return 1;
}

static inline int
Nvx3dValidateNvc0ObjectBindingsEx(const uint8_t *dwords, uint32_t dwordCount,
                                  const uint32_t classEngineIds[5],
                                  int requireGraphicsBinding,
                                  uint32_t *failureSubchannel,
                                  uint32_t *failureValue)
{
    uint32_t cursor=0, graphics=0;
    if(failureSubchannel) *failureSubchannel=0xffffffffU;
    if(failureValue) *failureValue=0;
    if(!dwords||!dwordCount||!classEngineIds) return 0;
    while(cursor<dwordCount) {
        uint32_t header=Nvx3dBatchReadDword(dwords,cursor);
        uint32_t type=header&0xe0000000U;
        if(type==0x80000000U) { cursor++; continue; }
        if(type!=0x20000000U&&type!=0x60000000U&&type!=0xa0000000U)
            return 0;
        {
            uint32_t count=(header>>16)&0x1fffU;
            uint32_t method=header&0x1fffU;
            uint32_t subchannel=(header>>13)&7U;
            if(!count||count>dwordCount-cursor-1U) return 0;
            if(method==0U) {
                uint32_t objectClass;
                objectClass=Nvx3dBatchReadDword(dwords,cursor+1U);
                if(type!=0x20000000U||count!=1U||subchannel>=5U||
                   !classEngineIds[subchannel]||
                   objectClass!=classEngineIds[subchannel]) {
                    if(failureSubchannel) *failureSubchannel=subchannel;
                    if(failureValue) *failureValue=objectClass;
                    return 0;
                }
                if(subchannel==0U) graphics=1U;
            }
            cursor+=count+1U;
        }
    }
    return !requireGraphicsBinding||graphics;
}

static inline int
Nvx3dValidateNvc0ObjectBindings(const uint8_t *dwords, uint32_t dwordCount,
                                const uint32_t classEngineIds[5],
                                int requireGraphicsBinding)
{
    return Nvx3dValidateNvc0ObjectBindingsEx(dwords,dwordCount,
            classEngineIds,requireGraphicsBinding,NULL,NULL);
}

/* An RM channel can have fewer than five engine objects. Require every packet
 * to target a subchannel with an object actually allocated on this channel;
 * otherwise methods sent to an unbound slot are undefined and can bypass the
 * class-aware policy. This check deliberately does not authorize methods. */
static inline int
Nvx3dValidateNvc0BoundSubchannels(const uint8_t *dwords,
                                  uint32_t dwordCount,
                                  const uint32_t classEngineIds[5])
{
    uint32_t cursor=0;
    if(!dwords||!dwordCount||!classEngineIds) return 0;
    while(cursor<dwordCount) {
        uint32_t header=Nvx3dBatchReadDword(dwords,cursor);
        uint32_t type=header&0xe0000000U;
        uint32_t subchannel=(header>>13)&7U;
        if(subchannel>=5U||!classEngineIds[subchannel]) return 0;
        if(type==0x80000000U) {
            cursor++;
            continue;
        }
        if(type!=0x20000000U&&type!=0x60000000U&&type!=0xa0000000U)
            return 0;
        {
            uint32_t count=(header>>16)&0x1fffU;
            uint32_t method=header&0x1fffU;
            if(!count||count>dwordCount-cursor-1U||
               (type==0x20000000U&&count>0x2000U-method)||
               (type==0xa0000000U&&count>1U&&method==0x1fffU))
                return 0;
            cursor+=count+1U;
        }
    }
    return 1;
}

static inline void
Nvx3dBuildNvc0MethodBitmap(uint32_t bitmap[5][80])
{
    uint32_t i,k;
    for(i=0;i<5U;i++)
        for(k=0;k<80U;k++)
            bitmap[i][k]=0U;
    for(i=0;i<NVX_3D_NVC0_ADDRESS_PAIR_COUNT;i++) {
        const NVX_3D_NVC0_ADDRESS_PAIR *p=&Nvx3dNvc0AddressPairs[i];
        uint32_t count=p->IndexCount?p->IndexCount:1U;
        if(p->Subchannel>=5U) continue;
        for(k=0;k<count;k++) {
            uint32_t hiWord=(p->HighMethod+k*p->IndexStride)>>2;
            uint32_t loWord=(p->LowMethod+k*p->IndexStride)>>2;
            if(hiWord<2560U) bitmap[p->Subchannel][hiWord>>5]|=(1U<<(hiWord&31U));
            if(loWord<2560U) bitmap[p->Subchannel][loWord>>5]|=(1U<<(loWord&31U));
        }
    }
}

static inline int
Nvx3dNvc0MethodMaybeAddress(uint32_t subchannel, uint32_t method)
{
    static uint32_t s_bitmap[5][80];
    static volatile int s_ready;
    uint32_t word=method>>2;
    if(subchannel>=5U||word>=2560U) return 0;
    if(!s_ready) {
        Nvx3dBuildNvc0MethodBitmap(s_bitmap);
        __sync_synchronize();
        s_ready=1;
    }
    return (s_bitmap[subchannel][word>>5]&(1U<<(word&31U)))!=0U;
}

static inline int
Nvx3dNvc0AddressMethodKind(uint32_t subchannel, uint32_t method,
                           uint32_t *pairIndex, uint32_t *arrayIndex)
{
    uint32_t lo=0,hi=NVX_3D_NVC0_ADDRESS_PAIR_COUNT,i,delta,element;
    const NVX_3D_NVC0_ADDRESS_PAIR *pair;

    if(!Nvx3dNvc0MethodMaybeAddress(subchannel,method))
        return 0;

    /* The generated table is sorted by (subchannel, high method). Address
     * validation visits every packet payload, and most methods are not BO
     * addresses. Find the nearest candidate logarithmically instead of
     * scanning every pair and array element for each dword. */
    while(lo<hi) {
        uint32_t mid=lo+(hi-lo)/2U;
        const NVX_3D_NVC0_ADDRESS_PAIR *candidate=
            &Nvx3dNvc0AddressPairs[mid];
        if(candidate->Subchannel<subchannel ||
           (candidate->Subchannel==subchannel &&
            candidate->HighMethod<=method))
            lo=mid+1U;
        else
            hi=mid;
    }
    if(!lo) return 0;
    i=lo-1U;
    pair=&Nvx3dNvc0AddressPairs[i];
    if(pair->Subchannel!=subchannel||method<pair->HighMethod) return 0;
    delta=method-pair->HighMethod;

    if(!pair->IndexStride) {
        if(!delta) element=0;
        else if(delta==4U) {
            if(pairIndex) *pairIndex=i;
            if(arrayIndex) *arrayIndex=0;
            return 2;
        } else return 0;
    } else if(delta%pair->IndexStride==0U &&
              delta/pair->IndexStride<pair->IndexCount) {
        element=delta/pair->IndexStride;
    } else if(delta>=4U && (delta-4U)%pair->IndexStride==0U &&
              (delta-4U)/pair->IndexStride<pair->IndexCount) {
        if(pairIndex) *pairIndex=i;
        if(arrayIndex) *arrayIndex=(delta-4U)/pair->IndexStride;
        return 2;
    } else return 0;

    if(pairIndex) *pairIndex=i;
    if(arrayIndex) *arrayIndex=element;
    return 1;
}

static inline int
Nvx3dNvc0AddressIsOwned(uint64_t address,
                        const NVX_3D_NVC0_ADDRESS_PAIR *pair,
                        const uint8_t *references,
                        uint32_t referenceCount,
                        const NVX_3D_ALLOC_BUFFER *ownedAllocations,
                        uint32_t ownedAllocationCount,
                        uint64_t clientToken)
{
    uint32_t i,j;
    /* Known address methods must resolve to an owned allocation. Treat a
     * zero GPUVA as invalid too; otherwise a null base can bypass the BO
     * reference and access checks below. */
    if(!address||!pair) return 0;

    /* The miniport resolves ownedAllocations from the batch reference list
     * in the same order.  Most submitted address pairs therefore need only
     * one aligned BO lookup per reference.  Keep the general lookup below as
     * a fallback for callers that provide an independently ordered list.
     * The fast path still checks the reference access, BO id, client token,
     * overflow-safe range, and address containment before accepting it. */
    if(referenceCount==ownedAllocationCount) {
        for(i=0;i<referenceCount;i++) {
            NVX_3D_BUFFER_REFERENCE reference;
            const NVX_3D_ALLOC_BUFFER *allocation=&ownedAllocations[i];
            uint64_t end;
            NVX_3D_COPY_BYTES(&reference,references+(uint64_t)i*sizeof(reference),
                   sizeof(reference));
            if((reference.Access&pair->Access)!=pair->Access||
               allocation->BufferId!=reference.BufferId||
               allocation->ClientToken!=clientToken||!allocation->GpuVa||
               !allocation->Bytes||
               allocation->GpuVa>UINT64_MAX-allocation->Bytes)
                continue;
            end=allocation->GpuVa+allocation->Bytes;
            if(address>=allocation->GpuVa&&address<end) return 1;
        }
    }

    /* Preserve support for arbitrary allocation ordering and duplicate IDs
     * in standalone validator callers. Batch validation rejects duplicates,
     * so the hot driver path normally returns above. */
    for(i=0;i<referenceCount;i++) {
        NVX_3D_BUFFER_REFERENCE reference;
        NVX_3D_COPY_BYTES(&reference,references+(uint64_t)i*sizeof(reference),
               sizeof(reference));
        if((reference.Access&pair->Access)!=pair->Access) continue;
        for(j=0;j<ownedAllocationCount;j++) {
            const NVX_3D_ALLOC_BUFFER *allocation=&ownedAllocations[j];
            uint64_t end;
            if(allocation->BufferId!=reference.BufferId||
               allocation->ClientToken!=clientToken||!allocation->GpuVa||
               !allocation->Bytes||allocation->GpuVa>UINT64_MAX-allocation->Bytes)
                continue;
            end=allocation->GpuVa+allocation->Bytes;
            if(address>=allocation->GpuVa&&address<end) return 1;
        }
    }
    return 0;
}

/* Each known direct address pair must be written together in one incrementing
 * packet. This prevents a low half from combining with stale high state from
 * an earlier batch. The resulting GPUVA must be covered by a referenced,
 * client-owned BO with access compatible with the method's engine role. */
static inline int
Nvx3dValidateNvc0AddressMethods(const uint8_t *dwords,
                               uint32_t dwordCount,
                               const uint8_t *references,
                               uint32_t referenceCount,
                               const NVX_3D_ALLOC_BUFFER *ownedAllocations,
                               uint32_t ownedAllocationCount,
                               uint64_t clientToken,
                               uint32_t *failureMethod,
                               uint64_t *failureAddress)
{
    uint32_t cursor=0;
    if(failureMethod) *failureMethod=0xffffffffU;
    if(failureAddress) *failureAddress=0;
    while(cursor<dwordCount) {
        uint32_t header=Nvx3dBatchReadDword(dwords,cursor);
        uint32_t packetType=header&0xe0000000U;
        uint32_t subchannel=(header>>13)&7U;
        if(packetType==0x80000000U) {
            uint32_t method=(header&0x1fffU)<<2;
            if(Nvx3dNvc0AddressMethodKind(subchannel,method,NULL,NULL)) {
                if(failureMethod) *failureMethod=method;
                return 0;
            }
            cursor++;
        } else {
            uint32_t count=(header>>16)&0x1fffU;
            uint32_t method=(header&0x1fffU)<<2;
            uint32_t i;
            for(i=0;i<count;i++) {
                /* NVC0 ONEINC advances from its header method only once;
                 * every payload after the first targets method+4. */
                uint32_t currentMethod=packetType==0x20000000U?
                    method+i*4U:
                    (packetType==0xa0000000U&&i?method+4U:method);
                uint32_t pairIndex,arrayIndex;
                int kind=Nvx3dNvc0AddressMethodKind(subchannel,currentMethod,
                                                   &pairIndex,&arrayIndex);
                if(kind==2) {
                    if(failureMethod) *failureMethod=currentMethod;
                    if(failureAddress)
                        *failureAddress=Nvx3dBatchReadDword(dwords,cursor+1U+i);
                    return 0;
                }
                if(kind==1) {
                    const NVX_3D_NVC0_ADDRESS_PAIR *pair=
                        &Nvx3dNvc0AddressPairs[pairIndex];
                    uint32_t high,low,expectedLow;
                    uint64_t address;
                    if((packetType!=0x20000000U &&
                        packetType!=0xa0000000U)||i+1U>=count) {
                        if(failureMethod) *failureMethod=currentMethod;
                        return 0;
                    }
                    expectedLow=pair->LowMethod+arrayIndex*pair->IndexStride;
                    /* Methods are byte offsets, while the packet header
                     * stores a 13-bit word index. 0x2384/0x2388 is a valid
                     * C797 constant-buffer pair; the old 0x1ffb bound
                     * accidentally compared byte offsets to word units. */
                    if(currentMethod>0x7ff8U||currentMethod+4U!=expectedLow) {
                        if(failureMethod) *failureMethod=currentMethod;
                        return 0;
                    }
                    high=Nvx3dBatchReadDword(dwords,cursor+1U+i);
                    low=Nvx3dBatchReadDword(dwords,cursor+2U+i);
                    if(high>0xffU) {
                        if(failureMethod) *failureMethod=currentMethod;
                        if(failureAddress) *failureAddress=(uint64_t)high<<32;
                        return 0;
                    }
                    address=((uint64_t)high<<32)|low;
                    if(!Nvx3dNvc0AddressIsOwned(address,pair,references,
                            referenceCount,ownedAllocations,
                            ownedAllocationCount,clientToken)) {
                        if(failureMethod) *failureMethod=currentMethod;
                        if(failureAddress) *failureAddress=address;
                        return 0;
                    }
                    i++;
                }
            }
            cursor+=count+1U;
        }
    }
    return 1;
}

/* Validate addresses in one already-framed packet. The batch validator calls
 * this from its framing walk so address checks do not parse the full stream a
 * second time. */
static inline int
Nvx3dValidateNvc0AddressPacket(const uint8_t *dwords, uint32_t cursor,
                               uint32_t packetHeader,
                               const uint8_t *references,
                               uint32_t referenceCount,
                               const NVX_3D_ALLOC_BUFFER *ownedAllocations,
                               uint32_t ownedAllocationCount,
                               uint64_t clientToken,
                               uint32_t *failureMethod,
                               uint64_t *failureAddress)
{
    uint32_t packetType=packetHeader&0xe0000000U;
    uint32_t subchannel=(packetHeader>>13)&7U;
    uint32_t count,method,i;
    if(packetType==0x80000000U) {
        method=(packetHeader&0x1fffU)<<2;
        if(Nvx3dNvc0AddressMethodKind(subchannel,method,NULL,NULL)) {
            if(failureMethod) *failureMethod=method;
            return 0;
        }
        return 1;
    }
    count=(packetHeader>>16)&0x1fffU;
    method=(packetHeader&0x1fffU)<<2;
    if(!count) return 0;
    /* NON_INC targets one method for every payload dword. */
    if(packetType==0x60000000U) {
        int kind=Nvx3dNvc0AddressMethodKind(subchannel,method,NULL,NULL);
        if(kind==2) {
            if(failureMethod) *failureMethod=method;
            if(failureAddress) *failureAddress=Nvx3dBatchReadDword(dwords,cursor+1U);
            return 0;
        }
        if(kind==1) {
            if(failureMethod) *failureMethod=method;
            return 0;
        }
        return 1;
    }
    /* ONE_INC targets `method` for payload 0 and `method+4` for payloads 1..count-1.
     * Fast-path when neither method is a known address register. */
    if(packetType==0xa0000000U &&
       !Nvx3dNvc0MethodMaybeAddress(subchannel,method) &&
       (count==1U || !Nvx3dNvc0MethodMaybeAddress(subchannel,method+4U))) {
        return 1;
    }
    for(i=0;i<count;i++) {
        uint32_t currentMethod=packetType==0x20000000U?
            method+i*4U:
            (packetType==0xa0000000U&&i?method+4U:method);
        uint32_t pairIndex,arrayIndex;
        int kind;
        if(!Nvx3dNvc0MethodMaybeAddress(subchannel,currentMethod))
            continue;
        kind=Nvx3dNvc0AddressMethodKind(subchannel,currentMethod,
                                        &pairIndex,&arrayIndex);
        if(kind==2) {
            if(failureMethod) *failureMethod=currentMethod;
            if(failureAddress)
                *failureAddress=Nvx3dBatchReadDword(dwords,cursor+1U+i);
            return 0;
        }
        if(kind==1) {
            const NVX_3D_NVC0_ADDRESS_PAIR *pair=
                &Nvx3dNvc0AddressPairs[pairIndex];
            uint32_t high,low,expectedLow;
            uint64_t address;
            if((packetType!=0x20000000U&&packetType!=0xa0000000U)||
               i+1U>=count) {
                if(failureMethod) *failureMethod=currentMethod;
                return 0;
            }
            expectedLow=pair->LowMethod+arrayIndex*pair->IndexStride;
            if(currentMethod>0x7ff8U||currentMethod+4U!=expectedLow) {
                if(failureMethod) *failureMethod=currentMethod;
                return 0;
            }
            high=Nvx3dBatchReadDword(dwords,cursor+1U+i);
            low=Nvx3dBatchReadDword(dwords,cursor+2U+i);
            if(high>0xffU) {
                if(failureMethod) *failureMethod=currentMethod;
                if(failureAddress) *failureAddress=(uint64_t)high<<32;
                return 0;
            }
            address=((uint64_t)high<<32)|low;
            if(!Nvx3dNvc0AddressIsOwned(address,pair,references,
                    referenceCount,ownedAllocations,
                    ownedAllocationCount,clientToken)) {
                if(failureMethod) *failureMethod=currentMethod;
                if(failureAddress) *failureAddress=address;
                return 0;
            }
            i++;
        }
    }
    return 1;
}

/* Validate packet framing, client-owned BO references, known direct address
 * pairs, and resource-relative relocations. This does not itself authorize
 * execution; the submit path additionally requires a live RM channel with
 * matching engine-object bindings and validates its subchannel assignments. */
static inline int
Nvx3dValidateNvc0BatchEx(const void *input, uint32_t inputBytes,
                         const NVX_3D_ALLOC_BUFFER *ownedAllocations,
                         uint32_t ownedAllocationCount,
                         uint64_t expectedClientToken,
                         const uint32_t classEngineIds[5],
                         uint32_t *failureSubchannel,
                         uint32_t *failureValue,
                         uint32_t *failureMethod,
                         uint64_t *failureAddress)
{
    NVX_3D_BATCH_HEADER header;
    const uint8_t *bytes=(const uint8_t *)input;
    const uint8_t *references,*dwords,*relocations;
    uint32_t requiredBytes;
    uint32_t cursor=0,i,j,relocationCursor=0;
    /* CommandWord is bounded by NVX_3D_MAX_PUSH_DWORDS, so a sorted 16-bit
     * index list is enough to validate all relocation payload locations
     * during the packet walk without reparsing the stream per relocation. */
    uint16_t relocationWords[NVX_3D_MAX_BATCH_RELOCATIONS];

    if(failureSubchannel) *failureSubchannel=0xffffffffU;
    if(failureValue) *failureValue=0;
    if(failureMethod) *failureMethod=0xffffffffU;
    if(failureAddress) *failureAddress=0;

    if(!input||inputBytes<sizeof(header)||
       ownedAllocationCount>NVX_3D_MAX_BATCH_BUFFERS||
       (ownedAllocationCount&&!ownedAllocations)||!expectedClientToken)
        return 0;
    NVX_3D_COPY_BYTES(&header,input,sizeof(header));
    if(header.Size!=sizeof(header)||header.Version!=NVX_3D_ABI_VERSION||
       !header.DwordCount||header.DwordCount>NVX_3D_MAX_PUSH_DWORDS||
       header.BufferReferenceCount>NVX_3D_MAX_BATCH_BUFFERS||
       header.RelocationCount>NVX_3D_MAX_BATCH_RELOCATIONS||
       header.ClientToken!=expectedClientToken||header.Reserved0||
       header.Reserved[0]||header.Reserved[1])
        return 0;

    if(!Nvx3dBatchRequiredBytes(&header,&requiredBytes)||
       requiredBytes!=inputBytes) return 0;
    references=bytes+sizeof(header);
    dwords=references+(uint64_t)header.BufferReferenceCount*
                      sizeof(NVX_3D_BUFFER_REFERENCE);
    relocations=dwords+(uint64_t)header.DwordCount*sizeof(uint32_t);

    /* Sort only the relocation command-word indices. The batch is capped at
     * 256 relocations; insertion sort is bounded and avoids a larger stack
     * allocation or heap call in the miniport hot path. */
    for(i=0;i<header.RelocationCount;i++) {
        NVX_3D_RELOCATION relocation;
        uint32_t insert;
        NVX_3D_COPY_BYTES(&relocation,relocations+(uint64_t)i*sizeof(relocation),
               sizeof(relocation));
        if(relocation.CommandWord>=header.DwordCount) return 0;
        insert=i;
        while(insert&&relocationWords[insert-1U]>relocation.CommandWord) {
            relocationWords[insert]=relocationWords[insert-1U];
            insert--;
        }
        if(insert&&relocationWords[insert-1U]==relocation.CommandWord)
            return 0;
        if(insert<i&&relocationWords[insert]==relocation.CommandWord)
            return 0;
        relocationWords[insert]=(uint16_t)relocation.CommandWord;
    }

    for(i=0;i<header.BufferReferenceCount;i++) {
        NVX_3D_BUFFER_REFERENCE reference;
        uint32_t matches=0;
        NVX_3D_COPY_BYTES(&reference,references+(uint64_t)i*sizeof(reference),
               sizeof(reference));
        if(!reference.BufferId||reference.Reserved||
           !(reference.Access&(NVX_3D_RELOC_READ|NVX_3D_RELOC_WRITE))||
           (reference.Access&~(NVX_3D_RELOC_READ|NVX_3D_RELOC_WRITE)))
            return 0;
        for(j=0;j<i;j++) {
            NVX_3D_BUFFER_REFERENCE previous;
            NVX_3D_COPY_BYTES(&previous,references+(uint64_t)j*sizeof(previous),
                   sizeof(previous));
            if(previous.BufferId==reference.BufferId) return 0;
        }
        for(j=0;j<ownedAllocationCount;j++) {
            const NVX_3D_ALLOC_BUFFER *allocation=&ownedAllocations[j];
            if(allocation->BufferId!=reference.BufferId) continue;
            if(++matches>1U||allocation->ClientToken!=header.ClientToken||
               !allocation->GpuVa||!allocation->Bytes)
                return 0;
        }
        if(matches!=1U) return 0;
    }

    while(cursor<header.DwordCount) {
        uint32_t packetStart=cursor;
        uint32_t packetHeader=Nvx3dBatchReadDword(dwords,cursor);
        uint32_t packetType=packetHeader&0xe0000000U;
        uint32_t packetEnd=cursor;
        if(packetType==0x80000000U) {
            /* Type-8 immediate methods encode their value in the header. */
            if(!Nvx3dValidateNvc0AddressPacket(dwords,cursor,packetHeader,
                    references,header.BufferReferenceCount,ownedAllocations,
                    ownedAllocationCount,header.ClientToken,failureMethod,
                    failureAddress)) return 0;
            cursor++;
        } else if(packetType==0x20000000U||packetType==0x60000000U||
                  packetType==0xa0000000U) {
            uint32_t count=(packetHeader>>16)&0x1fffU;
            uint32_t method=packetHeader&0x1fffU;
            if(!count||count>header.DwordCount-cursor-1U)
                return 0;
            packetEnd=cursor+count;
            /* Incrementing packets must not roll the 13-bit method field
             * into the subchannel bits. Non-incrementing packets repeatedly
             * address one method and therefore do not advance this field. */
            if((packetType==0x20000000U&&count>0x2000U-method)||
               (packetType==0xa0000000U&&count>1U&&method==0x1fffU))
                return 0;
            if(classEngineIds&&method==0U) {
                uint32_t subchannel=(packetHeader>>13)&7U;
                uint32_t objectClass;
                if(packetType!=0x20000000U||count!=1U||subchannel>=5U) {
                    if(failureSubchannel) *failureSubchannel=subchannel;
                    if(failureValue)
                        *failureValue=Nvx3dBatchReadDword(dwords,cursor+1U);
                    return 0;
                }
                objectClass=Nvx3dBatchReadDword(dwords,cursor+1U);
                if(!classEngineIds[subchannel]||
                   objectClass!=classEngineIds[subchannel]) {
                    if(failureSubchannel) *failureSubchannel=subchannel;
                    if(failureValue) *failureValue=objectClass;
                    return 0;
                }
            }
            if(!Nvx3dValidateNvc0AddressPacket(dwords,cursor,packetHeader,
                    references,header.BufferReferenceCount,ownedAllocations,
                    ownedAllocationCount,header.ClientToken,failureMethod,
                    failureAddress)) return 0;
            cursor+=count+1U;
        } else return 0;

        /* Relocation targets must be payload words, never packet headers.
         * The sorted targets advance monotonically with this framing walk,
         * replacing one full packet-stream rescan per relocation. */
        if(relocationCursor<header.RelocationCount&&
           relocationWords[relocationCursor]<packetStart)
            return 0;
        while(relocationCursor<header.RelocationCount&&
              relocationWords[relocationCursor]<=packetEnd) {
            if(relocationWords[relocationCursor]==packetStart)
                return 0;
            relocationCursor++;
        }
    }
    if(relocationCursor!=header.RelocationCount) return 0;
    for(i=0;i<header.RelocationCount;i++) {
        NVX_3D_RELOCATION relocation;
        uint32_t matches=0;
        NVX_3D_COPY_BYTES(&relocation,relocations+
               (uint64_t)i*sizeof(relocation),sizeof(relocation));
        for(j=0;j<ownedAllocationCount;j++) {
            const NVX_3D_ALLOC_BUFFER *allocation=&ownedAllocations[j];
            if(allocation->BufferId!=relocation.BufferId) continue;
            if(++matches>1U||allocation->ClientToken!=header.ClientToken||
               !Nvx3dValidateRelocation(&relocation,header.DwordCount,
                                        allocation))
                return 0;
        }
        if(matches!=1U) return 0;
        matches=0;
        for(j=0;j<header.BufferReferenceCount;j++) {
            NVX_3D_BUFFER_REFERENCE reference;
            NVX_3D_COPY_BYTES(&reference,references+(uint64_t)j*sizeof(reference),
                   sizeof(reference));
            if(reference.BufferId==relocation.BufferId &&
               (reference.Access&relocation.Access)==relocation.Access)
                matches++;
        }
        if(matches!=1U) return 0;
    }
    return 1;
}

static inline int
Nvx3dValidateNvc0Batch(const void *input, uint32_t inputBytes,
                       const NVX_3D_ALLOC_BUFFER *ownedAllocations,
                       uint32_t ownedAllocationCount,
                       uint64_t expectedClientToken)
{
    return Nvx3dValidateNvc0BatchEx(input,inputBytes,ownedAllocations,
            ownedAllocationCount,expectedClientToken,NULL,NULL,NULL,NULL,NULL);
}

typedef struct NVX_3D_FREE_BUFFER {
    uint32_t Size;
    uint32_t Version;
    uint64_t BufferId;
    uint64_t ClientToken;
} NVX_3D_FREE_BUFFER;

/* Follow this fixed header with Bytes payload bytes. Uploads are chunked so
 * the copy engine can stage them through its bounded coherent DMA window. */
typedef struct NVX_3D_UPLOAD_BUFFER {
    uint32_t Size;
    uint32_t Version;
    uint64_t BufferId;
    uint32_t Offset;
    uint32_t Bytes;
    uint32_t Reserved[2];
    uint64_t ClientToken;
} NVX_3D_UPLOAD_BUFFER;

/* Sorted, disjoint destination spans; concatenated payload follows the fixed
 * header. Never widen spans across unchanged, potentially GPU-owned bytes. */
typedef struct NVX_3D_UPLOAD_SPAN {
    uint32_t Offset;
    uint32_t Bytes;
} NVX_3D_UPLOAD_SPAN;

typedef struct NVX_3D_UPLOAD_SPANS {
    uint32_t Size;
    uint32_t Version;
    uint64_t BufferId;
    uint64_t ClientToken;
    uint32_t Count;
    uint32_t DataBytes;
    NVX_3D_UPLOAD_SPAN Spans[NVX_3D_MAX_UPLOAD_SPANS];
} NVX_3D_UPLOAD_SPANS;

static inline int
Nvx3dValidateUploadSpans(const NVX_3D_UPLOAD_SPANS *r,
                         uint32_t inputBytes, uint32_t allocatedBytes)
{
    uint32_t i, total=0, end=0;
    if(!r || inputBytes<sizeof(*r) || r->Size!=sizeof(*r) ||
       r->Version!=NVX_3D_ABI_VERSION || !r->BufferId || !r->ClientToken ||
       !r->Count || r->Count>NVX_3D_MAX_UPLOAD_SPANS || !r->DataBytes ||
       r->DataBytes>NVX_3D_MAX_UPLOAD_BYTES ||
       inputBytes!=sizeof(*r)+r->DataBytes) return 0;
    for(i=0;i<r->Count;i++) {
        const NVX_3D_UPLOAD_SPAN *span=&r->Spans[i];
        if(!span->Bytes || (span->Offset&3U) || (span->Bytes&3U) ||
           span->Offset<end || span->Offset>allocatedBytes ||
           span->Bytes>allocatedBytes-span->Offset ||
           span->Bytes>r->DataBytes-total) return 0;
        total+=span->Bytes;end=span->Offset+span->Bytes;
    }
    return total==r->DataBytes;
}

/* Download one bounded chunk through the CE to miniport staging memory.
 * Offsets and lengths are dword aligned; BO mapping can combine requests. */
typedef struct NVX_3D_DOWNLOAD_BUFFER {
    uint32_t Size;
    uint32_t Version;
    uint64_t BufferId;
    uint32_t Offset;
    uint32_t Bytes;
    uint32_t Reserved[2];
    uint64_t ClientToken;
} NVX_3D_DOWNLOAD_BUFFER;

/* Copy a client-owned, linear GART staging image into a clipped scanout
 * rectangle. The miniport derives both GPU addresses from owned metadata. */
typedef struct NVX_3D_PRESENT_COPY {
    uint32_t Size;
    uint32_t Version;
    uint64_t BufferId;
    uint64_t ClientToken;
    uint32_t SourceX;
    uint32_t SourceY;
    uint32_t SourcePitch;
    uint32_t DestinationX;
    uint32_t DestinationY;
    uint32_t Width;
    uint32_t Height;
    uint32_t Reserved;
} NVX_3D_PRESENT_COPY;

static inline int
Nvx3dValidatePresentCopy(const NVX_3D_PRESENT_COPY *request,
                         uint32_t inputBytes, uint32_t allocatedBytes,
                         uint32_t visibleWidth, uint32_t visibleHeight)
{
    uint64_t sourceXBytes, bytesPerLine, srcOffset, srcSpan, dstEndX, dstEndY;
    if (!request || inputBytes != sizeof(*request) ||
        request->Size != sizeof(*request) ||
        request->Version != NVX_3D_ABI_VERSION || !request->BufferId ||
        !request->ClientToken || request->Reserved || !request->Width ||
        !request->Height || request->Width > NVX_3D_MAX_SURFACE_DIMENSION ||
        request->Height > NVX_3D_MAX_SURFACE_DIMENSION ||
        !request->SourcePitch || (request->SourcePitch & 3U))
        return 0;
    sourceXBytes = (uint64_t)request->SourceX * 4U;
    bytesPerLine = (uint64_t)request->Width * 4U;
    dstEndX = (uint64_t)request->DestinationX + request->Width;
    dstEndY = (uint64_t)request->DestinationY + request->Height;
    if (sourceXBytes + bytesPerLine > request->SourcePitch ||
        dstEndX > visibleWidth || dstEndY > visibleHeight ||
        (bytesPerLine & 3U) || bytesPerLine > 0x01000000ULL)
        return 0;
    srcOffset = (uint64_t)request->SourceY * request->SourcePitch +
                sourceXBytes;
    srcSpan = (uint64_t)(request->Height - 1U) * request->SourcePitch +
              bytesPerLine;
    if (srcOffset > allocatedBytes || srcSpan > allocatedBytes - srcOffset ||
        srcSpan > 0x01000000ULL)
        return 0;
    return 1;
}

/* Bounded array, validated in full before submitting any rectangle. */
/* IOCTL_NVX_WDDM_PRESENT: GPU copy of a linear GART buffer rectangle into the VRAM segment at DstOffset/DstPitch
 * (the Copy.Destination* fields are relative to that surface; VisWidth/VisHeight bound it). */
typedef struct NVX_WDDM_PRESENT {
    NVX_3D_PRESENT_COPY Copy;
    uint64_t DstOffset;
    uint32_t DstPitch;
    uint32_t VisWidth;
    uint32_t VisHeight;
    uint32_t Reserved;
} NVX_WDDM_PRESENT;

typedef struct NVX_3D_PRESENT_BATCH {
    uint32_t Size;
    uint32_t Version;
    uint32_t Count;
    uint32_t Reserved;
    NVX_3D_PRESENT_COPY Copies[NVX_3D_MAX_COPY_RECTS];
} NVX_3D_PRESENT_BATCH;

static inline int
Nvx3dValidatePresentBatch(const NVX_3D_PRESENT_BATCH *r,uint32_t inputBytes,
                          uint32_t allocatedBytes,uint32_t width,uint32_t height)
{
    uint32_t i;
    if(!r||inputBytes!=sizeof(*r)||r->Size!=sizeof(*r)||
       r->Version!=NVX_3D_ABI_VERSION||!r->Count||
       r->Count>NVX_3D_MAX_COPY_RECTS||r->Reserved) return 0;
    for(i=0;i<r->Count;i++)
        if(r->Copies[i].BufferId!=r->Copies[0].BufferId||
           r->Copies[i].ClientToken!=r->Copies[0].ClientToken||
           !Nvx3dValidatePresentCopy(&r->Copies[i],sizeof(r->Copies[i]),
                                     allocatedBytes,width,height)) return 0;
    return 1;
}

typedef struct NVX_3D_SUBMIT {
    uint32_t Size;
    uint32_t Version;
    uint32_t Operation;
    uint32_t Width;
    /* Fixed target height is 16 except DRAW_TRIANGLES, where Height is the
     * vertex count (3..36), and dynamic color-target operations. */
    uint32_t Height;
    /* CLEAR_SURFACE and draw operations use packed AARRGGBB color. */
    uint32_t Color;
    uint64_t BufferId;
    uint64_t FenceValue;
    /* DRAW_TRIANGLE input: low/high halves of VertexBufferId. Dynamic color
       draw: vertex count, VBO low/high, target tile mode, and optional depth
       buffer ID low/high for DRAW_COLOR_TARGET_DEPTH. */
    uint32_t Reserved[6];
    uint64_t ClientToken;
    uint64_t RequestToken;
} NVX_3D_SUBMIT;

typedef struct NVX_3D_WAIT_FENCE {
    uint32_t Size;
    uint32_t Version;
    uint64_t FenceValue;
    uint32_t TimeoutMs;
    uint32_t Status;
} NVX_3D_WAIT_FENCE;

/* NVK_EXEC: one GPFIFO entry per client pushbuffer segment. */
#define NVX_3D_NVK_MAX_ENTRIES      64U
/* GPFIFO entries carry a 40-bit VA and a 21-bit dword length. */
#define NVX_3D_NVK_VA_LIMIT         (1ULL<<40)
#define NVX_3D_NVK_MAX_ENTRY_BYTES  (((1U<<21)-1U)*4U)
#define NVX_3D_NVK_ENTRY_INCOMPLETE   0x00000001U /* next entry must follow in this exec */
#define NVX_3D_NVK_ENTRY_NO_PREFETCH  0x00000002U /* GP_ENTRY1_SYNC_WAIT */
#define NVX_3D_NVK_ENTRY_FLAGS_MASK   0x00000003U

typedef struct NVX_3D_NVK_EXEC_ENTRY {
    uint64_t GpuVa;
    uint32_t Bytes;
    uint32_t Flags;
} NVX_3D_NVK_EXEC_ENTRY;

/* Followed by Count NVX_3D_NVK_EXEC_ENTRY records (input only). */
typedef struct NVX_3D_NVK_EXEC {
    uint32_t Size;     /* sizeof(NVX_3D_NVK_EXEC), not including entries */
    uint32_t Version;
    uint64_t ClientToken;
    uint32_t Count;
    uint32_t Reserved;
} NVX_3D_NVK_EXEC;

typedef struct NVX_3D_NVK_EXEC_RESULT {
    uint32_t Size;
    uint32_t Version;
    uint64_t FenceValue;
    uint64_t CompletedFence;
} NVX_3D_NVK_EXEC_RESULT;

typedef struct NVX_3D_NVK_WAIT {
    uint32_t Size;
    uint32_t Version;
    uint64_t ClientToken;
    uint64_t FenceValue;
    uint32_t TimeoutMs;
    uint32_t Status;
} NVX_3D_NVK_WAIT;

/* IOCTL_NVX_3D_SHARED_COPY: GPU copy between two registered linear GART buffers, possibly of different processes. Both
 * ids and tokens must be presented; the WDDM UMD passes them to the other process in the shared allocation's private data. */
typedef struct NVX_3D_SHARED_COPY {
    uint32_t Size;
    uint32_t Version;
    uint64_t SrcBufferId;
    uint64_t SrcToken;
    uint64_t DstBufferId;
    uint64_t DstToken;
    uint32_t BytesPerLine; /* also both pitches: the surfaces are tightly packed */
    uint32_t Lines;
} NVX_3D_SHARED_COPY;

static inline int
Nvx3dValidateSharedCopy(const NVX_3D_SHARED_COPY *request)
{
    return request && request->Size==sizeof(*request) && request->Version==NVX_3D_ABI_VERSION &&
           request->SrcBufferId && request->SrcToken && request->DstBufferId && request->DstToken &&
           request->SrcBufferId!=request->DstBufferId && request->BytesPerLine && request->Lines &&
           !(request->BytesPerLine&3U) && request->BytesPerLine<=16384U*4U && request->Lines<=16384U &&
           (uint64_t)request->BytesPerLine*request->Lines<=0x04000000ULL;
}

typedef struct NVX_3D_IMPORT_RM {
    uint32_t Size;
    uint32_t Version;
    uint64_t ClientToken;
    uint32_t RmMemory;
    uint32_t Reserved;
    uint64_t Bytes;
    uint64_t GpuVa;    /* the client's VA of the memory (informational) */
    uint64_t BufferId; /* out */
} NVX_3D_IMPORT_RM;

static inline int
Nvx3dValidateImportRm(const NVX_3D_IMPORT_RM *request)
{
    return request && request->Size==sizeof(*request) &&
        request->Version==NVX_3D_ABI_VERSION && request->ClientToken &&
        request->RmMemory && !request->Reserved && request->Bytes &&
        !(request->Bytes&0xfffULL) && request->Bytes<=NVX_3D_MAX_BUFFER_BYTES &&
        !request->BufferId;
}

/* Readback returns one 64x16 tile as row-major AARRGGBB pixels. For dynamic
 * color targets Reserved[0:1] specify a tile-aligned x/y origin. */
typedef struct NVX_3D_READBACK {
    uint32_t Size;
    uint32_t Version;
    uint64_t BufferId;
    uint32_t Width;
    uint32_t Height;
    uint32_t Reserved[2];
} NVX_3D_READBACK;

/* First Nouveau/NVC0 packet bridge experiment. This accepts only the exact
 * 28-dword, single-layer, full-target color clear emitted by
 * nvc0_clear_render_target; the miniport validates it and rebuilds the
 * corresponding C797 operation itself. It is intentionally not a general
 * pushbuffer ABI. */
typedef struct NVX_3D_NVC0_CLEAR {
    uint32_t Size;
    uint32_t Version;
    uint32_t DwordCount;
    uint32_t Reserved;
    uint64_t BufferId;
    uint64_t FenceValue;
    uint32_t Dwords[NVX_3D_NVC0_CLEAR_DWORDS];
    uint64_t ClientToken;
} NVX_3D_NVC0_CLEAR;

static inline uint32_t
Nvx3dNvc0SeqHeader(uint32_t method, uint32_t count)
{
    return 0x20000000U | (count << 16) | (method >> 2);
}

static inline uint32_t
Nvx3dNvc0IncOnceHeader(uint32_t method, uint32_t count)
{
    return 0xa0000000U | (count << 16) | (method >> 2);
}

static inline uint32_t
Nvx3dNvc0NonIncHeader(uint32_t method, uint32_t count)
{
    return 0x60000000U | (count << 16) | (method >> 2);
}

static inline uint32_t
Nvx3dNvc0ImmediateHeader(uint32_t method, uint32_t value)
{
    return 0x80000000U | (value << 16) | (method >> 2);
}

/* Convert a positive IEEE-754 UNORM float in [0,1] to an 8-bit component,
 * round-to-nearest, using integer arithmetic suitable for the XP miniport. */
static inline uint32_t
Nvx3dNvc0Unorm8(uint32_t bits)
{
    uint32_t exponent=(bits>>23)&0xffU;
    uint64_t product;
    uint32_t shift;
    if(!exponent) return 0;
    if(exponent>=150U) return 255U;
    shift=150U-exponent;
    if(shift>32U) return 0;
    product=(uint64_t)((bits&0x7fffffU)|0x800000U)*255U;
    product+=(uint64_t)1U<<(shift-1U);
    product>>=shift;
    return product>255U?255U:(uint32_t)product;
}

static inline int
Nvx3dNvc0FloatIsUnorm(uint32_t bits)
{
    return !(bits&0x80000000U) && bits<=0x3f800000U;
}

static inline int
Nvx3dValidateNvc0Clear(const NVX_3D_NVC0_CLEAR *request,
                       uint32_t inputBytes, uint64_t expectedClientToken,
                       uint64_t expectedGpuVa,
                       uint32_t allocatedBytes, uint32_t width,
                       uint32_t height, uint32_t pitchBytes,
                       uint32_t tileMode, uint32_t *packedAarrggbb)
{
    const uint32_t *d;
    uint64_t packetGpuVa;
    NVX_3D_COLOR_SURFACE_LAYOUT layout;
    uint32_t color;
    if(!request || inputBytes!=sizeof(*request) ||
       request->Size!=sizeof(*request) ||
       request->Version!=NVX_3D_ABI_VERSION || request->Reserved ||
       request->FenceValue || !request->BufferId ||
       !expectedClientToken || request->ClientToken!=expectedClientToken ||
       request->DwordCount!=NVX_3D_NVC0_CLEAR_DWORDS ||
       !expectedGpuVa || (expectedGpuVa&0xffffULL) ||
       !Nvx3dComputeColorSurfaceLayout(width,height,&layout) ||
       layout.PitchBytes!=pitchBytes || layout.TileMode!=tileMode ||
       allocatedBytes<layout.Bytes) return 0;

    d=request->Dwords;
    if(d[0]!=Nvx3dNvc0SeqHeader(0x0d80U,4U) ||
       d[5]!=Nvx3dNvc0SeqHeader(0x0ff4U,2U) ||
       d[8]!=Nvx3dNvc0SeqHeader(0x0d6cU,2U) ||
       d[11]!=Nvx3dNvc0SeqHeader(0x10f8U,1U) || d[12]!=0x10U ||
       d[13]!=Nvx3dNvc0SeqHeader(0x121cU,1U) ||
       d[15]!=Nvx3dNvc0SeqHeader(0x0800U,9U) ||
       d[25]!=Nvx3dNvc0ImmediateHeader(0x15d0U,0U) ||
       d[26]!=Nvx3dNvc0NonIncHeader(0x19d0U,1U) || d[27]!=0x3cU)
        return 0;

    if(!Nvx3dNvc0FloatIsUnorm(d[1]) ||
       !Nvx3dNvc0FloatIsUnorm(d[2]) ||
       !Nvx3dNvc0FloatIsUnorm(d[3]) ||
       !Nvx3dNvc0FloatIsUnorm(d[4])) return 0;
    if((d[6]&0xffffU) || (d[6]>>16)!=width ||
       (d[7]&0xffffU) || (d[7]>>16)!=height || d[14]!=1U)
        return 0;
    if(d[9]!=(width<<16) || d[10]!=(height<<16))
        return 0;

    packetGpuVa=((uint64_t)d[16]<<32)|d[17];
    if(packetGpuVa!=expectedGpuVa || d[18]!=width || d[19]!=height ||
       d[20]!=0xcfU || d[21]!=(tileMode&0xffffU) || d[22]!=1U ||
       d[23]!=allocatedBytes/4U || d[24]!=0U)
        return 0;

    color=(Nvx3dNvc0Unorm8(d[4])<<24)|
          (Nvx3dNvc0Unorm8(d[1])<<16)|
          (Nvx3dNvc0Unorm8(d[2])<<8)|
           Nvx3dNvc0Unorm8(d[3]);
    if(packedAarrggbb) *packedAarrggbb=color;
    return 1;
}

static inline int
Nvx3dValidateReadback(const NVX_3D_READBACK *request, uint32_t outputBytes,
                      uint32_t allocatedBytes)
{
    return request && request->Size==sizeof(*request) &&
        request->Version==NVX_3D_ABI_VERSION && request->BufferId &&
        request->Width==NVX_3D_TRIANGLE_WIDTH &&
        request->Height==NVX_3D_TRIANGLE_HEIGHT &&
        outputBytes>=NVX_3D_READBACK_BYTES &&
        allocatedBytes>=NVX_3D_TRIANGLE_TARGET_BYTES &&
        !(request->Reserved[0]&63U) && !(request->Reserved[1]&15U) &&
        request->Reserved[0]<NVX_3D_MAX_SURFACE_DIMENSION &&
        request->Reserved[1]<NVX_3D_MAX_SURFACE_DIMENSION;
}

static inline void
Nvx3dBuildCaps(NVX_3D_QUERY_CAPS *caps, uint32_t graphicsClass,
               int channelReady,
               int commandVerified, int channelFaulted, int mmuFaulted,
               int dataWriteVerified, int clearVerified,
               int userAllocReady, int submitReady)
{
    uint32_t i;
    if(!caps) return;
    for(i=0;i<sizeof(*caps);i++) ((uint8_t *)caps)[i]=0;
    caps->Size=(uint32_t)sizeof(*caps);
    caps->Version=NVX_3D_ABI_VERSION;
    caps->GraphicsClass=channelReady?graphicsClass:0U;
    caps->MaxPushDwords=NVX_3D_MAX_PUSH_DWORDS;
    caps->PageBytes=NVX_3D_PAGE_BYTES;
    caps->MaxBufferBytes=NVX_3D_MAX_BUFFER_BYTES;
    if(!channelReady || !commandVerified || channelFaulted || mmuFaulted) return;
    caps->Features=NVX_3D_FEATURE_GR_CHANNEL;
    if(dataWriteVerified) caps->Features|=NVX_3D_FEATURE_I2M_VERIFIED;
    if(clearVerified) caps->Features|=NVX_3D_FEATURE_CLEAR_VERIFIED;
    if(userAllocReady) caps->Features|=NVX_3D_FEATURE_USER_ALLOC|
        NVX_3D_FEATURE_UPLOAD;
    if(userAllocReady&&dataWriteVerified)
        caps->Features|=NVX_3D_FEATURE_DOWNLOAD;
    if(submitReady)
        caps->Features|=NVX_3D_FEATURE_FIXED_PROFILE_SUBMIT;
}

/* Capabilities backed by the per-process OpenRM RMAPI path alone. Keep this
 * separate from GSP channel/copy readiness so dormant legacy state cannot
 * accidentally select or advertise the handwritten backend. */
static inline void
Nvx3dBuildOpenRmCaps(NVX_3D_QUERY_CAPS *caps)
{
    uint32_t i;
    if(!caps) return;
    for(i=0;i<sizeof(*caps);i++) ((uint8_t *)caps)[i]=0;
    caps->Size=(uint32_t)sizeof(*caps);
    caps->Version=NVX_3D_ABI_VERSION;
    caps->MaxPushDwords=NVX_3D_MAX_PUSH_DWORDS;
    caps->PageBytes=NVX_3D_PAGE_BYTES;
    caps->MaxBufferBytes=NVX_3D_MAX_BUFFER_BYTES;
    caps->Features=NVX_3D_FEATURE_OPENRM_CLIENT|
                   NVX_3D_FEATURE_USER_ALLOC|
                   NVX_3D_FEATURE_DIRECT_MAP|
                   NVX_3D_FEATURE_NVC0_BATCH_SUBMIT|
                   NVX_3D_FEATURE_NVK_EXEC;
}

static inline int
Nvx3dQueryCaps(void *output, uint32_t outputBytes, uint32_t graphicsClass,
               int channelReady,
               int commandVerified, int channelFaulted, int mmuFaulted,
               int dataWriteVerified, int clearVerified,
               int userAllocReady, int submitReady)
{
    if(!output || outputBytes<sizeof(NVX_3D_QUERY_CAPS)) return 0;
    Nvx3dBuildCaps((NVX_3D_QUERY_CAPS *)output,graphicsClass,channelReady,commandVerified,
                   channelFaulted,mmuFaulted,dataWriteVerified,clearVerified,
                   userAllocReady,submitReady);
    return 1;
}

static inline int
Nvx3dValidateSubmit(const NVX_3D_SUBMIT *request, uint32_t inputBytes,
                    uint32_t allocatedBytes)
{
    uint32_t i;
    uint64_t vertexBufferId,depthBufferId;
    NVX_3D_COLOR_SURFACE_LAYOUT colorLayout;
    int validOperation;
    if(!request || inputBytes!=sizeof(*request) || request->Size!=sizeof(*request) ||
       request->Version!=NVX_3D_ABI_VERSION ||
       request->BufferId==0 || !request->RequestToken ||
       request->FenceValue || allocatedBytes<4096) return 0;
    validOperation=request->Operation==NVX_3D_SUBMIT_CLEAR_SURFACE ||
        request->Operation==NVX_3D_SUBMIT_TEST_TRIANGLE ||
        request->Operation==NVX_3D_SUBMIT_DRAW_TRIANGLE ||
        request->Operation==NVX_3D_SUBMIT_DRAW_TRIANGLE_PRESERVE ||
        request->Operation==NVX_3D_SUBMIT_CLEAR_DEPTH ||
        request->Operation==NVX_3D_SUBMIT_DRAW_TRIANGLE_DEPTH ||
        request->Operation==NVX_3D_SUBMIT_DRAW_TRIANGLES;
    if(!validOperation &&
       request->Operation!=NVX_3D_SUBMIT_CLEAR_COLOR_TARGET &&
       request->Operation!=NVX_3D_SUBMIT_DRAW_COLOR_TARGET &&
       request->Operation!=NVX_3D_SUBMIT_VERIFY_COLOR_TARGET_DRAW &&
       request->Operation!=NVX_3D_SUBMIT_DRAW_COLOR_TARGET_DEPTH &&
       request->Operation!=NVX_3D_SUBMIT_DRAW_COLOR_TARGET_DEPTH_ATTACH &&
       request->Operation!=NVX_3D_SUBMIT_DRAW_COLOR_TARGET_DEPTH_TEST_ONLY &&
       request->Operation!=NVX_3D_SUBMIT_CLEAR_COLOR_TARGET_DEPTH) return 0;
    if(request->Operation==NVX_3D_SUBMIT_CLEAR_COLOR_TARGET_DEPTH) {
        if(!request->Width||!request->Height||
           request->Width>NVX_3D_MAX_SURFACE_DIMENSION||
           request->Height>NVX_3D_MAX_SURFACE_DIMENSION) return 0;
        for(i=0;i<6;i++) if(request->Reserved[i]) return 0;
        return 1;
    }
    if(request->Operation==NVX_3D_SUBMIT_CLEAR_COLOR_TARGET) {
        if(!request->Width || !request->Height ||
           request->Width>NVX_3D_MAX_SURFACE_DIMENSION ||
           request->Height>NVX_3D_MAX_SURFACE_DIMENSION ||
           request->Reserved[0] || request->Reserved[1]) return 0;
        return 1;
    }
    if(request->Operation==NVX_3D_SUBMIT_DRAW_COLOR_TARGET ||
       request->Operation==NVX_3D_SUBMIT_VERIFY_COLOR_TARGET_DRAW ||
       request->Operation==NVX_3D_SUBMIT_DRAW_COLOR_TARGET_DEPTH ||
       request->Operation==NVX_3D_SUBMIT_DRAW_COLOR_TARGET_DEPTH_ATTACH ||
       request->Operation==NVX_3D_SUBMIT_DRAW_COLOR_TARGET_DEPTH_TEST_ONLY) {
        if(!Nvx3dComputeColorSurfaceLayout(request->Width,request->Height,
                                           &colorLayout) ||
           allocatedBytes<colorLayout.Bytes ||
           request->Height>NVX_3D_MAX_SURFACE_DIMENSION ||
           request->Reserved[0]<3U ||
           request->Reserved[0]>NVX_3D_MAX_BATCH_VERTICES ||
           request->Reserved[0]%3U ||
           request->Reserved[3]!=colorLayout.TileMode ||
           (!request->Reserved[1]&&!request->Reserved[2]) ||
           ((((uint64_t)request->Reserved[2]<<32)|request->Reserved[1])==
             request->BufferId))
            return 0;
        if(Nvx3dIsDynamicDepthDraw(request->Operation)) {
            depthBufferId=((uint64_t)request->Reserved[5]<<32)|
                          request->Reserved[4];
            if(!depthBufferId || depthBufferId==request->BufferId ||
               depthBufferId==(((uint64_t)request->Reserved[2]<<32)|
                                request->Reserved[1])) return 0;
        } else if(request->Reserved[4]||request->Reserved[5]) return 0;
        return 1;
    }
    if(request->Width!=64) return 0;
    if(request->Operation==NVX_3D_SUBMIT_DRAW_TRIANGLES) {
        if(request->Height<3U || request->Height>NVX_3D_MAX_BATCH_VERTICES ||
           request->Height%3U) return 0;
    } else if(request->Height!=16U) return 0;
    if(request->Color &&
       request->Operation!=NVX_3D_SUBMIT_CLEAR_SURFACE &&
       request->Operation!=NVX_3D_SUBMIT_DRAW_TRIANGLE &&
       request->Operation!=NVX_3D_SUBMIT_DRAW_TRIANGLE_PRESERVE &&
       request->Operation!=NVX_3D_SUBMIT_DRAW_TRIANGLE_DEPTH &&
       request->Operation!=NVX_3D_SUBMIT_DRAW_TRIANGLES) return 0;
    if((request->Operation==NVX_3D_SUBMIT_TEST_TRIANGLE ||
        request->Operation==NVX_3D_SUBMIT_DRAW_TRIANGLE ||
        request->Operation==NVX_3D_SUBMIT_DRAW_TRIANGLE_PRESERVE ||
        request->Operation==NVX_3D_SUBMIT_DRAW_TRIANGLE_DEPTH ||
        request->Operation==NVX_3D_SUBMIT_DRAW_TRIANGLES) &&
       allocatedBytes<NVX_3D_TRIANGLE_TARGET_BYTES) return 0;
    if((request->Operation==NVX_3D_SUBMIT_CLEAR_DEPTH ||
        request->Operation==NVX_3D_SUBMIT_DRAW_TRIANGLE_DEPTH) &&
       allocatedBytes<NVX_3D_DEPTH_TARGET_TOTAL_BYTES) return 0;
    vertexBufferId=((uint64_t)request->Reserved[1]<<32)|request->Reserved[0];
    if(request->Operation==NVX_3D_SUBMIT_DRAW_TRIANGLE ||
       request->Operation==NVX_3D_SUBMIT_DRAW_TRIANGLE_PRESERVE ||
       request->Operation==NVX_3D_SUBMIT_DRAW_TRIANGLE_DEPTH ||
       request->Operation==NVX_3D_SUBMIT_DRAW_TRIANGLES) {
        if(!vertexBufferId||vertexBufferId==request->BufferId) return 0;
    } else {
        for(i=0;i<sizeof(request->Reserved)/sizeof(request->Reserved[0]);i++)
            if(request->Reserved[i]) return 0;
        if(request->Operation==NVX_3D_SUBMIT_TEST_TRIANGLE&&request->Color)
            return 0;
    }
    return 1;
}

static inline uint64_t
Nvx3dSubmitVertexBufferId(const NVX_3D_SUBMIT *request)
{
    if(request&&(request->Operation==NVX_3D_SUBMIT_DRAW_COLOR_TARGET ||
                 request->Operation==NVX_3D_SUBMIT_VERIFY_COLOR_TARGET_DRAW ||
                 request->Operation==NVX_3D_SUBMIT_DRAW_COLOR_TARGET_DEPTH ||
                 request->Operation==NVX_3D_SUBMIT_DRAW_COLOR_TARGET_DEPTH_ATTACH ||
                 request->Operation==NVX_3D_SUBMIT_DRAW_COLOR_TARGET_DEPTH_TEST_ONLY))
        return ((uint64_t)request->Reserved[2]<<32)|request->Reserved[1];
    return request?(((uint64_t)request->Reserved[1]<<32)|
                    request->Reserved[0]):0;
}

static inline uint32_t
Nvx3dRequiredSubmitBytes(uint32_t operation)
{
    if(operation==NVX_3D_SUBMIT_CLEAR_DEPTH ||
       operation==NVX_3D_SUBMIT_DRAW_TRIANGLE_DEPTH)
        return NVX_3D_DEPTH_TARGET_TOTAL_BYTES;
    if(operation==NVX_3D_SUBMIT_TEST_TRIANGLE ||
       operation==NVX_3D_SUBMIT_DRAW_TRIANGLE ||
       operation==NVX_3D_SUBMIT_DRAW_TRIANGLE_PRESERVE ||
       operation==NVX_3D_SUBMIT_DRAW_TRIANGLES)
        return NVX_3D_TRIANGLE_TARGET_BYTES;
    return 4096U;
}

typedef struct NVX_3D_MAP_BUFFER {
    uint32_t Size;
    uint32_t Version;
    uint64_t BufferId;
    uint64_t ClientToken;
    uint64_t UserVirtualAddress;
} NVX_3D_MAP_BUFFER;

static inline int
Nvx3dValidateMap(const NVX_3D_MAP_BUFFER *request)
{
    return request && request->Size==sizeof(*request) &&
        request->Version==NVX_3D_ABI_VERSION && request->BufferId &&
        request->ClientToken;
}

static inline int
Nvx3dValidateFree(const NVX_3D_FREE_BUFFER *request)
{
    return request && request->Size==sizeof(*request) &&
        request->Version==NVX_3D_ABI_VERSION && request->BufferId &&
        request->ClientToken;
}

static inline int
Nvx3dValidateUpload(const NVX_3D_UPLOAD_BUFFER *request,
                    uint32_t inputBytes, uint32_t allocatedBytes)
{
    uint32_t i;
    if(!request || inputBytes<sizeof(*request) ||
       request->Size!=sizeof(*request) ||
       request->Version!=NVX_3D_ABI_VERSION || !request->BufferId ||
       !request->ClientToken ||
       !request->Bytes || request->Bytes>NVX_3D_MAX_UPLOAD_BYTES ||
       (request->Offset&3U) || (request->Bytes&3U) ||
       inputBytes!=sizeof(*request)+request->Bytes ||
       request->Offset>allocatedBytes ||
       request->Bytes>allocatedBytes-request->Offset) return 0;
    for(i=0;i<sizeof(request->Reserved)/sizeof(request->Reserved[0]);i++)
        if(request->Reserved[i]) return 0;
    return 1;
}

static inline int
Nvx3dValidateDownload(const NVX_3D_DOWNLOAD_BUFFER *request,
                      uint32_t inputBytes, uint32_t outputBytes,
                      uint32_t allocatedBytes)
{
    uint32_t i;
    if(!request || inputBytes!=sizeof(*request) ||
       request->Size!=sizeof(*request) ||
       request->Version!=NVX_3D_ABI_VERSION || !request->BufferId ||
       !request->ClientToken ||
       !request->Bytes || request->Bytes>NVX_3D_MAX_DOWNLOAD_BYTES ||
       (request->Offset&3U) || (request->Bytes&3U) ||
       outputBytes<request->Bytes || request->Offset>allocatedBytes ||
       request->Bytes>allocatedBytes-request->Offset) return 0;
    for(i=0;i<sizeof(request->Reserved)/sizeof(request->Reserved[0]);i++)
        if(request->Reserved[i]) return 0;
    return 1;
}

static inline int
Nvx3dValidateAlloc(const NVX_3D_ALLOC_BUFFER *request)
{
    NVX_3D_COLOR_SURFACE_LAYOUT layout;
    NVX_3D_DEPTH_SURFACE_LAYOUT depthLayout;
    if(!request || request->Size!=sizeof(*request) ||
       request->Version!=NVX_3D_ABI_VERSION || request->Usage>127U ||
       ((request->Usage&NVX_3D_USAGE_GART_BUFFER) &&
        ((request->Usage&~NVX_3D_USAGE_GART_BUFFER) ||
         request->MemoryKind || request->TileMode)) ||
       ((request->Usage&NVX_3D_USAGE_DEPTH_S8Z24) &&
        !(request->Usage&NVX_3D_USAGE_DEPTH_TARGET)) ||
       ((request->Usage&NVX_3D_USAGE_DEPTH_METHOD_S8Z24) &&
        !(request->Usage&NVX_3D_USAGE_DEPTH_S8Z24)) ||
       ((request->Usage&NVX_3D_USAGE_DEPTH_ZF32) &&
        !(request->Usage&NVX_3D_USAGE_DEPTH_TARGET)) ||
       ((request->Usage&NVX_3D_USAGE_DEPTH_ZF32) &&
        (request->Usage&(NVX_3D_USAGE_DEPTH_S8Z24|
                         NVX_3D_USAGE_DEPTH_METHOD_S8Z24))) ||
       ((request->Usage&NVX_3D_USAGE_COLOR_TARGET) &&
        (request->Usage&NVX_3D_USAGE_DEPTH_TARGET)) ||
       (request->Alignment &&
        (request->Alignment<NVX_3D_PAGE_BYTES ||
         request->Alignment>0x00200000U ||
         (request->Alignment&(request->Alignment-1U)))) ||
       request->MemoryKind>0xffU ||
       !request->Bytes || request->Bytes>NVX_3D_MAX_BUFFER_BYTES ||
       (request->Bytes&(NVX_3D_PAGE_BYTES-1U)) ||
       request->BufferId || request->GpuVa)
        return 0;

    if(request->Usage&NVX_3D_USAGE_COLOR_TARGET) {
        if(!Nvx3dComputeColorSurfaceLayout(request->Width,request->Height,
                                           &layout) ||
           request->Bytes!=layout.Bytes ||
           request->PitchBytes!=layout.PitchBytes ||
           request->TileMode!=layout.TileMode)
            return 0;
    } else if(request->Usage&NVX_3D_USAGE_DEPTH_TARGET) {
        if(request->Width||request->Height||request->PitchBytes||
           request->TileMode) {
            if(!Nvx3dComputeDepthSurfaceLayout(request->Width,
                    request->Height,&depthLayout) ||
               request->PitchBytes!=depthLayout.PitchBytes ||
               request->TileMode ||
               request->Bytes!=NVX_3D_DEPTH_TARGET_OFFSET+depthLayout.Bytes)
                return 0;
        } else if(request->Bytes!=NVX_3D_DEPTH_TARGET_TOTAL_BYTES) {
            return 0;
        }
    } else if(request->Width || request->Height || request->PitchBytes ||
              request->TileMode>0x70U) {
        return 0;
    }

    return 1;
}

static inline int
Nvx3dValidateWait(const NVX_3D_WAIT_FENCE *request)
{
    return request && request->Size==sizeof(*request) &&
        request->Version==NVX_3D_ABI_VERSION && request->FenceValue &&
        request->TimeoutMs<=30000U && request->Status==0;
}

/* Shared framing/range policy for NVK_EXEC (miniport and host tests). The
 * kernel cannot walk the client's GPU page tables, so the guarantees are:
 * bounded count, 4-byte alignment, a VA that fits the 40-bit GPFIFO field and
 * never carries the PRIV bit, and a length that fits the 21-bit field. The
 * channel belongs to one RM client whose VA space is private to it. */
static inline int
Nvx3dNvkExecRequiredBytes(const NVX_3D_NVK_EXEC *header, uint32_t *bytes)
{
    if(!header||!bytes||header->Size!=sizeof(*header)||
       header->Version!=NVX_3D_ABI_VERSION||!header->ClientToken||
       header->Reserved||!header->Count||
       header->Count>NVX_3D_NVK_MAX_ENTRIES) return 0;
    *bytes=(uint32_t)sizeof(*header)+
           header->Count*(uint32_t)sizeof(NVX_3D_NVK_EXEC_ENTRY);
    return 1;
}

static inline int
Nvx3dValidateNvkExecEntries(const NVX_3D_NVK_EXEC_ENTRY *entries,
                            uint32_t count)
{
    uint32_t i;
    if(!entries||!count||count>NVX_3D_NVK_MAX_ENTRIES) return 0;
    for(i=0;i<count;i++) {
        const NVX_3D_NVK_EXEC_ENTRY *e=&entries[i];
        if(!e->GpuVa||(e->GpuVa&3ULL)||e->GpuVa>=NVX_3D_NVK_VA_LIMIT||
           !e->Bytes||(e->Bytes&3U)||e->Bytes>NVX_3D_NVK_MAX_ENTRY_BYTES||
           e->GpuVa+e->Bytes>NVX_3D_NVK_VA_LIMIT||
           (e->Flags&~NVX_3D_NVK_ENTRY_FLAGS_MASK)) return 0;
        /* An incomplete push needs a successor inside the same exec. */
        if((e->Flags&NVX_3D_NVK_ENTRY_INCOMPLETE)&&i+1U==count) return 0;
    }
    return 1;
}

/* GPFIFO entry encoding (NVC56F_GP_ENTRY0/1): GET[31:2], GET_HI[7:0],
 * LEVEL=MAIN, LENGTH[30:10] in dwords, SYNC[31]. PRIV is never set. */
static inline uint64_t
Nvx3dNvkGpEntry(uint64_t va, uint32_t dwords, int syncWait)
{
    return (va&0xfffffffcULL)|(((va>>32)&0xffULL)<<32)|
           ((uint64_t)dwords<<42)|(syncWait?(1ULL<<63):0ULL);
}

static inline int
Nvx3dValidateNvkWait(const NVX_3D_NVK_WAIT *request)
{
    return request && request->Size==sizeof(*request) &&
        request->Version==NVX_3D_ABI_VERSION && request->ClientToken &&
        request->FenceValue && request->TimeoutMs<=30000U &&
        request->Status==0;
}

/* Shared request framing policy used by the miniport and host tests. */
static inline uint32_t
Nvx3dDispatch(uint32_t operation, const void *input, uint32_t inputBytes,
              void *output, uint32_t outputBytes, uint32_t *information,
              int channelReady, int commandVerified, int channelFaulted,
              int mmuFaulted, int dataWriteVerified, int clearVerified)
{
    if(information) *information=0;
    switch(operation) {
    case NVX_3D_OP_QUERY_CAPS:
        if(!Nvx3dQueryCaps(output,outputBytes,0,channelReady,commandVerified,
            channelFaulted,mmuFaulted,dataWriteVerified,clearVerified,0,0))
            return NVX_3D_STATUS_BUFFER_TOO_SMALL;
        if(information) *information=(uint32_t)sizeof(NVX_3D_QUERY_CAPS);
        return NVX_3D_STATUS_SUCCESS;
    case NVX_3D_OP_ALLOC:
        if(inputBytes!=sizeof(NVX_3D_ALLOC_BUFFER) ||
           !Nvx3dValidateAlloc((const NVX_3D_ALLOC_BUFFER *)input))
            return NVX_3D_STATUS_INVALID_PARAMETER;
        return NVX_3D_STATUS_SUCCESS;
    case NVX_3D_OP_SUBMIT:
        if(!Nvx3dValidateSubmit((const NVX_3D_SUBMIT *)input,inputBytes,
             input&&inputBytes==sizeof(NVX_3D_SUBMIT)?
                 Nvx3dRequiredSubmitBytes(
                    ((const NVX_3D_SUBMIT *)input)->Operation):4096))
            return NVX_3D_STATUS_INVALID_PARAMETER;
        return NVX_3D_STATUS_SUCCESS;
    case NVX_3D_OP_WAIT:
        if(inputBytes!=sizeof(NVX_3D_WAIT_FENCE) ||
           !Nvx3dValidateWait((const NVX_3D_WAIT_FENCE *)input))
            return NVX_3D_STATUS_INVALID_PARAMETER;
        return NVX_3D_STATUS_SUCCESS;
    case NVX_3D_OP_FREE:
        if(inputBytes!=sizeof(NVX_3D_FREE_BUFFER) ||
           !Nvx3dValidateFree((const NVX_3D_FREE_BUFFER *)input))
            return NVX_3D_STATUS_INVALID_PARAMETER;
        return NVX_3D_STATUS_SUCCESS;
    case NVX_3D_OP_READBACK:
        if(!output || inputBytes!=sizeof(NVX_3D_READBACK) ||
           !Nvx3dValidateReadback((const NVX_3D_READBACK *)input,
                                  outputBytes,NVX_3D_TRIANGLE_TARGET_BYTES))
            return NVX_3D_STATUS_INVALID_PARAMETER;
        if(information) *information=NVX_3D_READBACK_BYTES;
        return NVX_3D_STATUS_SUCCESS;
    case NVX_3D_OP_DOWNLOAD:
        if(!output || inputBytes!=sizeof(NVX_3D_DOWNLOAD_BUFFER) ||
           !Nvx3dValidateDownload((const NVX_3D_DOWNLOAD_BUFFER *)input,
                                  inputBytes,outputBytes,
                                  NVX_3D_MAX_BUFFER_BYTES))
            return NVX_3D_STATUS_INVALID_PARAMETER;
        if(information)
            *information=((const NVX_3D_DOWNLOAD_BUFFER *)input)->Bytes;
        return NVX_3D_STATUS_SUCCESS;
    default:
        return NVX_3D_STATUS_INVALID_PARAMETER;
    }
}

#endif
