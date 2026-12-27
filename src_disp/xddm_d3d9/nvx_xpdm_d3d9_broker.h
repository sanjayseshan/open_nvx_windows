/*
 * XPDM D3D9 HAL <-> user-mode Mesa broker wire format.
 *
 * This ABI is deliberately separate from the OpenGL ICD escape ABI and from
 * the WDDM UMD ABI. It contains no pointers: every payload must be copied into
 * the broker-owned queue before a kernel D3DHAL callback returns or waits.
 */
#ifndef NVX_XPDM_D3D9_BROKER_H
#define NVX_XPDM_D3D9_BROKER_H

#include <stdint.h>
#include <stddef.h>

#define NVX_XPDM_D3D9_BROKER_MAGIC 0x3944584eU /* "NXD9" */
#define NVX_XPDM_D3D9_BROKER_VERSION 3U
#define NVX_XPDM_D3D9_BROKER_SLOT_COUNT 8U
#define NVX_XPDM_D3D9_BROKER_PAYLOAD_BYTES 65536U
#define NVX_XPDM_D3D9_BROKER_MAX_TRIANGLES 3000U
#define NVX_XPDM_D3D9_BROKER_IOCTL_VERSION 2U
#define NVX_XPDM_D3D9_BROKER_IOCTL_SUBMIT_MAX_BYTES \
    (NVX_XPDM_D3D9_BROKER_PAYLOAD_BYTES + 48U)

/* DrvEscape entry points used by the separately running Nine worker. */
#define NVX_ESCAPE_XPDM_D3D9_BROKER_OPEN     0x8015U
#define NVX_ESCAPE_XPDM_D3D9_BROKER_CLOSE    0x8016U
#define NVX_ESCAPE_XPDM_D3D9_BROKER_REGISTER 0x8017U
#define NVX_ESCAPE_XPDM_D3D9_BROKER_SUBMIT   0x8018U
#define NVX_ESCAPE_XPDM_D3D9_BROKER_SIGNAL   0x8019U
#define NVX_ESCAPE_XPDM_D3D9_BROKER_ACK      0x801aU

#define NVX_XPDM_D3D9_OP_CREATE_CONTEXT 1U
#define NVX_XPDM_D3D9_OP_DESTROY_CONTEXT 2U
#define NVX_XPDM_D3D9_OP_SET_TARGET 3U
#define NVX_XPDM_D3D9_OP_DP2 4U
#define NVX_XPDM_D3D9_OP_FLUSH 5U
#define NVX_XPDM_D3D9_OP_CLEAR 6U
#define NVX_XPDM_D3D9_OP_READBACK 7U
#define NVX_XPDM_D3D9_OP_SET_RENDER_STATE 8U
#define NVX_XPDM_D3D9_OP_SET_TEXTURE_STAGE_STATE 9U
#define NVX_XPDM_D3D9_OP_SET_VIEWPORT 10U
#define NVX_XPDM_D3D9_OP_UNBIND_TEXTURE 11U
#define NVX_XPDM_D3D9_OP_UPLOAD_TEXTURE 12U
#define NVX_XPDM_D3D9_OP_BIND_TEXTURE 13U
#define NVX_XPDM_D3D9_OP_DESTROY_TEXTURE 14U
#define NVX_XPDM_D3D9_OP_VALIDATE_DEVICE 15U
#define NVX_XPDM_D3D9_OP_SET_TRANSFORM 16U
#define NVX_XPDM_D3D9_OP_SET_MATERIAL 17U
#define NVX_XPDM_D3D9_OP_SET_LIGHT 18U
#define NVX_XPDM_D3D9_OP_MULTIPLY_TRANSFORM 19U
#define NVX_XPDM_D3D9_OP_SET_CLIP_PLANE 20U
#define NVX_XPDM_D3D9_OP_SET_DEPTH_RANGE 21U
#define NVX_XPDM_D3D9_OP_SET_SCISSOR_RECT 22U

#define NVX_XPDM_D3D9_STATUS_PENDING 0U
#define NVX_XPDM_D3D9_STATUS_OK 1U
#define NVX_XPDM_D3D9_STATUS_INVALID 2U
#define NVX_XPDM_D3D9_STATUS_UNSUPPORTED 3U
#define NVX_XPDM_D3D9_STATUS_DEVICE_LOST 4U
#define NVX_XPDM_D3D9_STATUS_CANCELLED 5U

/* One command slot is published by the producer only after all fields and
 * payload bytes are written. Consumer acknowledges completion by storing the
 * matching Sequence and Status in the response fields. Sequence zero is
 * invalid; unsigned sequence wrap is handled by equality, not ordering. */
typedef struct NVX_XPDM_D3D9_BROKER_SLOT {
    uint32_t Sequence;
    uint32_t ProcessId;
    uint32_t ContextId;
    uint32_t Operation;
    uint32_t PayloadBytes;
    uint32_t TargetToken;
    uint32_t Width;
    uint32_t Height;
    uint32_t PitchBytes;
    uint32_t Format;
    uint32_t Flags;
    uint32_t Reserved;
    uint32_t CompletionSequence;
    uint32_t Status;
    uint32_t ResultBytes;
    uint32_t ErrorOffset;
    uint8_t Payload[NVX_XPDM_D3D9_BROKER_PAYLOAD_BYTES];
} NVX_XPDM_D3D9_BROKER_SLOT;

