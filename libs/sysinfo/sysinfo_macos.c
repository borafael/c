/* macOS: sysctl, Mach and IOKit. */
#ifdef __APPLE__

#include <stdio.h>
#include <string.h>

#include <mach/mach.h>
#include <sys/sysctl.h>
#include <sys/utsname.h>
#include <unistd.h>

#include <CoreFoundation/CoreFoundation.h>
#include <IOKit/IOKitLib.h>
#include <IOKit/ps/IOPSKeys.h>
#include <IOKit/ps/IOPowerSources.h>

#include "sysinfo_internal.h"

/* kIOMainPortDefault is macOS 12+, kIOMasterPortDefault is deprecated;
 * a null port means "the default" on every version. */
#define DEFAULT_PORT ((mach_port_t)0)

static int sysctl_str(const char *name, char *buf, size_t size) {
    size_t len = size;
    if (sysctlbyname(name, buf, &len, NULL, 0) != 0) { buf[0] = 0; return -1; }
    buf[size - 1] = 0;
    return 0;
}

static int64_t sysctl_int(const char *name) {
    int64_t v64 = 0;
    size_t len = sizeof v64;
    if (sysctlbyname(name, &v64, &len, NULL, 0) != 0) return 0;
    if (len == sizeof(int32_t)) { int32_t v32; memcpy(&v32, &v64, 4); return v32; }
    return v64;
}

/* ---- IOKit property helpers ---- */

static CFTypeRef prop(io_registry_entry_t e, const char *key, int recursive) {
    CFStringRef k = CFStringCreateWithCString(NULL, key, kCFStringEncodingUTF8);
    CFTypeRef v = recursive
        ? IORegistryEntrySearchCFProperty(e, kIOServicePlane, k, NULL,
                                          kIORegistryIterateRecursively)
        : IORegistryEntryCreateCFProperty(e, k, NULL, 0);
    CFRelease(k);
    return v;
}

/* A 4-byte little-endian number stored as CFData (PCI IDs, class code). */
static uint32_t prop_data_u32(io_registry_entry_t e, const char *key) {
    CFTypeRef v = prop(e, key, 0);
    uint32_t out = 0;
    if (v && CFGetTypeID(v) == CFDataGetTypeID() && CFDataGetLength(v) >= 4) {
        const UInt8 *b = CFDataGetBytePtr(v);
        out = (uint32_t)b[0] | (uint32_t)b[1] << 8 | (uint32_t)b[2] << 16 | (uint32_t)b[3] << 24;
    }
    if (v) CFRelease(v);
    return out;
}

/* A string stored as CFString or (NUL-terminated) CFData. */
static int prop_string(io_registry_entry_t e, const char *key, int recursive,
                       char *buf, size_t size) {
    CFTypeRef v = prop(e, key, recursive);
    int ok = 0;
    buf[0] = 0;
    if (v && CFGetTypeID(v) == CFStringGetTypeID()) {
        ok = CFStringGetCString(v, buf, (CFIndex)size, kCFStringEncodingUTF8);
    } else if (v && CFGetTypeID(v) == CFDataGetTypeID()) {
        CFIndex n = CFDataGetLength(v);
        if ((size_t)n >= size) n = (CFIndex)size - 1;
        memcpy(buf, CFDataGetBytePtr(v), (size_t)n);
        buf[n] = 0;
        ok = 1;
    }
    if (v) CFRelease(v);
    return ok;
}

static int64_t prop_number(io_registry_entry_t e, const char *key, int recursive) {
    CFTypeRef v = prop(e, key, recursive);
    int64_t out = 0;
    if (v && CFGetTypeID(v) == CFNumberGetTypeID())
        CFNumberGetValue(v, kCFNumberSInt64Type, &out);
    else if (v && CFGetTypeID(v) == CFDataGetTypeID() && CFDataGetLength(v) >= 4) {
        const UInt8 *b = CFDataGetBytePtr(v);
        CFIndex n = CFDataGetLength(v) >= 8 ? 8 : 4;
        for (CFIndex i = n - 1; i >= 0; i--) out = out << 8 | b[i];
    }
    if (v) CFRelease(v);
    return out;
}

/* ---- GPUs ---- */

static int pci_gpus(sysinfo_gpu *gpus, int max) {
    io_iterator_t it;
    if (IOServiceGetMatchingServices(DEFAULT_PORT, IOServiceMatching("IOPCIDevice"), &it) != KERN_SUCCESS)
        return 0;
    int n = 0;
    io_object_t dev;
    while ((dev = IOIteratorNext(it)) && n < max) {
        uint32_t cls = prop_data_u32(dev, "class-code");
        if ((cls >> 16) == 0x03) {                    /* display controller */
            sysinfo_gpu *g = &gpus[n++];
            memset(g, 0, sizeof *g);
            g->pci_vendor = (uint16_t)prop_data_u32(dev, "vendor-id");
            g->pci_device = (uint16_t)prop_data_u32(dev, "device-id");
            char model[128];
            prop_string(dev, "model", 0, model, sizeof model);
            sysinfo_copy_clean(g->model, sizeof g->model, model);
            int64_t mb = prop_number(dev, "VRAM,totalMB", 1);
            if (mb > 0) g->vram_bytes = (uint64_t)mb << 20;
            else {
                int64_t bytes = prop_number(dev, "VRAM,totalsize", 1);
                if (bytes > 0) g->vram_bytes = (uint64_t)bytes;
            }
            prop_string(dev, "IOClass", 1, g->driver, sizeof g->driver);
        }
        IOObjectRelease(dev);
    }
    IOObjectRelease(it);
    return n;
}

