/*
 * D3D9 / D3D9Ex probe for the WDDM UMD bring-up. Logs every step to C:\nvx\d3d9probe.log
 * (and COM1 when available) so a hang or crash shows the last step reached.
 */
#include <windows.h>
#include <psapi.h>
#include <d3d9.h>
#include <stdio.h>

#include "../include/nvx_escape.h"

/* Kernel log channel: D3DKMTEscape(NVX_ESC_LOG) -> KMD prints to the serial log. (COM1 from user mode
 * blocks: the QEMU file backend never raises the handshake lines.) */
typedef struct { HDC hDc; UINT hAdapter; LUID AdapterLuid; UINT VidPnSourceId; } NVX_KMT_OPENADAPTERFROMHDC;
typedef struct { UINT hAdapter, hDevice, Type, Flags; void *pPrivateDriverData; UINT PrivateDriverDataSize; UINT hContext; } NVX_KMT_ESCAPE;
typedef LONG (APIENTRY *PFN_OPENFROMHDC)(NVX_KMT_OPENADAPTERFROMHDC *);
typedef LONG (APIENTRY *PFN_KMTESCAPE)(const NVX_KMT_ESCAPE *);
static UINT g_kmtAdapter;
static PFN_KMTESCAPE g_kmtEscape;

static void klog(const char *text, int n)
{
    struct { NVX_ESCAPE h; char t[NVX_ESC_LOG_MAX]; } m;
    NVX_KMT_ESCAPE e;
    if (!g_kmtEscape) {
        HMODULE g = GetModuleHandleA("gdi32.dll");
        PFN_OPENFROMHDC open = g ? (PFN_OPENFROMHDC)GetProcAddress(g, "D3DKMTOpenAdapterFromHdc") : NULL;
        NVX_KMT_OPENADAPTERFROMHDC oa;
        if (!open) return;
        ZeroMemory(&oa, sizeof(oa));
        oa.hDc = GetDC(NULL);
        if (open(&oa) != 0) return;
        g_kmtAdapter = oa.hAdapter;
        g_kmtEscape = (PFN_KMTESCAPE)GetProcAddress(g, "D3DKMTEscape");
        if (!g_kmtEscape) return;
    }
    if (n > NVX_ESC_LOG_MAX) n = NVX_ESC_LOG_MAX;
    ZeroMemory(&m, sizeof(m.h));
    m.h.magic = NVX_ESC_MAGIC; m.h.op = NVX_ESC_LOG; m.h.arg2 = (unsigned)n;
    CopyMemory(m.t, text, n);
    ZeroMemory(&e, sizeof(e));
    e.hAdapter = g_kmtAdapter;
    e.pPrivateDriverData = &m;
    e.PrivateDriverDataSize = (UINT)(sizeof(m.h) + n);
    g_kmtEscape(&e);
}

static char g_tag[32];
static void plog(const char *fmt, ...)
{
    char buf[512];
    va_list ap;
    DWORD w;
    HANDLE h;
    int n;
    va_start(ap, fmt);
    n = _snprintf(buf, sizeof(buf) - 3, "%s", g_tag);
    n += _vsnprintf(buf + n, sizeof(buf) - 3 - n, fmt, ap);
    va_end(ap);
    if (n < 0) n = (int)strlen(buf);
    buf[n++] = '\r'; buf[n++] = '\n'; buf[n] = 0;
    h = CreateFileA("C:\\nvx\\d3d9probe.log", FILE_APPEND_DATA, FILE_SHARE_READ, NULL, OPEN_ALWAYS, FILE_FLAG_WRITE_THROUGH, NULL);
    if (h != INVALID_HANDLE_VALUE) { WriteFile(h, buf, (DWORD)n, &w, NULL); CloseHandle(h); }
    if (strncmp(fmt, "kmt:", 4) == 0 || strncmp(fmt, "d3d10:", 6) == 0 || strncmp(fmt, "l9:", 3) == 0 || strncmp(fmt, "dw:", 3) == 0) {
        HANDLE c = CreateFileA("\\\\.\\COM1", GENERIC_WRITE, 0, NULL, OPEN_EXISTING, 0, NULL);
        if (c != INVALID_HANDLE_VALUE) { WriteFile(c, buf, (DWORD)n, &w, NULL); CloseHandle(c); }
    }
    {
        char t[NVX_ESC_LOG_MAX];
        int k = _snprintf(t, sizeof(t), "D3D9PROBE %s", buf);
        klog(t, k < 0 ? (int)sizeof(t) : k);
    }
}

/* Final marker on the guest's COM1 (QEMU serial log) so the host can see the run is over. */
static void com_done(const char *msg)
{
    HANDLE h = CreateFileA("\\\\.\\COM1", GENERIC_WRITE, 0, NULL, OPEN_EXISTING, 0, NULL);
    DWORD w;
    if (h != INVALID_HANDLE_VALUE) {
        WriteFile(h, msg, (DWORD)strlen(msg), &w, NULL);
        CloseHandle(h);
    } else plog("COM1 open failed %lu", GetLastError());
}


/* What dwmcore can learn from dxgkrnl about our adapter: driver version, adapter type, UMD name. */
typedef struct { WCHAR DeviceName[32]; UINT hAdapter; LUID AdapterLuid; UINT VidPnSourceId; } NVXP_OPENGDI;
typedef struct { UINT hAdapter; UINT Type; void *pData; UINT Size; } NVXP_QAI;
static void kmt_dump(void)
{
    typedef LONG (APIENTRY *PFN_OPEN)(NVXP_OPENGDI *);
    typedef LONG (APIENTRY *PFN_QAI)(NVXP_QAI *);
    HMODULE g = LoadLibraryA("gdi32.dll");
    PFN_OPEN open = g ? (PFN_OPEN)GetProcAddress(g, "D3DKMTOpenAdapterFromGdiDisplayName") : NULL;
    PFN_QAI qai = g ? (PFN_QAI)GetProcAddress(g, "D3DKMTQueryAdapterInfo") : NULL;
    DISPLAY_DEVICEW dd;
    DWORD i;
    if (!open || !qai) { plog("kmt: exports missing open=%p qai=%p", open, qai); return; }
    for (i = 0; i < 4; i++) {
        NVXP_OPENGDI o;
        LONG st;
        ZeroMemory(&dd, sizeof(dd)); dd.cb = sizeof(dd);
        if (!EnumDisplayDevicesW(NULL, i, &dd, 0)) break;
        plog("kmt: display %lu name=%ls flags=0x%lx", i, dd.DeviceName, dd.StateFlags);
        ZeroMemory(&o, sizeof(o));
        lstrcpynW(o.DeviceName, dd.DeviceName, 32);
        st = open(&o);
        plog("kmt:   OpenAdapterFromGdiDisplayName st=0x%lx hAdapter=0x%x luid=%lx:%lx vidpn=%u", st, o.hAdapter, o.AdapterLuid.HighPart, o.AdapterLuid.LowPart, o.VidPnSourceId);
        if (st == 0) {
            static const UINT types[] = { 13, 15, 6, 9, 3, 4, 8 };
            static const char *names[] = { "DRIVERVERSION", "ADAPTERTYPE", "ADAPTERADDRESS", "CURRENTDISPLAYMODE", "GETSEGMENTSIZE", "ADAPTERGUID", "ADAPTERREGISTRYINFO" };
            unsigned k, j, z;
            {
                static const UINT sz[] = { 4, 8, 12, 16, 20, 24, 32, 36, 40, 44, 48, 52, 56, 64 };
                static const UINT tt[] = { 15, 9, 14, 12 };
                for (z = 0; z < 4; z++) {
                    for (k = 0; k < sizeof(sz) / sizeof(sz[0]); k++) {
                        unsigned char b2[128];
                        NVXP_QAI q2;
                        LONG s2;
                        ZeroMemory(b2, sizeof(b2));
                        q2.hAdapter = o.hAdapter; q2.Type = tt[z]; q2.pData = b2; q2.Size = sz[k];
                        s2 = qai(&q2);
                        if (s2 == 0) {
                            char hex[200]; int n = 0;
                            for (j = 0; j < sz[k] && j < 44; j++) n += _snprintf(hex + n, sizeof(hex) - n, "%02x", b2[j]);
                            plog("kmt:   QAI type %u size %u OK data=%s", tt[z], sz[k], hex);
                        }
                    }
                    plog("kmt:   QAI type %u scan done", tt[z]);
                }
            }
            {
                unsigned v;
                for (v = 0; v < 3; v++) {
                    UINT bufw[300]; NVXP_QAI q3; LONG s3;
                    ZeroMemory(bufw, sizeof(bufw)); bufw[0] = v;
                    q3.hAdapter = o.hAdapter; q3.Type = 1; q3.pData = bufw; q3.Size = 4 + 260 * 2;
                    s3 = qai(&q3);
                    plog("kmt:   QAI UMDRIVERNAME(1) ver=%u st=0x%lx name=%ls", v, s3, (WCHAR *)(bufw + 1));
                }
                { UINT ob[1200]; NVXP_QAI q4; LONG s4; ZeroMemory(ob, sizeof(ob));
                  q4.hAdapter = o.hAdapter; q4.Type = 2; q4.pData = ob; q4.Size = sizeof(ob);
                  s4 = qai(&q4);
                  plog("kmt:   QAI UMOPENGLINFO(2) st=0x%lx %ls", s4, (WCHAR *)ob); }
            }
            for (k = 0; k < sizeof(types) / sizeof(types[0]); k++) {
                unsigned char buf[600];
                NVXP_QAI q;
                ZeroMemory(buf, sizeof(buf));
                q.hAdapter = o.hAdapter; q.Type = types[k]; q.pData = buf; q.Size = (types[k] == 13 || types[k] == 15) ? 4 : (types[k] == 6) ? 12 : (types[k] == 3) ? 24 : (types[k] == 4) ? 16 : (types[k] == 9) ? 44 : 600;
                st = qai(&q);
                plog("kmt:   QAI %s(%u) st=0x%lx", names[k], types[k], st);
                if (st == 0 && types[k] != 8) {
                    char hex[200]; int n = 0;
                    for (j = 0; j < q.Size && j < 44; j++) n += _snprintf(hex + n, sizeof(hex) - n, "%02x", buf[j]);
                    plog("kmt:     data=%s", hex);
                }
            }
        }
    }
}

