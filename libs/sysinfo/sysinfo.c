/* Platform-independent parts: classification, machine ID derivation,
 * formatting. */
#include <ctype.h>
#include <stdio.h>
#include <string.h>

#include "sysinfo_internal.h"

void sysinfo_copy_clean(char *dst, size_t size, const char *src) {
    if (size == 0) return;
    size_t n = 0;
    int space = 0;
    while (*src && isspace((unsigned char)*src)) src++;
    for (; *src && n + 1 < size; src++) {
        unsigned char ch = (unsigned char)*src;
        if (isspace(ch)) { space = 1; continue; }
        if (space && n + 2 < size) dst[n++] = ' ';
        else if (space) break;
        space = 0;
        dst[n++] = (char)ch;
    }
    dst[n] = 0;
}

const char *sysinfo_pci_vendor_name(uint16_t vendor) {
    switch (vendor) {
    case 0x10DE: return "NVIDIA";
    case 0x1002: case 0x1022: return "AMD";
    case 0x8086: return "Intel";
    case 0x106B: return "Apple";
    case 0x5143: return "Qualcomm";
    case 0x1414: return "Microsoft";
    case 0x15AD: return "VMware";
    case 0x1AF4: return "Red Hat (virtio)";
    case 0x1234: return "QEMU";
    case 0x80EE: return "VirtualBox";
    case 0x102B: return "Matrox";
    case 0x1A03: return "ASPEED";
    default: return NULL;
    }
}

static int is_virtual_vendor(uint16_t v) {
    return v == 0x1414 || v == 0x15AD || v == 0x1AF4 || v == 0x1234 || v == 0x80EE;
}

/* Intel's discrete GPUs (Arc Alchemist / Battlemage) by device ID range;
 * everything else Intel makes is integrated. */
static int is_intel_discrete(uint16_t dev) {
    return (dev >= 0x5690 && dev <= 0x56FF) || (dev >= 0xE200 && dev <= 0xE2FF);
}

void sysinfo_classify_gpu(sysinfo_gpu *g) {
    if (g->kind != SYSINFO_GPU_UNKNOWN) return;
    g->kind_guessed = 1;
    uint16_t v = g->pci_vendor;
    if (is_virtual_vendor(v))
        g->kind = SYSINFO_GPU_VIRTUAL;
    else if (v == 0x10DE)
        g->kind = SYSINFO_GPU_DISCRETE;
    else if (v == 0x8086)
        g->kind = is_intel_discrete(g->pci_device) ? SYSINFO_GPU_DISCRETE
                                                   : SYSINFO_GPU_INTEGRATED;
    else if (v == 0x1002)
        /* APUs reserve a small carve-out (typically 512 MB, at most 2 GB);
         * discrete Radeons have more. */
        g->kind = g->vram_bytes > (2ull << 30) ? SYSINFO_GPU_DISCRETE
                                               : SYSINFO_GPU_INTEGRATED;
    else if (v == 0)
        g->kind = SYSINFO_GPU_INTEGRATED;   /* SoC display engines */
    else
        g->kind_guessed = 0;                /* honestly unknown */
}

const char *sysinfo_gpu_kind_name(sysinfo_gpu_kind k) {
    switch (k) {
    case SYSINFO_GPU_INTEGRATED: return "integrated";
    case SYSINFO_GPU_DISCRETE:   return "discrete";
    case SYSINFO_GPU_VIRTUAL:    return "virtual";
    default:                     return "unknown";
    }
}

const char *sysinfo_power_name(sysinfo_power p) {
    switch (p) {
    case SYSINFO_POWER_AC:      return "AC";
    case SYSINFO_POWER_BATTERY: return "battery";
    default:                    return "unknown";
    }
}