/* Shared section header. Producer publishes initialized slots, Claimed marks
 * requests copied by the worker, and Consumer advances only after the HAL
 * callback has copied the completion result. Thus a completed slot cannot be
 * reused before its waiter has observed the result. The first implementation
 * serializes HAL callbacks and permits one outstanding request. */
typedef struct NVX_XPDM_D3D9_BROKER_SHARED {
    uint32_t Magic;
    uint32_t Version;
    uint32_t HeaderBytes;
    uint32_t SlotBytes;
    uint32_t SlotCount;
    uint32_t Producer;
    uint32_t Claimed;
    uint32_t Consumer;
    uint32_t Shutdown;
    uint32_t OwnerProcessId;
    uint32_t Reserved[7];
    NVX_XPDM_D3D9_BROKER_SLOT Slots[NVX_XPDM_D3D9_BROKER_SLOT_COUNT];
} NVX_XPDM_D3D9_BROKER_SHARED;

/* METHOD_BUFFERED control envelope for the XP worker's queue mapping. The
 * returned address is valid only in the process that opened the NVX 3D client
 * session. Kernel callers keep the separate kernel alias in the session. */
typedef struct NVX_XPDM_D3D9_BROKER_OPEN {
    uint32_t Size;
    uint32_t Version;
    uint64_t ClientToken;
    uint64_t UserAddress;
    uint32_t SharedBytes;
    uint32_t Reserved[3];
} NVX_XPDM_D3D9_BROKER_OPEN;

typedef struct NVX_XPDM_D3D9_BROKER_CLOSE {
    uint32_t Size;
    uint32_t Version;
    uint64_t ClientToken;
    uint32_t Reserved[2];
} NVX_XPDM_D3D9_BROKER_CLOSE;

/* The worker registers the queue it opened. Only one worker queue may be
 * registered per adapter; the miniport binds this token to the caller PID. */
typedef struct NVX_XPDM_D3D9_BROKER_REGISTER {
    uint32_t Size;
    uint32_t Version;
    uint64_t ClientToken;
    uint32_t Flags;
    uint32_t Reserved;
} NVX_XPDM_D3D9_BROKER_REGISTER;

/* METHOD_BUFFERED enqueue envelope. Payload bytes immediately follow this
 * fixed header and are copied by the miniport before it returns. */
typedef struct NVX_XPDM_D3D9_BROKER_SUBMIT {
    uint32_t Size;
    uint32_t Version;
    uint32_t Operation;
    uint32_t ContextId;
    uint32_t TargetToken;
    uint32_t Width;
    uint32_t Height;
    uint32_t PitchBytes;
    uint32_t Format;
    uint32_t Flags;
    uint32_t PayloadBytes;
    uint32_t Reserved;
} NVX_XPDM_D3D9_BROKER_SUBMIT;

/* Sent by the registered worker after publishing CompletionSequence/Status
 * in the shared queue. DrvEscape signals the kernel DDI event; it does not
 * consume or acknowledge the slot. */
typedef struct NVX_XPDM_D3D9_BROKER_SIGNAL {
    uint32_t Size;
    uint32_t Version;
    uint32_t Sequence;
    uint32_t Reserved;
} NVX_XPDM_D3D9_BROKER_SIGNAL;

typedef struct NVX_XPDM_D3D9_BROKER_SUBMIT_RESULT {
    uint32_t Size;
    uint32_t Version;
    uint32_t Sequence;
    uint32_t Reserved;
} NVX_XPDM_D3D9_BROKER_SUBMIT_RESULT;

typedef struct NVX_XPDM_D3D9_BROKER_ACK {
    uint32_t Size;
    uint32_t Version;
    uint32_t Sequence;
    uint32_t Reserved;
} NVX_XPDM_D3D9_BROKER_ACK;

typedef struct NVX_XPDM_D3D9_BROKER_ACK_RESULT {
    uint32_t Size;
    uint32_t Version;
    uint32_t Sequence;
    uint32_t Status;
    uint32_t ResultBytes;
    uint32_t ErrorOffset;
} NVX_XPDM_D3D9_BROKER_ACK_RESULT;

/* ACK output is this fixed header followed by ResultBytes from the completed
 * slot payload. The miniport consumes the slot only when the whole result
 * fits in the caller's buffered IOCTL output. */

typedef struct NVX_XPDM_D3D9_BROKER_CREATE_CONTEXT {
    uint32_t Width;
    uint32_t Height;
    uint32_t Format;
    uint32_t TargetToken;
    uint32_t EnableDepth;
} NVX_XPDM_D3D9_BROKER_CREATE_CONTEXT;

typedef struct NVX_XPDM_D3D9_BROKER_SET_TARGET {
    uint32_t TargetToken;
    uint32_t Width;
    uint32_t Height;
    uint32_t PitchBytes;
    uint32_t Format;
    uint32_t Reserved[3];
} NVX_XPDM_D3D9_BROKER_SET_TARGET;

typedef struct NVX_XPDM_D3D9_BROKER_CLEAR {
    uint32_t Flags;
    uint32_t Color;
    uint32_t DepthBits;
    uint32_t Stencil;
    uint32_t RectCount;
} NVX_XPDM_D3D9_BROKER_CLEAR;

typedef struct NVX_XPDM_D3D9_BROKER_RECT {
    int32_t Left;
    int32_t Top;
    int32_t Right;
    int32_t Bottom;
} NVX_XPDM_D3D9_BROKER_RECT;

typedef struct NVX_XPDM_D3D9_BROKER_READBACK {
    uint32_t Offset;
    uint32_t Bytes;
} NVX_XPDM_D3D9_BROKER_READBACK;

