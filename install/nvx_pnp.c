/*
 * nvx_pnp.c - Native Win32 PnP, Service, and Registry helper for NVX Universal Installer.
 *
 * Dynamically loads setupapi.dll and newdev.dll so the binary has zero static
 * imports that could fail to resolve on Windows 9x or NT 4.0.
 *
 * Subcommands:
 *   nvx_pnp.exe install <inf_path>
 *     - Sets InstalledDisplayDrivers (REG_MULTI_SZ = "nvxdisp\0") on nvxmp\Device0.
 *     - Stages <inf_path> via SetupCopyOEMInfA and updates matching PCI\VEN_10DE
 *       devices via UpdateDriverForPlugAndPlayDevicesA.
 *
 *   nvx_pnp.exe install-pnp <inf_path>
 *     - Same PnP INF staging & device update without touching Services\nvxmp
 *       (used for WDDM on Vista+).
 *
 *   Exit codes for install / install-pnp:
 *     0  = success, no PnP reboot requested
 *     10 = success, PnP reboot requested
 *     1  = invalid arguments
 *
 *   nvx_pnp.exe is-driver-active
 *     - Returns 1 if nvxmp or nvx_wddm service is currently running, 0 otherwise.
 *
 *   nvx_pnp.exe check-testsign
 *     - Returns 0 if Windows Test Signing is enabled (CodeIntegrityOptions & 0x2
 *       or TESTSIGNING in SystemStartOptions), 1 otherwise.
 */

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <setupapi.h>
#include <stdio.h>
#include <string.h>
#include <ctype.h>

#ifndef INSTALLFLAG_FORCE
#define INSTALLFLAG_FORCE 0x00000001
#endif

typedef BOOL (WINAPI *PFN_SetupCopyOEMInfA)(
    PCSTR, PCSTR, DWORD, DWORD, PSTR, DWORD, PDWORD, PSTR *);
typedef HDEVINFO (WINAPI *PFN_SetupDiGetClassDevsA)(
    const GUID *, PCSTR, HWND, DWORD);
typedef BOOL (WINAPI *PFN_SetupDiEnumDeviceInfo)(
    HDEVINFO, DWORD, PSP_DEVINFO_DATA);
typedef BOOL (WINAPI *PFN_SetupDiGetDeviceRegistryPropertyA)(
    HDEVINFO, PSP_DEVINFO_DATA, DWORD, PDWORD, PBYTE, DWORD, PDWORD);
typedef BOOL (WINAPI *PFN_SetupDiDestroyDeviceInfoList)(HDEVINFO);
typedef BOOL (WINAPI *PFN_UpdateDriverForPlugAndPlayDevicesA)(
    HWND, LPCSTR, LPCSTR, DWORD, PBOOL);

static int str_istarts_with(const char *s, const char *prefix) {
    while (*prefix) {
        if (tolower((unsigned char)*s) != tolower((unsigned char)*prefix))
            return 0;
        s++;
        prefix++;
    }
    return 1;
}

static int extract_ven_dev(const char *hw_id, char *out, size_t out_sz) {
    const char *amp;
    size_t len;

    if (!str_istarts_with(hw_id, "PCI\\VEN_10DE&DEV_"))
        return 0;

    amp = strchr(hw_id + 13, '&');
    len = amp ? (size_t)(amp - hw_id) : strlen(hw_id);
    if (len == 0 || len >= out_sz)
        return 0;

    memcpy(out, hw_id, len);
    out[len] = '\0';
    return 1;
}

