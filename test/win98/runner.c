#define WIN32_LEAN_AND_MEAN
#define _WIN32_WINNT 0x0400
#include <windows.h>
#include <stdlib.h>
#include <winioctl.h>
#include <tlhelp32.h>

/* NT 4.0 kernel32 has no ToolHelp: resolve it at run time so the runner loads
 * there; the diagnostics that use it just see no snapshot. */
static HANDLE runner_snapshot(DWORD flags, DWORD pid)
{
    typedef HANDLE (WINAPI *Fn)(DWORD, DWORD);
    Fn fn = (Fn)GetProcAddress(GetModuleHandleA("kernel32.dll"),
                               "CreateToolhelp32Snapshot");
    return fn ? fn(flags, pid) : INVALID_HANDLE_VALUE;
}
static BOOL runner_module(const char *name, HANDLE snapshot, MODULEENTRY32 *entry)
{
    typedef BOOL (WINAPI *Fn)(HANDLE, MODULEENTRY32 *);
    Fn fn = (Fn)GetProcAddress(GetModuleHandleA("kernel32.dll"), name);
    return fn ? fn(snapshot, entry) : FALSE;
}
#include <string.h>

static void write_complete_marker(const char *text);

/* NT (NT4 test runs) has no Win98 WINVBE attach-on-mode-set; the display
 * driver already owns the boot mode, so the Win98 mode-selection and
 * recommit steps are skipped there. */
static BOOL running_on_nt(void)
{
    return (GetVersion() & 0x80000000u) == 0;
}

