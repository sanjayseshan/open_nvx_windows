/* VBE fallback: publish the BIOS's actual format, stride and physical base.
 * No RM or display-engine register programming is performed here. */
#include "nvx_vbe.h"
#include <stddef.h>

#if defined(NVX_NT31)
extern BOOLEAN NTAPI MmIsAddressValid(PVOID VirtualAddress);
#endif

_Static_assert(sizeof(NVX_INT10_ARGS) == 32, "INT10 register ABI");
_Static_assert(sizeof(NVX_INT10_INTERFACE) == (sizeof(void*) == 8 ? 72 : 36), "INT10 service ABI");
_Static_assert(sizeof(VBE_INFO_BLOCK) == 512, "VBE controller ABI");
_Static_assert(sizeof(VBE_MODE_INFO) == 256, "VBE mode ABI");

typedef struct _NVX_VIDEO_CLUT_ENTRY {
    UCHAR Red;
    UCHAR Green;
    UCHAR Blue;
    UCHAR Unused;
} NVX_VIDEO_CLUT_ENTRY;

typedef struct _NVX_VIDEO_CLUT {
    USHORT NumEntries;
    USHORT FirstEntry;
    NVX_VIDEO_CLUT_ENTRY LookupTable[1];
} NVX_VIDEO_CLUT;

BOOLEAN NvxVbeSuccess(VP_STATUS status, ULONG eax)
{
    /* VBE specifies AX, not the undefined high half of EAX. */
    return status == NO_ERROR && (eax & 0xffff) == 0x004f;
}