static void ensure_installed_display_drivers_reg(void) {
    HKEY hKey = NULL;
    LONG rc;
    static const char multi_sz[] = "nvxdisp\0";

    rc = RegCreateKeyExA(
        HKEY_LOCAL_MACHINE,
        "SYSTEM\\CurrentControlSet\\Services\\nvxmp\\Device0",
        0,
        NULL,
        REG_OPTION_NON_VOLATILE,
        KEY_SET_VALUE,
        NULL,
        &hKey,
        NULL);
    if (rc != ERROR_SUCCESS) {
        printf("[NVX-PNP] Warning: RegCreateKeyExA(nvxmp\\Device0) failed: %ld\n", rc);
        return;
    }

    rc = RegSetValueExA(
        hKey,
        "InstalledDisplayDrivers",
        0,
        REG_MULTI_SZ,
        (const BYTE *)multi_sz,
        (DWORD)sizeof(multi_sz));
    RegCloseKey(hKey);

    if (rc != ERROR_SUCCESS) {
        printf("[NVX-PNP] Warning: RegSetValueExA(InstalledDisplayDrivers) failed: %ld\n", rc);
    }
}

static int cmd_install(const char *inf_path, int write_xddm_reg) {
    HMODULE hSetupApi;
    HMODULE hNewDev;
    PFN_SetupCopyOEMInfA pSetupCopyOEMInfA;
    PFN_SetupDiGetClassDevsA pSetupDiGetClassDevsA;
    PFN_SetupDiEnumDeviceInfo pSetupDiEnumDeviceInfo;
    PFN_SetupDiGetDeviceRegistryPropertyA pSetupDiGetDeviceRegistryPropertyA;
    PFN_SetupDiDestroyDeviceInfoList pSetupDiDestroyDeviceInfoList;
    PFN_UpdateDriverForPlugAndPlayDevicesA pUpdateDriver;
    HDEVINFO dev_info;
    SP_DEVINFO_DATA dev_data;
    DWORD idx;
    BOOL any_reboot = FALSE;
    int matched = 0;
    int updated = 0;

    if (write_xddm_reg) {
        ensure_installed_display_drivers_reg();
    }

    hSetupApi = LoadLibraryA("setupapi.dll");
    hNewDev = LoadLibraryA("newdev.dll");
    if (!hSetupApi || !hNewDev) {
        printf("[NVX-PNP] setupapi.dll or newdev.dll unavailable; skipping PnP API call.\n");
        if (hNewDev) FreeLibrary(hNewDev);
        if (hSetupApi) FreeLibrary(hSetupApi);
        return 0;
    }

    pSetupCopyOEMInfA = (PFN_SetupCopyOEMInfA)(void *)GetProcAddress(hSetupApi, "SetupCopyOEMInfA");
    pSetupDiGetClassDevsA = (PFN_SetupDiGetClassDevsA)(void *)GetProcAddress(hSetupApi, "SetupDiGetClassDevsA");
    pSetupDiEnumDeviceInfo = (PFN_SetupDiEnumDeviceInfo)(void *)GetProcAddress(hSetupApi, "SetupDiEnumDeviceInfo");
    pSetupDiGetDeviceRegistryPropertyA = (PFN_SetupDiGetDeviceRegistryPropertyA)(void *)GetProcAddress(hSetupApi, "SetupDiGetDeviceRegistryPropertyA");
    pSetupDiDestroyDeviceInfoList = (PFN_SetupDiDestroyDeviceInfoList)(void *)GetProcAddress(hSetupApi, "SetupDiDestroyDeviceInfoList");
    pUpdateDriver = (PFN_UpdateDriverForPlugAndPlayDevicesA)(void *)GetProcAddress(hNewDev, "UpdateDriverForPlugAndPlayDevicesA");

    if (pSetupCopyOEMInfA) {
        if (!pSetupCopyOEMInfA(inf_path, NULL, SPOST_PATH, 0, NULL, 0, NULL, NULL)) {
            printf("[NVX-PNP] Warning: SetupCopyOEMInfA failed (err=%lu)\n", (unsigned long)GetLastError());
        } else {
            printf("[NVX-PNP] Staged INF via SetupCopyOEMInfA: %s\n", inf_path);
        }
    }

    if (!pSetupDiGetClassDevsA || !pSetupDiEnumDeviceInfo ||
        !pSetupDiGetDeviceRegistryPropertyA || !pSetupDiDestroyDeviceInfoList || !pUpdateDriver) {
        printf("[NVX-PNP] Required SetupAPI/NewDev entrypoints unavailable.\n");
        FreeLibrary(hNewDev);
        FreeLibrary(hSetupApi);
        return 0;
    }

    dev_info = pSetupDiGetClassDevsA(NULL, "PCI", NULL, DIGCF_PRESENT | DIGCF_ALLCLASSES);
    if (dev_info == INVALID_HANDLE_VALUE) {
        printf("[NVX-PNP] SetupDiGetClassDevsA failed (err=%lu)\n", (unsigned long)GetLastError());
        FreeLibrary(hNewDev);
        FreeLibrary(hSetupApi);
        return 0;
    }

    dev_data.cbSize = sizeof(dev_data);
    for (idx = 0; pSetupDiEnumDeviceInfo(dev_info, idx, &dev_data); idx++) {
        char buf[4096];
        DWORD reg_type = 0;
        DWORD req_size = 0;
        const char *p;

        if (!pSetupDiGetDeviceRegistryPropertyA(
                dev_info, &dev_data, SPDRP_HARDWAREID,
                &reg_type, (PBYTE)buf, sizeof(buf) - 2, &req_size)) {
            continue;
        }
        buf[sizeof(buf) - 2] = '\0';
        buf[sizeof(buf) - 1] = '\0';

        for (p = buf; *p; p += strlen(p) + 1) {
            char exact_id[64];
            BOOL reboot_req = FALSE;

            if (!extract_ven_dev(p, exact_id, sizeof(exact_id)))
                continue;

            matched++;
            printf("[NVX-PNP] Found NVIDIA PCI device: %s\n", exact_id);

            if (pUpdateDriver(NULL, exact_id, inf_path, INSTALLFLAG_FORCE, &reboot_req)) {
                updated++;
                printf("[NVX-PNP] Updated driver for %s (reboot=%d)\n",
                       exact_id, reboot_req ? 1 : 0);
                if (reboot_req)
                    any_reboot = TRUE;
            } else {
                DWORD err = GetLastError();
                if (err == ERROR_SUCCESS_REBOOT_REQUIRED) {
                    updated++;
                    any_reboot = TRUE;
                    printf("[NVX-PNP] Updated driver for %s (reboot required)\n", exact_id);
                } else {
                    printf("[NVX-PNP] UpdateDriverForPlugAndPlayDevicesA(%s) err=%lu\n",
                           exact_id, (unsigned long)err);
                }
            }
            break;
        }
    }

    pSetupDiDestroyDeviceInfoList(dev_info);
    FreeLibrary(hNewDev);
    FreeLibrary(hSetupApi);

    if (matched == 0) {
        printf("[NVX-PNP] No present PCI\\VEN_10DE device found; INF pre-staged.\n");
    } else if (updated == 0) {
        printf("[NVX-PNP] Matching GPU found but PnP update did not complete; use Device Manager if needed.\n");
    }

    return any_reboot ? 10 : 0;
}

