/* Linux: /proc, /sys, /etc. The text parsers and the sysfs walkers take
 * their input as arguments (text, or a root directory) so the tests can
 * feed them fixtures on any POSIX system. */
#include <ctype.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "sysinfo_internal.h"

#ifndef _WIN32
#  include <dirent.h>
#endif
#ifdef __linux__
#  include <sys/utsname.h>
#  include <unistd.h>
#endif

/* ---- small file helpers ---- */

#ifndef _WIN32

/* Build a path. If it doesn't fit, the result is empty (so opening it
 * fails) rather than a truncated path naming some other file. */
static void pathf(char *out, size_t size, const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(out, size, fmt, ap);
    va_end(ap);
    if (n < 0 || (size_t)n >= size) out[0] = 0;
}

/* Read up to cap-1 bytes, NUL-terminate. Returns length or -1. */
static long read_text(const char *path, char *buf, size_t cap) {
    FILE *f = fopen(path, "rb");
    if (!f) { if (cap) buf[0] = 0; return -1; }
    size_t n = fread(buf, 1, cap - 1, f);
    fclose(f);
    buf[n] = 0;
    return (long)n;
}

/* Read a whole file into a malloc'd, NUL-terminated buffer. */
static char *read_all(const char *path) {
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    size_t cap = 65536, len = 0;
    char *buf = malloc(cap);
    while (buf) {
        size_t n = fread(buf + len, 1, cap - len - 1, f);
        len += n;
        if (len + 1 < cap) break;
        char *bigger = realloc(buf, cap * 2);
        if (!bigger) { free(buf); buf = NULL; break; }
        buf = bigger;
        cap *= 2;
    }
    fclose(f);
    if (buf) buf[len] = 0;
    return buf;
}

/* One-line sysfs value, whitespace-trimmed. Returns 0 if read. */
static int read_line(const char *path, char *buf, size_t cap) {
    char tmp[256];
    if (read_text(path, tmp, sizeof tmp) < 0) { buf[0] = 0; return -1; }
    sysinfo_copy_clean(buf, cap, tmp);
    return 0;
}

static unsigned long read_hex(const char *path) {
    char buf[32];
    if (read_line(path, buf, sizeof buf) != 0) return 0;
    return strtoul(buf, NULL, 16);
}

#endif /* !_WIN32 */

/* Value of "key<sep>value" for the first line starting with key, where
 * sep is ':' (cpuinfo, meminfo) or '=' (os-release, uevent). Copies
 * the raw value (after the separator) into out. Returns 0 if found. */
static int find_field(const char *text, const char *key, char sep,
                      char *out, size_t size) {
    size_t klen = strlen(key);
    for (const char *line = text; line && *line; ) {
        const char *end = strchr(line, '\n');
        size_t len = end ? (size_t)(end - line) : strlen(line);
        if (len > klen && strncmp(line, key, klen) == 0) {
            const char *p = line + klen;
            while (p < line + len && (*p == ' ' || *p == '\t')) p++;
            if (p < line + len && *p == sep) {
                p++;
                size_t vlen = (size_t)(line + len - p);
                char tmp[512];
                if (vlen >= sizeof tmp) vlen = sizeof tmp - 1;
                memcpy(tmp, p, vlen);
                tmp[vlen] = 0;
                sysinfo_copy_clean(out, size, tmp);
                return 0;
            }
        }
        line = end ? end + 1 : NULL;
    }
    return -1;
}

/* ---- parsers ---- */

void sysinfo_parse_cpuinfo(const char *text, char *model, size_t model_size,
                           int *physical) {
    model[0] = 0;
    if (find_field(text, "model name", ':', model, model_size) != 0 &&
        find_field(text, "Hardware", ':', model, model_size) != 0)
        find_field(text, "Model", ':', model, model_size);

    /* Count unique (physical id, core id) pairs, one per processor block. */
    enum { MAX_CORES = 1024 };
    long seen[MAX_CORES];
    int nseen = 0;
    long phys = -1, core = -1;
    for (const char *line = text; ; ) {
        const char *end = strchr(line, '\n');
        size_t len = end ? (size_t)(end - line) : strlen(line);
        const char *colon = memchr(line, ':', len);
        if (colon) {
            if (strncmp(line, "physical id", 11) == 0) phys = strtol(colon + 1, NULL, 10);
            else if (strncmp(line, "core id", 7) == 0) core = strtol(colon + 1, NULL, 10);
        }
        if (len == 0 || !end) {                       /* end of a block */
            if (phys >= 0 && core >= 0 && nseen < MAX_CORES) {
                long key = phys * 65536 + core;
                int dup = 0;
                for (int i = 0; i < nseen; i++) if (seen[i] == key) { dup = 1; break; }
                if (!dup) seen[nseen++] = key;
            }
            phys = core = -1;
            if (!end) break;
        }
        line = end + 1;
    }
    *physical = nseen;
}