static LONG WINAPI crash_filter(EXCEPTION_POINTERS *e)
{
    plog("CRASH code=0x%08lx addr=%p", e->ExceptionRecord->ExceptionCode, e->ExceptionRecord->ExceptionAddress);
    {
        CONTEXT *c = e->ContextRecord;
        ULONG64 *q = (ULONG64 *)(ULONG_PTR)c->Rsp;
        HMODULE d = GetModuleHandleA("d3d9.dll");
        int k;
        plog("  rsp=%llx rax=%llx rcx=%llx rdx=%llx rbx=%llx rsi=%llx rdi=%llx d3d9=%p", c->Rsp, c->Rax, c->Rcx, c->Rdx, c->Rbx, c->Rsi, c->Rdi, d);
        for (k = 0; k < 24 && !IsBadReadPtr(q + k, 8); k++) {
            HMODULE hm = NULL; char nm[MAX_PATH] = "-";
            if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, (LPCSTR)(ULONG_PTR)q[k], &hm) && hm)
                GetModuleFileNameA(hm, nm, sizeof(nm));
            plog("  [rsp+%x]=%llx mod=%s off=%llx (d3d9 disasm va %llx)", k * 8, q[k], nm, hm ? q[k] - (ULONG64)(ULONG_PTR)hm : 0ULL, q[k] - (ULONG64)(ULONG_PTR)d + 0x7ff7a9f0000ULL);
        }
    }
    com_done("\r\nD3D9PROBE-CRASH\r\n");
    return EXCEPTION_EXECUTE_HANDLER;
}

typedef HRESULT (WINAPI *PFN_CREATE9EX)(UINT, IDirect3D9Ex **);

static void try_device(IDirect3D9 *d3d, UINT adapter, HWND wnd, DWORD vp, const char *tag)
{
    D3DPRESENT_PARAMETERS pp;
    IDirect3DDevice9 *dev = NULL;
    HRESULT hr;
    ZeroMemory(&pp, sizeof(pp));
    pp.Windowed = TRUE;
    pp.SwapEffect = D3DSWAPEFFECT_DISCARD;
    pp.BackBufferFormat = D3DFMT_UNKNOWN;
    pp.BackBufferWidth = 256;
    pp.BackBufferHeight = 256;
    pp.hDeviceWindow = wnd;
    plog("%s: CreateDevice adapter=%u vp=0x%lx ...", tag, adapter, vp);
    hr = IDirect3D9_CreateDevice(d3d, adapter, D3DDEVTYPE_HAL, wnd, vp, &pp, &dev);
    plog("%s: CreateDevice hr=0x%08lx dev=%p", tag, hr, dev);
    if (SUCCEEDED(hr) && dev) {
        hr = IDirect3DDevice9_Clear(dev, 0, NULL, D3DCLEAR_TARGET, D3DCOLOR_XRGB(0, 128, 255), 1.0f, 0);
        plog("%s: Clear hr=0x%08lx", tag, hr);
        hr = IDirect3DDevice9_BeginScene(dev);
        plog("%s: BeginScene hr=0x%08lx", tag, hr);
        hr = IDirect3DDevice9_EndScene(dev);
        plog("%s: EndScene hr=0x%08lx", tag, hr);
        hr = IDirect3DDevice9_Present(dev, NULL, NULL, NULL, NULL);
        plog("%s: Present hr=0x%08lx", tag, hr);
        IDirect3DDevice9_Release(dev);
        plog("%s: released", tag);
    }
}

static volatile LONG g_step;
#define STEP(n) InterlockedExchange(&g_step, (n))


/* Peek into the Win7 d3d9.dll CEnum (layout from d3d9 7601 disassembly): shows whether the runtime
 * disabled the HAL (caps flags 0x8 == 0x2000000) and what format ops it kept. */
static void peek_enum(void *d3d, unsigned adapter)
{
    unsigned char *e = (unsigned char *)d3d;
    unsigned char *a = e + 0x190 + (size_t)adapter * 0x308;
    unsigned i, cnt;
    unsigned char *fm;
    if (IsBadReadPtr(a, 0x308)) { plog("peek: adapter struct unreadable"); return; }
    plog("peek: enum+0x44 adapters=%lu enum+0x4f20(softonly)=%lu", *(DWORD *)(e + 0x44), *(DWORD *)(e + 0x4f20));
    plog("peek: caps dev=%lu ord=%lu caps=%08lx caps2=%08lx caps3=%08lx", *(DWORD *)a, *(DWORD *)(a + 4),
         *(DWORD *)(a + 8), *(DWORD *)(a + 0xc), *(DWORD *)(a + 0x10));
    plog("peek: devcaps2=%08lx maxstreams=%lu vs=%08lx ps=%08lx +15c=%08lx", *(DWORD *)(a + 0xd4), *(DWORD *)(a + 0xbc),
         *(DWORD *)(a + 0xc4), *(DWORD *)(a + 0xcc), *(DWORD *)(a + 0x15c));
    {   /* raw dump of the adapter struct tail and every heap pointer in it */
        unsigned off, q;
        for (off = 0x150; off < 0x308; off += 8) {
            unsigned long long v = *(unsigned long long *)(a + off);
            if (v > 0x10000ULL && v < 0x00007fffffffffffULL && !IsBadReadPtr((void *)(ULONG_PTR)v, 0x100)) {
                unsigned char *pp = (unsigned char *)(ULONG_PTR)v;
                plog("raw+%03x ptr=%llx cntprev=%lu:", off, v, *(DWORD *)(a + off - 4));
                for (q = 0; q < 3; q++)
                    plog("   e%u id@58=%lu ops@60=%08lx sz@0=%lu @50=%08lx @54=%08lx @64=%08lx", q,
                         *(DWORD *)(pp + q * 0x78 + 0x58), *(DWORD *)(pp + q * 0x78 + 0x60), *(DWORD *)(pp + q * 0x78),
                         *(DWORD *)(pp + q * 0x78 + 0x50), *(DWORD *)(pp + q * 0x78 + 0x54), *(DWORD *)(pp + q * 0x78 + 0x64));
            } else if (v)
                plog("raw+%03x val=%llx", off, v);
        }
    }
    cnt = *(DWORD *)(a + 0x160);
    fm = *(unsigned char **)(a + 0x168);
    plog("peek: fmtcount=%u fmtptr=%p", cnt, fm);
    for (i = 0; i < cnt && i < 40 && fm && !IsBadReadPtr(fm + (size_t)i * 0x78, 0x78); i++)
        plog("peek: fmt[%u] id=%lu ops=%08lx", i, *(DWORD *)(fm + (size_t)i * 0x78 + 0x58), *(DWORD *)(fm + (size_t)i * 0x78 + 0x60));
    {
        /* other lists: texture formats (+0x174 count, +0x178 ptr), z/stencil (+0x190, +0x198) */
        unsigned lc[2] = { *(DWORD *)(a + 0x174), *(DWORD *)(a + 0x190) };
        unsigned char *lp[2] = { *(unsigned char **)(a + 0x178), *(unsigned char **)(a + 0x198) };
        unsigned k;
        for (k = 0; k < 2; k++) {
            plog("peek: list%u count=%u ptr=%p", k, lc[k], lp[k]);
            for (i = 0; i < lc[k] && i < 40 && lp[k] && !IsBadReadPtr(lp[k] + (size_t)i * 0x78, 0x78); i++)
                plog("peek: list%u[%u] id=%lu ops=%08lx", k, i, *(DWORD *)(lp[k] + (size_t)i * 0x78 + 0x58), *(DWORD *)(lp[k] + (size_t)i * 0x78 + 0x60));
        }
    }
}


