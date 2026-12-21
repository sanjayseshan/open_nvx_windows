/* Host-side check of nvx_umd64.dll's GetCaps output against the rules the
 * Win7 x64 d3d9.dll runtime applies before it enables a driver's HAL
 * (found by disassembling d3d9.dll with its public PDB). A rule failure here
 * means CEnum::GetDeviceCaps returns D3DERR_NOTAVAILABLE and DWM never
 * creates a device, without needing a VM boot.
 *
 * Usage: wine nvx_umd_caps_check.exe [path\to\nvx_umd64.dll]
 * Exit code 0 when every rule passes. */
#include <windows.h>
#include <stdio.h>
#include <d3d9.h>
#include <d3dumddi.h>

typedef HRESULT (APIENTRY *PFN_OPEN)(D3DDDIARG_OPENADAPTER *);

static int g_fail;
static void check(int ok, const char *what)
{
    printf("%s  %s\n", ok ? "PASS" : "FAIL", what);
    if (!ok)
        g_fail++;
}

static UINT find_ops(const FORMATOP *f, UINT n, D3DDDIFORMAT fmt, int *present)
{
    UINT i;
    for (i = 0; i < n; i++)
        if (f[i].Format == fmt) {
            if (present) *present = 1;
            return f[i].Operations;
        }
    if (present) *present = 0;
    return 0;
}

