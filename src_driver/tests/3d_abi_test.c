#include "../nvx_3d_abi.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

_Static_assert(sizeof(NVX_3D_QUERY_CAPS)==56,
               "x86 and x64 capability ABI size must match");
_Static_assert(sizeof(NVX_3D_BATCH_HEADER)==40,
               "x86 and x64 batch header size must match");
_Static_assert(sizeof(NVX_3D_BUFFER_REFERENCE)==16,
               "x86 and x64 BO reference size must match");
_Static_assert(sizeof(NVX_3D_RELOCATION)==40,
               "x86 and x64 relocation size must match");

static uint32_t
build_test_batch(uint8_t *input, NVX_3D_ALLOC_BUFFER *allocation)
{
    NVX_3D_BATCH_HEADER header={0};
    uint32_t dwords[6];
    NVX_3D_BUFFER_REFERENCE reference={0};
    NVX_3D_RELOCATION relocs[2]={{0}};
    uint32_t inputBytes=(uint32_t)(sizeof(header)+sizeof(reference)+
                                   sizeof(dwords)+sizeof(relocs));

    header.Size=sizeof(header);
    header.Version=NVX_3D_ABI_VERSION;
    header.DwordCount=6;
    header.BufferReferenceCount=1;
    header.RelocationCount=2;
    header.ClientToken=0x123400000001ULL;
    reference.BufferId=allocation->BufferId;
    reference.Access=NVX_3D_RELOC_READ|NVX_3D_RELOC_WRITE;
    dwords[0]=Nvx3dNvc0SeqHeader(0x0100U,2U);
    dwords[1]=0;
    dwords[2]=0;
    dwords[3]=Nvx3dNvc0ImmediateHeader(0x0104U,1U);
    dwords[4]=Nvx3dNvc0NonIncHeader(0x0108U,1U);
    dwords[5]=0;

    relocs[0].CommandWord=1;
    relocs[0].Access=NVX_3D_RELOC_READ;
    relocs[0].BufferId=allocation->BufferId;
    relocs[0].BufferOffset=32;
    relocs[0].Bytes=4;
    relocs[1].CommandWord=5;
    relocs[1].Access=NVX_3D_RELOC_WRITE;
    relocs[1].BufferId=allocation->BufferId;
    relocs[1].BufferOffset=64;
    relocs[1].Bytes=8;

    memcpy(input,&header,sizeof(header));
    memcpy(input+sizeof(header),&reference,sizeof(reference));
    memcpy(input+sizeof(header)+sizeof(reference),dwords,sizeof(dwords));
    memcpy(input+sizeof(header)+sizeof(reference)+sizeof(dwords),
           relocs,sizeof(relocs));
    return inputBytes;
}

static void
test_nvc0_object_binding_translation(void)
{
    uint32_t stream[6]={0x20014000U,0x0000a040U,
                        0x20010000U,0x0000c797U,
                        0x20012000U,0x0000c7c0U};
    const NVX_3D_NVC0_OBJECT_BINDING bindings[3]={
        {2U,0x0000a040U,0x00123456U},
        {0U,0x0000c797U,0x00654321U},
        {1U,0x0000c7c0U,0x00765432U}
    };
    uint32_t original[6];
    memcpy(original,stream,sizeof(stream));
    assert(Nvx3dTranslateNvc0ObjectBindings((uint8_t *)stream,6U,
                                             bindings,3U));
    {
        uint32_t classIds[5]={0x00654321U,0x00765432U,
                              0x00123456U,0x40U,0x30U};
        assert(Nvx3dValidateNvc0ObjectBindings((const uint8_t *)stream,6U,
                                               classIds,1));
        assert(Nvx3dValidateNvc0ObjectBindings((const uint8_t *)stream,6U,
                                               classIds,0));
        classIds[0]=0x11U;
        assert(!Nvx3dValidateNvc0ObjectBindings((const uint8_t *)stream,6U,
                                                classIds,0));
        classIds[0]=0x10U;
    }
    assert(stream[0]==original[0]&&stream[2]==original[2]&&
           stream[4]==original[4]);
    assert(stream[1]==bindings[0].ClassEngineId);
    assert(stream[3]==bindings[1].ClassEngineId);
    assert(stream[5]==bindings[2].ClassEngineId);
    memcpy(stream,original,sizeof(stream));
    stream[1]=0xdeadbeefU;
    assert(!Nvx3dTranslateNvc0ObjectBindings((uint8_t *)stream,6U,
                                             bindings,3U));
    memcpy(stream,original,sizeof(stream));
    assert(!Nvx3dTranslateNvc0ObjectBindings((uint8_t *)stream,6U,
                                             bindings,2U));
    memcpy(stream,original,sizeof(stream));
    stream[0]=0x60014000U;
    assert(!Nvx3dTranslateNvc0ObjectBindings((uint8_t *)stream,6U,
                                             bindings,3U));
}