/* ---- in-process breakpoints inside Win7 d3d9.dll (diagnostic only) -------------------------------
 * INT3 at chosen instruction addresses (RVAs taken from the 7601 disassembly, image base 0x7ff7a9f0000);
 * the vectored handler logs registers plus a few stack dwords, restores the byte and single-steps. */
typedef struct { ULONG64 va; const char *name; unsigned char orig; } NVX_BP;
static NVX_BP g_bp[] = {
    { 0x7ff7aa0996dULL, "clone-start" }, { 0x7ff7aa099aeULL, "clone-alloc-done" }, { 0x7ff7aa06afcULL, "PopulateModeTables" },
    { 0x7ff7aa023e8ULL, "UpdateModeTable" }, { 0x7ff7aa3cd37ULL, "fabricate" }, { 0x7ff7aa4c6caULL, "4c6ca-store" },
    { 0x7ff7aa102f0ULL, "102f0-store" }, { 0x7ff7aa078dcULL, "store-list" },
};
#define NVX_NBP ((int)(sizeof(g_bp) / sizeof(g_bp[0])))
static ULONG64 g_d3dBase, g_pendingRestore;
static int g_pendingIdx = -1;
static ULONG64 g_wp;
static int g_wpn;
#define BPADDR(i) ((unsigned char *)(ULONG_PTR)(g_bp[i].va - 0x7ff7a9f0000ULL + g_d3dBase))

static LONG CALLBACK bp_handler(EXCEPTION_POINTERS *e)
{
    CONTEXT *c = e->ContextRecord;
    DWORD code = e->ExceptionRecord->ExceptionCode;
    if (code == EXCEPTION_BREAKPOINT) {
        int i;
        for (i = 0; i < NVX_NBP; i++) {
            if ((ULONG64)(ULONG_PTR)BPADDR(i) == c->Rip) {
                DWORD *sp = (DWORD *)(ULONG_PTR)c->Rsp;
                plog("BP %s rax=%llx rcx=%llx rdx=%llx r8=%llx r9=%llx rbx=%llx rsi=%llx rdi=%llx rbp=%llx r13=%llx r15=%llx",
                     g_bp[i].name, c->Rax, c->Rcx, c->Rdx, c->R8, c->R9, c->Rbx, c->Rsi, c->Rdi, c->Rbp, c->R13, c->R15);
                if (IsBadReadPtr(sp, 0x120) == 0)
                    plog("   stk[20..58]=%lx %lx %lx %lx %lx %lx %lx %lx %lx %lx %lx %lx | [80]=%lx [88]=%lx [8c]=%lx [90]=%lx",
                         sp[0x20/4], sp[0x28/4], sp[0x30/4], sp[0x38/4], sp[0x40/4], sp[0x48/4], sp[0x50/4], sp[0x58/4],
                         sp[0x60/4], sp[0x68/4], sp[0x70/4], sp[0x78/4], sp[0x80/4], sp[0x88/4], sp[0x8c/4], sp[0x90/4]);
                if (i == 1)
                    plog("   callback fn rva(disasm va)=%llx", c->Rbx - g_d3dBase + 0x7ff7a9f0000ULL);
                if (i == 2) {
                    unsigned char *base = (unsigned char *)(ULONG_PTR)c->Rsp;
                    DWORD n1 = *(DWORD *)(base + 0x280), n2 = *(DWORD *)(base + 0x288);
                    unsigned char *l1 = *(unsigned char **)(base + 0x290), *l2 = *(unsigned char **)(base + 0x298);
                    unsigned k;
                    plog("   cb out: n1=%lu l1=%p n2=%lu l2=%p hr=%lx", n1, l1, n2, l2, (DWORD)c->Rax);
                    for (k = 0; k < n1 && k < 40 && l1 && !IsBadReadPtr(l1 + k * 0x78, 0x78); k++)
                        plog("   l1[%u] id=%lu ops=%08lx", k, *(DWORD *)(l1 + k * 0x78 + 0x58), *(DWORD *)(l1 + k * 0x78 + 0x60));
                    for (k = 0; k < n2 && k < 8 && l2 && !IsBadReadPtr(l2 + k * 0x14, 0x14); k++)
                        plog("   l2[%u] %08lx %08lx %08lx %08lx %08lx", k, *(DWORD *)(l2 + k * 0x14), *(DWORD *)(l2 + k * 0x14 + 4), *(DWORD *)(l2 + k * 0x14 + 8), *(DWORD *)(l2 + k * 0x14 + 12), *(DWORD *)(l2 + k * 0x14 + 16));
                }
                {
                    ULONG64 rg[5] = { c->Rbx, c->Rsi, c->Rcx, c->Rdi, c->R12 };
                    const char *rn[5] = { "rbx", "rsi", "rcx", "rdi", "r12" };
                    int q;
                    for (q = 0; q < 5; q++)
                        if (rg[q] > 0x10000 && !IsBadReadPtr((void *)(ULONG_PTR)(rg[q] + 0x160), 0x10))
                            plog("   %s+160: cnt=%lu ptr=%llx", rn[q], *(DWORD *)(ULONG_PTR)(rg[q] + 0x160), *(unsigned long long *)(ULONG_PTR)(rg[q] + 0x168));
                }
                if (!strcmp(g_bp[i].name, "store-list") && !g_wp) {
                    ULONG64 en = (c->Rbx & ~0xFFFFULL) + 0x1300;
                    plog("   heap-derived enum guess %llx", en);
                    if (en) {
                        ULONG64 f0 = en + 0x190 + 0x160, f1 = en + 0x190 + 0x168;
                        g_wp = en;
                        c->Dr0 = f0; c->Dr1 = f1; c->Dr2 = f0 + 0x308; c->Dr3 = f1 + 0x308;
                        c->Dr7 = 0x55ULL | (1ULL<<16) | (1ULL<<20) | (1ULL<<24) | (1ULL<<28)
                               | (3ULL<<18) | (2ULL<<22) | (3ULL<<26) | (2ULL<<30);
                        plog("   armed watch on enum=%llx", en);
                    }
                }
                if (!strcmp(g_bp[i].name, "PopulateModeTables") && !g_wp) {
                    ULONG64 f0 = c->Rcx + 0x190 + 0x160, f1 = c->Rcx + 0x190 + 0x168;
                    g_wp = c->Rcx;
                    c->Dr0 = f0; c->Dr1 = f1; c->Dr2 = f0 + 0x308; c->Dr3 = f1 + 0x308;
                    c->Dr7 = 0x55ULL | (1ULL<<16) | (1ULL<<20) | (1ULL<<24) | (1ULL<<28)
                           | (3ULL<<18) | (2ULL<<22) | (3ULL<<26) | (2ULL<<30);
                    plog("   armed watch on enum=%llx fields %llx %llx", c->Rcx, f0, f1);
                }
                *BPADDR(i) = g_bp[i].orig;
                FlushInstructionCache(GetCurrentProcess(), BPADDR(i), 1);
                g_pendingIdx = i;
                c->EFlags |= 0x100;
                return EXCEPTION_CONTINUE_EXECUTION;
            }
        }
        return EXCEPTION_CONTINUE_SEARCH;
    }
    if (code == EXCEPTION_SINGLE_STEP && (c->Dr6 & 0xF)) {
        ULONG64 l = g_wp + 0x190 + 0x160;
        plog("WATCH hit dr6=%llx rip=%llx (disasm va %llx) a0cnt=%lu a0ptr=%llx a1cnt=%lu a1ptr=%llx", c->Dr6, c->Rip,
             c->Rip - g_d3dBase + 0x7ff7a9f0000ULL, *(DWORD *)(ULONG_PTR)l, *(unsigned long long *)(ULONG_PTR)(l + 8),
             *(DWORD *)(ULONG_PTR)(l + 0x308), *(unsigned long long *)(ULONG_PTR)(l + 0x308 + 8));
        if (g_wpn++ < 40) {
            DWORD *sp = (DWORD *)(ULONG_PTR)c->Rsp; ULONG64 *q = (ULONG64 *)(ULONG_PTR)c->Rsp; int k;
            for (k = 0; k < 8 && !IsBadReadPtr(q + k, 8); k++)
                plog("   ret[%d]=%llx", k, q[k] - g_d3dBase + 0x7ff7a9f0000ULL);
            (void)sp;
        }
        c->Dr6 = 0;
        if (g_pendingIdx >= 0) {
            *BPADDR(g_pendingIdx) = 0xCC;
            FlushInstructionCache(GetCurrentProcess(), BPADDR(g_pendingIdx), 1);
            g_pendingIdx = -1;
        }
        return EXCEPTION_CONTINUE_EXECUTION;
    }
    if (code == EXCEPTION_SINGLE_STEP && g_pendingIdx >= 0) {
        *BPADDR(g_pendingIdx) = 0xCC;
        FlushInstructionCache(GetCurrentProcess(), BPADDR(g_pendingIdx), 1);
        g_pendingIdx = -1;
        return EXCEPTION_CONTINUE_EXECUTION;
    }
    return EXCEPTION_CONTINUE_SEARCH;
}