static BOOLEAN AddMode(PNVX_DEVICE_EXTENSION dev, ULONG id, const VBE_MODE_INFO *v,
                       USHORT version, ULONG64 totalMemoryBytes)
{
    PVIDEO_MODE_INFORMATION m;
    (void)totalMemoryBytes;
    ULONG stride = v->BytesPerScanLine;
    ULONG rb=v->RedMaskSize, gb=v->GreenMaskSize, bb=v->BlueMaskSize;
    ULONG rp=v->RedFieldPosition, gp=v->GreenFieldPosition, bp=v->BlueFieldPosition;
    ULONG64 bytes, base=v->PhysBasePtr;
    ULONG i;
    if (version >= 0x300 && v->LinBytesPerScanLine) {
        stride = v->LinBytesPerScanLine;
        rb=v->LinRedMaskSize;gb=v->LinGreenMaskSize;bb=v->LinBlueMaskSize;
        rp=v->LinRedFieldPosition;gp=v->LinGreenFieldPosition;bp=v->LinBlueFieldPosition;
    }
    if ((v->ModeAttributes & 0x91) != 0x91 ||
        v->NumberOfPlanes != 1 || v->XResolution < 640 || v->YResolution < 480 ||
        (v->BitsPerPixel != 8 && v->BitsPerPixel != 15 &&
         v->BitsPerPixel != 16 && v->BitsPerPixel != 24 &&
         v->BitsPerPixel != 32) ||
        (v->BitsPerPixel == 8 ? v->MemoryModel != 4 : v->MemoryModel != 6) ||
        stride < (ULONG)v->XResolution * ((v->BitsPerPixel + 7) / 8))
        return FALSE;
    if (v->BitsPerPixel != 8 &&
        (!rb || !gb || !bb || rb > 8 || gb > 8 || bb > 8 ||
         rp + rb > v->BitsPerPixel || gp + gb > v->BitsPerPixel ||
         bp + bb > v->BitsPerPixel))
        return FALSE;
    bytes=(ULONG64)stride*v->YResolution;
    if (!base || bytes > 0xffffffffULL || base + bytes > 0x100000000ULL)
        return FALSE;
#if defined(NVX_NT31)
    if (totalMemoryBytes && bytes > totalMemoryBytes)
        return FALSE;
    if (base + ((bytes + 0xfffULL) & ~0xfffULL) > 0x100000000ULL)
        return FALSE;
#endif
#if !defined(NVX_NT31)
    if (base < (ULONG64)dev->PhysicalBar1.QuadPart ||
        base + bytes > (ULONG64)dev->PhysicalBar1.QuadPart + dev->Bar1Length)
        return FALSE;
#else
    /* NT 3.1's BIOS owns adapter selection. Match its reported LFB to any
     * NVIDIA BAR1 found at probe time, then pin this adapter to that match. */
    if (!dev->PhysicalBar1.QuadPart) {
        ULONG candidate;
        for (candidate = 0; candidate < dev->Nt31NvidiaCandidateCount; ++candidate) {
            if (base == (ULONG64)dev->Nt31NvidiaCandidateBar1[candidate].QuadPart) {
                dev->PhysicalBar1 = dev->Nt31NvidiaCandidateBar1[candidate];
                dev->PciBusNumber = dev->Nt31NvidiaCandidateBus[candidate];
                dev->PciSlot = dev->Nt31NvidiaCandidateSlot[candidate];
                dev->DeviceId = dev->Nt31NvidiaCandidateDeviceId[candidate];
                dev->RevisionId = dev->Nt31NvidiaCandidateRevision[candidate];
                LogStr("NVX [VBE/NT31]: BIOS LFB selected NVIDIA 10DE:");
                LogHex(dev->DeviceId);
                LogStr(" at bus ");
                LogHex(dev->PciBusNumber);
                LogStr(" slot ");
                LogHex(dev->PciSlot);
                LogStr(" BAR1 ");
                LogHex(dev->PhysicalBar1.QuadPart);
                LogStr("\n");
                break;
            }
        }
    }
    if (!dev->PhysicalBar1.QuadPart || base != (ULONG64)dev->PhysicalBar1.QuadPart)
        return FALSE;
#endif
    for(i=0;i<dev->NumModes;i++) {
        if(dev->ModeVbeIds[i]==id) return TRUE;
#if defined(NVX_NT31)
        if(dev->Modes[i].VisScreenWidth==v->XResolution &&
           dev->Modes[i].VisScreenHeight==v->YResolution &&
           dev->Modes[i].BitsPerPlane==v->BitsPerPixel)
            return TRUE;
#endif
    }
    if (dev->NumModes==MAX_NVX_MODES) return FALSE;
    i=dev->NumModes++;
    m=&dev->Modes[i];
    VideoPortZeroMemory(m,sizeof(*m));
    /* WINVBE's NT3X miniport ABI encodes mode i as i*8+hzi.  NT 3.1's
     * DDI sends that value back to IOCTL_VIDEO_SET_CURRENT_MODE, where
     * WINVBE divides by eight.  We expose only one BIOS refresh per mode,
     * at hzi 0, but must keep the same encoding for every mode entry. */
    m->Length=sizeof(*m);m->ModeIndex=i*8;
    m->VisScreenWidth=v->XResolution;m->VisScreenHeight=v->YResolution;
    m->ScreenStride=stride;m->NumberOfPlanes=1;m->BitsPerPlane=v->BitsPerPixel;
    m->Frequency=60; /* VBE's default refresh, no custom CRTC requested. */
    m->XMillimeter=320;m->YMillimeter=240;
    m->AttributeFlags=VIDEO_MODE_COLOR|VIDEO_MODE_GRAPHICS;
    if (v->BitsPerPixel == 8) {
        /* WINVBE's NT3X DDI treats 8-bpp modes as managed palettes and
         * scales COLORREF values to the VBE DAC's default six-bit range. */
        m->NumberRedBits=6;m->NumberGreenBits=6;m->NumberBlueBits=6;
        m->AttributeFlags|=VIDEO_MODE_PALETTE_DRIVEN|VIDEO_MODE_MANAGED_PALETTE;
    } else {
        m->NumberRedBits=rb;m->NumberGreenBits=gb;m->NumberBlueBits=bb;
        m->RedMask=((1UL<<rb)-1)<<rp;m->GreenMask=((1UL<<gb)-1)<<gp;
        m->BlueMask=((1UL<<bb)-1)<<bp;
    }
    /* Match WINVBE's NT3X VIDEO_MODE_INFORMATION contract: the bitmap
     * dimensions are visible pixels; ScreenStride carries row padding. */
    m->VideoMemoryBitmapWidth=v->XResolution;
    m->VideoMemoryBitmapHeight=v->YResolution;
    dev->ModeVbeIds[i]=id;
    dev->ModeFramebuffer[i].QuadPart=base;
    LogStr("NVX [VBE]: Mode ");LogHex(id);LogStr(" ");LogHex(v->XResolution);
    LogStr("x");LogHex(v->YResolution);LogStr(" bpp ");LogHex(v->BitsPerPixel);
    LogStr(" stride ");LogHex(stride);LogStr(" physical ");LogHex(base);LogStr("\n");
    return TRUE;
}

