#include "util/u_math.h"
#include <windows.h>
#include <stdio.h>

#include "util/u_debug.h"
#include "stw_winsys.h"
#include "stw_device.h"
#include "stw_tls.h"
#include "stw_context.h"
#include "gdi/gdi_sw_winsys.h"

#include "adapter9.h"
#include "surface9.h"
#include "pipe/p_screen.h"

/* Shared with the separately built NVX Mesa ICD. */
#include "pipe/p_state.h"
_Static_assert(sizeof(enum mesa_prim) == 1, "Gallium ABI requires packed mesa_prim");
_Static_assert(offsetof(struct pipe_draw_info, index_size) == 2,
               "Gallium draw index_size must match the ICD");

#include "target-helpers/inline_sw_helper.h"

#include "mesa99.h"
#include "util/u_upload_mgr.h"
#include "util/u_helpers.h"
#include "tgsi/tgsi_lowering.h"
#include "tgsi/tgsi_parse.h"


#include "../../mesa9x.h"

/* COM1 is shared with the miniport's direct UART log writes, which can consume
 * serial.sys's transmit-empty interrupt. Opening, writing or closing COM1 can
 * then block forever (CloseHandle waits for the transmit queue to drain), which
 * froze test apps and the 3DMark automation. Write from a short-lived thread,
 * wait at most 500 ms, and stop using COM1 in this process after a stall. */
static volatile LONG nvx_com1_dead;

typedef struct nvx_com1_job {
    DWORD len;
    char data[1];
} nvx_com1_job;

static DWORD WINAPI nvx_com1_thread(LPVOID param)
{
    nvx_com1_job *job = (nvx_com1_job *)param;
    HANDLE h = CreateFileA("\\\\.\\COM1", GENERIC_WRITE,
                           FILE_SHARE_READ | FILE_SHARE_WRITE, NULL,
                           OPEN_EXISTING, 0, NULL);
    if (h != INVALID_HANDLE_VALUE) {
        COMMTIMEOUTS timeouts;
        DWORD written = 0;
        ZeroMemory(&timeouts, sizeof(timeouts));
        timeouts.WriteTotalTimeoutConstant = 250;
        timeouts.WriteTotalTimeoutMultiplier = 2;
        SetCommTimeouts(h, &timeouts);
        WriteFile(h, job->data, job->len, &written, NULL);
        CloseHandle(h);
    }
    HeapFree(GetProcessHeap(), 0, job);
    return 0;
}

static void nvx_com1_write(const void *data, DWORD len)
{
    nvx_com1_job *job;
    HANDLE thread;
    if (nvx_com1_dead || !data || !len)
        return;
    job = (nvx_com1_job *)HeapAlloc(GetProcessHeap(), 0,
                                    sizeof(nvx_com1_job) + len);
    if (!job)
        return;
    job->len = len;
    CopyMemory(job->data, data, len);
    thread = CreateThread(NULL, 0, nvx_com1_thread, job, 0, NULL);
    if (!thread) {
        HeapFree(GetProcessHeap(), 0, job);
        return;
    }
    if (WaitForSingleObject(thread, 500) != WAIT_OBJECT_0)
        InterlockedExchange(&nvx_com1_dead, 1);
    CloseHandle(thread);
}

#define MESA99_ADAPTER_CNT 1

#define OPENGL_GETINFO 0x1101

const GUID IID_NineAdaper = { 0x0b1cfb95, 0x639b, 0x45d3, { 0x87, 0xf7, 0x5f, 0x9e, 0xde, 0xfa, 0xd0, 0x10 } };

#define ADAPTER() ((struct NineAdapter9*)This->adapter9)

typedef struct _opengl_icd_t
{
	long Version;
	long DriverVersion;
	char DLL[262]; /* wchat_t DLL */
} opengl_icd_t;

//static struct stw_winsys stw_winsys = {};

/* globals */
static HMODULE hMesa = NULL;

MesaScreenCreateH MesaScreenCreateProc = NULL;
MesaPresentH MesaPresentProc = NULL;
MesaDimensionsH MesaDimensionsProc = NULL;

INineNine *nineInst = NULL;
static CRITICAL_SECTION nine_if_cs;

void mesa99_printf(const char *file, const char *fn, int line, const char *fmt, ...)
{
	static int s_debug_enabled = 0;
	if (!s_debug_enabled) return;
  va_list args;
	FILE *fa;

	fa = fopen("C:\\mesa99.log", "ab");
	if(fa)
	{
		fprintf(fa, "%s:%s:%d: ", file, fn, line);
		va_start(args, fmt);
	  vfprintf(fa, fmt, args);
	  va_end(args);
	  fputs("\r\n", fa);
		fclose(fa);
	}
	char buf[1024];
	int n = snprintf(buf, sizeof(buf), "[MESA99] %s:%d: ", fn, line);
	va_start(args, fmt);
	int n2 = vsnprintf(buf + n, sizeof(buf) - n - 2, fmt, args);
	va_end(args);
	if (n2 > 0) n += n2;
	buf[n++] = '\r'; buf[n++] = '\n'; buf[n] = 0;
	OutputDebugStringA(buf);
	nvx_com1_write(buf, (DWORD)(n));
}

/* Lifecycle/failure diagnostics only; never called for normal frame traffic. */
void mesa99_report(const char *message)
{
    OutputDebugStringA(message);
    nvx_com1_write(message, (DWORD)((DWORD)strlen(message)));
}

/* Keep the bring-up trace to lifecycle boundaries; per-call logging obscures
 * benchmark timing and can overwhelm XP's serial/filesystem path. */
static void mesa99_stage(const char *stage)
{
	FILE *fa = fopen("C:\\mesa99.log", "ab");
	if (fa) {
		fprintf(fa, "[NINE_STAGE] %s\r\n", stage);
		fclose(fa);
	}
	OutputDebugStringA("[NINE_STAGE] ");
	OutputDebugStringA(stage);
	OutputDebugStringA("\r\n");
}

void nine_lock_proc()
{
	EnterCriticalSection(&nine_if_cs);
}

void nine_unlock_proc()
{
	LeaveCriticalSection(&nine_if_cs);
}