static void install_bps(HMODULE m)
{
    int i;
    g_d3dBase = (ULONG64)(ULONG_PTR)m;
    AddVectoredExceptionHandler(1, bp_handler);
    for (i = 0; i < NVX_NBP; i++) {
        DWORD old;
        unsigned char *a = BPADDR(i);
        if (!VirtualProtect(a, 1, PAGE_EXECUTE_READWRITE, &old)) { plog("bp %s VirtualProtect failed", g_bp[i].name); continue; }
        g_bp[i].orig = *a;
        *a = 0xCC;
        FlushInstructionCache(GetCurrentProcess(), a, 1);
    }
    plog("installed %d breakpoints, d3d9 base=%llx", NVX_NBP, g_d3dBase);
}


#include <dxgi.h>
#include <d3d10_1.h>
typedef HRESULT (WINAPI *PFN_CDXGIF)(REFIID, void **);
typedef HRESULT (WINAPI *PFN_D3D10CD1)(IDXGIAdapter *, D3D10_DRIVER_TYPE, HMODULE, UINT, D3D10_FEATURE_LEVEL1, UINT, ID3D10Device1 **);

/* Level9 requirement-check tracing: INT3 on d3d10level9's checker (VA from win7 sp1 6.2.9200.21830 image). */
typedef struct { ULONG64 va; const char *name; unsigned char orig, expect; } L9BP;
static L9BP g_l9[] = {
    { 0x1800340f8ULL, "checker-entry", 0, 0x48 },
    { 0x180034119ULL, "flags-and-cmp", 0, 0x74 },  /* je (flags ok) */
    { 0x180034141ULL, "mask-test", 0, 0x75 },      /* jne -> fail */
    { 0x180034172ULL, "min-test", 0, 0x72 },       /* jb  -> fail */
    { 0x1800341b4ULL, "fmax-test", 0, 0x0f },      /* ja  -> fail */
    { 0x180034245ULL, "fmt-found", 0, 0x75 },
    { 0x18003426bULL, "fmt-bits", 0, 0x74 },
    { 0x1800342b7ULL, "result-false", 0, 0x33 },
};
#define L9N ((int)(sizeof(g_l9) / sizeof(g_l9[0])))
static ULONG64 g_l9base;
static volatile LONG g_l9rearm = -1, g_l9cnt;
static LONG CALLBACK l9_veh(EXCEPTION_POINTERS *e)
{
    CONTEXT *c = e->ContextRecord;
    int i;
    if (e->ExceptionRecord->ExceptionCode == EXCEPTION_BREAKPOINT) {
        for (i = 0; i < L9N; i++) {
            unsigned char *a = (unsigned char *)(ULONG_PTR)(g_l9[i].va - 0x180000000ULL + g_l9base);
            if ((ULONG_PTR)e->ExceptionRecord->ExceptionAddress == (ULONG_PTR)a) {
                DWORD old;
                if (InterlockedIncrement(&g_l9cnt) < 400) {
                    ULONG64 *r8p = (ULONG64 *)(ULONG_PTR)c->R8;
                    if (!strcmp(g_l9[i].name, "checker-entry"))
                        plog("l9: %s rcx=%llx rdx=%llx(req) flags=%lx caps.flags=%lx", g_l9[i].name, c->Rcx, c->Rdx, 0UL,
                             IsBadReadPtr((void *)(ULONG_PTR)(c->Rcx + 0x130), 4) ? 0UL : *(DWORD *)(ULONG_PTR)(c->Rcx + 0x130));
                    else if (!strcmp(g_l9[i].name, "mask-test"))
                        plog("l9: mask entry=%llx off=%llx need=%08lx have&need=%08lx ZF=%d", c->Rdx, *(ULONG64 *)(ULONG_PTR)c->Rdx, *(DWORD *)(ULONG_PTR)(c->Rdx + 8), c->Rcx, !!(c->EFlags & 0x40));
                    else if (!strcmp(g_l9[i].name, "min-test"))
                        plog("l9: min capsoff=%llx have=%08lx need=%08lx CF=%d", c->Rcx * 4, *(DWORD *)(ULONG_PTR)(c->R10 + c->Rcx * 4), (DWORD)c->Rax, !!(c->EFlags & 1));
                    else if (!strcmp(g_l9[i].name, "fmax-test"))
                        plog("l9: fmax capsoff=%llx have=%08lx ZF=%d CF=%d", c->Rax * 4, *(DWORD *)(ULONG_PTR)(c->R10 + c->Rax * 4), !!(c->EFlags & 0x40), !!(c->EFlags & 1));
                    else if (!strcmp(g_l9[i].name, "fmt-found"))
                        plog("l9: fmt rax=%llx r11=%llx r9+rdx=%llx fmtid=%lu wantbits=%08lx", c->Rax, c->R11, c->R9 + c->Rdx, *(DWORD *)(ULONG_PTR)(c->R9 + c->Rdx), *(DWORD *)(ULONG_PTR)(c->R9 + c->Rdx + 4));
                    else
                        plog("l9: %s rax=%llx rbx=%llx rcx=%llx rdx=%llx r8=%llx r9=%llx rsi=%llx", g_l9[i].name, c->Rax, c->Rbx, c->Rcx, c->Rdx, c->R8, c->R9, c->Rsi);
                    (void)r8p;
                }
                VirtualProtect(a, 1, PAGE_EXECUTE_READWRITE, &old);
                *a = g_l9[i].orig;
                g_l9rearm = i;
                c->EFlags |= 0x100;
                return EXCEPTION_CONTINUE_EXECUTION;
            }
        }
    } else if (e->ExceptionRecord->ExceptionCode == EXCEPTION_SINGLE_STEP && g_l9rearm >= 0) {
        unsigned char *a = (unsigned char *)(ULONG_PTR)(g_l9[g_l9rearm].va - 0x180000000ULL + g_l9base);
        *a = 0xCC;
        g_l9rearm = -1;
        return EXCEPTION_CONTINUE_EXECUTION;
    }
    return EXCEPTION_CONTINUE_SEARCH;
}
static void l9_install(void)
{
    HMODULE m = LoadLibraryA("d3d10level9.dll");
    int i;
    if (!m) { plog("l9: LoadLibrary failed %lu", GetLastError()); return; }
    g_l9base = (ULONG64)(ULONG_PTR)m;
    AddVectoredExceptionHandler(1, l9_veh);
    for (i = 0; i < L9N; i++) {
        unsigned char *a = (unsigned char *)(ULONG_PTR)(g_l9[i].va - 0x180000000ULL + g_l9base);
        DWORD old;
        if (IsBadReadPtr(a, 1) || *a != g_l9[i].expect) { plog("l9: bp %s byte mismatch (%02x vs %02x)", g_l9[i].name, IsBadReadPtr(a, 1) ? 0 : *a, g_l9[i].expect); continue; }
        VirtualProtect(a, 1, PAGE_EXECUTE_READWRITE, &old);
        g_l9[i].orig = *a;
        *a = 0xCC;
    }
    plog("l9: installed, base=%llx", g_l9base);
}
static void d3d10_probe(void)
{
    HMODULE dx = LoadLibraryA("dxgi.dll"), d10 = LoadLibraryA("d3d10_1.dll");
    PFN_CDXGIF cf; PFN_D3D10CD1 cd; IDXGIFactory *f = NULL; HRESULT hr; UINT i;
    static const D3D10_FEATURE_LEVEL1 lv[] = { D3D10_FEATURE_LEVEL_10_1, D3D10_FEATURE_LEVEL_10_0,
        D3D10_FEATURE_LEVEL_9_3, D3D10_FEATURE_LEVEL_9_2, D3D10_FEATURE_LEVEL_9_1 };
    plog("d3d10: dxgi=%p d3d10_1=%p", dx, d10);
    if (getenv("NVX_PROBE_L9TRACE")) l9_install();
    if (!dx || !d10) return;
    cf = (PFN_CDXGIF)GetProcAddress(dx, "CreateDXGIFactory");
    cd = (PFN_D3D10CD1)GetProcAddress(d10, "D3D10CreateDevice1");
    hr = cf(&IID_IDXGIFactory, (void **)&f);
    plog("d3d10: CreateDXGIFactory hr=%08lx", hr);
    if (FAILED(hr)) return;
    if (getenv("NVX_PROBE_FULL")) { ID3D10Device1 *dv = NULL;
      hr = cd(NULL, D3D10_DRIVER_TYPE_HARDWARE, NULL, D3D10_CREATE_DEVICE_BGRA_SUPPORT, D3D10_FEATURE_LEVEL_9_1, D3D10_1_SDK_VERSION, &dv);
      plog("d3d10: NULL-adapter HW 9_1 hr=%08lx", hr); if (dv) dv->lpVtbl->Release(dv);
      dv = NULL;
      hr = cd(NULL, D3D10_DRIVER_TYPE_WARP, NULL, D3D10_CREATE_DEVICE_BGRA_SUPPORT, D3D10_FEATURE_LEVEL_10_1, D3D10_1_SDK_VERSION, &dv);
      plog("d3d10: WARP 10_1 hr=%08lx", hr); if (dv) dv->lpVtbl->Release(dv);
      dv = NULL;
      hr = cd(NULL, D3D10_DRIVER_TYPE_REFERENCE, NULL, 0, D3D10_FEATURE_LEVEL_10_0, D3D10_1_SDK_VERSION, &dv);
      plog("d3d10: REF 10_0 hr=%08lx", hr); if (dv) dv->lpVtbl->Release(dv); }
    for (i = 0; ; i++) {
        IDXGIAdapter *a = NULL; DXGI_ADAPTER_DESC d; UINT k; UINT64 umd = 0;
        hr = f->lpVtbl->EnumAdapters(f, i, &a);
        if (FAILED(hr)) { plog("d3d10: EnumAdapters(%u) hr=%08lx", i, hr); break; }
        hr = a->lpVtbl->GetDesc(a, &d);
        plog("d3d10: adapter %u GetDesc hr=%08lx vid=%04x dev=%04x vram=%llu sys=%llu shared=%llu", i, hr,
             d.VendorId, d.DeviceId, (unsigned long long)d.DedicatedVideoMemory,
             (unsigned long long)d.DedicatedSystemMemory, (unsigned long long)d.SharedSystemMemory);
        hr = a->lpVtbl->CheckInterfaceSupport(a, &IID_ID3D10Device, (LARGE_INTEGER *)&umd);
        plog("d3d10: CheckInterfaceSupport(ID3D10Device) hr=%08lx umd=%llx", hr, (unsigned long long)umd);
        for (k = 0; k < 4; k++) {
            IDXGIOutput *o = NULL; DXGI_OUTPUT_DESC od; UINT nm = 0; int w;
            hr = a->lpVtbl->EnumOutputs(a, k, &o);
            if (FAILED(hr)) { plog("d3d10: EnumOutputs(%u) hr=%08lx", k, hr); break; }
            hr = o->lpVtbl->GetDesc(o, &od);
            plog("d3d10: output %u GetDesc hr=%08lx attached=%d rect=%ld,%ld-%ld,%ld", k, hr, (int)od.AttachedToDesktop,
                 od.DesktopCoordinates.left, od.DesktopCoordinates.top, od.DesktopCoordinates.right, od.DesktopCoordinates.bottom);
            hr = o->lpVtbl->GetDisplayModeList(o, DXGI_FORMAT_B8G8R8A8_UNORM, 0, &nm, NULL);
            plog("d3d10: output %u GetDisplayModeList hr=%08lx count=%u", k, hr, nm);
            for (w = 0; w < 3; w++) {
                DWORD t0 = GetTickCount();
                hr = o->lpVtbl->WaitForVBlank(o);
                plog("d3d10: output %u WaitForVBlank hr=%08lx ms=%lu", k, hr, GetTickCount() - t0);
            }
            o->lpVtbl->Release(o);
        }
        for (k = 0; k < 5; k++) {
            ID3D10Device1 *dev = NULL;
            hr = cd(a, D3D10_DRIVER_TYPE_HARDWARE, NULL, D3D10_CREATE_DEVICE_BGRA_SUPPORT, lv[k], D3D10_1_SDK_VERSION, &dev);
            plog("d3d10: CreateDevice1(adapter %u level 0x%x) hr=%08lx dev=%p", i, (unsigned)lv[k], hr, dev);
            if (dev) {
                static const GUID iidRes = {0x035f3ab4,0x482e,0x4e50,{0xb4,0x1f,0x8a,0x7f,0x8b,0xd8,0x96,0x0b}};
                unsigned t;
                for (t = 0; t < 12; t++) {
                    D3D10_TEXTURE2D_DESC td; ID3D10Texture2D *tx = NULL; HRESULT h2;
                    ZeroMemory(&td, sizeof(td));
                    td.Width = 256; td.Height = 256; td.MipLevels = 1; td.ArraySize = 1; td.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
                    td.SampleDesc.Count = 1; td.Usage = D3D10_USAGE_DEFAULT;
                    td.BindFlags = D3D10_BIND_RENDER_TARGET | D3D10_BIND_SHADER_RESOURCE;
                    td.MiscFlags = D3D10_RESOURCE_MISC_SHARED;
                    h2 = dev->lpVtbl->CreateTexture2D(dev, &td, NULL, &tx);
                    plog("d3d10: shared-test %u CreateTexture2D hr=%08lx misc=%x", t, h2, (unsigned)td.MiscFlags);
                    if (SUCCEEDED(h2) && tx) {
                        IDXGIResource *r = NULL; HANDLE sh = NULL;
                        h2 = tx->lpVtbl->QueryInterface(tx, &iidRes, (void **)&r);
                        if (SUCCEEDED(h2) && r) { h2 = r->lpVtbl->GetSharedHandle(r, &sh); plog("d3d10: shared-test %u GetSharedHandle hr=%08lx handle=%p", t, h2, sh); r->lpVtbl->Release(r); }
                        tx->lpVtbl->Release(tx);
                    }
                }
                dev->lpVtbl->Release(dev); break;
            }
        }
    }
}


