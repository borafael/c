/* Windows: registry, Win32, and DXGI loaded at run time (no import
 * library needed, and missing DXGI just means no GPU list). */
#ifdef _WIN32

#ifndef _WIN32_WINNT
#  define _WIN32_WINNT 0x0601      /* Windows 7: GetActiveProcessorCount */
#endif
#ifndef WIN32_LEAN_AND_MEAN
#  define WIN32_LEAN_AND_MEAN
#endif
#define COBJMACROS
#include <windows.h>
#include <dxgi.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "sysinfo_internal.h"

#ifndef RRF_SUBKEY_WOW6464KEY
#  define RRF_SUBKEY_WOW6464KEY 0x00010000
#endif

/* Defined here so no dxguid import library is needed. */
static const GUID iid_dxgi_factory1 =
    { 0x770aae78, 0xf26f, 0x4dba, { 0xa8, 0x29, 0x25, 0x3c, 0x83, 0xd1, 0xb3, 0x87 } };
static const GUID iid_dxgi_device =
    { 0x54ec77fa, 0x1377, 0x44e6, { 0x8c, 0x32, 0x88, 0xfd, 0x5f, 0x44, 0xc8, 0x4c } };

/* Registry string from HKLM, always the native (64-bit) view. */
static int reg_string(const char *key, const char *value, char *buf, size_t size) {
    DWORD len = (DWORD)size;
    buf[0] = 0;
    if (RegGetValueA(HKEY_LOCAL_MACHINE, key, value, RRF_RT_REG_SZ | RRF_SUBKEY_WOW6464KEY,
                     NULL, buf, &len) != ERROR_SUCCESS) {
        buf[0] = 0;
        return -1;
    }
    buf[size - 1] = 0;
    return 0;
}

static void wide_to_utf8(const WCHAR *w, char *out, size_t size) {
    if (WideCharToMultiByte(CP_UTF8, 0, w, -1, out, (int)size, NULL, NULL) <= 0) out[0] = 0;
    out[size - 1] = 0;
}

/* ---- GPUs via DXGI ---- */

typedef HRESULT (WINAPI *create_factory1_fn)(REFIID, void **);

static int dxgi_gpus(sysinfo_gpu *gpus, int max) {
    HMODULE dll = LoadLibraryA("dxgi.dll");
    if (!dll) return 0;
    create_factory1_fn create = (create_factory1_fn)(void (*)(void))GetProcAddress(dll, "CreateDXGIFactory1");
    IDXGIFactory1 *factory = NULL;
    int n = 0;
    if (create && SUCCEEDED(create(&iid_dxgi_factory1, (void **)&factory))) {
        IDXGIAdapter1 *a;
        for (UINT i = 0; n < max && IDXGIFactory1_EnumAdapters1(factory, i, &a) != DXGI_ERROR_NOT_FOUND; i++) {
            DXGI_ADAPTER_DESC1 d;
            if (SUCCEEDED(IDXGIAdapter1_GetDesc1(a, &d)) && !(d.Flags & DXGI_ADAPTER_FLAG_SOFTWARE)) {
                sysinfo_gpu *g = &gpus[n++];
                memset(g, 0, sizeof *g);
                char desc[256];
                wide_to_utf8(d.Description, desc, sizeof desc);
                sysinfo_copy_clean(g->model, sizeof g->model, desc);
                g->pci_vendor = (uint16_t)d.VendorId;
                g->pci_device = (uint16_t)d.DeviceId;
                g->vram_bytes = (uint64_t)d.DedicatedVideoMemory;
                LARGE_INTEGER umd;
                if (SUCCEEDED(IDXGIAdapter1_CheckInterfaceSupport(a, &iid_dxgi_device, &umd)))
                    snprintf(g->driver, sizeof g->driver, "%u.%u.%u.%u",
                             (unsigned)HIWORD(umd.HighPart), (unsigned)LOWORD(umd.HighPart),
                             (unsigned)HIWORD(umd.LowPart), (unsigned)LOWORD(umd.LowPart));
            }
            IDXGIAdapter1_Release(a);
        }
        IDXGIFactory1_Release(factory);
    }
    FreeLibrary(dll);
    return n;
}

/* ---- entry points ---- */

typedef LONG (WINAPI *rtl_get_version_fn)(OSVERSIONINFOW *);

