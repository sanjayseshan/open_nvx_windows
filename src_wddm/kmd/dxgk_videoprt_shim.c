#include <stdint.h>
#include <stddef.h>

/*
 * videoprt.sys-over-dxgkrnl.sys + ntoskrnl.exe shim for src_driver/ OpenRM 535 + NVKMS.
 * Provides all VideoPort* symbols from src_driver/videoprt.def for WDDM 1.0 KMD.
 */

extern void *__stdcall ExAllocatePoolWithTag(uint32_t PoolType, size_t NumberOfBytes, uint32_t Tag);
extern void __stdcall ExFreePoolWithTag(void *P, uint32_t Tag);

uint32_t __stdcall VideoPortInitialize(void *Argument1, void *Argument2,
                                       void *HwInitializationData, void *HwContext)
{
    (void)Argument1;
    (void)Argument2;
    (void)HwInitializationData;
    (void)HwContext;
    return 0;
}

void __stdcall VideoPortZeroMemory(void *Destination, uint32_t Length)
{
    uint8_t *p = (uint8_t *)Destination;
    for (uint32_t i = 0; i < Length; ++i)
        p[i] = 0;
}

void __stdcall VideoPortMoveMemory(void *Destination, const void *Source, uint32_t Length)
{
    uint8_t *dst = (uint8_t *)Destination;
    const uint8_t *src = (const uint8_t *)Source;
    for (uint32_t i = 0; i < Length; ++i)
        dst[i] = src[i];
}

void *__stdcall VideoPortGetDeviceBase(void *HwDeviceExtension, uint64_t IoAddress,
                                       uint32_t NumberOfUchars, uint8_t InIoSpace)
{
    (void)HwDeviceExtension;
    (void)IoAddress;
    (void)NumberOfUchars;
    (void)InIoSpace;
    return NULL;
}

void __stdcall VideoPortFreeDeviceBase(void *HwDeviceExtension, void *MappedAddress)
{
    (void)HwDeviceExtension;
    (void)MappedAddress;
}

uint32_t __stdcall VideoPortMapMemory(void *HwDeviceExtension, uint64_t PhysicalAddress,
                                      uint32_t *Length, uint8_t *InIoSpace, void **VirtualAddress)
{
    (void)HwDeviceExtension;
    (void)PhysicalAddress;
    (void)Length;
    (void)InIoSpace;
    if (VirtualAddress)
        *VirtualAddress = NULL;
    return 1;
}

uint32_t __stdcall VideoPortUnmapMemory(void *HwDeviceExtension, void *VirtualAddress, void *ProcessHandle)
{
    (void)HwDeviceExtension;
    (void)VirtualAddress;
    (void)ProcessHandle;
    return 0;
}

uint32_t __stdcall VideoPortGetBusData(void *HwDeviceExtension, uint32_t BusDataType,
                                       uint32_t SlotNumber, void *Buffer,
                                       uint32_t Offset, uint32_t Length)
{
    (void)HwDeviceExtension;
    (void)BusDataType;
    (void)SlotNumber;
    (void)Buffer;
    (void)Offset;
    (void)Length;
    return 0;
}

uint32_t __stdcall VideoPortSetBusData(void *HwDeviceExtension, uint32_t BusDataType,
                                       uint32_t SlotNumber, void *Buffer,
                                       uint32_t Offset, uint32_t Length)
{
    (void)HwDeviceExtension;
    (void)BusDataType;
    (void)SlotNumber;
    (void)Buffer;
    (void)Offset;
    (void)Length;
    return 0;
}

void VideoPortDebugPrint(uint32_t DebugPrintLevel, const char *DebugMessage, ...)
{
    (void)DebugPrintLevel;
    (void)DebugMessage;
}

uint32_t __stdcall VideoPortVerifyAccessRanges(void *HwDeviceExtension, uint32_t NumAccessRanges, void *AccessRanges)
{
    (void)HwDeviceExtension;
    (void)NumAccessRanges;
    (void)AccessRanges;
    return 0;
}

uint32_t __stdcall VideoPortGetAccessRanges(void *HwDeviceExtension, uint32_t NumRequestedResources,
                                            void *RequestedResources, uint32_t NumAccessRanges,
                                            void *AccessRanges, void *VendorId, void *DeviceId,
                                            uint32_t *Slot)
{
    (void)HwDeviceExtension;
    (void)NumRequestedResources;
    (void)RequestedResources;
    (void)NumAccessRanges;
    (void)AccessRanges;
    (void)VendorId;
    (void)DeviceId;
    (void)Slot;
    return 1;
}