typedef struct NVX_XPDM_D3D9_BROKER_RENDER_STATE {
    uint32_t State;
    uint32_t Value;
} NVX_XPDM_D3D9_BROKER_RENDER_STATE;

typedef struct NVX_XPDM_D3D9_BROKER_TEXTURE_STAGE_STATE {
    uint32_t Stage;
    uint32_t State;
    uint32_t Value;
} NVX_XPDM_D3D9_BROKER_TEXTURE_STAGE_STATE;

typedef struct NVX_XPDM_D3D9_BROKER_VIEWPORT {
    uint32_t X;
    uint32_t Y;
    uint32_t Width;
    uint32_t Height;
} NVX_XPDM_D3D9_BROKER_VIEWPORT;

typedef struct NVX_XPDM_D3D9_BROKER_TRANSFORM {
    uint32_t State;
    float Matrix[16];
} NVX_XPDM_D3D9_BROKER_TRANSFORM;

typedef struct NVX_XPDM_D3D9_BROKER_CLIP_PLANE {
    uint32_t Index;
    float Plane[4];
} NVX_XPDM_D3D9_BROKER_CLIP_PLANE;

typedef struct NVX_XPDM_D3D9_BROKER_DEPTH_RANGE {
    float MinZ;
    float MaxZ;
} NVX_XPDM_D3D9_BROKER_DEPTH_RANGE;
typedef struct NVX_XPDM_D3D9_BROKER_SCISSOR_RECT {
    int32_t Left, Top, Right, Bottom;
} NVX_XPDM_D3D9_BROKER_SCISSOR_RECT;

typedef struct NVX_XPDM_D3D9_BROKER_MATERIAL {
    float Diffuse[4];
    float Ambient[4];
    float Specular[4];
    float Emissive[4];
    float Power;
} NVX_XPDM_D3D9_BROKER_MATERIAL;

typedef struct NVX_XPDM_D3D9_BROKER_LIGHT {
    uint32_t Index;
    uint32_t Operation;
    uint8_t Light[104];
} NVX_XPDM_D3D9_BROKER_LIGHT;

typedef struct NVX_XPDM_D3D9_BROKER_TEXTURE_BINDING {
    uint32_t Stage;
    uint32_t TextureToken;
} NVX_XPDM_D3D9_BROKER_TEXTURE_BINDING;

typedef struct NVX_XPDM_D3D9_BROKER_TEXTURE_UPLOAD {
    uint32_t TextureToken;
    uint32_t Width;
    uint32_t Height;
    uint32_t PitchBytes;
    uint32_t Format;
    uint32_t DataBytes;
} NVX_XPDM_D3D9_BROKER_TEXTURE_UPLOAD;

typedef struct NVX_XPDM_D3D9_BROKER_TEXTURE_TOKEN {
    uint32_t TextureToken;
} NVX_XPDM_D3D9_BROKER_TEXTURE_TOKEN;

typedef struct NVX_XPDM_D3D9_BROKER_VALIDATE_RESULT {
    uint32_t PassCount;
    int32_t Result;
} NVX_XPDM_D3D9_BROKER_VALIDATE_RESULT;

/* The DP2 payload begins with this header, followed by CommandBytes copied
 * from the runtime and then VertexBytes copied from its vertex input. The
 * offsets are relative to this payload; no process address crosses the ABI. */
typedef struct NVX_XPDM_D3D9_BROKER_DP2_HEADER {
    uint32_t CommandBytes;
    uint32_t VertexBytes;
    uint32_t VertexType;
    uint32_t VertexOffset;
} NVX_XPDM_D3D9_BROKER_DP2_HEADER;

/* OS-specific adapters provide these with 32-bit interlocked operations.
 * Acquire reads and release writes must include compiler and CPU barriers. */
typedef uint32_t (*NVX_XPDM_D3D9_LOAD_ACQUIRE)(volatile uint32_t *value);
typedef void (*NVX_XPDM_D3D9_STORE_RELEASE)(volatile uint32_t *value,
                                            uint32_t nextValue);

static inline uint32_t
NvxXpdmD3d9BrokerSlotIndex(uint32_t counter)
{
    return counter & (NVX_XPDM_D3D9_BROKER_SLOT_COUNT - 1U);
}

static inline int
NvxXpdmD3d9BrokerHasSpace(uint32_t producer, uint32_t consumer)
{
    return (uint32_t)(producer - consumer) < NVX_XPDM_D3D9_BROKER_SLOT_COUNT;
}

static inline int
NvxXpdmD3d9BrokerHasRequest(uint32_t claimed, uint32_t producer)
{
    return (uint32_t)(producer - claimed) != 0 &&
        (uint32_t)(producer - claimed) <= NVX_XPDM_D3D9_BROKER_SLOT_COUNT;
}

static inline int
NvxXpdmD3d9BrokerReserveProducer(
    NVX_XPDM_D3D9_BROKER_SHARED *shared,
    NVX_XPDM_D3D9_LOAD_ACQUIRE loadAcquire,
    uint32_t *counterOut,
    NVX_XPDM_D3D9_BROKER_SLOT **slotOut)
{
    uint32_t producer, consumer;
    if (!shared || !loadAcquire || !counterOut || !slotOut)
        return 0;
    producer = loadAcquire(&shared->Producer);
    consumer = loadAcquire(&shared->Consumer);
    if (!NvxXpdmD3d9BrokerHasSpace(producer, consumer))
        return 0;
    *counterOut = producer;
    *slotOut = &shared->Slots[NvxXpdmD3d9BrokerSlotIndex(producer)];
    return 1;
}