static BOOL GetGLICD(char *OutDllName, size_t OutDllNameSize)
{
	HWND hDesktop = GetDesktopWindow();
	HDC hdc = GetDC(hDesktop);
	DWORD testData = OPENGL_GETINFO;
	BOOL found = FALSE;
	static const char *const driverKeys[] = {
		/* Windows 9x (the path used by OPENGL32.DLL and the display INF). */
		"Software\\Microsoft\\Windows\\CurrentVersion\\OpenGLDrivers",
		/* Keep the XP/Wine NT-style registry location as a fallback. */
		"Software\\Microsoft\\Windows NT\\CurrentVersion\\OpenGLDrivers",
	};

	if (!hdc)
		return FALSE;
	if(ExtEscape(hdc, QUERYESCSUPPORT, sizeof(DWORD), (LPCSTR)&testData, 0, NULL))
	{
		opengl_icd_t icd = {};
		if(ExtEscape(hdc, OPENGL_GETINFO, 0, NULL, sizeof(opengl_icd_t), (LPSTR)&icd))
		{
			unsigned int i;
			for (i = 0; i < sizeof(driverKeys) / sizeof(driverKeys[0]); i++) {
				HKEY hKey;
				DWORD type = 0;
				DWORD size = (DWORD)OutDllNameSize;
				if (RegOpenKeyExA(HKEY_LOCAL_MACHINE, driverKeys[i], 0,
				                  KEY_READ, &hKey) != ERROR_SUCCESS)
					continue;
				if (RegQueryValueExA(hKey, icd.DLL, NULL, &type,
				                     (LPBYTE)OutDllName, &size) == ERROR_SUCCESS &&
				    type == REG_SZ && size > 1 && size <= OutDllNameSize) {
					OutDllName[size - 1] = '\0';
					found = TRUE;
				}
				RegCloseKey(hKey);
				if (found)
					break;
			}
		}
	}
	ReleaseDC(hDesktop, hdc);
	return found;
}