#if defined(NVX_NT31)
/* NT 3.1 VideoPort has VideoPortInt10 but predates VideoPortQueryServices.
 * WINVBE (ages2001) uses this same low-memory BIOS buffer convention. */
#define NVX_NT31_VBE_BUFFER 0x4000UL
static BOOLEAN NvxNt31BiosReady(PVOID extension)
{
    VIDEO_X86_BIOS_ARGUMENTS args;
    if (MmIsAddressValid((PVOID)0))
        return TRUE;
    VideoPortZeroMemory(&args, sizeof(args));
    args.Eax = 0x4f03;
    if (VideoPortInt10(extension, &args) != NO_ERROR)
        return FALSE;
    return MmIsAddressValid((PVOID)0);
}

static BOOLEAN NvxNt31BiosCall(PVOID extension, VIDEO_X86_BIOS_ARGUMENTS *args,
                               PVOID buffer, ULONG inputBytes,
                               ULONG outputBytes)
{
    if ((inputBytes || outputBytes) &&
        (!buffer || inputBytes > 512 || outputBytes > 512 ||
         !NvxNt31BiosReady(extension)))
        return FALSE;
    if (inputBytes)
        VideoPortMoveMemory((PVOID)NVX_NT31_VBE_BUFFER, buffer, inputBytes);
    if (inputBytes || outputBytes)
        args->Edi = NVX_NT31_VBE_BUFFER; /* NT 3.1 returns ES = 0. */
    if (VideoPortInt10(extension, args) != NO_ERROR)
        return FALSE;
    if (outputBytes)
        VideoPortMoveMemory(buffer, (PVOID)NVX_NT31_VBE_BUFFER, outputBytes);
    return TRUE;
}

static BOOLEAN NvxNt31ReadLowMemory(PVOID extension, ULONG address,
                                    PVOID buffer, ULONG bytes)
{
    ULONG i;
    if (!bytes || address >= 0x100000UL || bytes > 0x100000UL - address)
        return FALSE;
    if (address >= 0xC0000UL) {
        PNVX_DEVICE_EXTENSION dev = (PNVX_DEVICE_EXTENSION)extension;
        if (address + bytes > 0x100000UL)
            return FALSE;
        if (!dev->Nt31VbeRomVirtual) {
            PHYSICAL_ADDRESS romAddress;
            romAddress.QuadPart = 0xC0000UL;
            dev->Nt31VbeRomVirtual = VideoPortGetDeviceBase(
                extension, romAddress, 0x40000UL, FALSE);
            if (!dev->Nt31VbeRomVirtual)
                return FALSE;
        }
        VideoPortMoveMemory(buffer,
            (PUCHAR)dev->Nt31VbeRomVirtual + address - 0xC0000UL, bytes);
        return TRUE;
    }
    if (address >= 0xA0000UL || bytes > 0xA0000UL - address)
        return FALSE;
    for (i = address & ~0xfffUL; i <= ((address + bytes - 1) & ~0xfffUL); i += 0x1000UL)
        if (!MmIsAddressValid((PVOID)(ULONG_PTR)i))
            return FALSE;
    VideoPortMoveMemory(buffer, (PVOID)(ULONG_PTR)address, bytes);
    return TRUE;
}

static BOOLEAN NvxNt31SetPalette(PVOID extension, const NVX_VIDEO_CLUT *clut,
                                 ULONG count)
{
    ULONG first;
    if (count > clut->NumEntries || clut->FirstEntry > 256 ||
        count > 256 - clut->FirstEntry)
        return FALSE;
    for (first = 0; first < count;) {
        UCHAR palette[128 * 4];
        VIDEO_X86_BIOS_ARGUMENTS args;
        ULONG entries = count - first;
        ULONG i;
        if (entries > 128)
            entries = 128;
        for (i = 0; i < entries; ++i) {
            const NVX_VIDEO_CLUT_ENTRY *entry = &clut->LookupTable[first + i];
            /* VBE 4F09h palette entries are blue, green, red, unused. */
            palette[i * 4 + 0] = entry->Blue >> 2;
            palette[i * 4 + 1] = entry->Green >> 2;
            palette[i * 4 + 2] = entry->Red >> 2;
            palette[i * 4 + 3] = 0;
        }
        VideoPortZeroMemory(&args, sizeof(args));
        args.Eax = 0x4f09;
        args.Ebx = 0; /* set palette data */
        args.Ecx = entries;
        args.Edx = clut->FirstEntry + first;
        if (!NvxNt31BiosCall(extension, &args, palette, entries * 4, 0) ||
            !NvxVbeSuccess(NO_ERROR, args.Eax))
            return FALSE;
        first += entries;
    }
    return TRUE;
}
#endif