static inline int
NvxXpdmD3d9BrokerBeginRequest(NVX_XPDM_D3D9_BROKER_SLOT *slot,
                              uint32_t sequence)
{
    if (!slot || !sequence)
        return 0;
    slot->CompletionSequence = 0;
    slot->Status = NVX_XPDM_D3D9_STATUS_PENDING;
    slot->ResultBytes = 0;
    slot->ErrorOffset = 0;
    slot->Sequence = sequence;
    return 1;
}

static inline int
NvxXpdmD3d9BrokerPublishProducer(
    NVX_XPDM_D3D9_BROKER_SHARED *shared,
    uint32_t reservedCounter,
    NVX_XPDM_D3D9_LOAD_ACQUIRE loadAcquire,
    NVX_XPDM_D3D9_STORE_RELEASE storeRelease)
{
    uint32_t producer, consumer;
    if (!shared || !loadAcquire || !storeRelease)
        return 0;
    producer = loadAcquire(&shared->Producer);
    consumer = loadAcquire(&shared->Consumer);
    if (reservedCounter != producer ||
        (uint32_t)(producer - consumer) >=
            NVX_XPDM_D3D9_BROKER_SLOT_COUNT)
        return 0;
    storeRelease(&shared->Producer, reservedCounter + 1U);
    return 1;
}

static inline int
NvxXpdmD3d9BrokerClaimConsumer(
    NVX_XPDM_D3D9_BROKER_SHARED *shared,
    NVX_XPDM_D3D9_LOAD_ACQUIRE loadAcquire,
    NVX_XPDM_D3D9_STORE_RELEASE storeRelease,
    uint32_t *counterOut,
    NVX_XPDM_D3D9_BROKER_SLOT **slotOut)
{
    uint32_t claimed, producer;
    if (!shared || !loadAcquire || !storeRelease || !counterOut || !slotOut)
        return 0;
    claimed = loadAcquire(&shared->Claimed);
    producer = loadAcquire(&shared->Producer);
    if (!NvxXpdmD3d9BrokerHasRequest(claimed, producer))
        return 0;
    *counterOut = claimed;
    *slotOut = &shared->Slots[NvxXpdmD3d9BrokerSlotIndex(claimed)];
    storeRelease(&shared->Claimed, claimed + 1U);
    return 1;
}

static inline void
NvxXpdmD3d9BrokerPublishCompletion(
    NVX_XPDM_D3D9_BROKER_SLOT *slot,
    uint32_t sequence,
    uint32_t status,
    uint32_t resultBytes,
    uint32_t errorOffset,
    NVX_XPDM_D3D9_STORE_RELEASE storeRelease)
{
    if (!slot || !sequence || !storeRelease ||
        status <= NVX_XPDM_D3D9_STATUS_PENDING ||
        status > NVX_XPDM_D3D9_STATUS_CANCELLED ||
        resultBytes > NVX_XPDM_D3D9_BROKER_PAYLOAD_BYTES)
        return;
    slot->Status = status;
    slot->ResultBytes = resultBytes;
    slot->ErrorOffset = errorOffset;
    storeRelease(&slot->CompletionSequence, sequence);
}

static inline int
NvxXpdmD3d9BrokerAcknowledge(
    NVX_XPDM_D3D9_BROKER_SHARED *shared,
    uint32_t sequence,
    NVX_XPDM_D3D9_LOAD_ACQUIRE loadAcquire,
    NVX_XPDM_D3D9_STORE_RELEASE storeRelease)
{
    uint32_t consumer, producer;
    NVX_XPDM_D3D9_BROKER_SLOT *slot;
    if (!shared || !sequence || !loadAcquire || !storeRelease)
        return 0;
    consumer = loadAcquire(&shared->Consumer);
    producer = loadAcquire(&shared->Producer);
    if (consumer == producer)
        return 0;
    slot = &shared->Slots[NvxXpdmD3d9BrokerSlotIndex(consumer)];
    if (loadAcquire(&slot->CompletionSequence) != sequence ||
        slot->Status <= NVX_XPDM_D3D9_STATUS_PENDING ||
        slot->Status > NVX_XPDM_D3D9_STATUS_CANCELLED ||
        slot->ResultBytes > NVX_XPDM_D3D9_BROKER_PAYLOAD_BYTES)
        return 0;
    storeRelease(&shared->Consumer, consumer + 1U);
    return 1;
}

static inline int
NvxXpdmD3d9BrokerSharedValid(const NVX_XPDM_D3D9_BROKER_SHARED *shared,
                             uint32_t mappedBytes)
{
    return shared && mappedBytes >= sizeof(*shared) &&
        shared->Magic == NVX_XPDM_D3D9_BROKER_MAGIC &&
        shared->Version == NVX_XPDM_D3D9_BROKER_VERSION &&
        shared->HeaderBytes ==
            (uint32_t)offsetof(NVX_XPDM_D3D9_BROKER_SHARED, Slots) &&
        shared->SlotBytes == sizeof(NVX_XPDM_D3D9_BROKER_SLOT) &&
        shared->SlotCount == NVX_XPDM_D3D9_BROKER_SLOT_COUNT &&
        (uint32_t)(shared->Producer - shared->Consumer) <=
            NVX_XPDM_D3D9_BROKER_SLOT_COUNT &&
        (uint32_t)(shared->Claimed - shared->Consumer) <=
            NVX_XPDM_D3D9_BROKER_SLOT_COUNT &&
        (uint32_t)(shared->Producer - shared->Claimed) <=
            NVX_XPDM_D3D9_BROKER_SLOT_COUNT;
}