void sysinfo_platform_query(sysinfo *out) {
    snprintf(out->os_name, sizeof out->os_name, "Windows");

    /* GetVersionEx lies to unmanifested programs; RtlGetVersion doesn't. */
    OSVERSIONINFOW v;
    memset(&v, 0, sizeof v);
    v.dwOSVersionInfoSize = sizeof v;
    HMODULE ntdll = GetModuleHandleA("ntdll.dll");
    rtl_get_version_fn rtl = ntdll ? (rtl_get_version_fn)(void (*)(void))GetProcAddress(ntdll, "RtlGetVersion") : NULL;
    if (rtl && rtl(&v) == 0)
        snprintf(out->kernel, sizeof out->kernel, "%lu.%lu.%lu",
                 v.dwMajorVersion, v.dwMinorVersion, v.dwBuildNumber);

    const char *cv = "SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion";
    char product[64], display[32];
    reg_string(cv, "ProductName", product, sizeof product);
    reg_string(cv, "DisplayVersion", display, sizeof display);
    /* Windows 11 still calls itself "Windows 10" in ProductName. */
    if (v.dwBuildNumber >= 22000 && strncmp(product, "Windows 10", 10) == 0) product[9] = '1';
    snprintf(out->os_version, sizeof out->os_version, "%s%s%s", product,
             display[0] ? " " : "", display);

    SYSTEM_INFO si;
    GetNativeSystemInfo(&si);
    const char *arch = "unknown";
    switch (si.wProcessorArchitecture) {
    case PROCESSOR_ARCHITECTURE_AMD64: arch = "x86_64"; break;
    case PROCESSOR_ARCHITECTURE_INTEL: arch = "x86"; break;
#ifdef PROCESSOR_ARCHITECTURE_ARM64
    case PROCESSOR_ARCHITECTURE_ARM64: arch = "arm64"; break;
#endif
    }
    snprintf(out->arch, sizeof out->arch, "%s", arch);

    DWORD hl = (DWORD)sizeof out->hostname;
    if (!GetComputerNameExA(ComputerNameDnsHostname, out->hostname, &hl)) out->hostname[0] = 0;

    char cpu[128];
    if (reg_string("HARDWARE\\DESCRIPTION\\System\\CentralProcessor\\0",
                   "ProcessorNameString", cpu, sizeof cpu) == 0)
        sysinfo_copy_clean(out->cpu_model, sizeof out->cpu_model, cpu);

    DWORD len = 0;
    GetLogicalProcessorInformationEx(RelationProcessorCore, NULL, &len);
    if (len) {
        char *buf = malloc(len);
        if (buf && GetLogicalProcessorInformationEx(RelationProcessorCore,
                       (PSYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX)buf, &len)) {
            int cores = 0;
            for (DWORD off = 0; off < len; ) {
                PSYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX e = (PSYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX)(buf + off);
                if (e->Relationship == RelationProcessorCore) cores++;
                off += e->Size;
            }
            out->cpu_physical = cores;
        }
        free(buf);
    }
    out->cpu_logical = sysinfo_platform_cpu_logical();

    MEMORYSTATUSEX ms;
    ms.dwLength = sizeof ms;
    if (GlobalMemoryStatusEx(&ms)) {
        out->ram_total = ms.ullTotalPhys;
        out->ram_available = ms.ullAvailPhys;
    }

    SYSTEM_POWER_STATUS ps;
    if (GetSystemPowerStatus(&ps) && ps.BatteryFlag != 128 && ps.BatteryFlag != 255) {
        out->power = ps.ACLineStatus == 0 ? SYSINFO_POWER_BATTERY : SYSINFO_POWER_AC;
        if (ps.BatteryLifePercent <= 100) out->battery_percent = ps.BatteryLifePercent;
    }

    out->ngpus = dxgi_gpus(out->gpus, SYSINFO_GPUS_MAX);
}

int sysinfo_platform_cpu_logical(void) {
    DWORD n = GetActiveProcessorCount(ALL_PROCESSOR_GROUPS);
    return n > 0 ? (int)n : 1;
}

int sysinfo_platform_machine_id(char *buf, size_t size) {
    return reg_string("SOFTWARE\\Microsoft\\Cryptography", "MachineGuid", buf, size) == 0 && buf[0]
           ? 0 : -1;
}

#endif /* _WIN32 */