/* Debugger-style tracer for Dwm.exe: logs messages from dwmcore and the fatal-exit path. */
#include <tlhelp32.h>
typedef struct { ULONG64 rva; const char *name; unsigned char orig; ULONG64 base; } DWBP;
static DWBP g_dw[] = { { 0xa668, "dwm-msg", 0, 0 }, { 0xe3bc, "dwm-9023/9024", 0, 0 }, { 0xe9e0, "dwm-fatalexit", 0, 0 }, { 0x3620, "dwm-peek", 0, 0 }, { 0x1dac, "dwm-top", 0, 0 }, { 0x60ca4, "core-fail", 0, 0 }, { 0x334f0, "enq", 0, 0 }, { 0x11a42, "src", 0, 0 }, { 0x11aa6, "src", 0, 0 }, { 0x7a50a, "src", 0, 0 }, { 0x7aad7, "src", 0, 0 }, { 0x836e1, "src", 0, 0 }, { 0x84464, "src", 0, 0 }, { 0x847eb, "src", 0, 0 }, { 0x848f1, "src", 0, 0 }, { 0x84fc6, "src", 0, 0 }, { 0x8533c, "src", 0, 0 }, { 0x8535f, "src", 0, 0 }, { 0x8554e, "src", 0, 0 }, { 0x85590, "src", 0, 0 }, { 0x855d2, "src", 0, 0 }, { 0x85614, "src", 0, 0 }, { 0x8575a, "src", 0, 0 }, { 0x858ff, "src", 0, 0 }, { 0x85947, "src", 0, 0 }, { 0x85977, "src", 0, 0 }, { 0x8a9d0, "src", 0, 0 }, { 0x8a9ef, "src", 0, 0 }, { 0x97db1, "src", 0, 0 }, { 0x9a4f5, "src", 0, 0 }, { 0xa6578, "src", 0, 0 }, { 0xb0ac0, "src", 0, 0 }, { 0xb0acf, "src", 0, 0 } };
#define DWN ((int)(sizeof(g_dw) / sizeof(g_dw[0])))
static DWORD find_dwm(void)
{
    PROCESSENTRY32 pe; HANDLE sn = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0); DWORD pid = 0;
    if (sn == INVALID_HANDLE_VALUE) return 0;
    pe.dwSize = sizeof(pe);
    if (Process32First(sn, &pe)) do { if (!lstrcmpiA(pe.szExeFile, "dwm.exe")) { pid = pe.th32ProcessID; break; } } while (Process32Next(sn, &pe));
    CloseHandle(sn);
    return pid;
}
static int g_dwPassive;
static DWORD WINAPI dwm_trace(void *arg)
{
    DWORD end = GetTickCount() + 420000, lastpid = 0, lastkick = 0;
    (void)arg;
    if (!g_dwPassive) system("net stop uxsms >nul 2>&1");
    plog("dw: uxsms stopped; dwm pid now %lu", find_dwm());
    if (!g_dwPassive) {
        STARTUPINFOA si; PROCESS_INFORMATION pi; char cl[] = "net start uxsms";
        ZeroMemory(&si, sizeof(si)); si.cb = sizeof(si); si.dwFlags = STARTF_USESHOWWINDOW; si.wShowWindow = SW_HIDE;
        if (CreateProcessA(NULL, cl, NULL, NULL, FALSE, CREATE_NO_WINDOW, NULL, NULL, &si, &pi)) { CloseHandle(pi.hThread); CloseHandle(pi.hProcess); }
    }
    lastkick = GetTickCount();
    while (GetTickCount() < end) {
        DWORD pid = find_dwm();
        if (!g_dwPassive && !pid && GetTickCount() - lastkick > 60000) {
            lastkick = GetTickCount();
            plog("dw: restarting uxsms to launch dwm");
            system("net start uxsms >nul 2>&1");
        }
        DEBUG_EVENT ev; ULONG64 base = 0; HANDLE hp = NULL; int rearm = -1; DWORD rearmTid = 0;
        if (!pid || pid == lastpid) { Sleep(15); continue; }
        lastpid = pid;
        if (!DebugActiveProcess(pid)) { plog("dw: attach pid %lu failed %lu", pid, GetLastError()); continue; }
        DebugSetProcessKillOnExit(FALSE);
        plog("dw: attached to dwm pid %lu", pid);
        for (;;) {
            DWORD cont = DBG_CONTINUE;
            if (!WaitForDebugEvent(&ev, 20000)) { plog("dw: wait timeout/err %lu", GetLastError()); if (find_dwm() != pid) break; continue; }
            if (ev.dwDebugEventCode == CREATE_PROCESS_DEBUG_EVENT) {
                int i;
                base = (ULONG64)(ULONG_PTR)ev.u.CreateProcessInfo.lpBaseOfImage;
                hp = ev.u.CreateProcessInfo.hProcess;
                plog("dw: image base %llx", base);
                for (i = 0; i < 5; i++) {
                    unsigned char b = 0xCC; SIZE_T n; DWORD old;
                    g_dw[i].base = base;
                    VirtualProtectEx(hp, (void *)(ULONG_PTR)(base + g_dw[i].rva), 1, PAGE_EXECUTE_READWRITE, &old);
                    ReadProcessMemory(hp, (void *)(ULONG_PTR)(base + g_dw[i].rva), &g_dw[i].orig, 1, &n);
                    WriteProcessMemory(hp, (void *)(ULONG_PTR)(base + g_dw[i].rva), &b, 1, &n);
                }
                for (i = 5; i < DWN; i++) g_dw[i].base = 0;
                if (ev.u.CreateProcessInfo.hFile) CloseHandle(ev.u.CreateProcessInfo.hFile);
            } else if (ev.dwDebugEventCode == EXCEPTION_DEBUG_EVENT) {
                DWORD code = ev.u.Exception.ExceptionRecord.ExceptionCode;
                ULONG64 addr = (ULONG64)(ULONG_PTR)ev.u.Exception.ExceptionRecord.ExceptionAddress;
                HANDLE ht = OpenThread(THREAD_ALL_ACCESS, FALSE, ev.dwThreadId);
                if (code == EXCEPTION_BREAKPOINT && ht) {
                    int i, hit = -1;
                    for (i = 0; i < DWN; i++) if (g_dw[i].base && addr == g_dw[i].base + g_dw[i].rva) hit = i;
                    if (hit >= 0) {
                        CONTEXT c; SIZE_T n; unsigned char buf[0x3c]; ULONG64 ret = 0, st[6]; int k;
                        c.ContextFlags = CONTEXT_FULL; GetThreadContext(ht, &c);
                        ReadProcessMemory(hp, (void *)(ULONG_PTR)c.Rsp, st, sizeof(st), &n);
                        ret = st[0];
                        if (hit == 0) {
                            ZeroMemory(buf, sizeof(buf));
                            ReadProcessMemory(hp, (void *)(ULONG_PTR)c.Rcx, buf, sizeof(buf), &n);
                            plog("dw: dwm-msg ret=%llx rcx=%llx type=%lu words: %08lx %08lx %08lx %08lx %08lx %08lx %08lx %08lx %08lx %08lx", ret - base, c.Rcx,
                                 *(DWORD *)buf, ((DWORD *)buf)[1], ((DWORD *)buf)[2], ((DWORD *)buf)[3], ((DWORD *)buf)[4], ((DWORD *)buf)[5], ((DWORD *)buf)[6], ((DWORD *)buf)[7], ((DWORD *)buf)[8], ((DWORD *)buf)[9], ((DWORD *)buf)[10]);
                            if (*(DWORD *)buf > 30) {
                                ULONG64 sk[200]; unsigned z, hits = 0; SIZE_T nn2;
                                ZeroMemory(sk, sizeof(sk)); ReadProcessMemory(hp, (void *)(ULONG_PTR)c.Rsp, sk, sizeof(sk), &nn2);
                                for (z = 0; z < 200 && hits < 16; z++) { MEMORY_BASIC_INFORMATION m5; char n5[MAX_PATH] = "?"; char *sl5;
                                    if (!sk[z] || !VirtualQueryEx(hp, (void *)(ULONG_PTR)sk[z], &m5, sizeof(m5)) || m5.Type != MEM_IMAGE || !(m5.Protect & (PAGE_EXECUTE|PAGE_EXECUTE_READ|PAGE_EXECUTE_READWRITE|PAGE_EXECUTE_WRITECOPY))) continue;
                                    GetMappedFileNameA(hp, (void *)(ULONG_PTR)sk[z], n5, sizeof(n5)); sl5 = strrchr(n5, '\\');
                                    plog("dw: MSGFRAME[%u] %s+%llx", z, sl5 ? sl5 + 1 : n5, sk[z] - (ULONG64)(ULONG_PTR)m5.AllocationBase); hits++; }
                            }
                        } else if (hit == 4) {
                            DWORD mw[6]; SIZE_T nm2; static int tc; ZeroMemory(mw, sizeof(mw));
                            ReadProcessMemory(hp, (void *)(ULONG_PTR)c.Rcx, mw, sizeof(mw), &nm2);
                            if (++tc <= 300) plog("dw: TOP#%d tick=%lu outer=%lu w1=%08lx inner=%lu w3=%08lx w4=%08lx", tc, GetTickCount(), mw[0], mw[1], mw[2], mw[3], mw[4]);
                        } else if (hit >= 5) {
                            if (g_dw[hit].name[0] == 'e') {
                                static int ec; DWORD mt[4]; SIZE_T nm; ZeroMemory(mt, sizeof(mt));
                                ReadProcessMemory(hp, (void *)(ULONG_PTR)c.Rdx, mt, sizeof(mt), &nm);
                                if (++ec <= 80 || mt[0] > 26) {
                                    ULONG64 sk[160]; unsigned z, hits = 0; SIZE_T nn3; char line[400]; int o3;
                                    ZeroMemory(sk, sizeof(sk)); ReadProcessMemory(hp, (void *)(ULONG_PTR)c.Rsp, sk, sizeof(sk), &nn3);
                                    o3 = _snprintf(line, sizeof(line), "dw: ENQ type=%lu w1=%08lx w2=%08lx w3=%08lx from:", mt[0], mt[1], mt[2], mt[3]);
                                    for (z = 0; z < 160 && hits < 6 && o3 > 0 && o3 < 330; z++) { MEMORY_BASIC_INFORMATION m6; char n6[MAX_PATH] = "?"; char *sl6;
                                        if (!sk[z] || !VirtualQueryEx(hp, (void *)(ULONG_PTR)sk[z], &m6, sizeof(m6)) || m6.Type != MEM_IMAGE || !(m6.Protect & (PAGE_EXECUTE|PAGE_EXECUTE_READ|PAGE_EXECUTE_READWRITE|PAGE_EXECUTE_WRITECOPY))) continue;
                                        GetMappedFileNameA(hp, (void *)(ULONG_PTR)sk[z], n6, sizeof(n6)); sl6 = strrchr(n6, '\\');
                                        o3 += _snprintf(line + o3, sizeof(line) - o3, " %.12s+%llx", sl6 ? sl6 + 1 : n6, sk[z] - (ULONG64)(ULONG_PTR)m6.AllocationBase); hits++; }
                                    plog("%s", line);
                                }
                            } else if (g_dw[hit].name[0] == 'X') {
                                static int xc; if (++xc <= 60) {
                                    if (g_dw[hit].name[1] == 'c') {
                                        ULONG64 vt = 0, tgt = 0; char mn[MAX_PATH] = "?"; SIZE_T n3;
                                        ReadProcessMemory(hp, (void *)(ULONG_PTR)c.Rax, &vt, 8, &n3);
                                        ReadProcessMemory(hp, (void *)(ULONG_PTR)(c.Rax + 0x50), &tgt, 8, &n3);
                                        GetMappedFileNameA(hp, (void *)(ULONG_PTR)tgt, mn, sizeof(mn));
                                        plog("dw: %s tick=%lu obj=%llx target=%llx in %s", g_dw[hit].name, GetTickCount(), c.Rcx, tgt, mn);
                                    } else plog("dw: %s tick=%lu eax=%08lx", g_dw[hit].name, GetTickCount(), (DWORD)c.Rax);
                                }
                            } else {
                            ULONG64 chain[24]; SIZE_T n2; int q2, nn = 0; char ln[300]; int o;
                            static int sc; static unsigned char per[0x100000 / 16]; ZeroMemory(chain, sizeof(chain));
                            ReadProcessMemory(hp, (void *)(ULONG_PTR)c.Rsp, chain, sizeof(chain), &n2);
                            o = _snprintf(ln, sizeof(ln), "dw: SRC site=%llx chain:", g_dw[hit].rva);
                            for (q2 = 0; q2 < 24 && nn < 8; q2++)
                                if (chain[q2] > g_dw[hit].base && chain[q2] < g_dw[hit].base + 0x200000) { o += _snprintf(ln + o, sizeof(ln) - o, " %llx", chain[q2] - g_dw[hit].base); nn++; }
                            { unsigned idx = (unsigned)((g_dw[hit].rva >> 4) & 0xFFFF); if (idx < sizeof(per) && per[idx] < 3 && ++sc <= 150) { per[idx]++; plog("%s", ln); } }
                            }
                        } else if (hit == 4) {
                            static int cf; if (++cf <= 120) plog("dw: core-fail hr=%08lx line=%lu caller rva=%llx", (DWORD)c.Rcx, (DWORD)c.Rdx, ret - g_dw[4].base);
                        } else if (hit == 3) {
                            /* peek thunk: only log occasionally */
                            static int pk; if (++pk <= 3) plog("dw: peek ret=%llx", ret - base);
                        } else {
                            plog("dw: %s ret=%llx rcx=%llx", g_dw[hit].name, ret - base, c.Rcx);
                            for (k = 0; k < 6; k++) plog("dw:   stack[%d]=%llx (rva %llx)", k, st[k], st[k] - base);
                        }
                        c.Rip = addr; c.EFlags |= 0x100; SetThreadContext(ht, &c);
                        WriteProcessMemory(hp, (void *)(ULONG_PTR)addr, &g_dw[hit].orig, 1, &n);
                        FlushInstructionCache(hp, (void *)(ULONG_PTR)addr, 1);
                        rearm = hit; rearmTid = ev.dwThreadId;
                    } else if (!ev.u.Exception.dwFirstChance) cont = DBG_EXCEPTION_NOT_HANDLED;
                    else cont = DBG_CONTINUE; /* initial attach breakpoint */
                } else if (code == EXCEPTION_SINGLE_STEP && rearm >= 0 && rearmTid == ev.dwThreadId) {
                    unsigned char b = 0xCC; SIZE_T n;
                    WriteProcessMemory(hp, (void *)(ULONG_PTR)(g_dw[rearm].base + g_dw[rearm].rva), &b, 1, &n);
                    FlushInstructionCache(hp, (void *)(ULONG_PTR)(g_dw[rearm].base + g_dw[rearm].rva), 1);
                    rearm = -1;
                } else {
                    {
                        char mn[MAX_PATH] = "?"; ULONG64 mb = 0; MEMORY_BASIC_INFORMATION mbi; CONTEXT cx; SIZE_T nr; unsigned char code8[16]; unsigned q;
                        if (hp) {
                            GetMappedFileNameA(hp, (void *)(ULONG_PTR)addr, mn, sizeof(mn));
                            if (VirtualQueryEx(hp, (void *)(ULONG_PTR)addr, &mbi, sizeof(mbi))) mb = (ULONG64)(ULONG_PTR)mbi.AllocationBase;
                            plog("dw: EXC %08lx addr=%llx module=%s modbase=%llx rva=%llx first=%lu info0=%llx info1=%llx", code, addr, mn, mb, addr - mb,
                                 ev.u.Exception.dwFirstChance, (unsigned long long)ev.u.Exception.ExceptionRecord.ExceptionInformation[0], (unsigned long long)ev.u.Exception.ExceptionRecord.ExceptionInformation[1]);
                            if (ht) { cx.ContextFlags = CONTEXT_FULL; if (GetThreadContext(ht, &cx)) {
                                ULONG64 st2[10]; ZeroMemory(st2, sizeof(st2)); ReadProcessMemory(hp, (void *)(ULONG_PTR)cx.Rsp, st2, sizeof(st2), &nr);
                                plog("dw: EXC regs rax=%llx rcx=%llx rdx=%llx rbx=%llx rsi=%llx rdi=%llx rsp=%llx", cx.Rax, cx.Rcx, cx.Rdx, cx.Rbx, cx.Rsi, cx.Rdi, cx.Rsp);
                                for (q = 0; q < 10; q++) { MEMORY_BASIC_INFORMATION m2; char n2[MAX_PATH] = "?"; ULONG64 ab = 0; if (VirtualQueryEx(hp, (void *)(ULONG_PTR)st2[q], &m2, sizeof(m2)) && m2.Type == MEM_IMAGE) { GetMappedFileNameA(hp, (void *)(ULONG_PTR)st2[q], n2, sizeof(n2)); ab = (ULONG64)(ULONG_PTR)m2.AllocationBase; } plog("dw: EXC stack[%u]=%llx base=%llx rva=%llx %s", q, st2[q], ab, ab ? st2[q] - ab : 0ULL, n2); }
                            } }
                            if (code == 0xe06d7363 && ht) {
                                ULONG64 obj = (ULONG64)ev.u.Exception.ExceptionRecord.ExceptionInformation[1], hv[2] = {0, 0};
                                CONTEXT c3; ULONG64 sk[320]; unsigned z, hits = 0;
                                ReadProcessMemory(hp, (void *)(ULONG_PTR)obj, hv, sizeof(hv), &nr);
                                plog("dw: CXX obj=%llx vtbl=%llx hr=%08llx", obj, hv[0], hv[1] & 0xffffffffULL);
                                c3.ContextFlags = CONTEXT_FULL;
                                if (GetThreadContext(ht, &c3)) {
                                    ZeroMemory(sk, sizeof(sk)); ReadProcessMemory(hp, (void *)(ULONG_PTR)c3.Rsp, sk, sizeof(sk), &nr);
                                    for (z = 0; z < 320 && hits < 14; z++) { MEMORY_BASIC_INFORMATION m4; char n4[MAX_PATH] = "?"; char *sl; ULONG64 ab4;
                                        if (!sk[z] || !VirtualQueryEx(hp, (void *)(ULONG_PTR)sk[z], &m4, sizeof(m4)) || m4.Type != MEM_IMAGE || !(m4.Protect & (PAGE_EXECUTE|PAGE_EXECUTE_READ|PAGE_EXECUTE_READWRITE|PAGE_EXECUTE_WRITECOPY))) continue;
                                        ab4 = (ULONG64)(ULONG_PTR)m4.AllocationBase; GetMappedFileNameA(hp, (void *)(ULONG_PTR)sk[z], n4, sizeof(n4)); sl = strrchr(n4, '\\');
                                        plog("dw: CXX frame[%u] %s+%llx", z, sl ? sl + 1 : n4, sk[z] - ab4); hits++; }
                                }
                            }
                            ZeroMemory(code8, sizeof(code8)); (void)code8;
                        }
                    }
                    plog("dw: exception %08lx at %llx first=%lu", code, addr - base, ev.u.Exception.dwFirstChance);
                    cont = DBG_EXCEPTION_NOT_HANDLED;
                }
                if (ht) CloseHandle(ht);
            } else if (ev.dwDebugEventCode == EXIT_PROCESS_DEBUG_EVENT) {
                plog("dw: dwm exited code=0x%08lx", ev.u.ExitProcess.dwExitCode);
                ContinueDebugEvent(ev.dwProcessId, ev.dwThreadId, DBG_CONTINUE);
                break;
            } else if (ev.dwDebugEventCode == LOAD_DLL_DEBUG_EVENT) {
                if (ev.u.LoadDll.hFile) {
                    char nm[MAX_PATH] = "";
                    GetFinalPathNameByHandleA(ev.u.LoadDll.hFile, nm, sizeof(nm), 0);
                    if (strstr(nm, "dwmcore.dll") && hp) {
                        unsigned char b = 0xCC; SIZE_T n; DWORD old; int i;
                        for (i = 5; i < DWN; i++) {
                            g_dw[i].base = (ULONG64)(ULONG_PTR)ev.u.LoadDll.lpBaseOfDll;
                            VirtualProtectEx(hp, (void *)(ULONG_PTR)(g_dw[i].base + g_dw[i].rva), 1, PAGE_EXECUTE_READWRITE, &old);
                            ReadProcessMemory(hp, (void *)(ULONG_PTR)(g_dw[i].base + g_dw[i].rva), &g_dw[i].orig, 1, &n);
                            WriteProcessMemory(hp, (void *)(ULONG_PTR)(g_dw[i].base + g_dw[i].rva), &b, 1, &n);
                        }
                        plog("dw: dwmcore at %llx", g_dw[5].base);
                    }
                    CloseHandle(ev.u.LoadDll.hFile);
                }
            }
            ContinueDebugEvent(ev.dwProcessId, ev.dwThreadId, cont);
        }
    }
    return 0;
}