static void
test_nvc0_batch_validator(void)
{
    uint8_t input[sizeof(NVX_3D_BATCH_HEADER)+sizeof(NVX_3D_BUFFER_REFERENCE)+
                  6*sizeof(uint32_t)+
                  2*sizeof(NVX_3D_RELOCATION)];
    NVX_3D_ALLOC_BUFFER allocation={0};
    NVX_3D_ALLOC_BUFFER addressAllocations[2]={{0},{0}};
    NVX_3D_BATCH_HEADER header;
    NVX_3D_BUFFER_REFERENCE reference;
    NVX_3D_BUFFER_REFERENCE addressReferences[2]={{0},{0}};
    NVX_3D_RELOCATION reloc;
    uint8_t bindingInput[sizeof(NVX_3D_BATCH_HEADER)+2*sizeof(uint32_t)];
    uint32_t bindingDwords[2];
    uint32_t classIds[5]={0x0000c797U,0,0,0,0};
    uint32_t failureSubchannel,failureValue;
    uint32_t dword,inputBytes;
    uint32_t referenceOffset=(uint32_t)sizeof(header);
    uint32_t relocOffset=(uint32_t)(sizeof(header)+
        sizeof(NVX_3D_BUFFER_REFERENCE)+6*sizeof(uint32_t));
    const uint64_t token=0x123400000001ULL;

    allocation.Size=sizeof(allocation);
    allocation.Version=NVX_3D_ABI_VERSION;
    allocation.Bytes=4096;
    allocation.BufferId=17;
    allocation.GpuVa=0x23000000ULL;
    allocation.ClientToken=token;
    inputBytes=build_test_batch(input,&allocation);
    assert(Nvx3dValidateNvc0Batch(input,inputBytes,&allocation,1,token));

    /* Exercise both the aligned reference/BO fast path and the generic
     * reordered-allocation fallback. Both must enforce access and range. */
    addressAllocations[0]=allocation;
    addressAllocations[1]=allocation;
    addressAllocations[1].BufferId=18;
    addressAllocations[1].GpuVa=0x24000000ULL;
    addressReferences[0].BufferId=allocation.BufferId;
    addressReferences[0].Access=NVX_3D_RELOC_WRITE;
    addressReferences[1].BufferId=addressAllocations[1].BufferId;
    addressReferences[1].Access=NVX_3D_RELOC_WRITE;
    assert(Nvx3dNvc0AddressIsOwned(0x23000010ULL,
            &Nvx3dNvc0AddressPairs[0],(const uint8_t *)addressReferences,2,
            addressAllocations,2,token));
    {
        NVX_3D_ALLOC_BUFFER swap=addressAllocations[0];
        addressAllocations[0]=addressAllocations[1];
        addressAllocations[1]=swap;
    }
    assert(Nvx3dNvc0AddressIsOwned(0x23000010ULL,
            &Nvx3dNvc0AddressPairs[0],(const uint8_t *)addressReferences,2,
            addressAllocations,2,token));
    addressReferences[0].Access=NVX_3D_RELOC_READ;
    assert(!Nvx3dNvc0AddressIsOwned(0x23000010ULL,
            &Nvx3dNvc0AddressPairs[0],(const uint8_t *)addressReferences,2,
            addressAllocations,2,token));

    /* The submit validator checks object binding during the same packet walk
     * as framing/address validation, and preserves binding diagnostics. */
    memset(&header,0,sizeof(header));
    header.Size=sizeof(header);
    header.Version=NVX_3D_ABI_VERSION;
    header.DwordCount=2;
    header.ClientToken=token;
    bindingDwords[0]=Nvx3dNvc0SeqHeader(0U,1U);
    bindingDwords[1]=classIds[0];
    memcpy(bindingInput,&header,sizeof(header));
    memcpy(bindingInput+sizeof(header),bindingDwords,sizeof(bindingDwords));
    failureSubchannel=0xffffffffU;
    failureValue=0;
    assert(Nvx3dValidateNvc0BatchEx(bindingInput,sizeof(bindingInput),NULL,0,
            token,classIds,&failureSubchannel,&failureValue,NULL,NULL));
    classIds[0]=0x0000c7c0U;
    assert(!Nvx3dValidateNvc0BatchEx(bindingInput,sizeof(bindingInput),NULL,0,
            token,classIds,&failureSubchannel,&failureValue,NULL,NULL));
    assert(failureSubchannel==0U&&failureValue==0x0000c797U);
    classIds[0]=0x0000c797U;
    bindingDwords[0]=Nvx3dNvc0NonIncHeader(0U,1U);
    memcpy(bindingInput+sizeof(header),bindingDwords,sizeof(bindingDwords));
    assert(!Nvx3dValidateNvc0BatchEx(bindingInput,sizeof(bindingInput),NULL,0,
            token,classIds,&failureSubchannel,&failureValue,NULL,NULL));
    assert(failureSubchannel==0U);

    /* OpenRM channel submission must not execute packets on absent engine
     * objects or on unrepresented subchannels. */
    assert(Nvx3dValidateNvc0BoundSubchannels(
            (const uint8_t *)bindingDwords,2U,classIds));
    bindingDwords[0]=Nvx3dNvc0SeqHeader(0x0100U,1U)|(1U<<13);
    assert(!Nvx3dValidateNvc0BoundSubchannels(
            (const uint8_t *)bindingDwords,2U,classIds));
    classIds[1]=0x0000c5c0U;
    assert(Nvx3dValidateNvc0BoundSubchannels(
            (const uint8_t *)bindingDwords,2U,classIds));
    bindingDwords[0]=Nvx3dNvc0ImmediateHeader(0x0100U,0U)|(7U<<13);
    header.DwordCount=1U;
    memcpy(bindingInput,&header,sizeof(header));
    memcpy(bindingInput+sizeof(header),bindingDwords,sizeof(uint32_t));
    assert(!Nvx3dValidateNvc0BoundSubchannels(
            (const uint8_t *)bindingDwords,1U,classIds));
    bindingDwords[0]=Nvx3dNvc0ImmediateHeader(0x0100U,0U)|(1U<<13);
    memcpy(bindingInput+sizeof(header),bindingDwords,sizeof(uint32_t));
    assert(Nvx3dValidateNvc0BoundSubchannels(
            (const uint8_t *)bindingDwords,1U,classIds));
    assert(Nvx3dValidateNvc0BatchEx(bindingInput,
            (uint32_t)(sizeof(header)+sizeof(uint32_t)),NULL,0,token,
            NULL,NULL,NULL,NULL,NULL));

    inputBytes=build_test_batch(input,&allocation);
    dword=Nvx3dNvc0IncOnceHeader(0x0100U,2U);
    memcpy(input+sizeof(header)+sizeof(reference),&dword,sizeof(dword));
    assert(Nvx3dValidateNvc0Batch(input,inputBytes,&allocation,1,token));

    assert(!Nvx3dValidateNvc0Batch(input,inputBytes-1,&allocation,1,token));
    assert(!Nvx3dValidateNvc0Batch(input,inputBytes,&allocation,1,token+1));

    inputBytes=build_test_batch(input,&allocation);
    memcpy(&header,input,sizeof(header));
    header.Reserved[0]=1;
    memcpy(input,&header,sizeof(header));
    assert(!Nvx3dValidateNvc0Batch(input,inputBytes,&allocation,1,token));

    inputBytes=build_test_batch(input,&allocation);
    memcpy(&header,input,sizeof(header));
    header.Reserved0=1;
    memcpy(input,&header,sizeof(header));
    assert(!Nvx3dValidateNvc0Batch(input,inputBytes,&allocation,1,token));

    inputBytes=build_test_batch(input,&allocation);
    memcpy(&reference,input+referenceOffset,sizeof(reference));
    reference.BufferId++;
    memcpy(input+referenceOffset,&reference,sizeof(reference));
    assert(!Nvx3dValidateNvc0Batch(input,inputBytes,&allocation,1,token));

    inputBytes=build_test_batch(input,&allocation);
    memcpy(&reference,input+referenceOffset,sizeof(reference));
    reference.Access=4U;
    memcpy(input+referenceOffset,&reference,sizeof(reference));
    assert(!Nvx3dValidateNvc0Batch(input,inputBytes,&allocation,1,token));

    inputBytes=build_test_batch(input,&allocation);
    memcpy(&reference,input+referenceOffset,sizeof(reference));
    reference.Access=NVX_3D_RELOC_READ;
    memcpy(input+referenceOffset,&reference,sizeof(reference));
    assert(!Nvx3dValidateNvc0Batch(input,inputBytes,&allocation,1,token));

    inputBytes=build_test_batch(input,&allocation);
    memcpy(&reference,input+referenceOffset,sizeof(reference));
    reference.Reserved=1;
    memcpy(input+referenceOffset,&reference,sizeof(reference));
    assert(!Nvx3dValidateNvc0Batch(input,inputBytes,&allocation,1,token));

    inputBytes=build_test_batch(input,&allocation);
    memcpy(&header,input,sizeof(header));
    header.BufferReferenceCount=NVX_3D_MAX_BATCH_BUFFERS+1U;
    memcpy(input,&header,sizeof(header));
    assert(!Nvx3dValidateNvc0Batch(input,inputBytes,&allocation,1,token));

    inputBytes=build_test_batch(input,&allocation);
    memcpy(&header,input,sizeof(header));
    header.RelocationCount=NVX_3D_MAX_BATCH_RELOCATIONS+1U;
    memcpy(input,&header,sizeof(header));
    assert(!Nvx3dValidateNvc0Batch(input,inputBytes,&allocation,1,token));

    inputBytes=build_test_batch(input,&allocation);
    dword=0;
    memcpy(input+sizeof(header),&dword,sizeof(dword));
    assert(!Nvx3dValidateNvc0Batch(input,inputBytes,&allocation,1,token));

    inputBytes=build_test_batch(input,&allocation);
    dword=Nvx3dNvc0SeqHeader(0x0100U,4U);
    memcpy(input+sizeof(header),&dword,sizeof(dword));
    assert(!Nvx3dValidateNvc0Batch(input,inputBytes,&allocation,1,token));

    inputBytes=build_test_batch(input,&allocation);
    dword=Nvx3dNvc0SeqHeader(0x7ffcU,2U);
    memcpy(input+sizeof(header),&dword,sizeof(dword));
    assert(!Nvx3dValidateNvc0Batch(input,inputBytes,&allocation,1,token));

    inputBytes=build_test_batch(input,&allocation);
    memcpy(&reloc,input+relocOffset,sizeof(reloc));
    reloc.CommandWord=0; /* packet header, not method payload */
    memcpy(input+relocOffset,&reloc,sizeof(reloc));
    assert(!Nvx3dValidateNvc0Batch(input,inputBytes,&allocation,1,token));

    inputBytes=build_test_batch(input,&allocation);
    memcpy(&reloc,input+relocOffset,sizeof(reloc));
    reloc.CommandWord=3; /* immediate packet has no payload */
    memcpy(input+relocOffset,&reloc,sizeof(reloc));
    assert(!Nvx3dValidateNvc0Batch(input,inputBytes,&allocation,1,token));

    inputBytes=build_test_batch(input,&allocation);
    memcpy(input+relocOffset+sizeof(reloc),input+relocOffset,sizeof(reloc));
    assert(!Nvx3dValidateNvc0Batch(input,inputBytes,&allocation,1,token));

    inputBytes=build_test_batch(input,&allocation);
    memcpy(&reloc,input+relocOffset,sizeof(reloc));
    reloc.BufferId++;
    memcpy(input+relocOffset,&reloc,sizeof(reloc));
    assert(!Nvx3dValidateNvc0Batch(input,inputBytes,&allocation,1,token));

    inputBytes=build_test_batch(input,&allocation);
    memcpy(&reloc,input+relocOffset,sizeof(reloc));
    reloc.BufferOffset=allocation.Bytes-2;
    reloc.Bytes=8;
    memcpy(input+relocOffset,&reloc,sizeof(reloc));
    assert(!Nvx3dValidateNvc0Batch(input,inputBytes,&allocation,1,token));

    inputBytes=build_test_batch(input,&allocation);
    memcpy(&reloc,input+relocOffset,sizeof(reloc));
    reloc.Access=4;
    memcpy(input+relocOffset,&reloc,sizeof(reloc));
    assert(!Nvx3dValidateNvc0Batch(input,inputBytes,&allocation,1,token));

    inputBytes=build_test_batch(input,&allocation);
    memcpy(&reloc,input+relocOffset,sizeof(reloc));
    reloc.Access=0;
    memcpy(input+relocOffset,&reloc,sizeof(reloc));
    assert(!Nvx3dValidateNvc0Batch(input,inputBytes,&allocation,1,token));

    inputBytes=build_test_batch(input,&allocation);
    memcpy(&reloc,input+relocOffset,sizeof(reloc));
    reloc.Reserved[1]=1;
    memcpy(input+relocOffset,&reloc,sizeof(reloc));
    assert(!Nvx3dValidateNvc0Batch(input,inputBytes,&allocation,1,token));

    inputBytes=build_test_batch(input,&allocation);
    allocation.ClientToken=token+1;
    assert(!Nvx3dValidateNvc0Batch(input,inputBytes,&allocation,1,token));
}