uint8_t __stdcall VideoPortQueueDpc(void *HwDeviceExtension, void *CallbackRoutine, void *Context)
{
    (void)HwDeviceExtension;
    (void)CallbackRoutine;
    (void)Context;
    return 0;
}

uint32_t __stdcall VideoPortInt10(void *HwDeviceExtension, void *BiosArguments)
{
    (void)HwDeviceExtension;
    (void)BiosArguments;
    return 1;
}

void *__stdcall VideoPortAllocateCommonBuffer(void *HwDeviceExtension, void *VpDmaAdapter,
                                              size_t DesiredLength, uint64_t *LogicalAddress,
                                              uint8_t CacheEnabled, void *Reserved)
{
    (void)HwDeviceExtension;
    (void)VpDmaAdapter;
    (void)DesiredLength;
    (void)CacheEnabled;
    (void)Reserved;
    if (LogicalAddress)
        *LogicalAddress = 0;
    return NULL;
}

void __stdcall VideoPortFreeCommonBuffer(void *HwDeviceExtension, void *VpDmaAdapter,
                                         size_t Length, uint64_t LogicalAddress,
                                         void *VirtualAddress, uint8_t CacheEnabled)
{
    (void)HwDeviceExtension;
    (void)VpDmaAdapter;
    (void)Length;
    (void)LogicalAddress;
    (void)VirtualAddress;
    (void)CacheEnabled;
}

void __stdcall VideoPortStallExecution(uint32_t Microseconds)
{
    volatile uint32_t count = Microseconds * 100;
    while (count--) {
    }
}

uint32_t __stdcall VideoPortCreateEvent(void *HwDeviceExtension, uint32_t EventFlag,
                                        void *Unused, void **ppEvent)
{
    (void)HwDeviceExtension;
    (void)EventFlag;
    (void)Unused;
    if (ppEvent)
        *ppEvent = NULL;
    return 0;
}

uint32_t __stdcall VideoPortDeleteEvent(void *HwDeviceExtension, void *pEvent)
{
    (void)HwDeviceExtension;
    (void)pEvent;
    return 0;
}

int32_t __stdcall VideoPortSetEvent(void *HwDeviceExtension, void *pEvent)
{
    (void)HwDeviceExtension;
    (void)pEvent;
    return 0;
}

void __stdcall VideoPortClearEvent(void *HwDeviceExtension, void *pEvent)
{
    (void)HwDeviceExtension;
    (void)pEvent;
}

uint32_t __stdcall VideoPortWaitForSingleObject(void *HwDeviceExtension, void *Object, void *Timeout)
{
    (void)HwDeviceExtension;
    (void)Object;
    (void)Timeout;
    return 0;
}

uint64_t __stdcall VideoPortQueryPerformanceCounter(void *HwDeviceExtension, uint64_t *PerformanceFrequency)
{
    (void)HwDeviceExtension;
    if (PerformanceFrequency)
        *PerformanceFrequency = 10000000ULL;
    return 0;
}

uint32_t __stdcall VideoPortReadRegisterUlong(volatile uint32_t *Register)
{
    return *Register;
}

void __stdcall VideoPortWriteRegisterUlong(volatile uint32_t *Register, uint32_t Value)
{
    *Register = Value;
}

uint8_t __stdcall VideoPortReadRegisterUchar(volatile uint8_t *Register)
{
    return *Register;
}

void __stdcall VideoPortWriteRegisterUchar(volatile uint8_t *Register, uint8_t Value)
{
    *Register = Value;
}

void *__stdcall VideoPortGetDmaAdapter(void *HwDeviceExtension, void *VpDeviceDescription)
{
    (void)HwDeviceExtension;
    (void)VpDeviceDescription;
    return NULL;
}

void __stdcall VideoPortPutDmaAdapter(void *HwDeviceExtension, void *VpDmaAdapter)
{
    (void)HwDeviceExtension;
    (void)VpDmaAdapter;
}

uint32_t __stdcall VideoPortQueryServices(void *HwDeviceExtension, uint32_t ServicesType, void *Services)
{
    (void)HwDeviceExtension;
    (void)ServicesType;
    (void)Services;
    return 1;
}

uint32_t __stdcall VideoPortCreateSecondaryDisplay(void *HwDeviceExtension,
                                                   void **SecondaryDeviceExtension,
                                                   uint32_t Flag)
{
    (void)HwDeviceExtension;
    (void)SecondaryDeviceExtension;
    (void)Flag;
    return 1;
}

uint32_t __stdcall VideoPortEnumerateChildren(void *HwDeviceExtension, void *Reserved)
{
    (void)HwDeviceExtension;
    (void)Reserved;
    return 0;
}