/* Apple Silicon GPUs aren't PCI devices; they show up as accelerators. */
static int apple_gpus(sysinfo_gpu *gpus, int max) {
    io_iterator_t it;
    if (IOServiceGetMatchingServices(DEFAULT_PORT, IOServiceMatching("IOAccelerator"), &it) != KERN_SUCCESS)
        return 0;
    int n = 0;
    io_object_t dev;
    while ((dev = IOIteratorNext(it)) && n < max) {
        char model[96];
        if (prop_string(dev, "model", 0, model, sizeof model) && model[0]) {
            sysinfo_gpu *g = &gpus[n++];
            memset(g, 0, sizeof *g);
            int64_t cores = prop_number(dev, "gpu-core-count", 0);
            if (cores > 0) snprintf(g->model, sizeof g->model, "%s (%lld-core GPU)", model, (long long)cores);
            else snprintf(g->model, sizeof g->model, "%s", model);
            snprintf(g->vendor, sizeof g->vendor, "Apple");
            g->kind = SYSINFO_GPU_INTEGRATED;         /* unified memory */
            char cls[64];
            if (prop_string(dev, "IOClass", 0, cls, sizeof cls))
                snprintf(g->driver, sizeof g->driver, "%s", cls);
        }
        IOObjectRelease(dev);
    }
    IOObjectRelease(it);
    return n;
}

/* ---- power ---- */

static void power(sysinfo *out) {
    CFTypeRef info = IOPSCopyPowerSourcesInfo();
    if (!info) return;
    CFArrayRef list = IOPSCopyPowerSourcesList(info);
    int have_battery = 0;
    for (CFIndex i = 0; list && i < CFArrayGetCount(list); i++) {
        CFDictionaryRef d = IOPSGetPowerSourceDescription(info, CFArrayGetValueAtIndex(list, i));
        if (!d) continue;
        CFStringRef type = CFDictionaryGetValue(d, CFSTR(kIOPSTypeKey));
        if (!type || CFStringCompare(type, CFSTR(kIOPSInternalBatteryType), 0) != kCFCompareEqualTo)
            continue;
        have_battery = 1;
        CFNumberRef cur = CFDictionaryGetValue(d, CFSTR(kIOPSCurrentCapacityKey));
        CFNumberRef max = CFDictionaryGetValue(d, CFSTR(kIOPSMaxCapacityKey));
        int c = 0, m = 0;
        if (cur && max && CFNumberGetValue(cur, kCFNumberIntType, &c) &&
            CFNumberGetValue(max, kCFNumberIntType, &m) && m > 0)
            out->battery_percent = c * 100 / m;
    }
    if (have_battery) {
        CFStringRef src = IOPSGetProvidingPowerSourceType(info);
        out->power = src && CFStringCompare(src, CFSTR(kIOPSBatteryPowerValue), 0) == kCFCompareEqualTo
                   ? SYSINFO_POWER_BATTERY : SYSINFO_POWER_AC;
    }
    if (list) CFRelease(list);
    CFRelease(info);
}

/* ---- entry points ---- */

void sysinfo_platform_query(sysinfo *out) {
    snprintf(out->os_name, sizeof out->os_name, "macOS");
    sysctl_str("kern.osproductversion", out->os_version, sizeof out->os_version);
    sysctl_str("kern.osrelease", out->kernel, sizeof out->kernel);

    struct utsname u;
    if (uname(&u) == 0) snprintf(out->arch, sizeof out->arch, "%s", u.machine);
    if (sysctl_int("sysctl.proc_translated") == 1)      /* x86 build under Rosetta */
        snprintf(out->arch, sizeof out->arch, "arm64");
    if (gethostname(out->hostname, sizeof out->hostname) != 0) out->hostname[0] = 0;
    out->hostname[sizeof out->hostname - 1] = 0;

    char brand[128];
    sysctl_str("machdep.cpu.brand_string", brand, sizeof brand);
    sysinfo_copy_clean(out->cpu_model, sizeof out->cpu_model, brand);
    out->cpu_physical = (int)sysctl_int("hw.physicalcpu");
    out->cpu_logical = (int)sysctl_int("hw.logicalcpu");

    out->ram_total = (uint64_t)sysctl_int("hw.memsize");
    vm_statistics64_data_t vm;
    mach_msg_type_number_t count = HOST_VM_INFO64_COUNT;
    if (host_statistics64(mach_host_self(), HOST_VM_INFO64, (host_info64_t)&vm, &count) == KERN_SUCCESS) {
        uint64_t pages = (uint64_t)vm.free_count + vm.inactive_count +
                         vm.purgeable_count + vm.speculative_count;
        out->ram_available = pages * (uint64_t)vm_page_size;
    }

    power(out);
    out->ngpus = pci_gpus(out->gpus, SYSINFO_GPUS_MAX);
    if (out->ngpus == 0) out->ngpus = apple_gpus(out->gpus, SYSINFO_GPUS_MAX);
}

int sysinfo_platform_cpu_logical(void) {
    int n = (int)sysctl_int("hw.logicalcpu");
    return n > 0 ? n : 1;
}

int sysinfo_platform_machine_id(char *buf, size_t size) {
    io_service_t pe = IOServiceGetMatchingService(DEFAULT_PORT, IOServiceMatching("IOPlatformExpertDevice"));
    if (!pe) return -1;
    int ok = prop_string(pe, "IOPlatformUUID", 0, buf, size);
    IOObjectRelease(pe);
    return ok && buf[0] ? 0 : -1;
}

#endif /* __APPLE__ */