static void
test_nvc0_direct_address_validation(void)
{
    uint8_t input[sizeof(NVX_3D_BATCH_HEADER)+
                  sizeof(NVX_3D_BUFFER_REFERENCE)+4*sizeof(uint32_t)];
    NVX_3D_BATCH_HEADER header={0};
    NVX_3D_BUFFER_REFERENCE reference={0};
    NVX_3D_ALLOC_BUFFER allocation={0};
    uint32_t dwords[4]={0};
    uint32_t bytes;
    const uint64_t token=0x123400000001ULL;

    allocation.Size=sizeof(allocation);
    allocation.Version=NVX_3D_ABI_VERSION;
    allocation.Bytes=4096;
    allocation.BufferId=17;
    allocation.GpuVa=0x23000000ULL;
    allocation.ClientToken=token;
    reference.BufferId=allocation.BufferId;
    reference.Access=NVX_3D_RELOC_READ|NVX_3D_RELOC_WRITE;
    header.Size=sizeof(header);
    header.Version=NVX_3D_ABI_VERSION;
    header.DwordCount=3;
    header.BufferReferenceCount=1;
    header.ClientToken=token;
    dwords[0]=Nvx3dNvc0SeqHeader(0x0800U,2U);
    dwords[1]=(uint32_t)(allocation.GpuVa>>32);
    dwords[2]=(uint32_t)allocation.GpuVa;
    bytes=(uint32_t)(sizeof(header)+sizeof(reference)+3*sizeof(uint32_t));
    memcpy(input,&header,sizeof(header));
    memcpy(input+sizeof(header),&reference,sizeof(reference));
    memcpy(input+sizeof(header)+sizeof(reference),dwords,3*sizeof(uint32_t));
    assert(Nvx3dValidateNvc0Batch(input,bytes,&allocation,1,token));

    dwords[0]=Nvx3dNvc0IncOnceHeader(0x0800U,2U);
    memcpy(input+sizeof(header)+sizeof(reference),dwords,3*sizeof(uint32_t));
    assert(Nvx3dValidateNvc0Batch(input,bytes,&allocation,1,token));

    /* Captured Nouveau C797 selector B/C pair: 0x2384 is a byte method
     * offset above 0x1fff and must still validate against a referenced BO. */
    header.DwordCount=4;
    dwords[0]=Nvx3dNvc0SeqHeader(0x2380U,3U);
    dwords[1]=0x100U;
    dwords[2]=(uint32_t)(allocation.GpuVa>>32);
    dwords[3]=(uint32_t)allocation.GpuVa;
    bytes=(uint32_t)(sizeof(header)+sizeof(reference)+4*sizeof(uint32_t));
    memcpy(input,&header,sizeof(header));
    memcpy(input+sizeof(header)+sizeof(reference),dwords,4*sizeof(uint32_t));
    assert(Nvx3dValidateNvc0Batch(input,bytes,&allocation,1,token));
    header.DwordCount=3;
    bytes=(uint32_t)(sizeof(header)+sizeof(reference)+3*sizeof(uint32_t));

    dwords[2]=0;
    memcpy(input+sizeof(header)+sizeof(reference),dwords,3*sizeof(uint32_t));
    assert(!Nvx3dValidateNvc0Batch(input,bytes,&allocation,1,token));
    dwords[2]=(uint32_t)allocation.GpuVa;

    /* NVC0 vertex arrays encode GPU addresses as START_HIGH/START_LOW,
     * rather than ADDRESS_HIGH/ADDRESS_LOW. Validate that the indexed pair
     * is owned and has read access, as on the captured 24-vertex cube draw. */
    {
        uint32_t pairIndex=0xffffffffU,arrayIndex=0xffffffffU;
        const NVX_3D_NVC0_ADDRESS_PAIR *pair;
        header.DwordCount=4;
        reference.Access=NVX_3D_RELOC_READ;
        dwords[0]=Nvx3dNvc0SeqHeader(0x1c00U,3U);
        dwords[1]=0x00001018U; /* enabled, 24-byte vertex stride */
        dwords[2]=0;
        dwords[3]=(uint32_t)(allocation.GpuVa+0x3a8U);
        bytes=(uint32_t)(sizeof(header)+sizeof(reference)+4*sizeof(uint32_t));
        memcpy(input,&header,sizeof(header));
        memcpy(input+sizeof(header),&reference,sizeof(reference));
        memcpy(input+sizeof(header)+sizeof(reference),dwords,4*sizeof(uint32_t));
        assert(Nvx3dNvc0AddressMethodKind(0U,0x1c04U,&pairIndex,
                                         &arrayIndex)==1);
        pair=&Nvx3dNvc0AddressPairs[pairIndex];
        assert(pair->LowMethod==0x1c08U && pair->IndexStride==0x10U &&
               pair->IndexCount==32U && arrayIndex==0U &&
               pair->Access==NVX_3D_RELOC_READ);
        assert(Nvx3dValidateNvc0Batch(input,bytes,&allocation,1,token));
        dwords[3]=(uint32_t)(allocation.GpuVa+allocation.Bytes);
        memcpy(input+sizeof(header)+sizeof(reference),dwords,4*sizeof(uint32_t));
        assert(!Nvx3dValidateNvc0Batch(input,bytes,&allocation,1,token));
    }

    reference.Access=NVX_3D_RELOC_READ|NVX_3D_RELOC_WRITE;
    header.DwordCount=3;
    dwords[0]=Nvx3dNvc0SeqHeader(0x0800U,2U);
    dwords[1]=(uint32_t)(allocation.GpuVa>>32);
    dwords[2]=(uint32_t)allocation.GpuVa;
    bytes=(uint32_t)(sizeof(header)+sizeof(reference)+3*sizeof(uint32_t));
    memcpy(input,&header,sizeof(header));
    memcpy(input+sizeof(header),&reference,sizeof(reference));
    memcpy(input+sizeof(header)+sizeof(reference),dwords,3*sizeof(uint32_t));
    dwords[2]=(uint32_t)(allocation.GpuVa+allocation.Bytes);
    memcpy(input+sizeof(header)+sizeof(reference),dwords,3*sizeof(uint32_t));
    assert(!Nvx3dValidateNvc0Batch(input,bytes,&allocation,1,token));

    dwords[2]=(uint32_t)allocation.GpuVa;
    reference.Access=NVX_3D_RELOC_READ;
    memcpy(input+sizeof(header),&reference,sizeof(reference));
    memcpy(input+sizeof(header)+sizeof(reference),dwords,3*sizeof(uint32_t));
    assert(!Nvx3dValidateNvc0Batch(input,bytes,&allocation,1,token));

    reference.Access=NVX_3D_RELOC_READ|NVX_3D_RELOC_WRITE;
    header.DwordCount=4;
    dwords[0]=Nvx3dNvc0SeqHeader(0x0800U,1U);
    dwords[1]=(uint32_t)(allocation.GpuVa>>32);
    dwords[2]=Nvx3dNvc0SeqHeader(0x0804U,1U);
    dwords[3]=(uint32_t)allocation.GpuVa;
    bytes=(uint32_t)(sizeof(header)+sizeof(reference)+4*sizeof(uint32_t));
    memcpy(input,&header,sizeof(header));
    memcpy(input+sizeof(header),&reference,sizeof(reference));
    memcpy(input+sizeof(header)+sizeof(reference),dwords,4*sizeof(uint32_t));
    assert(!Nvx3dValidateNvc0Batch(input,bytes,&allocation,1,token));

    header.DwordCount=3;
    dwords[0]=Nvx3dNvc0NonIncHeader(0x0800U,2U);
    dwords[1]=(uint32_t)(allocation.GpuVa>>32);
    dwords[2]=(uint32_t)allocation.GpuVa;
    bytes=(uint32_t)(sizeof(header)+sizeof(reference)+3*sizeof(uint32_t));
    memcpy(input,&header,sizeof(header));
    memcpy(input+sizeof(header)+sizeof(reference),dwords,3*sizeof(uint32_t));
    assert(!Nvx3dValidateNvc0Batch(input,bytes,&allocation,1,token));
}

static void
build_nvc0_clear(NVX_3D_NVC0_CLEAR *request)
{
    const uint64_t gpuVa=0x23000000ULL;
    memset(request,0,sizeof(*request));
    request->Size=sizeof(*request);
    request->Version=NVX_3D_ABI_VERSION;
    request->DwordCount=NVX_3D_NVC0_CLEAR_DWORDS;
    request->BufferId=17;
    request->ClientToken=0x1234U;
    request->Dwords[0]=Nvx3dNvc0SeqHeader(0x0d80U,4U);
    request->Dwords[1]=0x3f000000U; /* R = 0.5 */
    request->Dwords[2]=0x3e800000U; /* G = 0.25 */
    request->Dwords[3]=0x3f800000U; /* B = 1.0 */
    request->Dwords[4]=0x3f800000U; /* A = 1.0 */
    request->Dwords[5]=Nvx3dNvc0SeqHeader(0x0ff4U,2U);
    request->Dwords[6]=64U<<16; /* full-width scissor at x=0 */
    request->Dwords[7]=16U<<16; /* full-height scissor at y=0 */
    request->Dwords[8]=Nvx3dNvc0SeqHeader(0x0d6cU,2U);
    request->Dwords[9]=64U<<16; /* full-width clear rect */
    request->Dwords[10]=16U<<16; /* full-height clear rect */
    request->Dwords[11]=Nvx3dNvc0SeqHeader(0x10f8U,1U);
    request->Dwords[12]=0x10U; /* use the validated full-target clear rect */
    request->Dwords[13]=Nvx3dNvc0SeqHeader(0x121cU,1U);
    request->Dwords[14]=1U; /* one render target */
    request->Dwords[15]=Nvx3dNvc0SeqHeader(0x0800U,9U);
    request->Dwords[16]=(uint32_t)(gpuVa>>32);
    request->Dwords[17]=(uint32_t)gpuVa;
    request->Dwords[18]=64U;
    request->Dwords[19]=16U;
    request->Dwords[20]=0xcfU; /* BGRA8 UNORM */
    request->Dwords[21]=0x10U; /* one-GOB block height */
    request->Dwords[22]=1U; /* one layer */
    request->Dwords[23]=65536U/4U;
    request->Dwords[24]=0U; /* base layer */
    request->Dwords[25]=Nvx3dNvc0ImmediateHeader(0x15d0U,0U);
    request->Dwords[26]=Nvx3dNvc0NonIncHeader(0x19d0U,1U);
    request->Dwords[27]=0x3cU; /* RGBA clear only */
}