void sysinfo_parse_meminfo(const char *text, uint64_t *total, uint64_t *available) {
    char v[64];
    *total = *available = 0;
    if (find_field(text, "MemTotal", ':', v, sizeof v) == 0)
        *total = strtoull(v, NULL, 10) * 1024;          /* kB */
    if (find_field(text, "MemAvailable", ':', v, sizeof v) == 0)
        *available = strtoull(v, NULL, 10) * 1024;
}

int sysinfo_parse_os_release(const char *text, char *out, size_t size) {
    char v[256];
    if (find_field(text, "PRETTY_NAME", '=', v, sizeof v) != 0 &&
        find_field(text, "NAME", '=', v, sizeof v) != 0)
        return -1;
    size_t n = strlen(v);
    const char *p = v;
    if (n >= 2 && (v[0] == '"' || v[0] == '\'') && v[n - 1] == v[0]) {
        v[n - 1] = 0;
        p = v + 1;
    }
    sysinfo_copy_clean(out, size, p);
    return 0;
}

int sysinfo_pci_ids_lookup(const char *text, uint16_t vendor, uint16_t device,
                           char *vendor_out, size_t vendor_size,
                           char *device_out, size_t device_size) {
    if (vendor_out && vendor_size) vendor_out[0] = 0;
    if (device_out && device_size) device_out[0] = 0;
    int in_vendor = 0, found_vendor = 0;
    for (const char *line = text; line && *line; ) {
        const char *end = strchr(line, '\n');
        size_t len = end ? (size_t)(end - line) : strlen(line);
        char buf[256];
        size_t n = len < sizeof buf - 1 ? len : sizeof buf - 1;
        memcpy(buf, line, n);
        buf[n] = 0;
        line = end ? end + 1 : NULL;

        if (buf[0] == '#' || buf[0] == 0) continue;
        if (buf[0] != '\t') {                           /* vendor line */
            if (in_vendor) break;                       /* passed ours */
            if (strncmp(buf, "C ", 2) == 0) break;      /* device classes */
            if (isxdigit((unsigned char)buf[0]) &&
                (uint16_t)strtoul(buf, NULL, 16) == vendor) {
                in_vendor = found_vendor = 1;
                if (vendor_out) sysinfo_copy_clean(vendor_out, vendor_size, buf + 4);
            }
        } else if (in_vendor && buf[1] != '\t') {       /* device line */
            if ((uint16_t)strtoul(buf + 1, NULL, 16) == device) {
                const char *name = buf + 5;
                /* "GA104 [GeForce RTX 3070]": the bracket is the
                 * marketing name, which is what people recognise. */
                const char *lb = strchr(name, '[');
                const char *rb = lb ? strrchr(name, ']') : NULL;
                if (device_out) {
                    if (lb && rb && rb > lb + 1) {
                        char tmp[256];
                        size_t k = (size_t)(rb - lb - 1);
                        memcpy(tmp, lb + 1, k);
                        tmp[k] = 0;
                        sysinfo_copy_clean(device_out, device_size, tmp);
                    } else {
                        sysinfo_copy_clean(device_out, device_size, name);
                    }
                }
                return 1;
            }
        }
    }
    return found_vendor ? 0 : -1;
}

/* ---- sysfs walkers ---- */

#ifndef _WIN32

static int is_card_name(const char *name) {
    if (strncmp(name, "card", 4) != 0 || !name[4]) return 0;
    for (const char *p = name + 4; *p; p++) if (!isdigit((unsigned char)*p)) return 0;
    return 1;
}

static const char *soc_vendor(const char *prefix) {
    static const struct { const char *p, *name; } map[] = {
        { "brcm", "Broadcom" }, { "arm", "Arm" }, { "qcom", "Qualcomm" },
        { "rockchip", "Rockchip" }, { "allwinner", "Allwinner" },
        { "amlogic", "Amlogic" }, { "mediatek", "MediaTek" },
        { "nvidia", "NVIDIA" }, { "apple", "Apple" }, { "img", "Imagination" },
    };
    for (size_t i = 0; i < sizeof map / sizeof map[0]; i++)
        if (strcmp(prefix, map[i].p) == 0) return map[i].name;
    return NULL;
}