static int check_svc_active(SC_HANDLE scm, const char *name) {
    SC_HANDLE svc = OpenServiceA(scm, name, SERVICE_QUERY_STATUS);
    SERVICE_STATUS status;
    int active = 0;
    if (svc) {
        if (QueryServiceStatus(svc, &status)) {
            if (status.dwCurrentState == SERVICE_RUNNING ||
                status.dwCurrentState == SERVICE_START_PENDING) {
                active = 1;
            }
        }
        CloseServiceHandle(svc);
    }
    return active;
}

static int cmd_is_driver_active(void) {
    SC_HANDLE scm = OpenSCManagerA(NULL, NULL, SC_MANAGER_CONNECT);
    int active = 0;
    if (!scm)
        return 0;

    if (check_svc_active(scm, "nvxmp") || check_svc_active(scm, "nvx_wddm"))
        active = 1;

    CloseServiceHandle(scm);
    return active;
}

static int str_icontains(const char *haystack, const char *needle) {
    size_t nlen = strlen(needle);
    if (nlen == 0)
        return 1;
    for (; *haystack; haystack++) {
        if (str_istarts_with(haystack, needle))
            return 1;
    }
    return 0;
}

typedef struct {
    ULONG Length;
    ULONG CodeIntegrityOptions;
} NVX_SYSTEM_CODEINTEGRITY_INFO;