int main(void)
{
    NVX_3D_ALLOC_BUFFER alloc={0};
    NVX_3D_FREE_BUFFER freeRequest={0};
    NVX_3D_UPLOAD_BUFFER upload={0};
    NVX_3D_DOWNLOAD_BUFFER download={0};
    NVX_3D_PRESENT_COPY present={0};
    NVX_3D_SUBMIT submit={0};
    NVX_3D_WAIT_FENCE wait={0};
    NVX_3D_READBACK readback={0};
    uint32_t readbackPixels[NVX_3D_READBACK_PIXELS];
    NVX_3D_QUERY_CAPS caps;
    NVX_3D_COLOR_SURFACE_LAYOUT surface;
    NVX_3D_DEPTH_SURFACE_LAYOUT depthSurface;
    NVX_3D_NVC0_CLEAR nvc0Clear, nvc0Bad;
    NVX_3D_CLIENT_SESSION clientSession={0};
    NVX_3D_CHANNEL_LEASE channelLease={0};
    uint32_t nvc0Color=0;
    uint32_t information=99;

    {
        NVX_3D_UPLOAD_SPANS r={0};
        NVX_3D_PRESENT_BATCH batch={0};
        uint32_t bytes=sizeof(r)+8U;
        assert(sizeof(r)==544);
        assert(sizeof(batch)==3600);
        r.Size=sizeof(r);r.Version=NVX_3D_ABI_VERSION;
        r.BufferId=r.ClientToken=1;r.Count=2;r.DataBytes=8;
        r.Spans[0].Offset=0;r.Spans[0].Bytes=4;
        r.Spans[1].Offset=4092;r.Spans[1].Bytes=4;
        assert(Nvx3dValidateUploadSpans(&r,bytes,4096));
        assert(!Nvx3dValidateUploadSpans(&r,bytes-1,4096));
        assert(!Nvx3dValidateUploadSpans(&r,bytes,4092));
        r.Spans[1].Offset=0;
        assert(!Nvx3dValidateUploadSpans(&r,bytes,4096));
        r.Spans[1].Offset=2;
        assert(!Nvx3dValidateUploadSpans(&r,bytes,4096));
        r.Spans[1].Offset=4092;r.DataBytes=4;
        assert(!Nvx3dValidateUploadSpans(&r,sizeof(r)+4,4096));
        r.DataBytes=8;r.Count=65;
        assert(!Nvx3dValidateUploadSpans(&r,bytes,4096));
        r.Count=0;
        assert(!Nvx3dValidateUploadSpans(&r,bytes,4096));
        batch.Size=sizeof(batch);batch.Version=NVX_3D_ABI_VERSION;
        batch.Count=2;
        batch.Copies[0].Size=sizeof(batch.Copies[0]);
        batch.Copies[0].Version=NVX_3D_ABI_VERSION;
        batch.Copies[0].BufferId=batch.Copies[0].ClientToken=1;
        batch.Copies[0].SourcePitch=256;
        batch.Copies[0].Width=batch.Copies[0].Height=16;
        batch.Copies[1]=batch.Copies[0];
        batch.Copies[1].DestinationX=16;
        assert(Nvx3dValidatePresentBatch(&batch,sizeof(batch),4096,64,64));
        batch.Copies[1].ClientToken=2;
        assert(!Nvx3dValidatePresentBatch(&batch,sizeof(batch),4096,64,64));
        batch.Copies[1].ClientToken=1;batch.Copies[1].DestinationX=63;
        assert(!Nvx3dValidatePresentBatch(&batch,sizeof(batch),4096,64,64));
        batch.Count=65;
        assert(!Nvx3dValidatePresentBatch(&batch,sizeof(batch),4096,64,64));
    }

    assert(sizeof(NVX_3D_QUERY_CAPS)==56);
    assert(Nvx3dPackPciLocation(0x2aU,0xabU)==
           (NVX_3D_PCI_LOCATION_VALID|0xab2aU));
    assert(sizeof(NVX_3D_ALLOC_BUFFER)==72);
    assert(sizeof(NVX_3D_BATCH_HEADER)==40);
    assert(sizeof(NVX_3D_RELOCATION)==40);
    assert(sizeof(NVX_3D_FREE_BUFFER)==24);
    assert(sizeof(NVX_3D_UPLOAD_BUFFER)==40);
    assert(sizeof(NVX_3D_DOWNLOAD_BUFFER)==40);
    assert(sizeof(NVX_3D_PRESENT_COPY)==56);
    assert(sizeof(NVX_3D_SUBMIT)==80);
    assert(sizeof(NVX_3D_WAIT_FENCE)==24);
    assert(sizeof(NVX_3D_READBACK)==32);
    assert(sizeof(NVX_3D_CLIENT_SESSION)==24);
    assert(sizeof(NVX_3D_CHANNEL_LEASE)==96);
    channelLease.Size=sizeof(channelLease);
    channelLease.Version=NVX_3D_ABI_VERSION;
    channelLease.Operation=NVX_3D_CHANNEL_OPEN;
    channelLease.ClientToken=0x123400000001ULL;
    assert(Nvx3dValidateChannelLease(&channelLease,NVX_3D_CHANNEL_OPEN));
    channelLease.ChannelHandle=7;
    channelLease.GraphicsObjectHandle=8;
    channelLease.ComputeObjectHandle=9;
    channelLease.GraphicsClassEngineId=10;
    channelLease.ComputeClassEngineId=11;
    channelLease.M2mfClassEngineId=12;
    channelLease.CopyClassEngineId=13;
    channelLease.TwoDClassEngineId=14;
    channelLease.GraphicsClassId=15;
    channelLease.ComputeClassId=16;
    channelLease.M2mfClassId=17;
    channelLease.TwoDClassId=18;
    channelLease.CopyClassId=19;
    channelLease.UserdOffset=0x1000;
    channelLease.GpfifoEntries=512;
    channelLease.Operation=NVX_3D_CHANNEL_CLOSE;
    assert(Nvx3dValidateChannelLease(&channelLease,NVX_3D_CHANNEL_CLOSE));
    channelLease.Reserved2=1;
    assert(!Nvx3dValidateChannelLease(&channelLease,NVX_3D_CHANNEL_CLOSE));
    channelLease.Reserved2=0;
    channelLease.ComputeObjectHandle=0;
    assert(!Nvx3dValidateChannelLease(&channelLease,NVX_3D_CHANNEL_CLOSE));
    clientSession.Size=sizeof(clientSession);
    clientSession.Version=NVX_3D_ABI_VERSION;
    clientSession.Operation=NVX_3D_CLIENT_OPEN;
    assert(Nvx3dValidateClientSession(&clientSession,NVX_3D_CLIENT_OPEN));
    clientSession.ClientToken=0x123400000001ULL;
    assert(Nvx3dValidateClientSession(&clientSession,NVX_3D_CLIENT_OPEN));
    clientSession.Operation=NVX_3D_CLIENT_CLOSE;
    assert(Nvx3dValidateClientSession(&clientSession,NVX_3D_CLIENT_CLOSE));
    clientSession.Reserved=1;
    assert(!Nvx3dValidateClientSession(&clientSession,NVX_3D_CLIENT_CLOSE));
    assert(sizeof(NVX_3D_COLOR_SURFACE_LAYOUT)==24);
    assert(sizeof(NVX_3D_NVC0_CLEAR)==152);
    test_nvc0_object_binding_translation();
    test_nvc0_batch_validator();
    test_nvc0_direct_address_validation();

    download.Size=sizeof(download);
    download.Version=NVX_3D_ABI_VERSION;
    download.BufferId=17;
    download.ClientToken=1;
    download.Offset=256;
    download.Bytes=4096;
    assert(Nvx3dValidateDownload(&download,sizeof(download),4096,8192));
    assert(Nvx3dValidateDownload(&download,sizeof(download),8192,8192));
    assert(!Nvx3dValidateDownload(&download,sizeof(download),4095,8192));
    assert(!Nvx3dValidateDownload(&download,sizeof(download),4096,4096));
    assert(!Nvx3dValidateDownload(&download,sizeof(download)-4,4096,8192));
    assert(!Nvx3dValidateDownload(&download,sizeof(download),4096,0));
    download.Offset=2;
    assert(!Nvx3dValidateDownload(&download,sizeof(download),4096,8192));
    download.Offset=256;download.Bytes=4097;
    assert(!Nvx3dValidateDownload(&download,sizeof(download),8192,8192));
    download.Bytes=4094;
    assert(!Nvx3dValidateDownload(&download,sizeof(download),4094,8192));
    download.Bytes=4096;download.Reserved[0]=1;
    assert(!Nvx3dValidateDownload(&download,sizeof(download),4096,8192));
    download.Reserved[0]=0;
    present.Size=sizeof(present);present.Version=NVX_3D_ABI_VERSION;
    present.BufferId=19;present.ClientToken=1;
    present.SourcePitch=1280;present.Width=300;present.Height=200;
    present.SourceX=4;present.SourceY=3;
    present.DestinationX=100;present.DestinationY=50;
    assert(Nvx3dValidatePresentCopy(&present,sizeof(present),
                                   1280U*240U,1920,1080));
    assert(!Nvx3dValidatePresentCopy(&present,sizeof(present)-1,
                                    1280U*240U,1920,1080));
    assert(!Nvx3dValidatePresentCopy(&present,sizeof(present),
                                    255935U,1920,1080));
    present.SourcePitch=1196;
    assert(!Nvx3dValidatePresentCopy(&present,sizeof(present),
                                    1280U*240U,1920,1080));
    present.SourcePitch=1280;present.SourceX=UINT32_MAX;
    assert(!Nvx3dValidatePresentCopy(&present,sizeof(present),
                                    1280U*240U,1920,1080));
    present.SourceX=4;present.DestinationX=1700;
    assert(!Nvx3dValidatePresentCopy(&present,sizeof(present),
                                    1280U*240U,1920,1080));
    present.DestinationX=100;present.Reserved=1;
    assert(!Nvx3dValidatePresentCopy(&present,sizeof(present),
                                    1280U*240U,1920,1080));
    present.Reserved=0;
    assert(Nvx3dDispatch(NVX_3D_OP_DOWNLOAD,&download,sizeof(download),
        readbackPixels,sizeof(readbackPixels),&information,
        0,0,0,0,0,0)==NVX_3D_STATUS_SUCCESS);
    assert(information==download.Bytes);
    assert(Nvx3dDispatch(NVX_3D_OP_DOWNLOAD,&download,sizeof(download),
        readbackPixels,download.Bytes-1,&information,
        0,0,0,0,0,0)==NVX_3D_STATUS_INVALID_PARAMETER);
    assert(Nvx3dNvc0Unorm8(0x00000000U)==0);
    assert(Nvx3dNvc0Unorm8(0x3e800000U)==64);
    assert(Nvx3dNvc0Unorm8(0x3f000000U)==128);
    assert(Nvx3dNvc0Unorm8(0x3f800000U)==255);

    assert(Nvx3dComputeColorSurfaceLayout(64,16,&surface));
    assert(surface.PitchBytes==256&&surface.TileMode==0x10&&
           surface.Bytes==65536&&surface.Reserved==0);
    assert(Nvx3dComputeColorSurfaceLayout(632,453,&surface));
    assert(surface.Width==632&&surface.Height==453&&
           surface.PitchBytes==2560&&surface.TileMode==0x40&&
           surface.Bytes==1310720);
    assert(Nvx3dChipsetFromBoot0(0x17000000U)==0x170U);
    assert(Nvx3dChipsetFromBoot0(0x16000000U)==0x160U);
    assert(Nvx3dChipsetFromBoot0(0x19000000U)==0x190U);
    assert(Nvx3dChipsetFromBoot0(0xffffffffU)==0U);
    assert(Nvx3dTuringColorPixelOffset(0,0,632,0x40)==0);
    assert(Nvx3dTuringColorPixelOffset(1,0,632,0x40)==4);
    assert(Nvx3dTuringColorPixelOffset(0,1,632,0x40)==16);
    assert(Nvx3dTuringColorPixelOffset(0,4,632,0x40)==128);
    assert(Nvx3dTuringColorPixelOffset(4,0,632,0x40)==64);
    assert(Nvx3dTuringColorPixelOffset(8,0,632,0x40)==256);
    assert(Nvx3dTuringColorPixelOffset(0,8,632,0x40)==512);
    assert(Nvx3dTuringColorPixelOffset(0,128,632,0x40)==327680);
    assert(Nvx3dComputeColorSurfaceLayout(4096,4096,&surface));
    assert(surface.PitchBytes==16384&&surface.TileMode==0x40&&
           surface.Bytes==64U*1024U*1024U);
    assert(!Nvx3dComputeColorSurfaceLayout(0,453,&surface));
    assert(!Nvx3dComputeColorSurfaceLayout(632,0,&surface));
    assert(!Nvx3dComputeColorSurfaceLayout(4097,453,&surface));
    assert(!Nvx3dComputeColorSurfaceLayout(4096,4097,&surface));
    assert(!Nvx3dComputeColorSurfaceLayout(4096,4096,NULL));
    assert(Nvx3dComputeDepthSurfaceLayout(64,16,&depthSurface));
    assert(depthSurface.PitchBytes==256&&depthSurface.Bytes==65536);
    assert(Nvx3dComputeDepthSurfaceLayout(632,453,&depthSurface));
    assert(depthSurface.PitchBytes==2560&&depthSurface.Bytes==1179648);
    assert(!Nvx3dComputeDepthSurfaceLayout(4097,453,&depthSurface));
    assert(!Nvx3dComputeDepthSurfaceLayout(632,0,&depthSurface));

    build_nvc0_clear(&nvc0Clear);
    assert(Nvx3dValidateNvc0Clear(&nvc0Clear,sizeof(nvc0Clear),
        0x1234U,0x23000000ULL,65536,64,16,256,0x10,&nvc0Color));
    assert(nvc0Color==0xff8040ffU);
    assert(!Nvx3dValidateNvc0Clear(&nvc0Clear,sizeof(nvc0Clear)-4,
        0x1234U,0x23000000ULL,65536,64,16,256,0x10,&nvc0Color));
    assert(!Nvx3dValidateNvc0Clear(&nvc0Clear,sizeof(nvc0Clear),
        0x1234U,0x23010000ULL,65536,64,16,256,0x10,&nvc0Color));
    assert(!Nvx3dValidateNvc0Clear(&nvc0Clear,sizeof(nvc0Clear),
        0x1234U,0x23000000ULL,65535,64,16,256,0x10,&nvc0Color));
    assert(!Nvx3dValidateNvc0Clear(&nvc0Clear,sizeof(nvc0Clear),
        0x1234U,0x23000000ULL,65536,64,16,260,0x10,&nvc0Color));
    assert(!Nvx3dValidateNvc0Clear(&nvc0Clear,sizeof(nvc0Clear),
        0x1234U,0x23000000ULL,65536,64,16,256,0x20,&nvc0Color));
#define REJECT_NVC0_CLEAR(_word, _value) do { \
        nvc0Bad=nvc0Clear; nvc0Bad.Dwords[(_word)]=(_value); \
        assert(!Nvx3dValidateNvc0Clear(&nvc0Bad,sizeof(nvc0Bad), \
            0x1234U,0x23000000ULL,65536,64,16,256,0x10,&nvc0Color)); \
    } while(0)
    REJECT_NVC0_CLEAR(0,0x40000000U); /* not an NVC0 sequential packet */
    REJECT_NVC0_CLEAR(5,Nvx3dNvc0SeqHeader(0x0ff8U,2U)); /* other method */
    REJECT_NVC0_CLEAR(1,0xbf000000U); /* negative clear component */
    REJECT_NVC0_CLEAR(2,0x7fc00000U); /* NaN component */
    REJECT_NVC0_CLEAR(3,0x3f800001U); /* component above one */
    REJECT_NVC0_CLEAR(6,(64U<<16)|1U); /* partial scissor */
    REJECT_NVC0_CLEAR(7,15U<<16); /* partial scissor */
    REJECT_NVC0_CLEAR(9,(63U<<16)); /* partial clear rectangle */
    REJECT_NVC0_CLEAR(10,(15U<<16)); /* partial clear rectangle */
    REJECT_NVC0_CLEAR(12,0x11U); /* unsupported clear-rectangle control */
    REJECT_NVC0_CLEAR(14,0U); /* no target */
    REJECT_NVC0_CLEAR(17,0x23000004U); /* unvalidated address */
    REJECT_NVC0_CLEAR(18,63U); /* target extent mismatch */
    REJECT_NVC0_CLEAR(20,0U); /* unsupported format */
    REJECT_NVC0_CLEAR(21,0x20U); /* mismatched tiling */
    REJECT_NVC0_CLEAR(22,2U); /* layered target */
    REJECT_NVC0_CLEAR(23,65536U/8U); /* invalid layer stride */
    REJECT_NVC0_CLEAR(24,1U); /* nonzero base layer */
    REJECT_NVC0_CLEAR(25,Nvx3dNvc0ImmediateHeader(0x15d0U,1U));
    REJECT_NVC0_CLEAR(27,0x3dU); /* depth/stencil or extra RT clear */