BOOLEAN NvxVbeSetColorRegisters(PVOID extension, const VOID *buffer,
                                ULONG bufferLength)
{
#if defined(NVX_NT31)
    PNVX_DEVICE_EXTENSION dev = (PNVX_DEVICE_EXTENSION)extension;
    const NVX_VIDEO_CLUT *clut = (const NVX_VIDEO_CLUT *)buffer;
    ULONG headerLength = offsetof(NVX_VIDEO_CLUT, LookupTable);
    ULONG entriesLength;
    if (!clut || bufferLength < headerLength || clut->FirstEntry > 256 ||
        clut->NumEntries > 256 - clut->FirstEntry)
        return FALSE;
    entriesLength = (ULONG)clut->NumEntries * sizeof(clut->LookupTable[0]);
    if (entriesLength > bufferLength - headerLength)
        return FALSE;
    if (dev->CurrentModeIndex >= dev->NumModes ||
        dev->Modes[dev->CurrentModeIndex].BitsPerPlane != 8)
        return TRUE;
    return NvxNt31SetPalette(extension, clut, clut->NumEntries);
#else
    (void)extension;
    (void)buffer;
    (void)bufferLength;
    return FALSE;
#endif
}

BOOLEAN NvxVbeSetMode(PVOID extension, ULONG index)
{
    PNVX_DEVICE_EXTENSION dev=extension;
    VIDEO_X86_BIOS_ARGUMENTS a;
    VP_STATUS status;
    ULONG id;
    if(index>=dev->NumModes) return FALSE;
#if !defined(NVX_NT31)
    if(dev->NativeDisplayChannelsReady && !dev->NativeDisplayFaulted &&
       index==dev->CurrentModeIndex &&
       dev->ActiveWidth==dev->Modes[index].VisScreenWidth &&
       dev->ActiveHeight==dev->Modes[index].VisScreenHeight &&
       dev->ActiveBpp==dev->Modes[index].BitsPerPlane) {
        LogStr("NVX [VBE]: current native mode already matches; preserving display channels.\n");
        return TRUE;
    }
    /* Once native channels own scanout, hand the request back to the
       caller's native modeset path. INT10 can reset both heads and fail,
       leaving no channels available to restore the old mode. */
    if(dev->NativeDisplayChannelsReady && !dev->NativeDisplayFaulted) {
        LogStr("NVX [VBE]: native channels own scanout; using native modeset.\n");
        return FALSE;
    }
    if(dev->NativeDisplayAttempted || dev->NativeDisplayChannelsReady) {
        LogStr("NVX [VBE]: releasing native channels before BIOS display reset.\n");
        if(!NvxGspReleaseDisplayChannels(dev)) return FALSE;
    }
#endif
    id=dev->ModeVbeIds[index];
    VideoPortZeroMemory(&a,sizeof(a));a.Eax=0x4f02;a.Ebx=id|0x4000;
    status=VideoPortInt10(extension,&a);
    LogStr("NVX [VBE]: SET_MODE ");LogHex(id);LogStr(" status ");LogHex(status);
    LogStr(" EAX ");LogHex(a.Eax);LogStr("\n");
    if(!NvxVbeSuccess(status,a.Eax)) return FALSE;
#if defined(NVX_NT31)
    if (dev->Modes[index].BitsPerPlane == 8) {
        /* The NT3X DDI reports six-bit palette channels and shifts palette
         * values accordingly. Put the BIOS DAC in that format explicitly. */
        VideoPortZeroMemory(&a, sizeof(a));
        a.Eax = 0x4f08;
        a.Ebx = 0x0600; /* set DAC width to six bits */
        status = VideoPortInt10(extension, &a);
        if (!NvxVbeSuccess(status, a.Eax) || ((a.Ebx >> 8) & 0xff) != 6)
            return FALSE;
    }
#endif
    VideoPortZeroMemory(&a,sizeof(a));a.Eax=0x4f03;
    status=VideoPortInt10(extension,&a);
    LogStr("NVX [VBE]: CURRENT_MODE EAX ");LogHex(a.Eax);LogStr(" BX ");LogHex(a.Ebx);LogStr("\n");
    if(!NvxVbeSuccess(status,a.Eax) || (a.Ebx&0x3fff)!=id) return FALSE;
    dev->CurrentModeIndex=index;
    dev->GspScanoutMapped=FALSE;
    dev->ActiveWidth=dev->Modes[index].VisScreenWidth;
    dev->ActiveHeight=dev->Modes[index].VisScreenHeight;
    dev->ActiveBpp=dev->Modes[index].BitsPerPlane;
    dev->ActiveFreq=dev->Modes[index].Frequency;
    return TRUE;
}