static inline int
NvxXpdmD3d9BrokerOpenValid(const NVX_XPDM_D3D9_BROKER_OPEN *request)
{
    uint32_t i;
    if (!request || request->Size != sizeof(*request) ||
        request->Version != NVX_XPDM_D3D9_BROKER_IOCTL_VERSION ||
        !request->ClientToken || request->UserAddress || request->SharedBytes)
        return 0;
    for (i = 0; i < 3; ++i)
        if (request->Reserved[i])
            return 0;
    return 1;
}

static inline int
NvxXpdmD3d9BrokerCloseValid(const NVX_XPDM_D3D9_BROKER_CLOSE *request)
{
    return request && request->Size == sizeof(*request) &&
        request->Version == NVX_XPDM_D3D9_BROKER_IOCTL_VERSION &&
        request->ClientToken && !request->Reserved[0] && !request->Reserved[1];
}

static inline int
NvxXpdmD3d9BrokerRegisterValid(
    const NVX_XPDM_D3D9_BROKER_REGISTER *request)
{
    return request && request->Size == sizeof(*request) &&
        request->Version == NVX_XPDM_D3D9_BROKER_IOCTL_VERSION &&
        request->ClientToken && !request->Flags && !request->Reserved;
}

static inline int
NvxXpdmD3d9BrokerSubmitValid(const NVX_XPDM_D3D9_BROKER_SUBMIT *request,
                             uint32_t inputBytes)
{
    uint32_t fixedBytes = (uint32_t)sizeof(*request);
    if (!request || inputBytes < fixedBytes || request->Size != fixedBytes ||
        request->Version != NVX_XPDM_D3D9_BROKER_IOCTL_VERSION ||
        request->Reserved ||
        request->PayloadBytes > NVX_XPDM_D3D9_BROKER_PAYLOAD_BYTES ||
        request->PayloadBytes != inputBytes - fixedBytes)
        return 0;
    return 1;
}

static inline int
NvxXpdmD3d9BrokerAckValid(const NVX_XPDM_D3D9_BROKER_ACK *request)
{
    return request && request->Size == sizeof(*request) &&
        request->Version == NVX_XPDM_D3D9_BROKER_IOCTL_VERSION &&
        request->Sequence && !request->Reserved;
}

/* 0 <= MinZ <= MaxZ <= 1 on the IEEE-754 bit patterns: the kernel is built
 * without FPU code. NaN and negative values fail; -0.0 counts as 0. */
static inline int
NvxXpdmD3d9BrokerDepthRangeValid(const float *minZ, const float *maxZ)
{
    union { float f; uint32_t u; } lo, hi;
    lo.f = *minZ;
    hi.f = *maxZ;
    if (lo.u == 0x80000000U)
        lo.u = 0;
    if (hi.u == 0x80000000U)
        hi.u = 0;
    return lo.u <= hi.u && hi.u <= 0x3f800000U;
}