static const char *pci_ids_paths[] = {
    "/usr/share/hwdata/pci.ids", "/usr/share/misc/pci.ids", "/usr/share/pci.ids",
};

int sysinfo_linux_gpus(const char *root, sysinfo_gpu *gpus, int max) {
    char path[1024];
    pathf(path, sizeof path, "%s/sys/class/drm", root);
    DIR *dir = opendir(path);
    if (!dir) return 0;

    /* Sort card names so the order is stable (card0, card1, ...). */
    char names[32][16];
    int nnames = 0;
    struct dirent *e;
    while ((e = readdir(dir)) && nnames < 32)
        if (is_card_name(e->d_name) && strlen(e->d_name) < 16)
            strcpy(names[nnames++], e->d_name);
    closedir(dir);
    for (int i = 1; i < nnames; i++)
        for (int j = i; j > 0 && atoi(names[j] + 4) < atoi(names[j - 1] + 4); j--) {
            char t[16];
            strcpy(t, names[j]); strcpy(names[j], names[j - 1]); strcpy(names[j - 1], t);
        }

    char *pci_ids = NULL;
    int pci_ids_tried = 0;
    int n = 0;
    for (int c = 0; c < nnames && n < max; c++) {
        char dev[1024], buf[512];
        pathf(dev, sizeof dev, "%s/sys/class/drm/%s/device", root, names[c]);

        char uevent[2048] = "";
        pathf(path, sizeof path, "%s/uevent", dev);
        if (read_text(path, uevent, sizeof uevent) < 0) continue;

        sysinfo_gpu g;
        memset(&g, 0, sizeof g);
        find_field(uevent, "DRIVER", '=', g.driver, sizeof g.driver);
        /* Firmware framebuffers aren't GPUs. */
        if (strcmp(g.driver, "simple-framebuffer") == 0 ||
            strcmp(g.driver, "simpledrm") == 0 || strcmp(g.driver, "efifb") == 0)
            continue;
        find_field(uevent, "PCI_SLOT_NAME", '=', g.bus_id, sizeof g.bus_id);

        /* One device can expose several cards; list it once. */
        int dup = 0;
        for (int k = 0; k < n && g.bus_id[0]; k++)
            if (strcmp(gpus[k].bus_id, g.bus_id) == 0) dup = 1;
        if (dup) continue;

        pathf(path, sizeof path, "%s/vendor", dev);
        g.pci_vendor = (uint16_t)read_hex(path);
        pathf(path, sizeof path, "%s/device", dev);
        g.pci_device = (uint16_t)read_hex(path);

        if (g.pci_vendor) {
            if (!pci_ids && !pci_ids_tried) {
                pci_ids_tried = 1;
                for (size_t k = 0; !pci_ids && k < sizeof pci_ids_paths / sizeof *pci_ids_paths; k++) {
                    pathf(path, sizeof path, "%s%s", root, pci_ids_paths[k]);
                    pci_ids = read_all(path);
                }
            }
            if (pci_ids)
                sysinfo_pci_ids_lookup(pci_ids, g.pci_vendor, g.pci_device,
                                       NULL, 0, g.model, sizeof g.model);
            /* The NVIDIA driver knows the exact product name. */
            if (g.pci_vendor == 0x10DE && g.bus_id[0]) {
                char info[2048];
                pathf(path, sizeof path, "%s/proc/driver/nvidia/gpus/%s/information",
                         root, g.bus_id);
                if (read_text(path, info, sizeof info) >= 0)
                    find_field(info, "Model", ':', g.model, sizeof g.model);
            }
            /* amdgpu reports VRAM. */
            pathf(path, sizeof path, "%s/mem_info_vram_total", dev);
            if (read_line(path, buf, sizeof buf) == 0)
                g.vram_bytes = strtoull(buf, NULL, 10);
        } else {
            /* A SoC GPU: describe it by its devicetree "compatible". */
            pathf(path, sizeof path, "%s/of_node/compatible", dev);
            char compat[256];
            long len = read_text(path, compat, sizeof compat);
            if (len > 0) {
                sysinfo_copy_clean(g.model, sizeof g.model, compat);  /* first string */
                char prefix[32];
                const char *comma = strchr(compat, ',');
                size_t pl = comma ? (size_t)(comma - compat) : 0;
                if (pl > 0 && pl < sizeof prefix) {
                    memcpy(prefix, compat, pl);
                    prefix[pl] = 0;
                    const char *v = soc_vendor(prefix);
                    snprintf(g.vendor, sizeof g.vendor, "%s", v ? v : prefix);
                }
            }
            if (!g.model[0]) snprintf(g.model, sizeof g.model, "%s", g.driver);
        }
        gpus[n++] = g;
    }
    free(pci_ids);
    return n;
}