BOOLEAN NvxVbeResetMode(PVOID extension)
{
#if defined(NVX_NT31)
    PNVX_DEVICE_EXTENSION dev = (PNVX_DEVICE_EXTENSION)extension;
    VIDEO_X86_BIOS_ARGUMENTS args;
    VP_STATUS status;

    /* Match WINVBE's ResetDevice behavior before NT 3.1 hands the VGA
     * hardware to a full-screen DOS/VDM or another display client. */
    VideoPortZeroMemory(&args, sizeof(args));
    args.Eax = 0x0003; /* BIOS text mode 80x25 */
    status = VideoPortInt10(extension, &args);
    if (status != NO_ERROR)
        return FALSE;
    dev->ActiveWidth = 0;
    dev->ActiveHeight = 0;
    dev->ActiveBpp = 0;
    dev->ActiveFreq = 0;
    dev->GspScanoutMapped = FALSE;
    return TRUE;
#else
    (void)extension;
    return FALSE;
#endif
}

static BOOLEAN NvxVbeEnumerate(PVOID extension, BOOLEAN recoverNative)
{
#if defined(NVX_NT31)
    PNVX_DEVICE_EXTENSION dev = (PNVX_DEVICE_EXTENSION)extension;
    VIDEO_X86_BIOS_ARGUMENTS args;
    VBE_INFO_BLOCK info;
    VBE_MODE_INFO mode;
    USHORT modeList[512];
    ULONG listAddress, count = 0, i;
    dev->NumModes = 0;
    VideoPortZeroMemory(&info, sizeof(info));
    info.VbeSignature[0] = 'V'; info.VbeSignature[1] = 'B';
    info.VbeSignature[2] = 'E'; info.VbeSignature[3] = '2';
    VideoPortZeroMemory(&args, sizeof(args));
    args.Eax = 0x4f00;
    if (!NvxNt31BiosCall(extension, &args, &info, sizeof(info), sizeof(info)) ||
        !NvxVbeSuccess(NO_ERROR, args.Eax) || info.VbeSignature[0] != 'V' ||
        info.VbeSignature[1] != 'E' || info.VbeSignature[2] != 'S' ||
        info.VbeSignature[3] != 'A' || info.VbeVersion < 0x200)
        return FALSE;
    listAddress = ((ULONG)(info.VideoModePtr >> 16) << 4) +
                  (USHORT)info.VideoModePtr;
    for (i = 0; i < 512; ++i) {
        if (!NvxNt31ReadLowMemory(extension, listAddress + i * sizeof(USHORT),
                                  &modeList[i], sizeof(USHORT)))
            return FALSE;
        if (modeList[i] == 0xffff) { count = i; break; }
    }
    if (!count)
        return FALSE;
    for (i = 0; i < count && dev->NumModes < MAX_NVX_MODES; ++i) {
        VideoPortZeroMemory(&mode, sizeof(mode));
        VideoPortZeroMemory(&args, sizeof(args));
        args.Eax = 0x4f01;
        args.Ecx = modeList[i];
        if (NvxNt31BiosCall(extension, &args, &mode, 0, sizeof(mode)) &&
            NvxVbeSuccess(NO_ERROR, args.Eax))
            (void)AddMode(dev, modeList[i], &mode, info.VbeVersion,
                          (ULONG64)info.TotalMemory << 16);
    }
    (void)recoverNative;
    if (!dev->NumModes) {
        LogStr("NVX [VBE/NT31]: BIOS reported no verified linear modes.\n");
        return FALSE;
    }
    return TRUE;
#else
    PNVX_DEVICE_EXTENSION dev=extension;
    NVX_INT10_INTERFACE api;
    NVX_INT10_ARGS a;
    VBE_INFO_BLOCK info;
    VBE_MODE_INFO mode;
    USHORT seg=0,off=0,list[512];
    ULONG size=512,i,count=0;
    VP_STATUS status;
    BOOLEAN allocated=FALSE;
    dev->NumModes=0;
    VideoPortZeroMemory(&api,sizeof(api));api.Size=sizeof(api);api.Version=1;
    status=VideoPortQueryServices(extension,4,&api); /* VideoPortServicesInt10 */
    LogStr("NVX [VBE]: INT10 service status ");LogHex(status);LogStr("\n");
    if(status!=NO_ERROR) return FALSE;
    LogStr("NVX [VBE]: api fn ptrs Alloc=");LogHex((unsigned long long)api.Allocate);
    LogStr(" Call=");LogHex((unsigned long long)api.Call);
    LogStr(" Ctx=");LogHex((unsigned long long)api.Context);LogStr("\n");
    if(!api.Allocate || !api.Free || !api.Read || !api.Write || !api.Call) goto done;
    status=api.Allocate(api.Context,&seg,&off,&size);
    LogStr("NVX [VBE]: api.Allocate status=");LogHex(status);
    LogStr(" seg=");LogHex(seg);LogStr(" off=");LogHex(off);LogStr(" size=");LogHex(size);LogStr("\n");
    if(status!=NO_ERROR) goto done;
    allocated=TRUE;
    if(size<512) goto done;
    VideoPortZeroMemory(&info,sizeof(info));
    info.VbeSignature[0]='V';info.VbeSignature[1]='B';info.VbeSignature[2]='E';info.VbeSignature[3]='2';
    status=api.Write(api.Context,seg,off,&info,sizeof(info));
    LogStr("NVX [VBE]: api.Write status=");LogHex(status);LogStr("\n");
    if(status!=NO_ERROR) goto done;
    VideoPortZeroMemory(&a,sizeof(a));a.Eax=0x4f00;a.SegEs=seg;a.Edi=off;
    status=api.Call(api.Context,&a);
    LogStr("NVX [VBE]: CONTROLLER EAX ");LogHex(a.Eax);LogStr(" status=");LogHex(status);LogStr("\n");
    if(!NvxVbeSuccess(status,a.Eax) || api.Read(api.Context,seg,off,&info,sizeof(info))!=NO_ERROR ||
       info.VbeSignature[0]!='V' || info.VbeSignature[1]!='E' ||
       info.VbeSignature[2]!='S' || info.VbeSignature[3]!='A' || info.VbeVersion<0x200) goto done;
    /* Copy the list before reusing the BIOS buffer; BIOS may place it there. */
    for(i=0;i<512;i++) {
        ULONG linear=((info.VideoModePtr>>16)<<4)+(info.VideoModePtr&0xffff)+i*2;
        if(linear>0xffffe || api.Read(api.Context,(USHORT)(linear>>4),(USHORT)(linear&15),&list[i],2)!=NO_ERROR) goto done;
        if(list[i]==0xffff) { count=i;break; }
    }
    if(!count) goto done;
    for(i=0;i<count && dev->NumModes<MAX_NVX_MODES;i++) {
        VideoPortZeroMemory(&mode,sizeof(mode));
        if(api.Write(api.Context,seg,off,&mode,sizeof(mode))!=NO_ERROR) break;
        VideoPortZeroMemory(&a,sizeof(a));a.Eax=0x4f01;a.Ecx=list[i];a.SegEs=seg;a.Edi=off;
        status=api.Call(api.Context,&a);
        if(NvxVbeSuccess(status,a.Eax) && api.Read(api.Context,seg,off,&mode,sizeof(mode))==NO_ERROR)
            AddMode(dev,list[i],&mode,info.VbeVersion,
                    (ULONG64)info.TotalMemory << 16);
    }
    /* Some VBE BIOSes report mode 0x177 as 1920x1080x32. On the second
       degraded-list attempt, query it directly; never invent its metadata. */
    if(recoverNative && dev->NumModes<=4) {
        VideoPortZeroMemory(&mode,sizeof(mode));
        if(api.Write(api.Context,seg,off,&mode,sizeof(mode))==NO_ERROR) {
            VideoPortZeroMemory(&a,sizeof(a));a.Eax=0x4f01;a.Ecx=0x177;
            a.SegEs=seg;a.Edi=off;
            status=api.Call(api.Context,&a);
            if(NvxVbeSuccess(status,a.Eax) &&
               api.Read(api.Context,seg,off,&mode,sizeof(mode))==NO_ERROR &&
               mode.XResolution==1920 && mode.YResolution==1080 && mode.BitsPerPixel==32) {
                ULONG oldCount=dev->NumModes,oldIndex=dev->CurrentModeIndex;
                LogStr("NVX [VBE]: native candidate attrs=");LogHex(mode.ModeAttributes);
                LogStr(" pitch=");LogHex(mode.LinBytesPerScanLine);
                LogStr(" base=");LogHex(mode.PhysBasePtr);LogStr("\n");
                /* Some NVIDIA BIOSes clear only the advertised support bit
                   when the mode is omitted. Keep every format/range check,
                   and require an actual successful SET/CURRENT_MODE trial. */
                mode.ModeAttributes|=1;
                if(AddMode(dev,0x177,&mode,info.VbeVersion,
                           (ULONG64)info.TotalMemory << 16) &&
                   dev->NumModes>oldCount) {
                    if(NvxVbeSetMode(extension,dev->NumModes-1)) {
                        LogStr("NVX [VBE]: recovered 1080p with verified BIOS SET/CURRENT_MODE.\n");
                    } else {
                        dev->NumModes=oldCount;
                        LogStr("NVX [VBE]: native mode-set refused; restoring fallback.\n");
                        if(!NvxVbeSetMode(extension,oldIndex<oldCount?oldIndex:0)) {
                            dev->NumModes=0;goto done;
                        }
                    }
                } else LogStr("NVX [VBE]: native metadata fails format/aperture validation.\n");
            } else LogStr("NVX [VBE]: BIOS rejected direct 1080p query; retaining verified fallback.\n");
        }
    }
done:
    if(allocated) api.Free(api.Context,seg,off);
    if(api.Dereference) api.Dereference(api.Context);
    if(!dev->NumModes) {
        LogStr("NVX [VBE]: No verified linear modes; refusing guessed framebuffer geometry.\n");
        return FALSE;
    }
    return TRUE;
#endif
}