#define TRY_LOAD_FUNC(_fname) \
	proc = GetProcAddress(hMesaTest, #_fname); \
	if(proc == NULL){FreeLibrary(hMesaTest); mesa99_dbg("not found %s in %s", #_fname, dllname); return FALSE;} \
	_fname ## Proc = (_fname ## H)proc;

static BOOL LoadWinsysDLL(char *dllname, HMODULE *OutHMesa)
{
	void *proc;
	HMODULE hMesaTest;
	
	mesa99_stage(dllname);
	hMesaTest = LoadLibraryA(dllname);
	if(hMesaTest)
	{
		mesa99_stage("ICD loaded; resolving Mesa screen/present exports");
		TRY_LOAD_FUNC(MesaScreenCreate)
		TRY_LOAD_FUNC(MesaPresent)
		TRY_LOAD_FUNC(MesaDimensions)
	}
	
	*OutHMesa = hMesaTest;
	return TRUE;
}

BOOL LoadWinsys()
{
	char dllname[MAX_PATH];
	mesa99_stage("LoadWinsys begin");
	if(GetGLICD(dllname, MAX_PATH-1))
	{
		mesa99_stage(dllname);
		LoadWinsysDLL(dllname, &hMesa);
	}
	
	if(!hMesa)
	{
		mesa99_dbg("mesa99: try nvxogl32.dll");
		LoadWinsysDLL("nvxogl32.dll", &hMesa);
	}
	if(!hMesa)
	{
		mesa99_dbg("mesa99: try opengl32.dll");
		LoadWinsysDLL("opengl32.dll", &hMesa);
	}
	
	if(!hMesa)
	{
		mesa99_dbg("mesa99: try mesa3d.dll");
		LoadWinsysDLL("mesa3d.dll", &hMesa);
	}
	
	/* debug */
	if(!hMesa)
	{
		mesa99_dbg("mesa99: try mesa3d.w98me.dll");
		LoadWinsysDLL("mesa3d.w98me.dll", &hMesa);
	}
	
	mesa99_stage(hMesa ? "LoadWinsys success" : "LoadWinsys failed");
	
	return hMesa ? TRUE : FALSE;
}

static void d3dadapter9_context_destroy(struct d3dadapter9_context *ctx)
{
	free(ctx);
}

static HRESULT d3dadapter9_context_create(struct d3dadapter9_context *ctx, struct pipe_screen *s)
{
	ctx->hal                        = s;
	/** @todo Need software device here. Currently assigned to hw device to prevent NineDevice9_ctor crash. */
	ctx->ref                        = ctx->hal;
	// D3DADAPTER_IDENTIFIER9 identifier;
	ctx->linear_framebuffer         = TRUE;
	ctx->throttling                 = FALSE;
	ctx->throttling_value           = 0;
	ctx->vblank_mode                = 1;
	/* Both WGL bridges use the rendering pipe_context during PresentBuffer:
	 * Win9x maps the resource; XP submits a staging copy and flushes it.
	 * Upstream's presentation worker assumes PresentBuffer only presents an
	 * external buffer. It cannot safely share our rendering context with the
	 * next frame. Keep the callback on the rendering thread on both systems. */
	ctx->thread_submit              = FALSE;
	ctx->discard_delayed_release    = FALSE;
	ctx->tearfree_discard           = FALSE;
	ctx->csmt_force                 = FALSE;
	ctx->dynamic_texture_workaround = FALSE;
	ctx->shader_inline_constants    = FALSE;
	ctx->memfd_virtualsizelimit     = -1;
	ctx->override_vram_size         = -1; /* Use device video memory */
	ctx->destroy                    = d3dadapter9_context_destroy;

	return D3D_OK;
}

/* IUnknown */
ULONG WINAPI NineNine_AddRef(INineNine *This)
{
	mesa99_dbg("enter");
	
	LONG cnt = InterlockedIncrement(&This->refcount);
	return cnt;
}

ULONG WINAPI NineNine_Release(INineNine *This)
{
	mesa99_dbg("enter");
	
	ULONG cnt = InterlockedDecrement(&This->refcount);
	if(cnt == 0)
	{
		
		//free(This);
	}
	
	return cnt;
}

HRESULT WINAPI NineNine_QueryInterface(INineNine *This, REFIID riid, void **ppvObject)
{
	mesa99_dbg("enter");
	
	if(
		IsEqualGUID(&IID_IDirect3D9Ex, riid) ||
		IsEqualGUID(&IID_IDirect3D9, riid) ||
		IsEqualGUID(&IID_IUnknown, riid)
	)
	{
		NineNine_AddRef(This);
		*ppvObject = This;
		return D3D_OK;
	}
	
	*ppvObject = NULL;
	return E_NOINTERFACE;
}

/* IDirect3D9 */
HRESULT WINAPI NineNine_RegisterSoftwareDevice(INineNine *This, void *pInitializeFunction)
{
	mesa99_dbg("enter");
	
	return D3DERR_INVALIDCALL;
}

UINT WINAPI NineNine_GetAdapterCount(INineNine *This)
{
	return MESA99_ADAPTER_CNT;
}

static struct pipe_screen *last_screen = NULL;

HRESULT WINAPI NineNine_GetAdapterIdentifier(INineNine *This, UINT Adapter, DWORD Flags, D3DADAPTER_IDENTIFIER9 *pIdentifier)
{
	if(Adapter >= NineNine_GetAdapterCount(This))
	{
		return D3DERR_INVALIDCALL;
	}
	
	mesa99_dbg("enter");
	
	memset(&pIdentifier->Driver[0], 0, sizeof(pIdentifier->Driver));
	memset(&pIdentifier->Description[0], 0, sizeof(pIdentifier->Description));
	memset(&pIdentifier->DeviceName[0], 0, sizeof(pIdentifier->DeviceName));
	
	strcpy(pIdentifier->Driver, "mesa99.dll");
	strcpy(pIdentifier->Description, "Mesa Nine");
	
	struct pipe_screen *sc = (This->screen && This->screen->get_name) ? This->screen : last_screen;
	if(sc && sc->get_name)
	{
		/* it's good idea to add mesa driver name to adapter name, but it need to be shorter */
		const char *driver_name = sc->get_name(sc);
		char *sep = NULL;
		char *sep_1 = strchr(driver_name, ';'); /* SVGA;... */
		char *sep_2 = strstr(driver_name, " ("); /* llvmpipe (... */
		if(sep_1 == NULL)
		{
			sep = sep_2;
		}
		else if(sep_2 == NULL)
		{
			sep = sep_1;
		}
		else
		{
			if(sep_2 > sep_1)
				sep = sep_1;
			else
				sep = sep_2;
		}

		strcat(pIdentifier->Description, " (");
		if(sep == NULL)
		{
			strcat(pIdentifier->Description, driver_name);
		}
		else
		{
			int l = sep-driver_name;
			int s = strlen(pIdentifier->Description);
			memcpy(pIdentifier->Description+s, driver_name, l);
			pIdentifier->Description[s+l] = '\0';
		}
		
		strcat(pIdentifier->Description, ")");
	}
	
	strcpy(pIdentifier->DeviceName, "\\\\.\\DISPLAY1");
	
	pIdentifier->DriverVersionLowPart  = (MESA9X_PATCH << 16) | MESA9X_BUILD;
	pIdentifier->DriverVersionHighPart = (MESA9X_MAJOR << 16) | MESA9X_MINOR;
	pIdentifier->VendorId = 0x15AD;
	pIdentifier->DeviceId = 0x0405;
	pIdentifier->SubSysId = 0x040515AD;
	pIdentifier->Revision = 0;
	memcpy(&pIdentifier->DeviceIdentifier, &IID_NineAdaper, sizeof(GUID));
	pIdentifier->WHQLLevel = 0;
	
	return D3D_OK;
}

UINT WINAPI NineNine_GetAdapterModeCount(INineNine *This, UINT Adapter, D3DFORMAT Format)
{
	if(Adapter >= NineNine_GetAdapterCount(This))
	{
		return 0;
	}
	
	mesa99_dbg("enter");
	
	switch(Format)
	{
		case D3DFMT_A8R8G8B8:
		case D3DFMT_X8R8G8B8:
		case D3DFMT_R8G8B8:
		case D3DFMT_R5G6B5:
			break;
		default:
			return 0;
			break;
	}
	
	int modes = 0;
	int iMode;
	DEVMODEA devMode;
	
	for(iMode = 0 ;; iMode++)
	{
		memset(&devMode, 0, sizeof(DEVMODE));
		devMode.dmSize = sizeof(DEVMODE);
		
		if(!EnumDisplaySettingsA(NULL, iMode, &devMode))
		{
			break;
		}
		
		switch(devMode.dmBitsPerPel)
		{
			case 16:
				if(Format == D3DFMT_R5G6B5)
				{
					modes++;
				}
				break;
			case 24:
				if(Format == D3DFMT_R8G8B8)
				{
					modes++;
				}
				break;
			case 32:
				if(Format == D3DFMT_A8R8G8B8 ||
					Format == D3DFMT_X8R8G8B8)
				{
					modes++;
				}
				break;
		}
	}

	return modes;
}

HRESULT WINAPI NineNine_EnumAdapterModes(INineNine *This, UINT Adapter, D3DFORMAT Format, UINT Mode, D3DDISPLAYMODE *pMode)
{
	if(Adapter >= NineNine_GetAdapterCount(This))
	{
		return D3DERR_INVALIDCALL;
	}
	
	mesa99_dbg("enter");
	
	int modes = 0;
	int iMode;
	DEVMODEA devMode;
	
	for(iMode = 0 ;; iMode++)
	{
		memset(&devMode, 0, sizeof(DEVMODE));
		devMode.dmSize = sizeof(DEVMODE);
		
		if(!EnumDisplaySettingsA(NULL, iMode, &devMode))
		{
			break;
		}
		
		switch(devMode.dmBitsPerPel)
		{
			case 16:
				if(Format == D3DFMT_R5G6B5)
				{
					if(modes == Mode)
					{
						pMode->Format      = D3DFMT_R5G6B5;
						pMode->RefreshRate = 0;
						pMode->Width       = devMode.dmPelsWidth;
						pMode->Height      = devMode.dmPelsHeight;
						
						return D3D_OK;
					}
					modes++;
				}
				break;
			case 24:
				if(Format == D3DFMT_R8G8B8)
				{
					if(modes == Mode)
					{
						pMode->Format      = D3DFMT_R8G8B8;
						pMode->RefreshRate = 0;
						pMode->Width       = devMode.dmPelsWidth;
						pMode->Height      = devMode.dmPelsHeight;
						
						return D3D_OK;
					}
					modes++;
				}
				break;
			case 32:
				if(Format == D3DFMT_A8R8G8B8 ||
					Format == D3DFMT_X8R8G8B8)
				{
					if(modes == Mode)
					{
						pMode->Format      = D3DFMT_X8R8G8B8;
						pMode->RefreshRate = 0;
						pMode->Width       = devMode.dmPelsWidth;
						pMode->Height      = devMode.dmPelsHeight;
						
						return D3D_OK;
					}
					modes++;
				}
				break;
		}
	}
	
	return D3DERR_NOTAVAILABLE;
}

HRESULT WINAPI NineNine_GetAdapterDisplayMode(INineNine *This, UINT Adapter, D3DDISPLAYMODE *pMode)
{
	if(Adapter >= NineNine_GetAdapterCount(This))
	{
		return D3DERR_INVALIDCALL;
	}
	
	mesa99_dbg("enter");
	
	DEVMODEA devMode = {0};
	devMode.dmSize = sizeof(DEVMODE);
	
	if(EnumDisplaySettingsA(NULL, ENUM_CURRENT_SETTINGS, &devMode))
	{
		switch(devMode.dmBitsPerPel)
		{
			case 16:
				pMode->Format = D3DFMT_R5G6B5;
				break;
			case 24:
				pMode->Format = D3DFMT_R8G8B8;
				break;
			case 32:
				pMode->Format = D3DFMT_X8R8G8B8;
				break;
			default:
				return D3DERR_NOTAVAILABLE;
		}
		
		pMode->RefreshRate = 0;
		pMode->Width       = devMode.dmPelsWidth;
		pMode->Height      = devMode.dmPelsHeight;
		return D3D_OK;
	}
	
	return D3DERR_INVALIDCALL;
}

HRESULT WINAPI NineNine_CheckDeviceType(INineNine *This, UINT Adapter, D3DDEVTYPE DevType, D3DFORMAT AdapterFormat, D3DFORMAT BackBufferFormat, BOOL bWindowed)
{
	if(Adapter >= NineNine_GetAdapterCount(This))
	{
		return D3DERR_INVALIDCALL;
	}
	
	mesa99_dbg("enter");
	return NineAdapter9_CheckDeviceType(ADAPTER(), DevType, AdapterFormat, BackBufferFormat, bWindowed);
}

HRESULT WINAPI NineNine_CheckDeviceFormat(INineNine *This, UINT Adapter, D3DDEVTYPE DeviceType, D3DFORMAT AdapterFormat, DWORD Usage, D3DRESOURCETYPE RType, D3DFORMAT CheckFormat)
{
	if(Adapter >= NineNine_GetAdapterCount(This))
	{
		return D3DERR_INVALIDCALL;
	}
	
	HRESULT rc = NineAdapter9_CheckDeviceFormat(ADAPTER(), DeviceType, AdapterFormat, Usage, RType, CheckFormat);
	mesa99_printf(__FILE__, __FUNCTION__, __LINE__, "CheckFormat: DevType=%d AdpFmt=0x%x Usage=0x%lx RType=%d ChkFmt=0x%x -> rc=0x%08lx",
	              DeviceType, AdapterFormat, (unsigned long)Usage, RType, CheckFormat, (unsigned long)rc);
	
	return rc;
}

HRESULT WINAPI NineNine_CheckDeviceMultiSampleType(INineNine *This, UINT Adapter, D3DDEVTYPE DeviceType, D3DFORMAT SurfaceFormat, BOOL Windowed, D3DMULTISAMPLE_TYPE MultiSampleType, DWORD *pQualityLevels)
{
	if(Adapter >= NineNine_GetAdapterCount(This))
	{
		mesa99_printf(__FILE__, __FUNCTION__, __LINE__, "Adapter %u >= Count %u -> INVALIDCALL", Adapter, NineNine_GetAdapterCount(This));
		return D3DERR_INVALIDCALL;
	}
	
	mesa99_dbg("enter");
	HRESULT hr = NineAdapter9_CheckDeviceMultiSampleType(ADAPTER(), DeviceType, SurfaceFormat, Windowed, MultiSampleType, pQualityLevels);
	mesa99_printf(__FILE__, __FUNCTION__, __LINE__, "CheckMSAA: DevType=%d Fmt=0x%x Win=%d MSAA=%d -> hr=0x%08lx, q=%lu",
	              DeviceType, SurfaceFormat, Windowed, MultiSampleType, (unsigned long)hr, pQualityLevels ? *pQualityLevels : 0);
	return hr;
}

HRESULT WINAPI NineNine_CheckDepthStencilMatch(INineNine *This, UINT Adapter, D3DDEVTYPE DeviceType, D3DFORMAT AdapterFormat, D3DFORMAT RenderTargetFormat, D3DFORMAT DepthStencilFormat)
{
	if(Adapter >= NineNine_GetAdapterCount(This))
	{
		return D3DERR_INVALIDCALL;
	}
	
	mesa99_dbg("enter");
	return NineAdapter9_CheckDepthStencilMatch(ADAPTER(), DeviceType, AdapterFormat, RenderTargetFormat, DepthStencilFormat);
}

HRESULT WINAPI NineNine_CheckDeviceFormatConversion(INineNine *This, UINT Adapter, D3DDEVTYPE DeviceType, D3DFORMAT SourceFormat, D3DFORMAT TargetFormat)
{
	if(Adapter >= NineNine_GetAdapterCount(This))
	{
		return D3DERR_INVALIDCALL;
	}
	
	mesa99_dbg("enter");
	return NineAdapter9_CheckDeviceFormatConversion(ADAPTER(), DeviceType, SourceFormat, TargetFormat);
}

HRESULT WINAPI NineNine_GetDeviceCaps(INineNine *This, UINT Adapter, D3DDEVTYPE DeviceType, D3DCAPS9 *pCaps)
{
	if(Adapter >= NineNine_GetAdapterCount(This))
	{
		return D3DERR_INVALIDCALL;
	}

	mesa99_dbg("enter");
	return NineAdapter9_GetDeviceCaps(ADAPTER(), DeviceType, pCaps);
}

/* from: https://devblogs.microsoft.com/oldnewthing/20070809-00/?p=25643 */
static HMONITOR GetPrimaryMonitorHandle()
{
	const POINT ptZero = {0, 0};
	return MonitorFromPoint(ptZero, MONITOR_DEFAULTTOPRIMARY);
}

HMONITOR WINAPI NineNine_GetAdapterMonitor(INineNine *This, UINT Adapter)
{
	if(Adapter >= NineNine_GetAdapterCount(This))
	{
		return NULL;
	}

	mesa99_dbg("enter");
	return GetPrimaryMonitorHandle();
}

static void nvx_nine_log_text(const char *text)
{
	DWORD written;
	HANDLE file = CreateFileA("C:\\nvx_exception.log", FILE_APPEND_DATA,
		FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_ALWAYS,
		FILE_ATTRIBUTE_NORMAL, NULL);
	if (file != INVALID_HANDLE_VALUE) {
		WriteFile(file, text, (DWORD)strlen(text), &written, NULL);
		CloseHandle(file);
	}
}

static void nvx_nine_describe(char *out, size_t n, ULONG_PTR address)
{
	MEMORY_BASIC_INFORMATION m;
	char module[MAX_PATH] = "unknown";
	ULONG_PTR base = 0;
	if (VirtualQuery((void *)address, &m, sizeof(m)) && m.Type == MEM_IMAGE) {
		base = (ULONG_PTR)m.AllocationBase;
		GetModuleFileNameA((HMODULE)base, module, sizeof(module));
	}
	snprintf(out, n, "%p %s+0x%lx", (void *)address, module,
	         (unsigned long)(base ? address - base : 0));
}

static PVOID nvx_nine_veh_handle;

static LONG CALLBACK nvx_nine_veh(EXCEPTION_POINTERS *ep)
{
	static volatile LONG count;
	char line[600], d[400];
	const EXCEPTION_RECORD *r = ep->ExceptionRecord;
	if (r->ExceptionCode != EXCEPTION_ACCESS_VIOLATION ||
	    InterlockedIncrement(&count) > 8)
		return EXCEPTION_CONTINUE_SEARCH;
	nvx_nine_describe(d, sizeof(d), (ULONG_PTR)r->ExceptionAddress);
	snprintf(line, sizeof(line),
	         "[NINE_AV] pid=%lu tid=%lu ip=%s access=%lu target=%p\r\n",
	         (unsigned long)GetCurrentProcessId(),
	         (unsigned long)GetCurrentThreadId(), d,
	         (unsigned long)r->ExceptionInformation[0],
	         (void *)r->ExceptionInformation[1]);
	nvx_nine_log_text(line);
#ifndef _WIN64
	{
		const DWORD *stack = (const DWORD *)ep->ContextRecord->Esp;
		int i, found = 0;
		snprintf(line, sizeof(line),
		         "[NINE_AV] eax=%08lx ebx=%08lx ecx=%08lx edx=%08lx esi=%08lx edi=%08lx ebp=%08lx esp=%08lx\r\n",
		         ep->ContextRecord->Eax, ep->ContextRecord->Ebx,
		         ep->ContextRecord->Ecx, ep->ContextRecord->Edx,
		         ep->ContextRecord->Esi, ep->ContextRecord->Edi,
		         ep->ContextRecord->Ebp, ep->ContextRecord->Esp);
		nvx_nine_log_text(line);
		for (i = 0; i < 256 && found < 16; i++) {
			MEMORY_BASIC_INFORMATION m;
			if (IsBadReadPtr(&stack[i], 4))
				break;
			if (VirtualQuery((void *)(ULONG_PTR)stack[i], &m, sizeof(m)) &&
			    m.Type == MEM_IMAGE &&
			    (m.Protect & (PAGE_EXECUTE | PAGE_EXECUTE_READ |
			                  PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY))) {
				nvx_nine_describe(d, sizeof(d), stack[i]);
				snprintf(line, sizeof(line), "[NINE_AV]   stack[%d] %s\r\n", i, d);
				nvx_nine_log_text(line);
				found++;
			}
		}
	}
#endif
	return EXCEPTION_CONTINUE_SEARCH;
}

HRESULT WINAPI NineNine_CreateDevice(INineNine *This, UINT Adapter, D3DDEVTYPE DeviceType, HWND hFocusWindow, DWORD BehaviorFlags,
	D3DPRESENT_PARAMETERS *pPresentationParameters, IDirect3DDevice9 **ppReturnedDeviceInterface)
{
	HRESULT rc;
	ID3DPresentGroup *pg = NULL;
	mesa99_stage("CreateDevice begin");
	
	if(Adapter >= MESA99_ADAPTER_CNT)
	{
		return D3DERR_INVALIDCALL;
	}
	
	mesa99_dbg("enter");
	//nine_lock();
	
	rc = ID3DPresentGroup_new(This, hFocusWindow, &pg);
	if(rc !=  D3D_OK)
	{
		mesa99_stage("ID3DPresentGroup_new failed");
		mesa99_dbg("ID3DPresentGroup_new FAIL");
		nine_unlock();
		return rc;
	}
	
	mesa99_printf(__FILE__, __FUNCTION__, __LINE__, "CreateDevice: DevType=%d Focus=%p Flags=0x%lx BackBuf=%ux%u Fmt=0x%x MSAA=%d SwEff=%d Win=%d Depth=%d AutoDepthFmt=0x%x",
	              DeviceType, hFocusWindow, (unsigned long)BehaviorFlags,
	              pPresentationParameters ? pPresentationParameters->BackBufferWidth : 0,
	              pPresentationParameters ? pPresentationParameters->BackBufferHeight : 0,
	              pPresentationParameters ? pPresentationParameters->BackBufferFormat : 0,
	              pPresentationParameters ? pPresentationParameters->MultiSampleType : 0,
	              pPresentationParameters ? pPresentationParameters->SwapEffect : 0,
	              pPresentationParameters ? pPresentationParameters->Windowed : 0,
	              pPresentationParameters ? pPresentationParameters->EnableAutoDepthStencil : 0,
	              pPresentationParameters ? pPresentationParameters->AutoDepthStencilFormat : 0);
	rc = NineAdapter9_CreateDevice(ADAPTER(), Adapter, DeviceType, hFocusWindow, BehaviorFlags, pPresentationParameters, (IDirect3D9 *)This, pg, ppReturnedDeviceInterface);
	{
		char stage[160];
		snprintf(stage, sizeof(stage), "NineAdapter9_CreateDevice %s rc=0x%08lx %ux%u fmt=0x%x win=%d depth=%d/0x%x flags=0x%lx",
		         SUCCEEDED(rc) ? "succeeded" : "failed", (unsigned long)rc,
		         pPresentationParameters ? pPresentationParameters->BackBufferWidth : 0,
		         pPresentationParameters ? pPresentationParameters->BackBufferHeight : 0,
		         pPresentationParameters ? pPresentationParameters->BackBufferFormat : 0,
		         pPresentationParameters ? pPresentationParameters->Windowed : 0,
		         pPresentationParameters ? pPresentationParameters->EnableAutoDepthStencil : 0,
		         pPresentationParameters ? pPresentationParameters->AutoDepthStencilFormat : 0,
		         (unsigned long)BehaviorFlags);
		mesa99_stage(stage);
	}
	/* Register the crash logger after the device exists: 3DMark's startup
	 * probing raises benign first-chance faults that it handles itself, and a
	 * handler installed from DllMain coincided with launch exits (code 128). */
	if (SUCCEEDED(rc)) {
		static volatile LONG veh_installed;
		/* Resolve at run time: Win9x kernel32 has no vectored handlers,
		 * and a static import would stop mesa99.dll loading there. */
		typedef PVOID (WINAPI *nvx_add_veh_fn)(ULONG, PVECTORED_EXCEPTION_HANDLER);
		if (InterlockedExchange(&veh_installed, 1) == 0) {
			HMODULE k32 = GetModuleHandleA("kernel32.dll");
			nvx_add_veh_fn add_veh = k32 ? (nvx_add_veh_fn)(void *)
				GetProcAddress(k32, "AddVectoredExceptionHandler") : NULL;
			if (add_veh)
				nvx_nine_veh_handle = add_veh(1, nvx_nine_veh);
		}
	}
	mesa99_printf(__FILE__, __FUNCTION__, __LINE__, "NineAdapter9_CreateDevice returned rc=0x%08lx, ppDevice=%p", (unsigned long)rc, ppReturnedDeviceInterface ? *ppReturnedDeviceInterface : NULL);
	if(FAILED(rc))
	{
		mesa99_dbg("FAILED NineAdapter9_CreateDevice");
	}
	
	//nine_unlock();
	
	return rc;
}

/* IDirect3D9Ex */
HRESULT WINAPI NineNine_CreateDeviceEx(INineNine *This, UINT Adapter, D3DDEVTYPE DeviceType, HWND hFocusWindow, DWORD BehaviorFlags,
	D3DPRESENT_PARAMETERS *pPresentationParameters, D3DDISPLAYMODEEX *pFullscreenDisplayMode, IDirect3DDevice9Ex **ppReturnedDeviceInterface)
{
	HRESULT rc;
	ID3DPresentGroup *pg = NULL;
	
	if(Adapter >= MESA99_ADAPTER_CNT)
	{
		return D3DERR_INVALIDCALL;
	}
	
	mesa99_dbg("enter");
	//nine_lock();
	
	rc = ID3DPresentGroup_new(This, hFocusWindow, &pg);
	if(rc !=  D3D_OK)
	{
		nine_unlock();
		return rc;
	}
	
	rc = NineAdapter9_CreateDeviceEx(ADAPTER(), Adapter, DeviceType, hFocusWindow, BehaviorFlags, pPresentationParameters,
		pFullscreenDisplayMode, (IDirect3D9Ex *)This, pg, ppReturnedDeviceInterface
	);
	
	//nine_unlock();
	
	return rc;
}

UINT WINAPI NineNine_GetAdapterModeCountEx(INineNine *This, UINT Adapter, const D3DDISPLAYMODEFILTER *pFilter)
{
	if(pFilter->Size != sizeof(D3DDISPLAYMODEFILTER))
	{
		return D3DERR_INVALIDCALL;
	}
	
	if(Adapter >= NineNine_GetAdapterCount(This))
	{
		return 0;
	}
	
	if(pFilter->ScanLineOrdering == D3DSCANLINEORDERING_INTERLACED)
	{
		return 0;
	}
	
	mesa99_dbg("enter");
	
	switch(pFilter->Format)
	{
		case D3DFMT_A8R8G8B8:
		case D3DFMT_X8R8G8B8:
		case D3DFMT_R8G8B8:
		case D3DFMT_R5G6B5:
			break;
		default:
			return 0;
			break;
	}
	
	int modes = 0;
	int iMode;
	DEVMODEA devMode;
	
	for(iMode = 0 ;; iMode++)
	{
		memset(&devMode, 0, sizeof(DEVMODE));
		devMode.dmSize = sizeof(DEVMODE);
		
		if(!EnumDisplaySettingsA(NULL, iMode, &devMode))
		{
			break;
		}
		
		switch(devMode.dmBitsPerPel)
		{
			case 16:
				if(pFilter->Format == D3DFMT_R5G6B5)
				{
					modes++;
				}
				break;
			case 24:
				if(pFilter->Format == D3DFMT_R8G8B8)
				{
					modes++;
				}
				break;
			case 32:
				if(pFilter->Format == D3DFMT_A8R8G8B8 ||
					pFilter->Format == D3DFMT_X8R8G8B8)
				{
					modes++;
				}
				break;
		}
	}

	return modes;
}

HRESULT WINAPI NineNine_EnumAdapterModesEx(INineNine *This, UINT Adapter, const D3DDISPLAYMODEFILTER *pFilter, UINT Mode, D3DDISPLAYMODEEX *pMode)
{
	if(pFilter->Size != sizeof(D3DDISPLAYMODEFILTER))
	{
		return D3DERR_INVALIDCALL;
	}
	
	if(Adapter >= NineNine_GetAdapterCount(This))
	{
		return D3DERR_NOTAVAILABLE;
	}
	
	if(pFilter->ScanLineOrdering == D3DSCANLINEORDERING_INTERLACED)
	{
		return D3DERR_NOTAVAILABLE;
	}
	
	mesa99_dbg("enter");
	
	int modes = 0;
	int iMode;
	DEVMODEA devMode;
	
	for(iMode = 0 ;; iMode++)
	{
		memset(&devMode, 0, sizeof(DEVMODE));
		devMode.dmSize = sizeof(DEVMODE);
		
		if(!EnumDisplaySettingsA(NULL, iMode, &devMode))
		{
			break;
		}
		
		switch(devMode.dmBitsPerPel)
		{
			case 16:
				if(pFilter->Format == D3DFMT_R5G6B5)
				{
					if(modes == Mode)
					{
						pMode->Format      = D3DFMT_R5G6B5;
						pMode->RefreshRate = 0;
						pMode->Width       = devMode.dmPelsWidth;
						pMode->Height      = devMode.dmPelsHeight;
						
						return D3D_OK;
					}
					modes++;
				}
				break;
			case 24:
				if(pFilter->Format == D3DFMT_R8G8B8)
				{
					if(modes == Mode)
					{
						pMode->Format      = D3DFMT_R8G8B8;
						pMode->RefreshRate = 0;
						pMode->Width       = devMode.dmPelsWidth;
						pMode->Height      = devMode.dmPelsHeight;
						
						return D3D_OK;
					}
					modes++;
				}
				break;
			case 32:
				if(pFilter->Format == D3DFMT_A8R8G8B8 ||
					pFilter->Format == D3DFMT_X8R8G8B8)
				{
					if(modes == Mode)
					{
						pMode->Format      = D3DFMT_X8R8G8B8;
						pMode->RefreshRate = 0;
						pMode->Width       = devMode.dmPelsWidth;
						pMode->Height      = devMode.dmPelsHeight;
						
						return D3D_OK;
					}
					modes++;
				}
				break;
		}
	}
	
	return D3DERR_NOTAVAILABLE;
}

HRESULT WINAPI NineNine_GetAdapterDisplayModeEx(INineNine *This, UINT Adapter, D3DDISPLAYMODEEX *pMode, D3DDISPLAYROTATION *pRotation)
{
	if(Adapter >= NineNine_GetAdapterCount(This))
	{
		return D3DERR_INVALIDCALL;
	}
	
	mesa99_dbg("enter");
	
	DEVMODEA devMode = {0};
	devMode.dmSize = sizeof(DEVMODE);
	
	if(EnumDisplaySettingsA(NULL, ENUM_CURRENT_SETTINGS, &devMode))
	{
		if(pMode != NULL)
		{
			switch(devMode.dmBitsPerPel)
			{
				case 16:
					pMode->Format = D3DFMT_R5G6B5;
					break;
				case 24:
					pMode->Format = D3DFMT_R8G8B8;
					break;
				case 32:
					pMode->Format = D3DFMT_X8R8G8B8;
					break;
				default:
					return D3DERR_NOTAVAILABLE;
			}
			
			pMode->RefreshRate = 0;
			pMode->Width       = devMode.dmPelsWidth;
			pMode->Height      = devMode.dmPelsHeight;
			pMode->ScanLineOrdering = D3DSCANLINEORDERING_PROGRESSIVE;
		}
		
		if(pRotation)
		{
			*pRotation = D3DDISPLAYROTATION_IDENTITY;
		}
		
		return D3D_OK;
	}
	
	return D3DERR_INVALIDCALL;
}

HRESULT WINAPI NineNine_GetAdapterLUID(INineNine *This, UINT Adapter, LUID *pLUID)
{
	mesa99_dbg("enter");
	
	return D3DERR_INVALIDCALL;
}

static IDirect3D9ExVtbl NineNineEx_vtable = {
	(void *)NineNine_QueryInterface,
	(void *)NineNine_AddRef,
	(void *)NineNine_Release,
	(void *)NineNine_RegisterSoftwareDevice,
	(void *)NineNine_GetAdapterCount,
	(void *)NineNine_GetAdapterIdentifier,
	(void *)NineNine_GetAdapterModeCount,
	(void *)NineNine_EnumAdapterModes,
	(void *)NineNine_GetAdapterDisplayMode,
	(void *)NineNine_CheckDeviceType,
	(void *)NineNine_CheckDeviceFormat,
	(void *)NineNine_CheckDeviceMultiSampleType,
	(void *)NineNine_CheckDepthStencilMatch,
	(void *)NineNine_CheckDeviceFormatConversion,
	(void *)NineNine_GetDeviceCaps,
	(void *)NineNine_GetAdapterMonitor,
	(void *)NineNine_CreateDevice,
	(void *)NineNine_GetAdapterModeCountEx,
	(void *)NineNine_EnumAdapterModesEx,
	(void *)NineNine_GetAdapterDisplayModeEx,
	(void *)NineNine_CreateDeviceEx,
	(void *)NineNine_GetAdapterLUID
};



/* Mesa screen, pipe context, resources, and Nine frontend all come from
 * the same pinned Mesa 25.1.9 source tree. Pass the upstream Gallium
 * objects directly; no cross-version layout or callback translation. */

HRESULT WINAPI NineNine_new(INineNine **ppOut)
{
    HRESULT hr;
    HWND desktop;
    HDC hdc;
    struct pipe_screen *screen = NULL;
    INineNine *res;

    if (!ppOut)
        return D3DERR_INVALIDCALL;
    *ppOut = NULL;

    mesa99_stage("NineNine_new begin");
    if (!MesaScreenCreateProc) {
        mesa99_stage("MesaScreenCreate export missing");
        return D3DERR_INVALIDCALL;
    }

    screen = last_screen;
    if (!screen) {
        desktop = GetDesktopWindow();
        hdc = GetDC(desktop);
        if (!hdc)
            return D3DERR_INVALIDCALL;
        if (!MesaScreenCreateProc(hdc, &screen, MESA_SCREEN_USE_TGSI) || !screen) {
            ReleaseDC(desktop, hdc);
            mesa99_stage("MesaScreenCreate failed");
            return D3DERR_INVALIDCALL;
        }
        ReleaseDC(desktop, hdc);
        last_screen = screen;
        mesa99_stage("MesaScreenCreate returned Mesa 25.1.6 pipe_screen");
    }

    res = calloc(1, sizeof(*res));
    if (!res)
        return E_OUTOFMEMORY;
    res->base.lpVtbl = &NineNineEx_vtable;
    res->refcount = 1;
    res->screen = screen;

    hr = d3dadapter9_context_create(&res->ctx, screen);
    mesa99_stage(SUCCEEDED(hr) ? "d3dadapter9 context created" :
                                  "d3dadapter9 context creation failed");
    if (SUCCEEDED(hr))
        hr = NineAdapter9_new(&res->ctx, (struct NineAdapter9 **)&res->adapter9);
    if (FAILED(hr)) {
        mesa99_stage("NineAdapter9_new failed");
        free(res);
        return hr;
    }

    *ppOut = res;
    mesa99_stage("NineNine_new succeeded");
    return D3D_OK;
}

/* d3d9.dll like interface
 * (mostly )from Wine
 */
#define DECLSPEC_HOTPATCH

void WINAPI DebugSetMute(void) {
    /* nothing to do */
}

IDirect3D9 * WINAPI DECLSPEC_HOTPATCH Direct3DCreate9(UINT sdk_version)
{
	mesa99_stage("Direct3DCreate9 enter");
	if(mesa99_init())
	{
		NineNine_AddRef(nineInst);
		mesa99_stage("Direct3DCreate9 succeeded");
		return (IDirect3D9*)nineInst;
	}
	mesa99_stage("Direct3DCreate9 failed");
	
	return NULL;
}

HRESULT WINAPI DECLSPEC_HOTPATCH Direct3DCreate9Ex(UINT sdk_version, IDirect3D9Ex **d3d9ex)
{
	mesa99_dbg("enter");
	if(mesa99_init())
	{
		NineNine_AddRef(nineInst);
		*d3d9ex = (IDirect3D9Ex*)nineInst;
	
		return D3D_OK;
	}
	return D3DERR_NOTAVAILABLE;
}

/*******************************************************************
 *       Direct3DShaderValidatorCreate9 (D3D9.@)
 *
 * No documentation available for this function.
 * SDK only says it is internal and shouldn't be used.
 */
void* WINAPI Direct3DShaderValidatorCreate9(void)
{
    return NULL;
}

static int D3DPERF_event_level = 0;

/***********************************************************************
 *              D3DPERF_BeginEvent (D3D9.@)
 */
int WINAPI D3DPERF_BeginEvent(D3DCOLOR color, const WCHAR *name)
{
    return D3DPERF_event_level++;
}

/***********************************************************************
 *              D3DPERF_EndEvent (D3D9.@)
 */
int WINAPI D3DPERF_EndEvent(void) {
    return --D3DPERF_event_level;
}

/***********************************************************************
 *              D3DPERF_GetStatus (D3D9.@)
 */
DWORD WINAPI D3DPERF_GetStatus(void) {
    return 0;
}

/***********************************************************************
 *              D3DPERF_SetOptions (D3D9.@)
 *
 */
void WINAPI D3DPERF_SetOptions(DWORD options)
{

}

/***********************************************************************
 *              D3DPERF_QueryRepeatFrame (D3D9.@)
 */
BOOL WINAPI D3DPERF_QueryRepeatFrame(void) {
    return FALSE;
}

/***********************************************************************
 *              D3DPERF_SetMarker (D3D9.@)
 */
void WINAPI D3DPERF_SetMarker(D3DCOLOR color, const WCHAR *name)
{

}

/***********************************************************************
 *              D3DPERF_SetRegion (D3D9.@)
 */
void WINAPI D3DPERF_SetRegion(D3DCOLOR color, const WCHAR *name)
{
	
}

/***********************************************************************/


/* Crash diagnostics for the x86 Nine runtime: record first-chance access
 * violations with the faulting module/offset and a crude stack walk. The
 * handler never alters exception dispatch. */
BOOL WINAPI DllMain(HINSTANCE hModule, DWORD fdwReason, LPVOID lpvReserved)
{
	switch (fdwReason)
	{
		case DLL_PROCESS_ATTACH:
			InitializeCriticalSection(&nine_if_cs);
			break;
		case DLL_PROCESS_DETACH:
			/* Unregister the crash logger before this module is unmapped:
			 * apps that FreeLibrary(d3d9.dll) (on native x86 that is this
			 * DLL) would otherwise dispatch their next exception, even
			 * OutputDebugString's, into unmapped code and die with
			 * 0xC0000005 during exit. */
			if (nvx_nine_veh_handle) {
				typedef ULONG (WINAPI *nvx_remove_veh_fn)(PVOID);
				HMODULE k32 = GetModuleHandleA("kernel32.dll");
				nvx_remove_veh_fn remove_veh = k32 ? (nvx_remove_veh_fn)(void *)
					GetProcAddress(k32, "RemoveVectoredExceptionHandler") : NULL;
				if (remove_veh)
					remove_veh(nvx_nine_veh_handle);
				nvx_nine_veh_handle = NULL;
			}
			if(lpvReserved == NULL)
			{
				mesa99_cleanup();
				DeleteCriticalSection(&nine_if_cs);
			}
			break;
		case DLL_THREAD_ATTACH:
			break;
		case DLL_THREAD_DETACH:
			break;
		default:
			break;
	}

	return TRUE;
}

static BOOL mesa99_init_status = FALSE;

BOOL mesa99_init()
{
	mesa99_stage("mesa99_init begin");
	if(mesa99_init_status) return TRUE;
	
	if(LoadWinsys())
	{
		if(nine_init())
		{
			HRESULT hr = NineNine_new(&nineInst);
			mesa99_stage(SUCCEEDED(hr) ? "NineNine_new returned D3D_OK" : "NineNine_new returned failure");
			if(hr == D3D_OK)
			{
				mesa99_init_status = TRUE;
				return TRUE;
			}
			nine_deinit();
		}
	}
	else mesa99_stage("LoadWinsys failed during init");
	
	return FALSE;	
}

void mesa99_cleanup()
{
	if(mesa99_init_status)
	{
		if(hMesa)
		{
			FreeLibrary(hMesa);
			hMesa = NULL;
		}
				
		mesa99_dbg("Cleanup, num refs: %d", nineInst->refcount);
				
		nine_deinit();
	}
}