void *__stdcall VideoPortAllocatePool(void *HwDeviceExtension, uint32_t PoolType,
                                      size_t NumberOfBytes, uint32_t Tag)
{
    (void)HwDeviceExtension;
    return ExAllocatePoolWithTag(PoolType, NumberOfBytes, Tag);
}

void __stdcall VideoPortFreePool(void *HwDeviceExtension, void *Ptr)
{
    (void)HwDeviceExtension;
    if (Ptr)
        ExFreePoolWithTag(Ptr, 0);
}

uint32_t __stdcall VideoPortCreateSpinLock(void *HwDeviceExtension, void **SpinLock)
{
    (void)HwDeviceExtension;
    if (SpinLock)
        *SpinLock = NULL;
    return 0;
}

uint32_t __stdcall VideoPortDeleteSpinLock(void *HwDeviceExtension, void *SpinLock)
{
    (void)HwDeviceExtension;
    (void)SpinLock;
    return 0;
}

void __stdcall VideoPortAcquireSpinLock(void *HwDeviceExtension, void *SpinLock, uint8_t *OldIrql)
{
    (void)HwDeviceExtension;
    (void)SpinLock;
    if (OldIrql)
        *OldIrql = 0;
}

void __stdcall VideoPortReleaseSpinLock(void *HwDeviceExtension, void *SpinLock, uint8_t NewIrql)
{
    (void)HwDeviceExtension;
    (void)SpinLock;
    (void)NewIrql;
}

uint8_t __stdcall VideoPortGetCurrentIrql(void)
{
    return 0;
}

void __stdcall VideoPortQuerySystemTime(uint64_t *CurrentTime)
{
    if (CurrentTime)
        *CurrentTime = 0;
}

uint32_t __stdcall VideoPortGetRegistryParameters(void *HwDeviceExtension, void *ParameterName,
                                                  uint8_t IsParameterFileName, void *GetRegistryRoutine,
                                                  void *Context)
{
    (void)HwDeviceExtension;
    (void)ParameterName;
    (void)IsParameterFileName;
    (void)GetRegistryRoutine;
    (void)Context;
    return 1;
}

uint32_t __stdcall VideoPortSetRegistryParameters(void *HwDeviceExtension, void *ValueName,
                                                  void *ValueData, uint32_t ValueLength)
{
    (void)HwDeviceExtension;
    (void)ValueName;
    (void)ValueData;
    (void)ValueLength;
    return 1;
}

extern void nvx_wddm_serial_puts(const char *s);

void LogStr(const char *s)
{
    nvx_wddm_serial_puts(s);
}

void LogHex(uint64_t val)
{
    char buf[19];
    buf[0] = '0';
    buf[1] = 'x';
    for (int i = 0; i < 16; ++i) {
        uint8_t nib = (uint8_t)((val >> ((15 - i) * 4)) & 0xF);
        buf[2 + i] = (char)(nib < 10 ? ('0' + nib) : ('a' + nib - 10));
    }
    buf[18] = '\0';
    nvx_wddm_serial_puts(buf);
}

void NvxOpenRmGpuLockReleased(void *owner)
{
    (void)owner;
}

void NvxFlushDmaRange(void *addr, size_t len)
{
    (void)addr;
    (void)len;
}

void NvxOpenRmTrace(const char *msg, uint64_t a, uint64_t b)
{
    (void)a;
    (void)b;
    if (msg)
        nvx_wddm_serial_puts(msg);
}

void NvxGspLogDisplayChannelState(void *owner, uint32_t head)
{
    (void)owner;
    (void)head;
}

uint8_t NvxGspVerifyDisplays(void *owner)
{
    (void)owner;
    return 1;
}

void nvx_nvkms_detach(void *owner)
{
    (void)owner;
}

uint32_t Nvx3dBindOpenRmClient(void *owner, uint32_t hClient)
{
    (void)owner;
    (void)hClient;
    return 0;
}

uint8_t Nvx3dOpenRmValidateCurrentSession(void *owner)
{
    (void)owner;
    return 1;
}

void *dpMalloc(size_t size)
{
    return ExAllocatePoolWithTag(0, size, 0x44504D41);
}

void dpFree(void *ptr)
{
    if (ptr)
        ExFreePoolWithTag(ptr, 0);
}

uint8_t nvx_dplib_attach_begin(void *owner, uint32_t displayId, uint32_t head, const void *timing)
{
    (void)owner;
    (void)displayId;
    (void)head;
    (void)timing;
    return 1;
}

void nvx_dplib_attach_end(void *owner, uint32_t displayId, uint8_t cancelled)
{
    (void)owner;
    (void)displayId;
    (void)cancelled;
}

void nvx_dplib_shutdown(void *owner)
{
    (void)owner;
}