static void report(const char *text)
{
    DWORD written;
    HANDLE log = CreateFileA("C:\\test_accel\\win98\\runner.log",
        GENERIC_WRITE, FILE_SHARE_READ, NULL, OPEN_ALWAYS,
        FILE_ATTRIBUTE_NORMAL, NULL);
    HANDLE serial;
    if (log != INVALID_HANDLE_VALUE) {
        SetFilePointer(log, 0, NULL, FILE_END);
        WriteFile(log, text, (DWORD)strlen(text), &written, NULL);
        CloseHandle(log);
    }
    /* User-mode COM1 writes can block against the miniport's direct UART
     * use on NT; the NT runner relies on runner.log instead. */
    if (running_on_nt())
        return;
    serial = CreateFileA("\\\\.\\COM1", GENERIC_WRITE,
        FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
    if (serial != INVALID_HANDLE_VALUE) {
        WriteFile(serial, text, (DWORD)strlen(text), &written, NULL);
        CloseHandle(serial);
    }
}

static void report_file(const char *path, DWORD max_bytes)
{
    HANDLE file;
    DWORD size, remaining, count;
    char buffer[257];
    file = CreateFileA(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE,
        NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (file == INVALID_HANDLE_VALUE) {
        report("[WIN98-GFX-TEST] unable to open diagnostic file\r\n");
        return;
    }
    size = GetFileSize(file, NULL);
    if (size == INVALID_FILE_SIZE) {
        CloseHandle(file);
        report("[WIN98-GFX-TEST] unable to size diagnostic file\r\n");
        return;
    }
    remaining = size < max_bytes ? size : max_bytes;
    report("[WIN98-GFX-TEST] begin D9Switcher log\r\n");
    while (remaining) {
        DWORD request = remaining > 256 ? 256 : remaining;
        if (!ReadFile(file, buffer, request, &count, NULL) || !count)
            break;
        buffer[count] = '\0';
        report(buffer);
        remaining -= count;
    }
    report("\r\n[WIN98-GFX-TEST] end D9Switcher log\r\n");
    CloseHandle(file);
}

static void report_process_modules(DWORD process_id)
{
    HANDLE snapshot = runner_snapshot(TH32CS_SNAPMODULE, process_id);
    MODULEENTRY32 module;
    char line[320];
    DWORD count = 0;

    if (snapshot == INVALID_HANDLE_VALUE) {
        wsprintfA(line, "[WIN98-GFX-TEST] module snapshot failed error=%lu\r\n",
            GetLastError());
        report(line);
        return;
    }
    ZeroMemory(&module, sizeof(module));
    module.dwSize = sizeof(module);
    if (runner_module("Module32First", snapshot, &module)) {
        do {
            wsprintfA(line,
                "[WIN98-MODULE] base=%08lX size=%08lX name=%s path=%s\r\n",
                (DWORD)(ULONG_PTR)module.modBaseAddr, module.modBaseSize,
                module.szModule, module.szExePath);
            report(line);
            ++count;
            module.dwSize = sizeof(module);
        } while (runner_module("Module32Next", snapshot, &module));
    }
    wsprintfA(line, "[WIN98-GFX-TEST] module snapshot count=%lu\r\n", count);
    report(line);
    CloseHandle(snapshot);
}

typedef struct debug_thread_entry {
    DWORD id;
    HANDLE handle;
} DEBUG_THREAD_ENTRY;

static DEBUG_THREAD_ENTRY *find_debug_thread(DEBUG_THREAD_ENTRY *threads,
                                              DWORD count, DWORD id)
{
    DWORD i;
    for (i = 0; i < count; ++i) {
        if (threads[i].id == id)
            return &threads[i];
    }
    return NULL;
}

static void report_debug_exception(const DEBUG_EVENT *event, HANDLE process,
                                   DEBUG_THREAD_ENTRY *threads,
                                   DWORD thread_count)
{
    const EXCEPTION_RECORD *record = &event->u.Exception.ExceptionRecord;
    char line[192];
    BYTE code[16];
    SIZE_T copied = 0;
    DWORD i;
    DEBUG_THREAD_ENTRY *thread;
    CONTEXT context;

    /* Log each fault address a few times: a repeated handled probe must not
       hide a later, different fault. */
    if (event->u.Exception.dwFirstChance) {
        static DWORD addresses[64], counts[64], used;
        DWORD at = (DWORD)(ULONG_PTR)record->ExceptionAddress, k;
        for (k = 0; k < used && addresses[k] != at; ++k) { }
        if (k == used) {
            if (used == 64) return;
            addresses[used++] = at;
        }
        if (counts[k]++ >= 64) {
            /* Past the cap keep one short line, so the last fault before a
             * silent process death is still visible. */
            char brief[96];
            wsprintfA(brief, "[WIN98-DEBUG] capped code=%08lX at=%08lX thread=%lu\r\n",
                record->ExceptionCode, at, event->dwThreadId);
            report(brief);
            return;
        }
    }

    wsprintfA(line,
        "[WIN98-DEBUG] exception code=%08lX address=%08lX first_chance=%lu thread=%lu\r\n",
        record->ExceptionCode, (DWORD)(ULONG_PTR)record->ExceptionAddress,
        event->u.Exception.dwFirstChance, event->dwThreadId);
    report(line);
    if (record->NumberParameters >= 2) {
        wsprintfA(line, "[WIN98-DEBUG] access kind=%08lX address=%08lX\r\n",
            (DWORD)record->ExceptionInformation[0],
            (DWORD)record->ExceptionInformation[1]);
        report(line);
    }

    if (record->ExceptionCode == 0xE06D7363UL && record->NumberParameters >= 3) {
        /* MSVC C++ throw: print the thrown type and any message string. */
        DWORD object[8], info[4], array[2], type[2], k;
        SIZE_T got = 0;
        char text[96];
        ZeroMemory(object, sizeof(object));
        ReadProcessMemory(process, (LPCVOID)record->ExceptionInformation[1],
                          object, sizeof(object), &got);
        if (ReadProcessMemory(process, (LPCVOID)record->ExceptionInformation[2],
                              info, sizeof(info), &got) &&
            ReadProcessMemory(process, (LPCVOID)info[3], array, sizeof(array), &got) &&
            ReadProcessMemory(process, (LPCVOID)array[1], type, sizeof(type), &got)) {
            ZeroMemory(text, sizeof(text));
            ReadProcessMemory(process, (LPCVOID)(type[1] + 8), text, 64, &got);
            wsprintfA(line, "[WIN98-THROW] type=%.64s\r\n", text);
            report(line);
        }
        for (k = 0; k < 8; ++k) {
            ZeroMemory(text, sizeof(text));
            if (object[k] > 0x10000UL && ReadProcessMemory(process,
                    (LPCVOID)object[k], text, 80, &got) &&
                text[0] >= 32 && text[0] < 127 && text[1] >= 32 && text[2] >= 32) {
                wsprintfA(line, "[WIN98-THROW]  +%lu \"%.80s\"\r\n", k * 4, text);
                report(line);
            }
        }
    }

    thread = find_debug_thread(threads, thread_count, event->dwThreadId);
    if (thread && thread->handle) {
        ZeroMemory(&context, sizeof(context));
        context.ContextFlags = CONTEXT_FULL;
        if (GetThreadContext(thread->handle, &context)) {
            wsprintfA(line,
                "[WIN98-DEBUG] regs eax=%08lX ebx=%08lX ecx=%08lX edx=%08lX esi=%08lX edi=%08lX ebp=%08lX esp=%08lX eip=%08lX\r\n",
                context.Eax, context.Ebx, context.Ecx, context.Edx,
                context.Esi, context.Edi, context.Ebp, context.Esp,
                context.Eip);
            report(line);
            if (ReadProcessMemory(process, (LPCVOID)context.Esp, code,
                                  sizeof(code), &copied) && copied) {
                report("[WIN98-DEBUG] stack-bytes=");
                for (i = 0; i < copied; ++i) {
                    wsprintfA(line, "%02X%s", code[i],
                        (i + 1 == copied) ? "\r\n" : " ");
                    report(line);
                }
            }
            if (record->ExceptionCode == EXCEPTION_ACCESS_VIOLATION) {
                /* Deep stack at the fault so the caller of a system-DLL
                   crash can be attributed. */
                DWORD deep[256];
                SIZE_T got = 0;
                ZeroMemory(deep, sizeof(deep));
                /* Read in chunks: Win9x fails a read that crosses the top. */
                for (i = 0; i < 256; i += 16) {
                    if (!ReadProcessMemory(process,
                            (LPCVOID)(context.Esp + i * 4), &deep[i], 64, &got))
                        break;
                    wsprintfA(line, "[WIN98-AV]  %08lX %08lX %08lX %08lX %08lX %08lX %08lX %08lX\r\n",
                        deep[i], deep[i+1], deep[i+2], deep[i+3],
                        deep[i+4], deep[i+5], deep[i+6], deep[i+7]);
                    report(line);
                    wsprintfA(line, "[WIN98-AV]  %08lX %08lX %08lX %08lX %08lX %08lX %08lX %08lX\r\n",
                        deep[i+8], deep[i+9], deep[i+10], deep[i+11],
                        deep[i+12], deep[i+13], deep[i+14], deep[i+15]);
                    report(line);
                }
            }
            if (context.Esi && ReadProcessMemory(process,
                    (LPCVOID)context.Esi, code, sizeof(code), &copied) && copied) {
                report("[WIN98-DEBUG] esi-target-bytes=");
                for (i = 0; i < copied; ++i) {
                    wsprintfA(line, "%02X%s", code[i],
                        (i + 1 == copied) ? "\r\n" : " ");
                    report(line);
                }
            }
        } else {
            wsprintfA(line, "[WIN98-DEBUG] GetThreadContext failed error=%lu\r\n",
                GetLastError());
            report(line);
        }
    }

    if (ReadProcessMemory(process, record->ExceptionAddress, code,
                          sizeof(code), &copied) && copied) {
        report("[WIN98-DEBUG] bytes-at-exception=");
        for (i = 0; i < copied; ++i) {
            wsprintfA(line, "%02X%s", code[i], (i + 1 == copied) ? "\r\n" : " ");
            report(line);
        }
    }

    /* First-chance exceptions may be part of normal Win32 control flow.
       Preserve the app's behavior while recording the module map so an
       unhandled Win9x IPF can be attributed without opening a DOS prompt. */
    report_process_modules(event->dwProcessId);
}

/* Deep-stack sampler: Win9x cannot deliver a stack overflow to the debugger,
 * so record the main thread's call chain while it is still getting deeper. */
typedef struct { HANDLE process, thread; } STACK_SAMPLER;

static DWORD WINAPI sample_main_stack(LPVOID arg)
{
    static const DWORD depth[] = { 0x80000, 0xB0000, 0xE0000 };
    static DWORD words[1024];
    STACK_SAMPLER *s = (STACK_SAMPLER *)arg;
    DWORD top = 0, level = 0, deepest = 0, failures = 0, samples = 0;
    char status[112];

    report("[WIN98-DEEP] sampler start\r\n");
    while (level < 3) {
        CONTEXT c;
        Sleep(1);
        if (SuspendThread(s->thread) == (DWORD)-1) {
            wsprintfA(status, "[WIN98-DEEP] suspend failed error=%lu after=%lu\r\n",
                GetLastError(), samples);
            report(status);
            break;
        }
        ZeroMemory(&c, sizeof(c));
        c.ContextFlags = CONTEXT_CONTROL | CONTEXT_INTEGER;
        if (GetThreadContext(s->thread, &c)) {
            ++samples;
            if (samples <= 3 || samples % 20000 == 0) {
                wsprintfA(status, "[WIN98-DEEP] sample=%lu esp=%08lX eip=%08lX top=%08lX\r\n",
                    samples, c.Esp, c.Eip, top);
                report(status);
            }
            /* VirtualQueryEx does not report another process's stack on
             * Win9x. The first sample is near the base of a fresh thread. */
            /* Only a user-mode stack address can seed the top. */
            if (!top && c.Esp >= 0x00400000 && c.Esp < 0x80000000)
                top = (c.Esp + 0xFFFF) & ~0xFFFFUL;
            if (top && c.Esp < top && top - c.Esp >= deepest + 0x10000) {
                deepest = top - c.Esp;
                wsprintfA(status, "[WIN98-DEEP] depth=%lu esp=%08lX eip=%08lX samples=%lu\r\n",
                    deepest, c.Esp, c.Eip, samples);
                report(status);
            }
            if (top && c.Esp < top && top - c.Esp >= depth[level]) {
                DWORD at, i, shown = 0;
                char line[96];
                wsprintfA(line, "[WIN98-DEEP] level=%lu esp=%08lX top=%08lX\r\n",
                    level, c.Esp, top);
                report(line);
                for (at = c.Esp; at < top && shown < 600; at += sizeof(words)) {
                    SIZE_T got = 0;
                    if (!ReadProcessMemory(s->process, (LPCVOID)at, words,
                                           sizeof(words), &got) && !got)
                        break;
                    for (i = 0; i < got / 4 && shown < 600; ++i) {
                        DWORD v = words[i];
                        if ((v >= 0x00401000 && v < 0x00670000) ||
                            (v >= 0x02130000 && v < 0x02258000) ||
                            (v >= 0x6AF40000 && v < 0x70000000)) {
                            wsprintfA(line, "[WIN98-DEEP] %lu %08lX %08lX\r\n",
                                level, at + i * 4, v);
                            report(line);
                            ++shown;
                        }
                    }
                }
                ++level;
            }
        }
        else if (failures++ < 3) {
            wsprintfA(status, "[WIN98-DEEP] context failed error=%lu\r\n", GetLastError());
            report(status);
        }
        ResumeThread(s->thread);
    }
    return 0;
}

static BOOL wait_for_debugged_process(const PROCESS_INFORMATION *process,
                                      DWORD report_after_ms)
{
    DEBUG_EVENT event;
    DEBUG_THREAD_ENTRY threads[64];
    DWORD thread_count = 0;
    DWORD start = GetTickCount();
    BOOL reported_running = FALSE;
    DWORD hang_dumps = 0;
    DWORD dumped_event = 0;
    DWORD last_event = GetTickCount();
    ZeroMemory(threads, sizeof(threads));

    for (;;) {
        DWORD status;
        if (!WaitForDebugEvent(&event, 1000)) {
            if (hang_dumps < 4 && thread_count && dumped_event != last_event && GetTickCount() - start > 60000 &&
                GetTickCount() - last_event >= 20000) {
                /* No debug events for 20 s: dump every thread's EIP/ESP and
                 * stack so a Win16Mutex / wait deadlock can be attributed. */
                DWORD i;
                ++hang_dumps;
                dumped_event = last_event;
                report("[WIN98-HANG] ---- quiet for 20 s ----\r\n");
                for (i = 0; i < thread_count; ++i) {
                    CONTEXT ctx;
                    DWORD stack[96], got = 0, k;
                    char hl[160];
                    if (!threads[i].handle) continue;
                    ZeroMemory(&ctx, sizeof(ctx));
                    ctx.ContextFlags = CONTEXT_CONTROL | CONTEXT_INTEGER;
                    SuspendThread(threads[i].handle);
                    if (GetThreadContext(threads[i].handle, &ctx)) {
                        wsprintfA(hl, "[WIN98-HANG] tid=%lu eip=%08lX esp=%08lX ebp=%08lX eax=%08lX ebx=%08lX\r\n",
                            threads[i].id, ctx.Eip, ctx.Esp, ctx.Ebp, ctx.Eax, ctx.Ebx);
                        report(hl);
                        ZeroMemory(stack, sizeof(stack));
                        if (ReadProcessMemory(process->hProcess, (LPCVOID)ctx.Esp,
                                              stack, sizeof(stack), &got)) {
                            for (k = 0; k + 4 <= got / 4 && k < 96; k += 4) {
                                wsprintfA(hl, "[WIN98-HANG]  stack %08lX %08lX %08lX %08lX\r\n",
                                    stack[k], stack[k+1], stack[k+2], stack[k+3]);
                                report(hl);
                            }
                        }
                    } else {
                        wsprintfA(hl, "[WIN98-HANG] tid=%lu GetThreadContext failed\r\n", threads[i].id);
                        report(hl);
                    }
                    ResumeThread(threads[i].handle);
                }
                report_process_modules(event.dwProcessId ? event.dwProcessId : process->dwProcessId);
            }
            if (!reported_running && GetTickCount() - start >= report_after_ms) {
                report("[WIN98-GFX-TEST] 3DMark03 still running under debugger; leaving it open\r\n");
                write_complete_marker("3DMARK03 STILL RUNNING UNDER DEBUGGER\r\n");
                reported_running = TRUE;
            }
            continue;
        }

        status = DBG_CONTINUE;
        last_event = GetTickCount();
        switch (event.dwDebugEventCode) {
        case EXCEPTION_DEBUG_EVENT:
            if (event.u.Exception.ExceptionRecord.ExceptionCode ==
                    EXCEPTION_BREAKPOINT ||
                event.u.Exception.ExceptionRecord.ExceptionCode ==
                    EXCEPTION_SINGLE_STEP) {
                status = DBG_CONTINUE;
            } else {
                report_debug_exception(&event, process->hProcess, threads,
                                       thread_count);
                status = DBG_EXCEPTION_NOT_HANDLED;
            }
            break;
        case CREATE_PROCESS_DEBUG_EVENT:
            {
                static STACK_SAMPLER sampler;
                DWORD tid;
                HANDLE h;
                sampler.process = process->hProcess;
                sampler.thread = event.u.CreateProcessInfo.hThread;
                h = CreateThread(NULL, 0, sample_main_stack, &sampler, 0, &tid);
                if (h)
                    CloseHandle(h);
            }
            if (thread_count < sizeof(threads) / sizeof(threads[0])) {
                threads[thread_count].id = event.dwThreadId;
                threads[thread_count].handle = event.u.CreateProcessInfo.hThread;
                ++thread_count;
            } else if (event.u.CreateProcessInfo.hThread) {
                CloseHandle(event.u.CreateProcessInfo.hThread);
            }
            if (event.u.CreateProcessInfo.hFile)
                CloseHandle(event.u.CreateProcessInfo.hFile);
            break;
        case CREATE_THREAD_DEBUG_EVENT:
        {
            char cl[110];
            wsprintfA(cl, "[WIN98-DEBUG] t=%lu create-thread id=%lu start=%08lX\r\n",
                GetTickCount(), event.dwThreadId,
                (DWORD)(ULONG_PTR)event.u.CreateThread.lpStartAddress);
            report(cl);
        }
            if (thread_count < sizeof(threads) / sizeof(threads[0])) {
                threads[thread_count].id = event.dwThreadId;
                threads[thread_count].handle = event.u.CreateThread.hThread;
                ++thread_count;
            } else if (event.u.CreateThread.hThread) {
                CloseHandle(event.u.CreateThread.hThread);
            }
            break;
        case EXIT_THREAD_DEBUG_EVENT: {
            char tl[96];
            DEBUG_THREAD_ENTRY *thread = find_debug_thread(
                threads, thread_count, event.dwThreadId);
            wsprintfA(tl, "[WIN98-DEBUG] t=%lu exit-thread id=%lu code=%08lX\r\n",
                GetTickCount(), event.dwThreadId, event.u.ExitThread.dwExitCode);
            report(tl);
            if (thread && thread->handle) {
                CloseHandle(thread->handle);
                thread->handle = NULL;
            }
            break;
        }
        case UNLOAD_DLL_DEBUG_EVENT: {
            char ul[96];
            wsprintfA(ul, "[WIN98-DEBUG] t=%lu unload-dll base=%08lX\r\n",
                GetTickCount(), (DWORD)(ULONG_PTR)event.u.UnloadDll.lpBaseOfDll);
            report(ul);
            break;
        }
        case OUTPUT_DEBUG_STRING_EVENT: {
            char buf[200], ol[260];
            SIZE_T got = 0;
            WORD n = event.u.DebugString.nDebugStringLength;
            if (n > sizeof(buf) - 1) n = sizeof(buf) - 1;
            if (!event.u.DebugString.fUnicode &&
                ReadProcessMemory(process->hProcess, event.u.DebugString.lpDebugStringData, buf, n, &got)) {
                buf[got < sizeof(buf) ? got : sizeof(buf) - 1] = 0;
                wsprintfA(ol, "[WIN98-DEBUG] t=%lu dbgstr %s\r\n", GetTickCount(), buf);
                report(ol);
            }
            break;
        }
        case LOAD_DLL_DEBUG_EVENT:
            if (event.u.LoadDll.hFile)
                CloseHandle(event.u.LoadDll.hFile);
            break;
        case EXIT_PROCESS_DEBUG_EVENT: {
            char line[128];
            DWORD i;
            wsprintfA(line, "[WIN98-DEBUG] process exit code=%08lX\r\n",
                event.u.ExitProcess.dwExitCode);
            report(line);
            write_complete_marker(event.u.ExitProcess.dwExitCode ?
                "3DMARK03 EXITED WITH ERROR (DEBUGGED)\r\n" :
                "3DMARK03 EXITED (DEBUGGED)\r\n");
            for (i = 0; i < thread_count; ++i) {
                if (threads[i].handle)
                    CloseHandle(threads[i].handle);
            }
            return TRUE;
        }
        default:
            break;
        }

        if (!ContinueDebugEvent(event.dwProcessId, event.dwThreadId, status)) {
            report("[WIN98-DEBUG] ContinueDebugEvent failed\r\n");
            return FALSE;
        }
    }
}

static void write_complete_marker(const char *text)
{
    HANDLE marker = CreateFileA("C:\\test_accel\\win98\\complete.txt",
        GENERIC_WRITE, FILE_SHARE_READ, NULL, CREATE_ALWAYS,
        FILE_ATTRIBUTE_NORMAL, NULL);
    if (marker != INVALID_HANDLE_VALUE) {
        DWORD written;
        WriteFile(marker, text, (DWORD)strlen(text), &written, NULL);
        CloseHandle(marker);
    }
}

static void ensure_opengl_icd_registration(void)
{
    HKEY key;
    BOOL key_open = FALSE;
    LONG status = RegOpenKeyExA(HKEY_LOCAL_MACHINE,
        "Software\\Microsoft\\Windows\\CurrentVersion\\OpenGLDrivers",
        0, KEY_READ | KEY_WRITE, &key);
    DWORD type = 0, size = 128;
    char dll[128];
    if (status == ERROR_SUCCESS) {
        key_open = TRUE;
        status = RegQueryValueExA(key, "NVX", NULL, &type,
                                  (LPBYTE)dll, &size);
        if (status == ERROR_SUCCESS && type == REG_SZ) {
            dll[sizeof(dll) - 1] = '\0';
            report("[WIN98-GFX-TEST] OpenGL ICD registry NVX=");
            report(dll);
            report("\r\n");
            RegCloseKey(key);
            return;
        }
    } else {
        DWORD disposition = 0;
        status = RegCreateKeyExA(HKEY_LOCAL_MACHINE,
            "Software\\Microsoft\\Windows\\CurrentVersion\\OpenGLDrivers",
            0, NULL, REG_OPTION_NON_VOLATILE, KEY_READ | KEY_WRITE,
            NULL, &key, &disposition);
        key_open = status == ERROR_SUCCESS;
    }
    if (status == ERROR_SUCCESS && key_open) {
        static const char dll[] = "nvxogl32.dll";
        status = RegSetValueExA(key, "NVX", 0, REG_SZ,
                                (const BYTE *)dll, sizeof(dll));
        RegCloseKey(key);
    }
    report(status == ERROR_SUCCESS ?
        "[WIN98-GFX-TEST] OpenGL ICD registry NVX repaired\r\n" :
        "[WIN98-GFX-TEST] OpenGL ICD registry update failed\r\n");
}

static void enable_winedd_for_tests(void)
{
    HKEY key;
    DWORD disposition;
    LONG status = RegCreateKeyExA(HKEY_LOCAL_MACHINE,
        "Software\\DDSwitcher", 0, NULL, REG_OPTION_NON_VOLATILE,
        KEY_READ | KEY_WRITE, NULL, &key, &disposition);
    if (status == ERROR_SUCCESS) {
        static const char wine[] = "wine";
        status = RegSetValueExA(key, "legacy_ddraw.exe", 0, REG_SZ,
                                (const BYTE *)wine, sizeof(wine));
        if (status == ERROR_SUCCESS)
            status = RegSetValueExA(key, "3dmark99.exe", 0, REG_SZ,
                                    (const BYTE *)wine, sizeof(wine));
        RegCloseKey(key);
    }
    report(status == ERROR_SUCCESS ?
        "[WIN98-GFX-TEST] DDSwitcher routes legacy tests to WineD3D\r\n" :
        "[WIN98-GFX-TEST] DDSwitcher registry setup failed\r\n");
}

static void enable_nine_for_test(void)
{
    HKEY key;
    DWORD disposition;
    LONG status = RegCreateKeyExA(HKEY_LOCAL_MACHINE,
        "Software\\D9Switcher", 0, NULL, REG_OPTION_NON_VOLATILE,
        KEY_READ | KEY_WRITE, NULL, &key, &disposition);
    if (status == ERROR_SUCCESS) {
        /* v600: Direct3D 9 runs on WineD3D (over Zink); Gallium Nine is gone. */
        static const char wine[] = "wine";
        status = RegSetValueExA(key, "nine_d3d9.exe", 0, REG_SZ,
                                (const BYTE *)wine, sizeof(wine));
        if (status == ERROR_SUCCESS)
            status = RegSetValueExA(key, "3DMark03.exe", 0, REG_SZ,
                                    (const BYTE *)wine, sizeof(wine));
        RegCloseKey(key);
    }
    report(status == ERROR_SUCCESS ?
        "[WIN98-GFX-TEST] D9Switcher routes D3D9 smoke test and 3DMark03 to WineD3D\r\n" :
        "[WIN98-GFX-TEST] D9Switcher registry setup failed\r\n");
}

static BOOL enable_ms_runtime_for_halprobe(void)
{
    HKEY key;
    DWORD disposition;
    LONG status = RegCreateKeyExA(HKEY_LOCAL_MACHINE,
        "Software\\D9Switcher", 0, NULL, REG_OPTION_NON_VOLATILE,
        KEY_READ | KEY_WRITE, NULL, &key, &disposition);
    if (status == ERROR_SUCCESS) {
        static const char system[] = "system";
        status = RegSetValueExA(key, "halprobe.exe", 0, REG_SZ,
                                (const BYTE *)system, sizeof(system));
        RegCloseKey(key);
    }
    report(status == ERROR_SUCCESS ?
        "[WIN98-GFX-TEST] D9Switcher routes halprobe.exe to Microsoft runtime\r\n" :
        "[WIN98-GFX-TEST] failed to select Microsoft runtime for halprobe.exe\r\n");
    return status == ERROR_SUCCESS;
}

static void repaint_desktop(const char *stage)
{
    HWND desktop = GetDesktopWindow();
    HWND progman = FindWindowA("Progman", NULL);
    HWND shell = progman ? FindWindowExA(progman, NULL,
        "SHELLDLL_DefView", NULL) : NULL;
    DEVMODEA mode;
    report("[WIN98-GFX-TEST] desktop repaint "); report(stage); report("\r\n");
    ZeroMemory(&mode, sizeof(mode));
    mode.dmSize = sizeof(mode);
    if (EnumDisplaySettingsA(NULL, ENUM_CURRENT_SETTINGS, &mode)) {
        char line[128];
        wsprintfA(line, "[WIN98-GFX-TEST] display mode %ux%ux%u\r\n",
            (unsigned)mode.dmPelsWidth, (unsigned)mode.dmPelsHeight,
            (unsigned)mode.dmBitsPerPel);
        report(line);
    } else {
        report("[WIN98-GFX-TEST] display mode query failed\r\n");
    }
    if (desktop) {
        RedrawWindow(desktop, NULL, NULL,
            RDW_INVALIDATE | RDW_ERASE | RDW_UPDATENOW | RDW_ALLCHILDREN);
        UpdateWindow(desktop);
    }
    /* On Win98 Explorer owns the desktop view as a child window of Progman.
       Redraw it explicitly; invalidating GetDesktopWindow alone doesn't
       reliably repaint the shell's backing surface after a D3D window exits. */
    if (progman) {
        InvalidateRect(progman, NULL, TRUE);
        RedrawWindow(progman, NULL, NULL,
            RDW_INVALIDATE | RDW_ERASE | RDW_UPDATENOW | RDW_ALLCHILDREN);
        UpdateWindow(progman);
    }
    if (shell) {
        InvalidateRect(shell, NULL, TRUE);
        RedrawWindow(shell, NULL, NULL,
            RDW_INVALIDATE | RDW_ERASE | RDW_UPDATENOW | RDW_ALLCHILDREN);
        UpdateWindow(shell);
    }
}

/* A GUI surface can stay readable after a head stops scanning it. Re-apply
 * the already-active mode after Nine exits; this deliberately does not select
 * another resolution, it asks the display driver to recommit its current
 * scanout state and then lets the shell repaint it. */
static void recommit_current_display_mode(void)
{
    DEVMODEA mode;
    LONG status;
    ZeroMemory(&mode, sizeof(mode));
    mode.dmSize = sizeof(mode);
    if (!EnumDisplaySettingsA(NULL, ENUM_CURRENT_SETTINGS, &mode)) {
        report("[WIN98-GFX-TEST] display recommit: current mode query failed\r\n");
        return;
    }
    mode.dmFields = DM_PELSWIDTH | DM_PELSHEIGHT | DM_BITSPERPEL;
    status = ChangeDisplaySettingsA(&mode, CDS_FULLSCREEN | CDS_RESET);
    {
        char line[128];
        wsprintfA(line,
            "[WIN98-GFX-TEST] display recommit %ux%ux%u status=%ld (0x%08lX)\r\n",
            (unsigned)mode.dmPelsWidth, (unsigned)mode.dmPelsHeight,
            (unsigned)mode.dmBitsPerPel, status, (DWORD)status);
        report(line);
    }
}

static BOOL run_test(const char *exe, const char *args, const char *label,
                     DWORD timeout_ms)
{
    STARTUPINFOA startup;
    PROCESS_INFORMATION process;
    char command[512];
    DWORD result;
    ZeroMemory(&startup, sizeof(startup));
    ZeroMemory(&process, sizeof(process));
    startup.cb = sizeof(startup);
    lstrcpyA(command, "C:\\test_accel\\win98\\");
    lstrcatA(command, exe);
    lstrcatA(command, " ");
    lstrcatA(command, args);
    report("[WIN98-GFX-TEST] start "); report(label); report("\r\n");
    /* Every child here is a Win32 GUI executable (-mwindows).  CREATE_NEW_CONSOLE
       asks Win9x to create a DOS box for it; after the final D3D test exits,
       that console can remain as a black foreground surface over the desktop. */
    if (!CreateProcessA(NULL, command, NULL, NULL, FALSE,
                        0, NULL,
                        "C:\\test_accel\\win98", &startup, &process)) {
        report("[WIN98-GFX-TEST] CreateProcess failed\r\n");
        return FALSE;
    }
    if (WaitForSingleObject(process.hProcess, timeout_ms) == WAIT_TIMEOUT) {
        report("[WIN98-GFX-TEST] timeout "); report(label); report("; terminating\r\n");
        TerminateProcess(process.hProcess, 0xDEAD);
        WaitForSingleObject(process.hProcess, 5000);
        CloseHandle(process.hThread);
        CloseHandle(process.hProcess);
        return FALSE;
    }
    GetExitCodeProcess(process.hProcess, &result);
    CloseHandle(process.hThread);
    CloseHandle(process.hProcess);
    report("[WIN98-GFX-TEST] exit "); report(label);
    report(result ? " FAIL\r\n" : " PASS\r\n");
    return result == 0;
}

static void launch_3dmark03_once(void)
{
    static const char exe[] =
        "C:\\Program Files\\Futuremark\\3DMark03\\3DMark03.exe";
    STARTUPINFOA startup;
    PROCESS_INFORMATION process;
    char command[512];
    DWORD wait_result, exit_code = 0;
    BOOL debug_enabled = GetFileAttributesA(
        "C:\\test_accel\\win98\\debug-3dmark03-once.txt") != INVALID_FILE_ATTRIBUTES;

    DeleteFileA("C:\\test_accel\\win98\\3dmark03-once.txt");
    DeleteFileA("C:\\test_accel\\win98\\debug-3dmark03-once.txt");
    DeleteFileA("C:\\d9switch.log");
    /* Consume the one-shot before starting the app, so a crash/reboot cannot
       launch another copy automatically on the next boot. */
    write_complete_marker("RUNNING 3DMARK03; one-shot consumed\r\n");
    /* Record the D3D9 caps and verify a small hardware-backed draw
       before the benchmark performs its own game-test capability filtering. */
    run_test("nine_d3d9.exe", "", "WINED3D-D3D9-PRECHECK", 60000);
    report("[WIN98-GFX-TEST] launching 3DMark03 with D9Switcher WineD3D route\r\n");
    ZeroMemory(&startup, sizeof(startup));
    ZeroMemory(&process, sizeof(process));
    startup.cb = sizeof(startup);
    wsprintfA(command, "\"%s\"", exe);
    report(debug_enabled ?
        "[WIN98-GFX-TEST] starting 3DMark03 with Win32 debug-event capture\r\n" :
        "[WIN98-GFX-TEST] starting 3DMark03 without debugger\r\n");
    if (!CreateProcessA(NULL, command, NULL, NULL, FALSE,
            debug_enabled ? DEBUG_ONLY_THIS_PROCESS : 0, NULL,
            "C:\\Program Files\\Futuremark\\3DMark03", &startup, &process)) {
        if (debug_enabled) {
            report("[WIN98-DEBUG] debug launch failed; retrying normal launch\r\n");
            if (CreateProcessA(NULL, command, NULL, NULL, FALSE, 0, NULL,
                    "C:\\Program Files\\Futuremark\\3DMark03", &startup, &process))
                debug_enabled = FALSE;
            else
                process.hProcess = NULL;
        }
        if (!process.hProcess) {
        char line[128];
        wsprintfA(line, "[WIN98-GFX-TEST] 3DMark03 CreateProcess failed error=%lu\r\n",
            GetLastError());
        report(line);
        write_complete_marker("FAIL 3DMARK03 CreateProcess\r\n");
        report_file("C:\\d9switch.log", 8192);
        return;
        }
    }

    if (debug_enabled) {
        /* DEBUG_ONLY_THIS_PROCESS pauses at loader events until the debugger
           acknowledges them, so do not sleep before dispatch starts. */
        report("[WIN98-GFX-TEST] debugger event loop active\r\n");
        wait_for_debugged_process(&process, 600000);
        if (GetExitCodeProcess(process.hProcess, &exit_code)) {
            char line[128];
            wsprintfA(line, "[WIN98-GFX-TEST] debugged process exit code=0x%08lX\r\n",
                exit_code);
            report(line);
        }
    } else {
        /* Capture module bases before the app exercises device creation. */
        Sleep(3000);
        report_process_modules(process.dwProcessId);
        wait_result = WaitForSingleObject(process.hProcess, 600000);
    }
    if (!debug_enabled && wait_result == WAIT_TIMEOUT) {
        report("[WIN98-GFX-TEST] 3DMark03 still running after 10 minutes; leaving it open\r\n");
        write_complete_marker("3DMARK03 STILL RUNNING\r\n");
    } else if (!debug_enabled && wait_result == WAIT_OBJECT_0 &&
               GetExitCodeProcess(process.hProcess, &exit_code)) {
        char line[128];
        wsprintfA(line, "[WIN98-GFX-TEST] 3DMark03 exited code=0x%08lX\r\n", exit_code);
        report(line);
        write_complete_marker(exit_code ? "3DMARK03 EXITED WITH ERROR\r\n" :
                                           "3DMARK03 EXITED\r\n");
    } else if (!debug_enabled) {
        report("[WIN98-GFX-TEST] 3DMark03 wait/exit-code query failed\r\n");
        write_complete_marker("3DMARK03 STATUS UNKNOWN\r\n");
    }
    CloseHandle(process.hThread);
    CloseHandle(process.hProcess);
    report_file("C:\\d9switch.log", 8192);
}

/* The Win98 VxD attaches OpenRM on the first INIT_GSP request so the multi-second
   attach runs in a normal thread, not inside a VMM boot-time event. Do this
   before any test so the adapter is fully initialized first. */
static void __attribute__((unused)) attach_adapter(void)
{
    HANDLE vxd;
    DWORD bytes = 0, start, status_ok;
    char line[160];
    vxd = CreateFileA("\\\\.\\NVX", 0, 0, NULL, 0, FILE_FLAG_DELETE_ON_CLOSE, NULL);
    if (vxd == INVALID_HANDLE_VALUE) {
        wsprintfA(line, "[WIN98-GFX-TEST] attach: open NVX VxD failed error=%lu\r\n",
            GetLastError());
        report(line);
        return;
    }
    start = GetTickCount();
    status_ok = DeviceIoControl(vxd, 0x0004, NULL, 0, NULL, 0, &bytes, NULL);
    wsprintfA(line, "[WIN98-GFX-TEST] attach: INIT_GSP %s error=%lu elapsed_ms=%lu\r\n",
        status_ok ? "ok" : "failed", status_ok ? 0UL : GetLastError(),
        GetTickCount() - start);
    report(line);
    CloseHandle(vxd);
}

/* After the adapter attaches, switch to the monitor's native mode when the
   display driver offers it. WINVBE commits it through the VxD native-mode
   (OpenRM/NVKMS) path rather than a VBE mode set. */
static void select_native_mode(void)
{
    DEVMODEA mode, current;
    DWORD i, found = 0;
    LONG status;
    char line[200];
    ZeroMemory(&mode, sizeof(mode));
    mode.dmSize = sizeof(mode);
    for (i = 0; EnumDisplaySettingsA(NULL, i, &mode); ++i) {
        if (mode.dmPelsWidth == 2560 && mode.dmPelsHeight == 1440 &&
            mode.dmBitsPerPel == 32) { found = 1; break; }
    }
    wsprintfA(line, "[WIN98-GFX-TEST] native mode: %lu modes listed, 2560x1440x32 %s\r\n",
        i, found ? "present" : "absent");
    report(line);
    if (!found) {
        /* The driver builds its mode list when it loads, before the adapter
           attached. Ask Windows to reinitialize it, then look again. */
        report("[WIN98-GFX-TEST] native mode: requesting display reinitialization\r\n");
        recommit_current_display_mode();
        ZeroMemory(&mode, sizeof(mode));
        mode.dmSize = sizeof(mode);
        for (i = 0; EnumDisplaySettingsA(NULL, i, &mode); ++i) {
            if (mode.dmPelsWidth == 2560 && mode.dmPelsHeight == 1440 &&
                mode.dmBitsPerPel == 32) { found = 1; break; }
        }
        wsprintfA(line, "[WIN98-GFX-TEST] native mode: after reset %lu modes, 2560x1440x32 %s\r\n",
            i, found ? "present" : "absent");
        report(line);
    }
    if (!found)
        return;
    mode.dmFields = DM_PELSWIDTH | DM_PELSHEIGHT | DM_BITSPERPEL;
    status = ChangeDisplaySettingsA(&mode, 0);
    ZeroMemory(&current, sizeof(current));
    current.dmSize = sizeof(current);
    EnumDisplaySettingsA(NULL, ENUM_CURRENT_SETTINGS, &current);
    wsprintfA(line, "[WIN98-GFX-TEST] native mode: ChangeDisplaySettings status=%ld now %lux%lux%lu\r\n",
        status, current.dmPelsWidth, current.dmPelsHeight, current.dmBitsPerPel);
    report(line);
}

int WINAPI WinMain(HINSTANCE instance, HINSTANCE previous,
                   LPSTR command_line, int show)
{
    HANDLE mutex;
    HANDLE marker;
    BOOL result = TRUE;
    (void)instance; (void)previous; (void)command_line; (void)show;
    mutex = CreateMutexA(NULL, TRUE, "NVXWin98GraphicsTestRunner");
    if (!mutex || GetLastError() == ERROR_ALREADY_EXISTS) {
        if (mutex) CloseHandle(mutex);
        return 0;
    }
    if (GetFileAttributesA("C:\\test_accel\\win98\\complete.txt") !=
        INVALID_FILE_ATTRIBUTES) {
        CloseHandle(mutex);
        return 0;
    }
    report("[WIN98-GFX-TEST] runner begin\r\n");
    if (!running_on_nt())
        select_native_mode();   /* WINVBE attaches OpenRM on demand for the native mode */
    if (!running_on_nt())
        ensure_opengl_icd_registration();
    enable_winedd_for_tests();
    enable_nine_for_test();
    if (GetFileAttributesA("C:\\test_accel\\win98\\ms-runtime-once.txt") !=
        INVALID_FILE_ATTRIBUTES) {
        BOOL route_ok;
        DeleteFileA("C:\\test_accel\\win98\\ms-runtime-once.txt");
        DeleteFileA("C:\\d9switch.log");
        write_complete_marker("RUNNING MICROSOFT D3D9 RUNTIME HAL PROBE\r\n");
        route_ok = enable_ms_runtime_for_halprobe();
        result = route_ok && run_test("halprobe.exe", "",
            "MICROSOFT-D3D9-RUNTIME-HAL", 60000);
        report_file("C:\\d9switch.log", 4096);
        write_complete_marker(result ? "PASS MICROSOFT D3D9 HAL PROBE\r\n" :
            "FAIL MICROSOFT D3D9 HAL PROBE (see runner.log)\r\n");
        report(result ?
            "[WIN98-GFX-TEST] Microsoft D3D9 HAL probe PASS\r\n" :
            "[WIN98-GFX-TEST] Microsoft D3D9 HAL probe FAIL\r\n");
        CloseHandle(mutex);
        return result ? 0 : 1;
    }
    if (GetFileAttributesA("C:\\test_accel\\win98\\3dmark03-once.txt") !=
        INVALID_FILE_ATTRIBUTES) {
        launch_3dmark03_once();
        CloseHandle(mutex);
        return 0;
    }
    if (GetFileAttributesA("C:\\test_accel\\win98\\2d-only-once.txt") !=
        INVALID_FILE_ATTRIBUTES) {
        /* Keep display-path validation isolated from the later 3D tests,
           which can change modes or leave the scanout blank on Win98. */
        DeleteFileA("C:\\test_accel\\win98\\2d-only-once.txt");
        result = run_test("antigravity.exe", "--2d-only", "GDI-2D-ONLY", 30000);
        repaint_desktop("after one-shot 2D test");
        Sleep(1000);
        marker = CreateFileA("C:\\test_accel\\win98\\complete.txt",
            GENERIC_WRITE, FILE_SHARE_READ, NULL, CREATE_ALWAYS,
            FILE_ATTRIBUTE_NORMAL, NULL);
        if (marker != INVALID_HANDLE_VALUE) {
            const char *text = result ? "PASS 2D-ONLY\r\n" : "FAIL 2D-ONLY\r\n";
            DWORD written;
            WriteFile(marker, text, (DWORD)strlen(text), &written, NULL);
            CloseHandle(marker);
        }
        report(result ? "[WIN98-GFX-TEST] one-shot 2D test PASS\r\n" :
                        "[WIN98-GFX-TEST] one-shot 2D test FAIL\r\n");
        CloseHandle(mutex);
        return result ? 0 : 1;
    }
    result &= run_test("antigravity.exe", "--2d-only", "GDI-2D", 30000);
    result &= run_test("antigravity.exe", "--opengl-only", "OPENGL-CUBE", 180000);
    result &= run_test("wglgears.exe", "-info -seconds 10", "WGL-GEARS", 120000);
    result &= run_test("legacy_ddraw.exe", "", "LEGACY-DDRAW-D3D", 60000);
    result &= run_test("nine_d3d9.exe", "", "WINED3D-D3D9-FRAME-TRIANGLE", 60000);
    /* Nine presents through the WGL/GDI window path on Win98. Force the
       desktop to repaint after its test window is destroyed so a stale
       invalidated region cannot look like a scanout failure. */
    if (!running_on_nt())
        recommit_current_display_mode();
    repaint_desktop("after Nine");
    result &= run_test("antigravity.exe", "--2d-only", "GDI-2D-POST-NINE", 30000);
    repaint_desktop("after post-Nine GDI");
    /* Optional GDI timing run (window drag, fills, blits) when requested by
       C:\test_accel\win98\bench-once.txt; results go to gdi_bench.log. */
    if (GetFileAttributesA("C:\\test_accel\\win98\\bench-once.txt") != 0xFFFFFFFFUL)
        (void)run_test("bench98.exe", "", "GDI-BENCH", 240000);
    Sleep(3000);
    marker = CreateFileA("C:\\test_accel\\win98\\complete.txt",
        GENERIC_WRITE, FILE_SHARE_READ, NULL, CREATE_ALWAYS,
        FILE_ATTRIBUTE_NORMAL, NULL);
    if (marker != INVALID_HANDLE_VALUE) {
        const char *text = result ? "PASS\r\n" : "FAIL (see COM1 log)\r\n";
        DWORD written;
        WriteFile(marker, text, (DWORD)strlen(text), &written, NULL);
        CloseHandle(marker);
    }
    report(result ? "[WIN98-GFX-TEST] runner complete PASS\r\n" :
                    "[WIN98-GFX-TEST] runner complete FAIL\r\n");
    CloseHandle(mutex);
    return result ? 0 : 1;
}