char *sysinfo_format_bytes(uint64_t bytes, char *buf, size_t size) {
    const double gib = 1024.0 * 1024.0 * 1024.0, mib = 1024.0 * 1024.0;
    if (bytes >= (1ull << 30)) snprintf(buf, size, "%.1f GiB", (double)bytes / gib);
    else if (bytes >= (1ull << 20)) snprintf(buf, size, "%.0f MiB", (double)bytes / mib);
    else snprintf(buf, size, "%llu B", (unsigned long long)bytes);
    return buf;
}

int sysinfo_query(sysinfo *out) {
    memset(out, 0, sizeof *out);
    out->battery_percent = -1;
    sysinfo_platform_query(out);
    if (out->cpu_logical < 1) out->cpu_logical = sysinfo_platform_cpu_logical();
    if (out->cpu_logical < 1) out->cpu_logical = 1;
    if (out->cpu_physical < 1 || out->cpu_physical > out->cpu_logical)
        out->cpu_physical = out->cpu_logical;
    if (out->ram_available > out->ram_total) out->ram_available = out->ram_total;
    for (int i = 0; i < out->ngpus; i++) {
        sysinfo_gpu *g = &out->gpus[i];
        if (!g->vendor[0]) {
            const char *v = sysinfo_pci_vendor_name(g->pci_vendor);
            if (v) snprintf(g->vendor, sizeof g->vendor, "%s", v);
        }
        sysinfo_classify_gpu(g);
    }
    return 0;
}

int sysinfo_cpu_logical(void) {
    int n = sysinfo_platform_cpu_logical();
    return n < 1 ? 1 : n;
}

int sysinfo_machine_id(const char *app, char out[33]) {
    char raw[128];
    out[0] = 0;
    if (sysinfo_platform_machine_id(raw, sizeof raw) != 0 || !raw[0]) return -1;
    /* Normalise: lower-case hex digits only, so "ABCD-..." and "abcd..."
     * (the same UUID in different spellings) give one ID. */
    char norm[128];
    size_t n = 0;
    for (const char *p = raw; *p && n + 1 < sizeof norm; p++)
        if (isxdigit((unsigned char)*p)) norm[n++] = (char)tolower((unsigned char)*p);
    norm[n] = 0;
    if (n < 16) return -1;            /* not a real ID */

    /* Same construction as systemd's app-specific IDs: the OS ID is the
     * secret key, the app name the message. */
    const char *msg = app ? app : "";
    uint8_t mac[32];
    sysinfo_hmac_sha256(norm, n, msg, strlen(msg), mac);
    static const char hex[] = "0123456789abcdef";
    for (int i = 0; i < 16; i++) {
        out[2 * i]     = hex[mac[i] >> 4];
        out[2 * i + 1] = hex[mac[i] & 15];
    }
    out[32] = 0;
    return 0;
}

/* ---- other POSIX systems (BSDs, ...): the basics only ---- */

#if !defined(__linux__) && !defined(__APPLE__) && !defined(_WIN32)
#include <sys/utsname.h>
#include <unistd.h>

void sysinfo_platform_query(sysinfo *out) {
    struct utsname u;
    if (uname(&u) == 0) {
        snprintf(out->os_name, sizeof out->os_name, "%s", u.sysname);
        snprintf(out->kernel, sizeof out->kernel, "%s", u.release);
        snprintf(out->arch, sizeof out->arch, "%s", u.machine);
    }
    if (gethostname(out->hostname, sizeof out->hostname) != 0) out->hostname[0] = 0;
    out->hostname[sizeof out->hostname - 1] = 0;
    out->cpu_logical = sysinfo_platform_cpu_logical();
#if defined(_SC_PHYS_PAGES) && defined(_SC_PAGESIZE)
    out->ram_total = (uint64_t)sysconf(_SC_PHYS_PAGES) * (uint64_t)sysconf(_SC_PAGESIZE);
#endif
}

int sysinfo_platform_cpu_logical(void) {
    long n = sysconf(_SC_NPROCESSORS_ONLN);
    return n > 0 ? (int)n : 1;
}

int sysinfo_platform_machine_id(char *buf, size_t size) {
    (void)size;
    buf[0] = 0;
    return -1;
}
#endif