static inline int
NvxXpdmD3d9BrokerRequestValid(const NVX_XPDM_D3D9_BROKER_SLOT *slot)
{
    if (!slot || !slot->Sequence || !slot->ProcessId || slot->Reserved ||
        slot->PayloadBytes > NVX_XPDM_D3D9_BROKER_PAYLOAD_BYTES)
        return 0;

    switch (slot->Operation) {
    case NVX_XPDM_D3D9_OP_CREATE_CONTEXT:
        if (slot->PayloadBytes != sizeof(NVX_XPDM_D3D9_BROKER_CREATE_CONTEXT) ||
            !slot->Width || !slot->Height || !slot->Format || !slot->TargetToken)
            return 0;
        {
            const NVX_XPDM_D3D9_BROKER_CREATE_CONTEXT *create =
                (const NVX_XPDM_D3D9_BROKER_CREATE_CONTEXT *)slot->Payload;
            return create->Width == slot->Width &&
                create->Height == slot->Height &&
                create->Format == slot->Format &&
                create->TargetToken == slot->TargetToken &&
                create->EnableDepth <= 1U;
        }
    case NVX_XPDM_D3D9_OP_DESTROY_CONTEXT:
    case NVX_XPDM_D3D9_OP_FLUSH:
        return slot->ContextId && slot->PayloadBytes == 0;
    case NVX_XPDM_D3D9_OP_CLEAR:
        if (!slot->ContextId || !slot->TargetToken || !slot->Width ||
            !slot->Height || !slot->Format ||
            slot->PayloadBytes < sizeof(NVX_XPDM_D3D9_BROKER_CLEAR))
            return 0;
        {
            const NVX_XPDM_D3D9_BROKER_CLEAR *clear =
                (const NVX_XPDM_D3D9_BROKER_CLEAR *)slot->Payload;
            uint32_t rectBytes;
            if (clear->RectCount >
                (NVX_XPDM_D3D9_BROKER_PAYLOAD_BYTES - sizeof(*clear)) /
                    sizeof(NVX_XPDM_D3D9_BROKER_RECT))
                return 0;
            rectBytes = clear->RectCount *
                (uint32_t)sizeof(NVX_XPDM_D3D9_BROKER_RECT);
            return slot->PayloadBytes == sizeof(*clear) + rectBytes;
        }
    case NVX_XPDM_D3D9_OP_SET_RENDER_STATE:
        return slot->ContextId && slot->TargetToken && slot->Width &&
            slot->Height && slot->Format &&
            slot->PayloadBytes == sizeof(NVX_XPDM_D3D9_BROKER_RENDER_STATE);
    case NVX_XPDM_D3D9_OP_SET_TEXTURE_STAGE_STATE:
        return slot->ContextId && slot->TargetToken && slot->Width &&
            slot->Height && slot->Format &&
            slot->PayloadBytes ==
                sizeof(NVX_XPDM_D3D9_BROKER_TEXTURE_STAGE_STATE) &&
            ((const NVX_XPDM_D3D9_BROKER_TEXTURE_STAGE_STATE *)slot->Payload)->Stage == 0U;
    case NVX_XPDM_D3D9_OP_SET_VIEWPORT: {
        const NVX_XPDM_D3D9_BROKER_VIEWPORT *viewport =
            (const NVX_XPDM_D3D9_BROKER_VIEWPORT *)slot->Payload;
        return slot->ContextId && slot->TargetToken && slot->Width &&
            slot->Height && slot->Format &&
            slot->PayloadBytes == sizeof(*viewport) && viewport->Width &&
            viewport->Height && viewport->X <= slot->Width &&
            viewport->Y <= slot->Height &&
            viewport->Width <= slot->Width - viewport->X &&
            viewport->Height <= slot->Height - viewport->Y;
    }
    case NVX_XPDM_D3D9_OP_SET_TRANSFORM: {
        const NVX_XPDM_D3D9_BROKER_TRANSFORM *transform =
            (const NVX_XPDM_D3D9_BROKER_TRANSFORM *)slot->Payload;
        return slot->ContextId && slot->TargetToken && slot->Width &&
            slot->Height && slot->Format &&
            slot->PayloadBytes == sizeof(*transform) &&
            (transform->State == 2U || transform->State == 3U ||
             transform->State == 256U);
    }
    case NVX_XPDM_D3D9_OP_MULTIPLY_TRANSFORM: {
        const NVX_XPDM_D3D9_BROKER_TRANSFORM *transform =
            (const NVX_XPDM_D3D9_BROKER_TRANSFORM *)slot->Payload;
        return slot->ContextId && slot->TargetToken && slot->Width &&
            slot->Height && slot->Format &&
            slot->PayloadBytes == sizeof(*transform) &&
            (transform->State == 2U || transform->State == 3U ||
             transform->State == 256U);
    }
    case NVX_XPDM_D3D9_OP_SET_CLIP_PLANE: {
        const NVX_XPDM_D3D9_BROKER_CLIP_PLANE *plane =
            (const NVX_XPDM_D3D9_BROKER_CLIP_PLANE *)slot->Payload;
        return slot->ContextId && slot->TargetToken && slot->Width &&
            slot->Height && slot->Format &&
            slot->PayloadBytes == sizeof(*plane) && plane->Index < 8U;
    }
    case NVX_XPDM_D3D9_OP_SET_DEPTH_RANGE: {
        const NVX_XPDM_D3D9_BROKER_DEPTH_RANGE *range =
            (const NVX_XPDM_D3D9_BROKER_DEPTH_RANGE *)slot->Payload;
        return slot->ContextId && slot->TargetToken && slot->Width &&
            slot->Height && slot->Format &&
            slot->PayloadBytes == sizeof(*range) &&
            NvxXpdmD3d9BrokerDepthRangeValid(&range->MinZ, &range->MaxZ);
    }
    case NVX_XPDM_D3D9_OP_SET_SCISSOR_RECT: {
        const NVX_XPDM_D3D9_BROKER_SCISSOR_RECT *rect =
            (const NVX_XPDM_D3D9_BROKER_SCISSOR_RECT *)slot->Payload;
        return slot->ContextId && slot->TargetToken && slot->Width &&
            slot->Height && slot->Format &&
            slot->PayloadBytes == sizeof(*rect) &&
            rect->Left <= rect->Right && rect->Top <= rect->Bottom;
    }
    case NVX_XPDM_D3D9_OP_SET_MATERIAL:
        return slot->ContextId && slot->TargetToken && slot->Width &&
            slot->Height && slot->Format &&
            slot->PayloadBytes == sizeof(NVX_XPDM_D3D9_BROKER_MATERIAL);
    case NVX_XPDM_D3D9_OP_SET_LIGHT: {
        const NVX_XPDM_D3D9_BROKER_LIGHT *light =
            (const NVX_XPDM_D3D9_BROKER_LIGHT *)slot->Payload;
        return slot->ContextId && slot->TargetToken && slot->Width &&
            slot->Height && slot->Format &&
            slot->PayloadBytes == sizeof(*light) && light->Index < 8U &&
            light->Operation <= 2U;
    }
    case NVX_XPDM_D3D9_OP_UNBIND_TEXTURE:
        return slot->ContextId && slot->TargetToken && slot->Width &&
            slot->Height && slot->Format &&
            slot->PayloadBytes ==
                sizeof(NVX_XPDM_D3D9_BROKER_TEXTURE_BINDING) &&
            ((const NVX_XPDM_D3D9_BROKER_TEXTURE_BINDING *)slot->Payload)->Stage < 8U;
    case NVX_XPDM_D3D9_OP_BIND_TEXTURE:
        return slot->ContextId && slot->TargetToken && slot->Width &&
            slot->Height && slot->Format &&
            slot->PayloadBytes ==
                sizeof(NVX_XPDM_D3D9_BROKER_TEXTURE_BINDING) &&
            ((const NVX_XPDM_D3D9_BROKER_TEXTURE_BINDING *)slot->Payload)->Stage < 8U &&
            ((const NVX_XPDM_D3D9_BROKER_TEXTURE_BINDING *)slot->Payload)->TextureToken;
    case NVX_XPDM_D3D9_OP_UPLOAD_TEXTURE: {
        const NVX_XPDM_D3D9_BROKER_TEXTURE_UPLOAD *upload =
            (const NVX_XPDM_D3D9_BROKER_TEXTURE_UPLOAD *)slot->Payload;
        return slot->ContextId && slot->TargetToken && slot->Width &&
            slot->Height && slot->Format &&
            slot->PayloadBytes >= sizeof(*upload) && upload->TextureToken &&
            upload->Width && upload->Height && upload->PitchBytes &&
            upload->DataBytes <= NVX_XPDM_D3D9_BROKER_PAYLOAD_BYTES - sizeof(*upload) &&
            upload->DataBytes == slot->PayloadBytes - sizeof(*upload);
    }
    case NVX_XPDM_D3D9_OP_DESTROY_TEXTURE:
        return slot->ContextId &&
            slot->PayloadBytes ==
                sizeof(NVX_XPDM_D3D9_BROKER_TEXTURE_TOKEN) &&
            ((const NVX_XPDM_D3D9_BROKER_TEXTURE_TOKEN *)slot->Payload)->TextureToken;
    case NVX_XPDM_D3D9_OP_VALIDATE_DEVICE:
        return slot->ContextId && slot->PayloadBytes == 0;
    case NVX_XPDM_D3D9_OP_READBACK: {
        const NVX_XPDM_D3D9_BROKER_READBACK *readback;
        if (!slot->ContextId || !slot->TargetToken || !slot->Width ||
            !slot->Height || !slot->Format ||
            slot->PayloadBytes != sizeof(*readback))
            return 0;
        readback = (const NVX_XPDM_D3D9_BROKER_READBACK *)slot->Payload;
        return readback->Bytes &&
            readback->Bytes <= NVX_XPDM_D3D9_BROKER_PAYLOAD_BYTES;
    }
    case NVX_XPDM_D3D9_OP_SET_TARGET: {
        const NVX_XPDM_D3D9_BROKER_SET_TARGET *target;
        uint32_t i;
        if (!slot->ContextId || slot->PayloadBytes != sizeof(*target))
            return 0;
        target = (const NVX_XPDM_D3D9_BROKER_SET_TARGET *)slot->Payload;
        if (!target->TargetToken || !target->Width || !target->Height ||
            !target->PitchBytes || !target->Format)
            return 0;
        for (i = 0; i < 3; ++i)
            if (target->Reserved[i])
                return 0;
        return 1;
    }
    case NVX_XPDM_D3D9_OP_DP2: {
        const NVX_XPDM_D3D9_BROKER_DP2_HEADER *dp2;
        uint32_t bytes;
        if (!slot->ContextId || slot->PayloadBytes < sizeof(*dp2))
            return 0;
        dp2 = (const NVX_XPDM_D3D9_BROKER_DP2_HEADER *)slot->Payload;
        if (dp2->CommandBytes > NVX_XPDM_D3D9_BROKER_PAYLOAD_BYTES - sizeof(*dp2))
            return 0;
        bytes = (uint32_t)sizeof(*dp2) + dp2->CommandBytes;
        if (dp2->VertexBytes > NVX_XPDM_D3D9_BROKER_PAYLOAD_BYTES - bytes)
            return 0;
        return bytes + dp2->VertexBytes == slot->PayloadBytes &&
            dp2->VertexOffset == bytes;
    }
    default:
        return 0;
    }
}

