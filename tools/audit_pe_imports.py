#!/usr/bin/env python3
"""Audit a PE DLL's imports against an OS floor.
usage: audit_pe_imports.py <arch: x86_64|i686> <dll> <floor: win2000|xp|nt4|win98>
Exit 1 when the DLL imports something the floor OS does not export (and no local
compat object resolved it). Lists are the APIs known to be missing, not a full
export table: extend them when a new import shows up on a real guest."""
import re, subprocess, sys
arch, path, floor = sys.argv[1:4]
VISTA = {"InitializeSRWLock","AcquireSRWLockExclusive","ReleaseSRWLockExclusive","AcquireSRWLockShared",
         "ReleaseSRWLockShared","TryAcquireSRWLockExclusive","InitializeConditionVariable","SleepConditionVariableCS",
         "SleepConditionVariableSRW","WakeConditionVariable","WakeAllConditionVariable","GetTickCount64",
         "InitOnceExecuteOnce","InitOnceBeginInitialize","InitOnceComplete","GetLogicalProcessorInformationEx",
         "CreateSymbolicLinkW","CancelIoEx","WaitOnAddress","WakeByAddressSingle","WakeByAddressAll",
         "GetSystemTimePreciseAsFileTime","SetThreadStackGuarantee","CreateWaitableTimerExW","SetFileInformationByHandle",
         "GetFileInformationByHandleEx","GetFinalPathNameByHandleW","FlsAlloc_ex","CreateEventExW","CreateMutexExW",
         "CreateSemaphoreExW","GetCurrentProcessorNumberEx","SetThreadDescription","QueryUnbiasedInterruptTime"}
WIN2000 = {"GetFileSizeEx", "GetModuleHandleExA", "GetModuleHandleExW",
           "GetNativeSystemInfo", "GetProcessId", "GetSystemTimes",
           "GetThreadId", "IsDebuggerPresent", "GetConsoleWindow",
           "TryEnterCriticalSection", "GetComputerNameExA", "GetComputerNameExW"}
# GetProcessAffinityMask is available on Win95/98 (it reports one-CPU masks).
WIN9X = {"AddVectoredExceptionHandler","RemoveVectoredExceptionHandler","GetConsoleWindow","GetModuleHandleExW",
         "GetProcessTimes","GetThreadTimes","GlobalMemoryStatusEx","IsDebuggerPresent",
         "SetThreadAffinityMask","GetRandomRgn","SwitchToThread","_aligned_malloc","_aligned_realloc","_aligned_free",
         "CreateToolhelp32Snapshot_nt","TryEnterCriticalSection_95","MonitorFromPoint_95"}
NT4 = {"AddVectoredExceptionHandler","RemoveVectoredExceptionHandler","GetConsoleWindow","GetModuleHandleExW",
       "GlobalMemoryStatusEx","CreateToolhelp32Snapshot","Thread32First","Thread32Next","Module32First","Module32Next",
       "EnumDisplayMonitors","MonitorFromWindow","MonitorFromPoint","GetMonitorInfoA","GetMonitorInfoW",
       "EnumDisplaySettingsExA","EnumDisplaySettingsExW","_aligned_malloc","_aligned_realloc","_aligned_free",
       "GetTickCount64","CreateWaitableTimerExW"}
bad = {"win2000": VISTA | WIN2000, "xp": VISTA,
       "nt4": VISTA | NT4, "win98": VISTA | WIN9X}[floor]
# KeExpandKernelStackAndCallout is supported on x64 Server 2003 and on all
# architectures starting with Vista. XP x64 inherits the Server 2003 kernel
# export; XP x86, Windows 2000 x86, and NT4 x86 must not import it.
if arch == "i686" and floor in {"win2000", "xp", "nt4"}:
    bad.add("KeExpandKernelStackAndCallout")
out = subprocess.run([f"{arch}-w64-mingw32-objdump", "-p", path], capture_output=True, text=True).stdout
dll = None; hits = []
for l in out.splitlines():
    m = re.match(r"\s*DLL Name: (\S+)", l)
    if m: dll = m.group(1); continue
    m = re.match(r"\s+[0-9a-f]+\s+[0-9a-f]+\s+(\S+)\s*$", l)
    if m and dll and m.group(1) in bad: hits.append(f"{dll}!{m.group(1)}")
warn = []
if floor == "win98":
    # Win9x implements only a few kernel32 *W entry points (the rest return ERROR_CALL_NOT_IMPLEMENTED);
    # code that reaches them needs unicows.dll or an A-API fallback.
    OKW = {"MultiByteToWideChar","WideCharToMultiByte","lstrlenW","GetCommandLineW","CompareStringW","GetStringTypeW",
           "LCMapStringW","lstrcpyW","lstrcpynW","lstrcatW","FormatMessageW_x"}
    dll = None
    for l in out.splitlines():
        m = re.match(r"\s*DLL Name: (\S+)", l)
        if m: dll = m.group(1); continue
        m = re.match(r"\s+[0-9a-f]+\s+[0-9a-f]+\s+(\S+W)\s*$", l)
        if m and dll and dll.lower() == "kernel32.dll" and m.group(1) not in OKW: warn.append(m.group(1))
if warn:
    print(f"  WARN (needs unicows on Win9x/Me if reached): {len(warn)} kernel32 W APIs, e.g. " + ", ".join(sorted(set(warn))[:6]))
print(f"{path} [{floor}]: " + ("OK" if not hits else "UNRESOLVED " + ", ".join(sorted(set(hits)))))
sys.exit(1 if hits else 0)