typedef LONG (WINAPI *PFN_NtQuerySystemInformation)(
    ULONG SystemInformationClass,
    PVOID SystemInformation,
    ULONG SystemInformationLength,
    PULONG ReturnLength);

static int cmd_check_testsign(void) {
    HMODULE hNtDll = GetModuleHandleA("ntdll.dll");
    if (hNtDll) {
        PFN_NtQuerySystemInformation pNtQuery =
            (PFN_NtQuerySystemInformation)(void *)GetProcAddress(
                hNtDll, "NtQuerySystemInformation");
        if (pNtQuery) {
            NVX_SYSTEM_CODEINTEGRITY_INFO info;
            ULONG ret_len = 0;
            info.Length = sizeof(info);
            info.CodeIntegrityOptions = 0;
            /* SystemCodeIntegrityInformation = 103, CODEINTEGRITY_OPTION_TESTSIGN = 0x2 */
            if (pNtQuery(103, &info, sizeof(info), &ret_len) == 0) {
                if (info.CodeIntegrityOptions & 0x00000002u) {
                    printf("[NVX-PNP] Test Signing is enabled (CodeIntegrityOptions=0x%lx).\n",
                           (unsigned long)info.CodeIntegrityOptions);
                    return 0;
                }
            }
        }
    }

    /* Fallback: check SystemStartOptions in registry */
    {
        HKEY hKey = NULL;
        if (RegOpenKeyExA(HKEY_LOCAL_MACHINE,
                          "SYSTEM\\CurrentControlSet\\Control",
                          0, KEY_QUERY_VALUE, &hKey) == ERROR_SUCCESS) {
            char opts[1024];
            DWORD sz = sizeof(opts) - 1;
            DWORD type = 0;
            if (RegQueryValueExA(hKey, "SystemStartOptions", NULL, &type,
                                 (PBYTE)opts, &sz) == ERROR_SUCCESS) {
                opts[sz] = '\0';
                if (str_icontains(opts, "TESTSIGNING")) {
                    RegCloseKey(hKey);
                    printf("[NVX-PNP] Test Signing is enabled (SystemStartOptions).\n");
                    return 0;
                }
            }
            RegCloseKey(hKey);
        }
    }

    printf("[NVX-PNP] Test Signing is NOT enabled.\n");
    return 1;
}

int main(int argc, char **argv) {
    if (argc >= 3 && strcmp(argv[1], "install") == 0) {
        return cmd_install(argv[2], 1);
    }
    if (argc >= 3 && strcmp(argv[1], "install-pnp") == 0) {
        return cmd_install(argv[2], 0);
    }
    if (argc >= 2 && strcmp(argv[1], "is-driver-active") == 0) {
        return cmd_is_driver_active();
    }
    if (argc >= 2 && strcmp(argv[1], "check-testsign") == 0) {
        return cmd_check_testsign();
    }

    fprintf(stderr, "Usage:\n");
    fprintf(stderr, "  %s install <inf_path>\n", argv[0]);
    fprintf(stderr, "  %s install-pnp <inf_path>\n", argv[0]);
    fprintf(stderr, "  %s is-driver-active\n", argv[0]);
    fprintf(stderr, "  %s check-testsign\n", argv[0]);
    return 1;
}