BOOLEAN NvxVbeInitialize(PVOID extension)
{
    PNVX_DEVICE_EXTENSION dev=extension;
#if defined(NVX_NT31)
    /* NT 3.1 exposes the real-mode BIOS buffer in the CSRSS address space.
     * WINVBE therefore waits until the display DDI requests modes rather
     * than calling INT 10h from HwInitialize.  The DDI selects the initial
     * mode later through IOCTL_VIDEO_SET_CURRENT_MODE. */
    (void)dev;
    return NvxVbeEnumerate(extension, FALSE);
#else
    ULONG attempt;
    for(attempt=0;attempt<2;attempt++) {
        ULONG i,initial=0;
        if(!NvxVbeEnumerate(extension,attempt!=0)) return FALSE;
        for(i=1;i<dev->NumModes;i++) {
            const VIDEO_MODE_INFORMATION *m=&dev->Modes[i], *b=&dev->Modes[initial];
            ULONG64 area=(ULONG64)m->VisScreenWidth*m->VisScreenHeight;
            ULONG64 best=(ULONG64)b->VisScreenWidth*b->VisScreenHeight;
            if(area<best || (area==best && m->BitsPerPlane>b->BitsPerPlane)) initial=i;
        }
        if(!NvxVbeSetMode(extension,initial)) return FALSE;
        if(attempt==0 && dev->NumModes==4) {
            LogStr("NVX [VBE]: Four-mode degraded list; retrying controller discovery after verified mode set.\n");
            continue;
        }
        return TRUE;
    }
    return TRUE;
#endif
}