static DWORD WINAPI probe_main(void *arg);

int main(int argc, char **argv)
{
    HANDLE t;
    DWORD i;
    SetUnhandledExceptionFilter(crash_filter);
    if (argc >= 2) {
        /* child: one NVXFMT variant, fresh d3d9/UMD load */
        _snprintf(g_tag, sizeof(g_tag), "[v%s] ", argv[1]);
        plog("child pid=%lu", GetCurrentProcessId());
    } else if (getenv("NVX_DWM_ONLY")) {
        g_dwPassive = 1;
        plog("dwm-only passive tracer pid=%lu", GetCurrentProcessId());
        dwm_trace(NULL);
        return 0;
    } else {
        plog("probe launched pid=%lu, waiting 45 s", GetCurrentProcessId());
        CreateThread(NULL, 0, dwm_trace, NULL, 0, NULL);
        kmt_dump();
        d3d10_probe();
        Sleep(45000);
    }
    if (argc < 2) {
        static const char *vars[] = { "0" };
        char exe[MAX_PATH];
        unsigned k;
        GetModuleFileNameA(NULL, exe, sizeof(exe));
        for (k = 0; k < sizeof(vars) / sizeof(vars[0]); k++) {
            STARTUPINFOA si; PROCESS_INFORMATION pi; char cl[MAX_PATH + 16];
            ZeroMemory(&si, sizeof(si)); si.cb = sizeof(si);
            SetEnvironmentVariableA("NVXFMT", vars[k]);
            _snprintf(cl, sizeof(cl), "\"%s\" %s", exe, vars[k]);
            if (CreateProcessA(NULL, cl, NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi)) {
                if (WaitForSingleObject(pi.hProcess, 90000) != WAIT_OBJECT_0) { plog("variant %s timed out", vars[k]); TerminateProcess(pi.hProcess, 1); }
                CloseHandle(pi.hProcess); CloseHandle(pi.hThread);
            } else plog("variant %s CreateProcess failed %lu", vars[k], GetLastError());
        }
        plog("all variants done");
    }
    t = CreateThread(NULL, 0, probe_main, NULL, 0, NULL);
    for (i = 0; i < (argc >= 2 ? 12u : 24u); i++) {
        if (WaitForSingleObject(t, 5000) == WAIT_OBJECT_0) { plog("probe thread finished"); break; }
        plog("heartbeat %lus step=%ld", (i + 1) * 5, g_step);
    }
    return 0;
}

