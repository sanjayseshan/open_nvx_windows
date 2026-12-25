/* nvx_hang_dump: sample every thread of a running process for hang triage.
 *   nvx_hang_dump.exe <image.exe> <out.log>
 * Suspends each thread, logs EIP/ESP and the first stack words that point
 * into loaded modules (module+offset; resolve on the host with nm/addr2line),
 * then resumes it. Build as 32-bit to sample 32-bit (WoW64) processes. */
#include <windows.h>
#include <tlhelp32.h>
#include <psapi.h>
#include <stdio.h>
#include <string.h>

#define MAX_MODS 256
static struct { DWORD_PTR base, end; char name[64]; } g_mods[MAX_MODS];
static int g_nmods;

static void load_modules(HANDLE proc)
{
   HMODULE mods[MAX_MODS];
   DWORD needed = 0;
   if (!EnumProcessModules(proc, mods, sizeof(mods), &needed))
      return;
   for (DWORD i = 0; i < needed / sizeof(HMODULE) && g_nmods < MAX_MODS; i++) {
      MODULEINFO mi;
      char path[MAX_PATH];
      if (!GetModuleInformation(proc, mods[i], &mi, sizeof(mi)) ||
          !GetModuleFileNameExA(proc, mods[i], path, sizeof(path)))
         continue;
      const char *b = strrchr(path, '\\');
      g_mods[g_nmods].base = (DWORD_PTR)mi.lpBaseOfDll;
      g_mods[g_nmods].end = (DWORD_PTR)mi.lpBaseOfDll + mi.SizeOfImage;
      lstrcpynA(g_mods[g_nmods].name, b ? b + 1 : path, sizeof(g_mods[0].name));
      g_nmods++;
   }
}

static const char *mod_of(DWORD_PTR a, DWORD_PTR *off)
{
   for (int i = 0; i < g_nmods; i++)
      if (a >= g_mods[i].base && a < g_mods[i].end) {
         *off = a - g_mods[i].base;
         return g_mods[i].name;
      }
   return NULL;
}

int main(int argc, char **argv)
{
   if (argc < 3)
      return 2;
   HANDLE tok;
   if (OpenProcessToken(GetCurrentProcess(), TOKEN_ADJUST_PRIVILEGES | TOKEN_QUERY, &tok)) {
      TOKEN_PRIVILEGES tp;
      tp.PrivilegeCount = 1;
      tp.Privileges[0].Attributes = SE_PRIVILEGE_ENABLED;
      if (LookupPrivilegeValueA(NULL, "SeDebugPrivilege", &tp.Privileges[0].Luid))
         AdjustTokenPrivileges(tok, FALSE, &tp, 0, NULL, NULL);
      CloseHandle(tok);
   }
   FILE *f = fopen(argv[2], "a");
   if (!f)
      return 3;
   HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS | TH32CS_SNAPTHREAD, 0);
   PROCESSENTRY32 pe = { sizeof(pe) };
   DWORD pid = 0;
   for (BOOL ok = Process32First(snap, &pe); ok; ok = Process32Next(snap, &pe))
      if (!_stricmp(pe.szExeFile, argv[1])) { pid = pe.th32ProcessID; break; }
   fprintf(f, "=== hang dump %s pid=%lu tick=%lu\n", argv[1], pid, GetTickCount());
   if (!pid) { fclose(f); CloseHandle(snap); return 4; }
   HANDLE proc = OpenProcess(PROCESS_QUERY_INFORMATION | PROCESS_VM_READ, FALSE, pid);
   if (proc)
      load_modules(proc);
   fprintf(f, "proc=%p err=%lu modules=%d\n", (void *)proc, proc ? 0UL : GetLastError(), g_nmods);
   for (int i = 0; i < g_nmods; i++)
      fprintf(f, "  mod %08lx %s\n", (unsigned long)g_mods[i].base, g_mods[i].name);
   THREADENTRY32 te = { sizeof(te) };
   int nthreads = 0;
   for (BOOL ok = Thread32First(snap, &te); ok; ok = Thread32Next(snap, &te)) {
      if (te.th32OwnerProcessID != pid)
         continue;
      nthreads++;
      HANDLE th = OpenThread(THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT | THREAD_QUERY_INFORMATION, FALSE, te.th32ThreadID);
      if (!th) {
         fprintf(f, "tid=%lu OpenThread err=%lu\n", te.th32ThreadID, GetLastError());
         continue;
      }
      CONTEXT ctx;
      memset(&ctx, 0, sizeof(ctx));
      ctx.ContextFlags = CONTEXT_FULL;
      SuspendThread(th);
      if (!GetThreadContext(th, &ctx))
         fprintf(f, "tid=%lu GetThreadContext err=%lu\n", te.th32ThreadID, GetLastError());
      else {
         DWORD_PTR off = 0;
         const char *m = mod_of(ctx.Eip, &off);
         fprintf(f, "tid=%lu eip=%08lx %s+0x%lx esp=%08lx ebp=%08lx\n", te.th32ThreadID,
                 (unsigned long)ctx.Eip, m ? m : "?", (unsigned long)off,
                 (unsigned long)ctx.Esp, (unsigned long)ctx.Ebp);
         DWORD stack[1024];
         SIZE_T got = 0;
         if (proc && ReadProcessMemory(proc, (LPCVOID)(DWORD_PTR)ctx.Esp, stack, sizeof(stack), &got)) {
            int shown = 0;
            for (SIZE_T i = 0; i < got / 4 && shown < 40; i++) {
               m = mod_of(stack[i], &off);
               if (m && _stricmp(m, "ntdll.dll") && _stricmp(m, "kernel32.dll")) {
                  fprintf(f, "   [%04lx] %s+0x%lx\n", (unsigned long)(i * 4), m, (unsigned long)off);
                  shown++;
               } else if (m && shown < 40) {
                  fprintf(f, "   [%04lx] %s+0x%lx\n", (unsigned long)(i * 4), m, (unsigned long)off);
                  shown++;
               }
            }
         }
      }
      ResumeThread(th);
      CloseHandle(th);
   }
   fprintf(f, "threads=%d\n", nthreads);
   if (proc)
      CloseHandle(proc);
   CloseHandle(snap);
   fclose(f);
   return 0;
}