void sysinfo_linux_power(const char *root, sysinfo_power *power, int *percent) {
    *power = SYSINFO_POWER_UNKNOWN;
    *percent = -1;
    char dirpath[1024], path[1200];
    snprintf(dirpath, sizeof dirpath, "%s/sys/class/power_supply", root);
    DIR *dir = opendir(dirpath);
    if (!dir) return;

    int have_battery = 0, ac_online = 0, discharging = 0, pct_sum = 0, pct_n = 0;
    struct dirent *e;
    while ((e = readdir(dir))) {
        if (e->d_name[0] == '.') continue;
        char base[1100], type[32], v[64];
        pathf(base, sizeof base, "%s/%s", dirpath, e->d_name);
        pathf(path, sizeof path, "%s/type", base);
        if (read_line(path, type, sizeof type) != 0) continue;
        if (strcmp(type, "Battery") == 0) {
            /* A wireless mouse's battery says scope=Device. */
            pathf(path, sizeof path, "%s/scope", base);
            if (read_line(path, v, sizeof v) == 0 && strcmp(v, "Device") == 0) continue;
            have_battery = 1;
            pathf(path, sizeof path, "%s/status", base);
            if (read_line(path, v, sizeof v) == 0 && strcmp(v, "Discharging") == 0)
                discharging = 1;
            pathf(path, sizeof path, "%s/capacity", base);
            if (read_line(path, v, sizeof v) == 0) { pct_sum += atoi(v); pct_n++; }
        } else if (strcmp(type, "Mains") == 0 || strcmp(type, "USB") == 0) {
            pathf(path, sizeof path, "%s/online", base);
            if (read_line(path, v, sizeof v) == 0 && atoi(v) == 1) ac_online = 1;
        }
    }
    closedir(dir);

    if (pct_n) *percent = pct_sum / pct_n;
    if (ac_online) *power = SYSINFO_POWER_AC;
    else if (have_battery) *power = discharging ? SYSINFO_POWER_BATTERY : SYSINFO_POWER_AC;
}

#endif /* !_WIN32 */

/* ---- platform entry points ---- */

#ifdef __linux__

void sysinfo_platform_query(sysinfo *out) {
    snprintf(out->os_name, sizeof out->os_name, "Linux");

    char *text = read_all("/etc/os-release");
    if (!text) text = read_all("/usr/lib/os-release");
    if (text) { sysinfo_parse_os_release(text, out->os_version, sizeof out->os_version); free(text); }

    struct utsname u;
    if (uname(&u) == 0) {
        sysinfo_copy_clean(out->kernel, sizeof out->kernel, u.release);
        const char *arch = u.machine;
        if (strcmp(arch, "aarch64") == 0) arch = "arm64";
        sysinfo_copy_clean(out->arch, sizeof out->arch, arch);
    }
    if (gethostname(out->hostname, sizeof out->hostname) != 0) out->hostname[0] = 0;
    out->hostname[sizeof out->hostname - 1] = 0;

    text = read_all("/proc/cpuinfo");
    if (text) {
        sysinfo_parse_cpuinfo(text, out->cpu_model, sizeof out->cpu_model, &out->cpu_physical);
        free(text);
    }
    if (!out->cpu_model[0]) {
        char m[256];
        if (read_text("/sys/firmware/devicetree/base/model", m, sizeof m) > 0)
            sysinfo_copy_clean(out->cpu_model, sizeof out->cpu_model, m);
    }
    out->cpu_logical = sysinfo_platform_cpu_logical();

    text = read_all("/proc/meminfo");
    if (text) { sysinfo_parse_meminfo(text, &out->ram_total, &out->ram_available); free(text); }

    sysinfo_linux_power("", &out->power, &out->battery_percent);
    out->ngpus = sysinfo_linux_gpus("", out->gpus, SYSINFO_GPUS_MAX);
}

int sysinfo_platform_cpu_logical(void) {
    long n = sysconf(_SC_NPROCESSORS_ONLN);
    return n > 0 ? (int)n : 1;
}

int sysinfo_platform_machine_id(char *buf, size_t size) {
    if (read_line("/etc/machine-id", buf, size) == 0 && buf[0]) return 0;
    if (read_line("/var/lib/dbus/machine-id", buf, size) == 0 && buf[0]) return 0;
    return -1;
}

#endif /* __linux__ */