static DWORD WINAPI probe_main(void *arg)
{
    HMODULE m;
    IDirect3D9 *d3d;
    PFN_CREATE9EX create9ex;
    D3DCAPS9 caps;
    HRESULT hr;
    UINT n, i;
    HWND wnd;

    (void)arg;
    STEP(1); plog("loading d3d9.dll");
    m = LoadLibraryA("d3d9.dll");
    STEP(2);
    plog("LoadLibrary d3d9 = %p err=%lu", m, m ? 0 : GetLastError());
    if (!m) return 1;
    if (g_tag[0] && getenv("NVXBP")) install_bps(m);

    STEP(3);
    wnd = CreateWindowA("STATIC", "nvx d3d9 probe", WS_OVERLAPPEDWINDOW | WS_VISIBLE, 0, 0, 300, 300, NULL, NULL, NULL, NULL);
    plog("window %p", wnd);

    STEP(4); plog("calling Direct3DCreate9");
    d3d = ((IDirect3D9 *(WINAPI *)(UINT))GetProcAddress(m, "Direct3DCreate9"))(D3D_SDK_VERSION);
    STEP(5);
    plog("Direct3DCreate9 = %p", d3d);
    if (!d3d) return 1;
    n = IDirect3D9_GetAdapterCount(d3d);
    plog("adapters = %u", n);
    for (i = 0; i < n; i++) {
        D3DADAPTER_IDENTIFIER9 id;
        ZeroMemory(&id, sizeof(id));
        hr = IDirect3D9_GetAdapterIdentifier(d3d, i, 0, &id);
        plog("adapter %u ident hr=0x%08lx driver=%s desc=%s", i, hr, id.Driver, id.Description);
        ZeroMemory(&caps, sizeof(caps));
        hr = IDirect3D9_GetDeviceCaps(d3d, i, D3DDEVTYPE_HAL, &caps);
        plog("adapter %u HAL caps hr=0x%08lx vs=0x%lx ps=0x%lx caps2=0x%lx devcaps=0x%lx", i, hr,
             caps.VertexShaderVersion, caps.PixelShaderVersion, caps.Caps2, caps.DevCaps);
        hr = IDirect3D9_CheckDeviceType(d3d, i, D3DDEVTYPE_HAL, D3DFMT_X8R8G8B8, D3DFMT_X8R8G8B8, TRUE);
        plog("adapter %u CheckDeviceType(X8R8G8B8 windowed) hr=0x%08lx", i, hr);
        peek_enum(d3d, i);
    }
    if (g_tag[0]) {
        /* variant child: also try one device, then leave without Release (avoid teardown hangs) */
        try_device(d3d, 0, wnd, D3DCREATE_HARDWARE_VERTEXPROCESSING, "d3d9-hwvp");
        plog("child done");
        ExitProcess(0);
    }
    STEP(6);
    try_device(d3d, 0, wnd, D3DCREATE_SOFTWARE_VERTEXPROCESSING, "d3d9-swvp");
    STEP(7);
    try_device(d3d, 0, wnd, D3DCREATE_HARDWARE_VERTEXPROCESSING, "d3d9-hwvp");
    IDirect3D9_Release(d3d);

    create9ex = (PFN_CREATE9EX)GetProcAddress(m, "Direct3DCreate9Ex");
    plog("Direct3DCreate9Ex proc = %p", create9ex);
    if (create9ex) {
        IDirect3D9Ex *ex = NULL;
        hr = create9ex(D3D_SDK_VERSION, &ex);
        plog("Direct3DCreate9Ex hr=0x%08lx obj=%p", hr, ex);
        if (SUCCEEDED(hr) && ex) {
            try_device((IDirect3D9 *)ex, 0, wnd, D3DCREATE_HARDWARE_VERTEXPROCESSING, "d3d9ex-hwvp");
            IDirect3D9Ex_Release(ex);
        }
    }
    STEP(9);
    plog("probe done");
    com_done("\r\nD3D9PROBE-DONE\r\n");
    return 0;
}