static inline int
NvxXpdmD3d9BrokerCompleted(const NVX_XPDM_D3D9_BROKER_SLOT *slot,
                           uint32_t sequence)
{
    return slot && sequence && slot->CompletionSequence == sequence &&
        slot->Status > NVX_XPDM_D3D9_STATUS_PENDING &&
        slot->Status <= NVX_XPDM_D3D9_STATUS_CANCELLED &&
        slot->ResultBytes <= NVX_XPDM_D3D9_BROKER_PAYLOAD_BYTES;
}

#if defined(__cplusplus)
static_assert(sizeof(NVX_XPDM_D3D9_BROKER_SLOT) ==
              65536U + 64U, "XPDM D3D9 broker slot ABI drift");
static_assert(sizeof(NVX_XPDM_D3D9_BROKER_CREATE_CONTEXT) == 20U,
              "XPDM D3D9 create-context ABI drift");
static_assert(sizeof(NVX_XPDM_D3D9_BROKER_CLEAR) == 20U,
              "XPDM D3D9 clear ABI drift");
static_assert(sizeof(NVX_XPDM_D3D9_BROKER_RECT) == 16U,
              "XPDM D3D9 rectangle ABI drift");
static_assert(sizeof(NVX_XPDM_D3D9_BROKER_READBACK) == 8U,
              "XPDM D3D9 readback ABI drift");
static_assert(sizeof(NVX_XPDM_D3D9_BROKER_RENDER_STATE) == 8U,
              "XPDM D3D9 render-state ABI drift");
static_assert(sizeof(NVX_XPDM_D3D9_BROKER_TEXTURE_STAGE_STATE) == 12U,
              "XPDM D3D9 texture-stage ABI drift");
static_assert(sizeof(NVX_XPDM_D3D9_BROKER_VIEWPORT) == 16U,
              "XPDM D3D9 viewport ABI drift");