int main(int argc, char **argv)
{
    const char *path = argc > 1 ? argv[1] : "nvx_umd64.dll";
    HMODULE m = LoadLibraryA(path);
    PFN_OPEN open;
    D3DDDI_ADAPTERCALLBACKS cbs;
    D3DDDI_ADAPTERFUNCS funcs;
    D3DDDIARG_OPENADAPTER oa;
    D3DDDIARG_GETCAPS gc;
    D3DCAPS9 caps;
    UINT count = 0, i, accel = 0;
    FORMATOP *fmts;
    HRESULT hr;

    if (!m) { printf("FAIL  LoadLibrary(%s) error %lu\n", path, GetLastError()); return 2; }
    open = (PFN_OPEN)GetProcAddress(m, "OpenAdapter");
    if (!open) { printf("FAIL  no OpenAdapter export\n"); return 2; }

    ZeroMemory(&cbs, sizeof(cbs));
    ZeroMemory(&funcs, sizeof(funcs));
    ZeroMemory(&oa, sizeof(oa));
    oa.hAdapter = (HANDLE)(ULONG_PTR)0x1234;
    oa.Interface = 9;                         /* D3D9 runtime */
    oa.Version = D3D_UMD_INTERFACE_VERSION;
    oa.pAdapterCallbacks = &cbs;
    oa.pAdapterFuncs = &funcs;
    hr = open(&oa);
    check(hr == S_OK && funcs.pfnGetCaps && funcs.pfnCreateDevice, "OpenAdapter returns S_OK with GetCaps/CreateDevice");
    if (hr != S_OK || !funcs.pfnGetCaps) return 1;

    /* Same order the runtime uses: D3D9 caps, then format count/data. */
    ZeroMemory(&gc, sizeof(gc));
    gc.Type = D3DDDICAPS_GETD3D9CAPS; gc.pData = &caps; gc.DataSize = sizeof(caps);
    check(funcs.pfnGetCaps(oa.hAdapter, &gc) == S_OK, "GETD3D9CAPS");
    {
        const DWORD *w = (const DWORD *)&caps; unsigned i;
        printf("CAPSDUMP");
        for (i = 0; i < sizeof(caps) / 4; i++) printf(" %08lx", w[i]);
        printf("\n");
    }
    {
        typedef int (*PFN_NINECAPS)(void *);
        PFN_NINECAPS nc = (PFN_NINECAPS)GetProcAddress(m, "NvxDebugNineCaps");
        static D3DCAPS9 nine;
        if (nc && nc(&nine)) {
            const DWORD *a = (const DWORD *)&caps, *b = (const DWORD *)&nine;
            unsigned i;
            printf("---- D3DCAPS9 dword diff: offset ours nine (ours&~nine | nine&~ours)\n");
            for (i = 0; i < sizeof(caps) / 4; i++)
                if (a[i] != b[i])
                    printf("  +0x%03x ours=%08lx nine=%08lx  missing-in-ours=%08lx extra-in-ours=%08lx\n", i * 4, a[i], b[i], b[i] & ~a[i], a[i] & ~b[i]);
            printf("---- end diff\n");
        } else printf("NOTE  Nine caps not available\n");
    }
    gc.Type = D3DDDICAPS_GETFORMATCOUNT; gc.pData = &count; gc.DataSize = sizeof(count);
    check(funcs.pfnGetCaps(oa.hAdapter, &gc) == S_OK && count > 0, "GETFORMATCOUNT > 0");
    fmts = (FORMATOP *)calloc(count ? count : 1, sizeof(*fmts));
    gc.Type = D3DDDICAPS_GETFORMATDATA; gc.pData = fmts; gc.DataSize = count * sizeof(*fmts);
    check(funcs.pfnGetCaps(oa.hAdapter, &gc) == S_OK, "GETFORMATDATA");

    printf("formats=%u  VS=%08lx PS=%08lx DevCaps2=%08lx MaxStreams=%lu VtxPCaps=%08lx\n",
           count, caps.VertexShaderVersion, caps.PixelShaderVersion, caps.DevCaps2,
           caps.MaxStreams, caps.VertexProcessingCaps);

    /* Format rules (d3d9.dll format validation). */
    for (i = 0; i < count; i++) {
        UINT ops = fmts[i].Operations;
        char msg[160];
        if (ops & FORMATOP_3DACCELERATION) {
            accel++;
            snprintf(msg, sizeof msg, "format %u: 3DACCELERATION only together with DISPLAYMODE", (unsigned)fmts[i].Format);
            check((ops & FORMATOP_DISPLAYMODE) != 0, msg);
        }
    }
    check(accel > 0, "at least one format has 3DACCELERATION (else D3DERR_NOTAVAILABLE)");
    {
        int p;
        UINT a8 = find_ops(fmts, count, D3DDDIFMT_A8R8G8B8, &p);
        check(!(a8 & FORMATOP_3DACCELERATION), "A8R8G8B8 has no 3DACCELERATION");
        a8 = find_ops(fmts, count, D3DDDIFMT_A1R5G5B5, &p);
        check(!(a8 & FORMATOP_3DACCELERATION), "A1R5G5B5 has no 3DACCELERATION");
        check(!((find_ops(fmts, count, D3DDDIFMT_R5G6B5, NULL) & FORMATOP_DISPLAYMODE) &&
                (find_ops(fmts, count, D3DDDIFMT_X1R5G5B5, NULL) & FORMATOP_DISPLAYMODE)),
              "not both R5G6B5 and X1R5G5B5 as display modes");
        check((find_ops(fmts, count, D3DDDIFMT_X8R8G8B8, &p) & (FORMATOP_DISPLAYMODE | FORMATOP_3DACCELERATION)) ==
              (FORMATOP_DISPLAYMODE | FORMATOP_3DACCELERATION), "X8R8G8B8 is a 3D-accelerated display mode (DWM desktop format)");
    }

    /* Caps rules (HAL disable conditions). */
    check((caps.DevCaps2 & D3DDEVCAPS2_STREAMOFFSET) != 0, "DevCaps2 has STREAMOFFSET");
    if (caps.VertexShaderVersion >= D3DVS_VERSION(2, 0))
        check(caps.MaxStreams >= 8, "VS2.0+ needs MaxStreams >= 8");
    check(caps.PixelShaderVersion >= D3DPS_VERSION(2, 0), "PS >= 2.0 (DWM requirement)");
    check(caps.MaxTextureWidth >= 2560 && caps.MaxTextureHeight >= 1440, "max texture covers a 2560x1440 desktop");

    printf(g_fail ? "RESULT: %d rule(s) failed\n" : "RESULT: all rules passed\n", g_fail);
    return g_fail ? 1 : 0;
}