#undef REJECT_NVC0_CLEAR
    nvc0Bad=nvc0Clear;nvc0Bad.FenceValue=1;
    assert(!Nvx3dValidateNvc0Clear(&nvc0Bad,sizeof(nvc0Bad),
        0x1234U,0x23000000ULL,65536,64,16,256,0x10,NULL));
    nvc0Bad=nvc0Clear;nvc0Bad.Reserved=1;
    assert(!Nvx3dValidateNvc0Clear(&nvc0Bad,sizeof(nvc0Bad),
        0x1234U,0x23000000ULL,65536,64,16,256,0x10,NULL));
    nvc0Bad=nvc0Clear;nvc0Bad.ClientToken++;
    assert(!Nvx3dValidateNvc0Clear(&nvc0Bad,sizeof(nvc0Bad),
        0x1234U,0x23000000ULL,65536,64,16,256,0x10,NULL));
    nvc0Bad=nvc0Clear;nvc0Bad.ClientToken=0;
    assert(!Nvx3dValidateNvc0Clear(&nvc0Bad,sizeof(nvc0Bad),
        0x1234U,0x23000000ULL,65536,64,16,256,0x10,NULL));
    assert(!Nvx3dValidateNvc0Clear(&nvc0Clear,sizeof(nvc0Clear),
        0,0x23000000ULL,65536,64,16,256,0x10,NULL));
    nvc0Bad=nvc0Clear;nvc0Bad.DwordCount++;
    assert(!Nvx3dValidateNvc0Clear(&nvc0Bad,sizeof(nvc0Bad),
        0x1234U,0x23000000ULL,65536,64,16,256,0x10,NULL));

    Nvx3dBuildCaps(&caps,0,0,0,0,0,0,0,0,0);
    assert(caps.Size==sizeof(caps)&&caps.Version==NVX_3D_ABI_VERSION);
    assert(caps.GraphicsClass==0&&caps.PageBytes==NVX_3D_PAGE_BYTES);
    assert(caps.Features==0&&caps.MaxPushDwords==NVX_3D_MAX_PUSH_DWORDS&&
        caps.MaxBufferBytes==NVX_3D_MAX_BUFFER_BYTES);
    Nvx3dBuildOpenRmCaps(&caps);
    assert(caps.Size==sizeof(caps)&&caps.Version==NVX_3D_ABI_VERSION);
    assert(caps.GraphicsClass==0&&
        caps.Features==(NVX_3D_FEATURE_OPENRM_CLIENT|
                        NVX_3D_FEATURE_USER_ALLOC|
                        NVX_3D_FEATURE_DIRECT_MAP|
                        NVX_3D_FEATURE_NVC0_BATCH_SUBMIT|
                        NVX_3D_FEATURE_NVK_EXEC));
    assert(caps.MaxPushDwords==NVX_3D_MAX_PUSH_DWORDS&&
        caps.PageBytes==NVX_3D_PAGE_BYTES&&
        caps.MaxBufferBytes==NVX_3D_MAX_BUFFER_BYTES);
    Nvx3dBuildCaps(&caps,0xc797U,1,1,0,0,1,1,1,1);
    assert(caps.GraphicsClass==0xc797U);
    Nvx3dBuildCaps(&caps,0xc697U,1,1,0,0,1,1,1,1);
    assert(caps.GraphicsClass==0xc697U);
    assert(caps.Features==(NVX_3D_FEATURE_GR_CHANNEL|
        NVX_3D_FEATURE_I2M_VERIFIED|NVX_3D_FEATURE_CLEAR_VERIFIED|
        NVX_3D_FEATURE_USER_ALLOC|NVX_3D_FEATURE_UPLOAD|
        NVX_3D_FEATURE_DOWNLOAD|NVX_3D_FEATURE_FIXED_PROFILE_SUBMIT));
    assert(!(caps.Features&NVX_3D_FEATURE_NVC0_BATCH_SUBMIT));
    assert(Nvx3dDispatch(NVX_3D_OP_QUERY_CAPS,NULL,0,&caps,sizeof(caps),
        &information,1,1,0,0,1,1)==NVX_3D_STATUS_SUCCESS);
    assert(information==sizeof(caps)&&caps.Features!=0);
    assert(Nvx3dDispatch(NVX_3D_OP_QUERY_CAPS,NULL,0,&caps,sizeof(caps)-1,
        &information,1,1,0,0,1,1)==NVX_3D_STATUS_BUFFER_TOO_SMALL);
    assert(information==0);
    assert(Nvx3dDispatch(NVX_3D_OP_QUERY_CAPS,NULL,0,&caps,sizeof(caps),
        &information,1,1,0,1,1,1)==NVX_3D_STATUS_SUCCESS);
    assert(caps.Features==0);

    alloc.Size=sizeof(alloc);alloc.Version=NVX_3D_ABI_VERSION;
    alloc.Usage=3;alloc.Bytes=NVX_3D_DEPTH_TARGET_TOTAL_BYTES;
    assert(Nvx3dValidateAlloc(&alloc));
    assert(Nvx3dComputeColorSurfaceLayout(632,453,&surface));
    alloc.Usage=NVX_3D_USAGE_COLOR_TARGET;alloc.Bytes=surface.Bytes;
    alloc.Width=surface.Width;alloc.Height=surface.Height;
    alloc.PitchBytes=surface.PitchBytes;alloc.TileMode=surface.TileMode;
    assert(Nvx3dValidateAlloc(&alloc));
    alloc.PitchBytes++;
    assert(!Nvx3dValidateAlloc(&alloc));
    alloc.PitchBytes=surface.PitchBytes;alloc.TileMode++;
    assert(!Nvx3dValidateAlloc(&alloc));
    alloc.TileMode=surface.TileMode;alloc.Bytes-=NVX_3D_SURFACE_ALIGNMENT;
    assert(!Nvx3dValidateAlloc(&alloc));
    alloc.Usage=0;alloc.Width=alloc.Height=alloc.PitchBytes=alloc.TileMode=0;
    alloc.Bytes=0x04080000U; /* NVC0 TLS allocation size from nvc0_screen.c. */
    assert(Nvx3dValidateAlloc(&alloc));
    alloc.Bytes=0x10000U;alloc.TileMode=0x20U;alloc.MemoryKind=0xfeU;
    assert(Nvx3dValidateAlloc(&alloc));
    alloc.MemoryKind=0x100U;
    assert(!Nvx3dValidateAlloc(&alloc));
    alloc.MemoryKind=0;alloc.TileMode=0;alloc.Usage=NVX_3D_USAGE_GART_BUFFER;
    alloc.MemoryKind=0xfeU;
    assert(!Nvx3dValidateAlloc(&alloc));
    alloc.MemoryKind=0;alloc.Usage=0;
    alloc.Bytes=surface.Bytes;alloc.Usage|=NVX_3D_USAGE_DEPTH_TARGET;
    assert(!Nvx3dValidateAlloc(&alloc));
    alloc.Usage=3;alloc.Bytes=65536;alloc.Width=alloc.Height=0;
    alloc.PitchBytes=alloc.TileMode=0;
    assert(!Nvx3dValidateAlloc(&alloc));
    alloc.Bytes=NVX_3D_DEPTH_TARGET_TOTAL_BYTES;
    assert(Nvx3dValidateAlloc(&alloc));
    alloc.Usage=7;alloc.Bytes=NVX_3D_DEPTH_TARGET_TOTAL_BYTES;
    assert(Nvx3dValidateAlloc(&alloc));
    alloc.Usage=15;
    assert(Nvx3dValidateAlloc(&alloc));
    alloc.Usage=NVX_3D_USAGE_DEPTH_TARGET|NVX_3D_USAGE_DEPTH_ZF32;
    alloc.Bytes=NVX_3D_DEPTH_TARGET_TOTAL_BYTES;
    assert(Nvx3dValidateAlloc(&alloc));
    assert(Nvx3dComputeDepthSurfaceLayout(632,453,&depthSurface));
    alloc.Width=depthSurface.Width;alloc.Height=depthSurface.Height;
    alloc.PitchBytes=depthSurface.PitchBytes;
    alloc.Bytes=NVX_3D_DEPTH_TARGET_OFFSET+depthSurface.Bytes;
    assert(Nvx3dValidateAlloc(&alloc));
    alloc.PitchBytes++;
    assert(!Nvx3dValidateAlloc(&alloc));
    alloc.PitchBytes=depthSurface.PitchBytes;
    alloc.TileMode=1;
    assert(!Nvx3dValidateAlloc(&alloc));
    alloc.Width=alloc.Height=alloc.PitchBytes=alloc.TileMode=0;
    alloc.Bytes=NVX_3D_DEPTH_TARGET_TOTAL_BYTES;
    alloc.Usage=NVX_3D_USAGE_DEPTH_TARGET|NVX_3D_USAGE_DEPTH_ZF32|
                NVX_3D_USAGE_DEPTH_S8Z24;
    assert(!Nvx3dValidateAlloc(&alloc));
    alloc.Usage=4;assert(!Nvx3dValidateAlloc(&alloc));
    alloc.Usage=8;assert(!Nvx3dValidateAlloc(&alloc));
    alloc.Usage=3;alloc.Bytes=NVX_3D_DEPTH_TARGET_TOTAL_BYTES;
    assert(Nvx3dDispatch(NVX_3D_OP_ALLOC,&alloc,sizeof(alloc),NULL,0,NULL,
        0,0,0,0,0,0)==NVX_3D_STATUS_SUCCESS);
    alloc.Bytes=65535;assert(!Nvx3dValidateAlloc(&alloc));
    alloc.Bytes=NVX_3D_MAX_BUFFER_BYTES+4096;assert(!Nvx3dValidateAlloc(&alloc));
    alloc.Bytes=4096;alloc.BufferId=1;assert(!Nvx3dValidateAlloc(&alloc));

    upload.Size=sizeof(upload);upload.Version=NVX_3D_ABI_VERSION;
    upload.BufferId=1;upload.Offset=128;upload.Bytes=256;upload.ClientToken=1;
    assert(Nvx3dValidateUpload(&upload,sizeof(upload)+upload.Bytes,4096));
    assert(!Nvx3dValidateUpload(&upload,sizeof(upload)+upload.Bytes-1,4096));
    assert(!Nvx3dValidateUpload(&upload,sizeof(upload)+upload.Bytes,383));
    upload.Offset++;
    assert(!Nvx3dValidateUpload(&upload,sizeof(upload)+upload.Bytes,4096));
    upload.Offset--;
    upload.Bytes--;
    assert(!Nvx3dValidateUpload(&upload,sizeof(upload)+upload.Bytes,4096));
    upload.Bytes++;
    upload.Offset=UINT32_MAX-64;
    assert(!Nvx3dValidateUpload(&upload,sizeof(upload)+upload.Bytes,4096));
    upload.Offset=0;upload.Bytes=NVX_3D_MAX_UPLOAD_BYTES+1;
    assert(!Nvx3dValidateUpload(&upload,sizeof(upload)+upload.Bytes,65536));
    upload.Bytes=256;upload.Reserved[0]=1;
    assert(!Nvx3dValidateUpload(&upload,sizeof(upload)+upload.Bytes,4096));
    upload.Reserved[0]=0;

    submit.Size=sizeof(submit);submit.Version=NVX_3D_ABI_VERSION;
    submit.RequestToken=1;
    submit.Operation=NVX_3D_SUBMIT_CLEAR_SURFACE;
    submit.Width=64;submit.Height=16;submit.BufferId=1;
    assert(Nvx3dValidateSubmit(&submit,sizeof(submit),65536));
    submit.Color=0xffffffffU;
    assert(Nvx3dValidateSubmit(&submit,sizeof(submit),65536));
    submit.Color=0x12345678U;
    assert(Nvx3dValidateSubmit(&submit,sizeof(submit),65536));
    submit.Color=0;
    assert(Nvx3dDispatch(NVX_3D_OP_SUBMIT,&submit,sizeof(submit),NULL,0,NULL,
        0,0,0,0,0,0)==NVX_3D_STATUS_SUCCESS);
    submit.Operation=NVX_3D_SUBMIT_TEST_TRIANGLE;
    submit.Color=0x12345678U;
    assert(!Nvx3dValidateSubmit(&submit,sizeof(submit),65536));
    submit.Color=0;
    assert(!Nvx3dValidateSubmit(&submit,sizeof(submit),65535));
    assert(Nvx3dValidateSubmit(&submit,sizeof(submit),65536));
    assert(Nvx3dDispatch(NVX_3D_OP_SUBMIT,&submit,sizeof(submit),NULL,0,NULL,
        0,0,0,0,0,0)==NVX_3D_STATUS_SUCCESS);
    submit.Operation=NVX_3D_SUBMIT_DRAW_TRIANGLE;
    submit.Reserved[0]=2;submit.Color=0xff00ff00U;
    assert(Nvx3dValidateSubmit(&submit,sizeof(submit),65536));
    assert(Nvx3dSubmitVertexBufferId(&submit)==2);
    assert(Nvx3dDispatch(NVX_3D_OP_SUBMIT,&submit,sizeof(submit),NULL,0,NULL,
        0,0,0,0,0,0)==NVX_3D_STATUS_SUCCESS);
    submit.Operation=NVX_3D_SUBMIT_DRAW_TRIANGLE_PRESERVE;
    submit.Color=0xffff0000U;
    assert(Nvx3dValidateSubmit(&submit,sizeof(submit),65536));
    assert(Nvx3dDispatch(NVX_3D_OP_SUBMIT,&submit,sizeof(submit),NULL,0,NULL,
        0,0,0,0,0,0)==NVX_3D_STATUS_SUCCESS);
    submit.Operation=NVX_3D_SUBMIT_DRAW_TRIANGLES;
    submit.Height=36;
    assert(Nvx3dValidateSubmit(&submit,sizeof(submit),65536));
    submit.Height=4;
    assert(!Nvx3dValidateSubmit(&submit,sizeof(submit),65536));
    submit.Height=39;
    assert(!Nvx3dValidateSubmit(&submit,sizeof(submit),65536));
    submit.Height=16;
    submit.Operation=NVX_3D_SUBMIT_CLEAR_DEPTH;
    submit.Color=0;submit.Reserved[0]=0;
    assert(!Nvx3dValidateSubmit(&submit,sizeof(submit),
                                NVX_3D_DEPTH_TARGET_TOTAL_BYTES-1));
    assert(Nvx3dValidateSubmit(&submit,sizeof(submit),
                               NVX_3D_DEPTH_TARGET_TOTAL_BYTES));
    assert(Nvx3dRequiredSubmitBytes(submit.Operation)==
           NVX_3D_DEPTH_TARGET_TOTAL_BYTES);
    submit.Operation=NVX_3D_SUBMIT_DRAW_TRIANGLE_DEPTH;
    submit.Reserved[0]=2;
    assert(!Nvx3dValidateSubmit(&submit,sizeof(submit),
                                NVX_3D_DEPTH_TARGET_TOTAL_BYTES-1));
    assert(Nvx3dValidateSubmit(&submit,sizeof(submit),
                               NVX_3D_DEPTH_TARGET_TOTAL_BYTES));
    assert(Nvx3dDispatch(NVX_3D_OP_SUBMIT,&submit,sizeof(submit),NULL,0,NULL,
        0,0,0,0,0,0)==NVX_3D_STATUS_SUCCESS);
    assert(Nvx3dSubmitVertexBufferId(&submit)==2);
    assert(Nvx3dRequiredSubmitBytes(submit.Operation)==
           NVX_3D_DEPTH_TARGET_TOTAL_BYTES);
    submit.Reserved[0]=1;
    assert(!Nvx3dValidateSubmit(&submit,sizeof(submit),
                                NVX_3D_DEPTH_TARGET_TOTAL_BYTES));
    submit.Reserved[0]=0;submit.Operation=NVX_3D_SUBMIT_CLEAR_DEPTH;
    submit.Color=0x01020304U;
    assert(!Nvx3dValidateSubmit(&submit,sizeof(submit),
                                NVX_3D_DEPTH_TARGET_TOTAL_BYTES));
    submit.Color=0;submit.Reserved[0]=1;
    assert(!Nvx3dValidateSubmit(&submit,sizeof(submit),
                                NVX_3D_DEPTH_TARGET_TOTAL_BYTES));
    submit.Reserved[0]=0;
    submit.Operation=NVX_3D_SUBMIT_DRAW_TRIANGLE_PRESERVE;
    submit.Color=0xffff0000U;
    submit.Reserved[0]=1;
    assert(!Nvx3dValidateSubmit(&submit,sizeof(submit),65536));
    submit.Reserved[0]=0;
    assert(!Nvx3dValidateSubmit(&submit,sizeof(submit),65536));
    submit.Operation=NVX_3D_SUBMIT_TEST_TRIANGLE;submit.Color=0;
    submit.Operation=99;
    assert(!Nvx3dValidateSubmit(&submit,sizeof(submit),65536));
    submit.Operation=NVX_3D_SUBMIT_CLEAR_SURFACE;
    assert(!Nvx3dValidateSubmit(&submit,sizeof(submit),4095));
    submit.Width=65;assert(!Nvx3dValidateSubmit(&submit,sizeof(submit),65536));
    submit.Width=64;submit.Reserved[0]=1;
    assert(!Nvx3dValidateSubmit(&submit,sizeof(submit),65536));
    submit.Reserved[0]=0;
    submit.Operation=NVX_3D_SUBMIT_CLEAR_COLOR_TARGET;
    submit.Width=632;submit.Height=453;submit.Color=0xff204080U;
    assert(Nvx3dComputeColorSurfaceLayout(632,453,&surface));
    assert(Nvx3dValidateSubmit(&submit,sizeof(submit),surface.Bytes));
    submit.Reserved[0]=1;
    assert(!Nvx3dValidateSubmit(&submit,sizeof(submit),surface.Bytes));
    submit.Reserved[0]=0;submit.Width=4097;
    assert(!Nvx3dValidateSubmit(&submit,sizeof(submit),surface.Bytes));
    submit.Operation=NVX_3D_SUBMIT_DRAW_COLOR_TARGET;
    submit.Width=surface.Width;submit.Height=surface.Height;
    submit.Color=0xff20d040U;submit.BufferId=1;
    submit.Reserved[0]=6;submit.Reserved[1]=2;
    submit.Reserved[2]=0;submit.Reserved[3]=surface.TileMode;
    assert(Nvx3dValidateSubmit(&submit,sizeof(submit),surface.Bytes));
    assert(Nvx3dSubmitVertexBufferId(&submit)==2);
    submit.Operation=NVX_3D_SUBMIT_VERIFY_COLOR_TARGET_DRAW;
    assert(Nvx3dValidateSubmit(&submit,sizeof(submit),surface.Bytes));
    submit.Operation=NVX_3D_SUBMIT_DRAW_COLOR_TARGET_DEPTH;
    submit.Reserved[4]=3;submit.Reserved[5]=0;
    assert(Nvx3dValidateSubmit(&submit,sizeof(submit),surface.Bytes));
    assert(Nvx3dDepthModeForOperation(submit.Operation)==5U);
    submit.Operation=NVX_3D_SUBMIT_DRAW_COLOR_TARGET_DEPTH_ATTACH;
    assert(Nvx3dValidateSubmit(&submit,sizeof(submit),surface.Bytes));
    assert(Nvx3dDepthModeForOperation(submit.Operation)==2U);
    submit.Operation=NVX_3D_SUBMIT_DRAW_COLOR_TARGET_DEPTH_TEST_ONLY;
    assert(Nvx3dValidateSubmit(&submit,sizeof(submit),surface.Bytes));
    assert(Nvx3dDepthModeForOperation(submit.Operation)==3U);
    submit.Operation=NVX_3D_SUBMIT_DRAW_COLOR_TARGET_DEPTH;
    submit.Reserved[4]=2;
    assert(!Nvx3dValidateSubmit(&submit,sizeof(submit),surface.Bytes));
    submit.Reserved[4]=3;submit.Reserved[5]=0;
    submit.Operation=NVX_3D_SUBMIT_CLEAR_COLOR_TARGET_DEPTH;
    memset(submit.Reserved,0,sizeof(submit.Reserved));
    assert(Nvx3dValidateSubmit(&submit,sizeof(submit),surface.Bytes));
    submit.Reserved[0]=1;
    assert(!Nvx3dValidateSubmit(&submit,sizeof(submit),surface.Bytes));
    submit.Reserved[0]=0;
    submit.Operation=NVX_3D_SUBMIT_DRAW_COLOR_TARGET;
    submit.Reserved[0]=5;
    assert(!Nvx3dValidateSubmit(&submit,sizeof(submit),surface.Bytes));
    submit.Reserved[0]=6;submit.Reserved[3]=0;
    assert(!Nvx3dValidateSubmit(&submit,sizeof(submit),surface.Bytes));
    submit.Reserved[3]=surface.TileMode;submit.Reserved[1]=0;
    assert(!Nvx3dValidateSubmit(&submit,sizeof(submit),surface.Bytes));

    wait.Size=sizeof(wait);wait.Version=NVX_3D_ABI_VERSION;
    wait.FenceValue=1;wait.TimeoutMs=30000;
    assert(Nvx3dValidateWait(&wait));
    assert(Nvx3dDispatch(NVX_3D_OP_WAIT,&wait,sizeof(wait),NULL,0,NULL,
        0,0,0,0,0,0)==NVX_3D_STATUS_SUCCESS);
    wait.TimeoutMs=30001;assert(!Nvx3dValidateWait(&wait));

    freeRequest.Size=sizeof(freeRequest);freeRequest.Version=NVX_3D_ABI_VERSION;
    freeRequest.BufferId=1;freeRequest.ClientToken=1;
    assert(Nvx3dValidateFree(&freeRequest));
    assert(Nvx3dDispatch(NVX_3D_OP_FREE,&freeRequest,sizeof(freeRequest),NULL,0,
        NULL,0,0,0,0,0,0)==NVX_3D_STATUS_SUCCESS);
    freeRequest.BufferId=0;assert(!Nvx3dValidateFree(&freeRequest));

    readback.Size=sizeof(readback);readback.Version=NVX_3D_ABI_VERSION;
    readback.BufferId=1;readback.Width=NVX_3D_TRIANGLE_WIDTH;
    readback.Height=NVX_3D_TRIANGLE_HEIGHT;
    assert(Nvx3dValidateReadback(&readback,NVX_3D_READBACK_BYTES,
                                 NVX_3D_TRIANGLE_TARGET_BYTES));
    assert(Nvx3dDispatch(NVX_3D_OP_READBACK,&readback,sizeof(readback),
        readbackPixels,sizeof(readbackPixels),&information,0,0,0,0,0,0)==
        NVX_3D_STATUS_SUCCESS);
    assert(information==NVX_3D_READBACK_BYTES);
    assert(!Nvx3dValidateReadback(&readback,NVX_3D_READBACK_BYTES-1,
                                  NVX_3D_TRIANGLE_TARGET_BYTES));
    readback.Width++;
    assert(!Nvx3dValidateReadback(&readback,NVX_3D_READBACK_BYTES,
                                  NVX_3D_TRIANGLE_TARGET_BYTES));
    readback.Width--;
    readback.Reserved[1]=1;
    assert(!Nvx3dValidateReadback(&readback,NVX_3D_READBACK_BYTES,
                                  NVX_3D_TRIANGLE_TARGET_BYTES));
    readback.Reserved[1]=16;
    assert(Nvx3dValidateReadback(&readback,NVX_3D_READBACK_BYTES,
                                  NVX_3D_TRIANGLE_TARGET_BYTES));
    readback.Reserved[0]=1;
    assert(!Nvx3dValidateReadback(&readback,NVX_3D_READBACK_BYTES,
                                  NVX_3D_TRIANGLE_TARGET_BYTES));

    /* NVK_EXEC / NVK_WAIT framing, range policy and GPFIFO encoding. */
    {
        NVX_3D_NVK_EXEC nvk;
        NVX_3D_NVK_EXEC_ENTRY e[2];
        NVX_3D_NVK_WAIT nw;
        NVX_3D_QUERY_CAPS nvkCaps;
        uint32_t nvkBytes=0;
        assert(sizeof(NVX_3D_NVK_EXEC_ENTRY)==16U);
        assert(sizeof(NVX_3D_NVK_EXEC)==24U);
        assert(sizeof(NVX_3D_NVK_EXEC_RESULT)==24U);
        assert(sizeof(NVX_3D_NVK_WAIT)==32U);
        memset(&nvk,0,sizeof(nvk));
        nvk.Size=sizeof(nvk);nvk.Version=NVX_3D_ABI_VERSION;
        nvk.ClientToken=7;nvk.Count=2;
        assert(Nvx3dNvkExecRequiredBytes(&nvk,&nvkBytes));
        assert(nvkBytes==sizeof(nvk)+2U*sizeof(e[0]));
        nvk.Count=0;assert(!Nvx3dNvkExecRequiredBytes(&nvk,&nvkBytes));
        nvk.Count=NVX_3D_NVK_MAX_ENTRIES+1U;
        assert(!Nvx3dNvkExecRequiredBytes(&nvk,&nvkBytes));
        nvk.Count=NVX_3D_NVK_MAX_ENTRIES;
        assert(Nvx3dNvkExecRequiredBytes(&nvk,&nvkBytes));
        nvk.Count=1;nvk.ClientToken=0;
        assert(!Nvx3dNvkExecRequiredBytes(&nvk,&nvkBytes));
        nvk.ClientToken=7;nvk.Reserved=1;
        assert(!Nvx3dNvkExecRequiredBytes(&nvk,&nvkBytes));
        nvk.Reserved=0;nvk.Version++;
        assert(!Nvx3dNvkExecRequiredBytes(&nvk,&nvkBytes));
        nvk.Version--;

        memset(e,0,sizeof(e));
        e[0].GpuVa=0x100000;e[0].Bytes=64;
        e[1].GpuVa=0x200004;e[1].Bytes=4;e[1].Flags=NVX_3D_NVK_ENTRY_NO_PREFETCH;
        assert(Nvx3dValidateNvkExecEntries(e,2));
        e[0].Flags=NVX_3D_NVK_ENTRY_INCOMPLETE;
        assert(Nvx3dValidateNvkExecEntries(e,2));
        assert(!Nvx3dValidateNvkExecEntries(e,1)); /* incomplete w/o successor */
        e[0].Flags=0x4;assert(!Nvx3dValidateNvkExecEntries(e,2));
        e[0].Flags=0;e[0].GpuVa=2;assert(!Nvx3dValidateNvkExecEntries(e,2));
        e[0].GpuVa=0;assert(!Nvx3dValidateNvkExecEntries(e,2));
        e[0].GpuVa=NVX_3D_NVK_VA_LIMIT;assert(!Nvx3dValidateNvkExecEntries(e,2));
        e[0].GpuVa=NVX_3D_NVK_VA_LIMIT-64U; /* last 64 bytes still fit */
        assert(Nvx3dValidateNvkExecEntries(e,2));
        e[0].GpuVa=NVX_3D_NVK_VA_LIMIT-60U; /* misaligned + overruns */
        assert(!Nvx3dValidateNvkExecEntries(e,2));
        e[0].GpuVa=NVX_3D_NVK_VA_LIMIT-32U;e[0].Bytes=64; /* overruns */
        assert(!Nvx3dValidateNvkExecEntries(e,2));
        e[0].GpuVa=0x100000;e[0].Bytes=0;
        assert(!Nvx3dValidateNvkExecEntries(e,2));
        e[0].Bytes=6;assert(!Nvx3dValidateNvkExecEntries(e,2));
        e[0].Bytes=NVX_3D_NVK_MAX_ENTRY_BYTES;
        assert(Nvx3dValidateNvkExecEntries(e,2));
        e[0].Bytes=NVX_3D_NVK_MAX_ENTRY_BYTES+4U;
        assert(!Nvx3dValidateNvkExecEntries(e,2));
        assert(!Nvx3dValidateNvkExecEntries(NULL,1));

        /* GP_ENTRY: GET[31:2], GET_HI[39:32], LENGTH[62:42], SYNC[63]; the
         * PRIV bit (40) and LEVEL (41) are never set. */
        assert(Nvx3dNvkGpEntry(0x12345678ULL,10U,0)==
               (0x12345678ULL|(10ULL<<42)));
        assert(Nvx3dNvkGpEntry(0xab00001000ULL,1U,1)==
               (0x1000ULL|(0xabULL<<32)|(1ULL<<42)|(1ULL<<63)));
        assert(!(Nvx3dNvkGpEntry(NVX_3D_NVK_VA_LIMIT-4U,
                 (1U<<21)-1U,0)&((1ULL<<40)|(1ULL<<41))));

        memset(&nw,0,sizeof(nw));
        nw.Size=sizeof(nw);nw.Version=NVX_3D_ABI_VERSION;
        nw.ClientToken=7;nw.FenceValue=1;nw.TimeoutMs=100;
        assert(Nvx3dValidateNvkWait(&nw));
        nw.ClientToken=0;assert(!Nvx3dValidateNvkWait(&nw));
        nw.ClientToken=7;nw.FenceValue=0;assert(!Nvx3dValidateNvkWait(&nw));
        nw.FenceValue=1;nw.TimeoutMs=30001U;assert(!Nvx3dValidateNvkWait(&nw));
        nw.TimeoutMs=0;nw.Status=1;assert(!Nvx3dValidateNvkWait(&nw));

        /* The new escapes must not collide with any existing code. */
        assert(NVX_ESCAPE_3D_NVK_EXEC!=NVX_ESCAPE_3D_NVK_WAIT);
        assert(NVX_ESCAPE_3D_NVK_EXEC>0x801aU&&NVX_ESCAPE_3D_NVK_WAIT>0x801aU);
        Nvx3dBuildOpenRmCaps(&nvkCaps);
        assert(nvkCaps.Features&NVX_3D_FEATURE_NVK_EXEC);
        assert(nvkCaps.Features&NVX_3D_FEATURE_NVC0_BATCH_SUBMIT);
    }

    puts("3D ABI layout, capabilities, ownership and command checks passed");
    return 0;
}