static_assert(sizeof(NVX_XPDM_D3D9_BROKER_OPEN) == 40U,
              "XPDM D3D9 broker-open ABI drift");
static_assert(sizeof(NVX_XPDM_D3D9_BROKER_CLOSE) == 24U,
              "XPDM D3D9 broker-close ABI drift");
static_assert(sizeof(NVX_XPDM_D3D9_BROKER_REGISTER) == 24U,
              "XPDM D3D9 broker-register ABI drift");
static_assert(sizeof(NVX_XPDM_D3D9_BROKER_SUBMIT) == 48U,
              "XPDM D3D9 broker-submit ABI drift");
static_assert(sizeof(NVX_XPDM_D3D9_BROKER_SIGNAL) == 16U,
              "XPDM D3D9 broker-signal ABI drift");
static_assert(sizeof(NVX_XPDM_D3D9_BROKER_SUBMIT_RESULT) == 16U,
              "XPDM D3D9 submit-result ABI drift");
static_assert(sizeof(NVX_XPDM_D3D9_BROKER_ACK) == 16U,
              "XPDM D3D9 broker-ack ABI drift");
static_assert(sizeof(NVX_XPDM_D3D9_BROKER_ACK_RESULT) == 24U,
              "XPDM D3D9 ack-result ABI drift");
static_assert(sizeof(NVX_XPDM_D3D9_BROKER_SHARED) ==
              68U + NVX_XPDM_D3D9_BROKER_SLOT_COUNT * (65536U + 64U),
              "XPDM D3D9 shared-section ABI drift");
static_assert((NVX_XPDM_D3D9_BROKER_SLOT_COUNT &
               (NVX_XPDM_D3D9_BROKER_SLOT_COUNT - 1U)) == 0,
              "XPDM D3D9 broker slot count must be a power of two");
#else
_Static_assert(sizeof(NVX_XPDM_D3D9_BROKER_SLOT) ==
               65536U + 64U, "XPDM D3D9 broker slot ABI drift");
_Static_assert(sizeof(NVX_XPDM_D3D9_BROKER_CREATE_CONTEXT) == 20U,
               "XPDM D3D9 create-context ABI drift");
_Static_assert(sizeof(NVX_XPDM_D3D9_BROKER_CLEAR) == 20U,
               "XPDM D3D9 clear ABI drift");
_Static_assert(sizeof(NVX_XPDM_D3D9_BROKER_RECT) == 16U,
               "XPDM D3D9 rectangle ABI drift");
_Static_assert(sizeof(NVX_XPDM_D3D9_BROKER_READBACK) == 8U,
               "XPDM D3D9 readback ABI drift");
_Static_assert(sizeof(NVX_XPDM_D3D9_BROKER_RENDER_STATE) == 8U,
               "XPDM D3D9 render-state ABI drift");
_Static_assert(sizeof(NVX_XPDM_D3D9_BROKER_TEXTURE_STAGE_STATE) == 12U,
               "XPDM D3D9 texture-stage ABI drift");
_Static_assert(sizeof(NVX_XPDM_D3D9_BROKER_VIEWPORT) == 16U,
               "XPDM D3D9 viewport ABI drift");
_Static_assert(sizeof(NVX_XPDM_D3D9_BROKER_TEXTURE_BINDING) == 8U,
               "XPDM D3D9 texture-binding ABI drift");
_Static_assert(sizeof(NVX_XPDM_D3D9_BROKER_TEXTURE_UPLOAD) == 24U,
               "XPDM D3D9 texture-upload ABI drift");
_Static_assert(sizeof(NVX_XPDM_D3D9_BROKER_TEXTURE_TOKEN) == 4U,
               "XPDM D3D9 texture-token ABI drift");
_Static_assert(sizeof(NVX_XPDM_D3D9_BROKER_OPEN) == 40U,
               "XPDM D3D9 broker-open ABI drift");
_Static_assert(sizeof(NVX_XPDM_D3D9_BROKER_CLOSE) == 24U,
               "XPDM D3D9 broker-close ABI drift");
_Static_assert(sizeof(NVX_XPDM_D3D9_BROKER_REGISTER) == 24U,
               "XPDM D3D9 broker-register ABI drift");
_Static_assert(sizeof(NVX_XPDM_D3D9_BROKER_SUBMIT) == 48U,
               "XPDM D3D9 broker-submit ABI drift");
_Static_assert(sizeof(NVX_XPDM_D3D9_BROKER_SIGNAL) == 16U,
               "XPDM D3D9 broker-signal ABI drift");
_Static_assert(sizeof(NVX_XPDM_D3D9_BROKER_SUBMIT_RESULT) == 16U,
               "XPDM D3D9 submit-result ABI drift");
_Static_assert(sizeof(NVX_XPDM_D3D9_BROKER_ACK) == 16U,
               "XPDM D3D9 broker-ack ABI drift");
_Static_assert(sizeof(NVX_XPDM_D3D9_BROKER_ACK_RESULT) == 24U,
               "XPDM D3D9 ack-result ABI drift");
_Static_assert(sizeof(NVX_XPDM_D3D9_BROKER_SHARED) ==
               68U + NVX_XPDM_D3D9_BROKER_SLOT_COUNT * (65536U + 64U),
               "XPDM D3D9 shared-section ABI drift");
_Static_assert((NVX_XPDM_D3D9_BROKER_SLOT_COUNT &
                (NVX_XPDM_D3D9_BROKER_SLOT_COUNT - 1U)) == 0,
               "XPDM D3D9 broker slot count must be a power of two");
#endif

#endif
