#ifndef SYSINFO_H
#define SYSINFO_H

#include <stddef.h>
#include <stdint.h>

/*
 * What this machine is: OS, CPU, memory, power and GPUs.
 *
 * Linux reads /proc and /sys; macOS uses sysctl and IOKit; Windows uses
 * the registry, Win32 calls and DXGI (loaded at run time, so linking
 * needs nothing extra). Anything a platform can't tell is left empty or
 * zero rather than guessed, except where a field says it is a guess.
 *
 * The GPU list is an *inventory*: every display adapter the OS knows
 * about, whether or not a particular API can use it. On a laptop with
 * two GPUs, for instance, OpenGL normally runs on the integrated one
 * unless asked otherwise (DRI_PRIME=1 on Linux).
 *
 * sysinfo_query is not cheap (it walks devices and may parse the PCI ID
 * database): call it once at startup, not every frame.
 */

#define SYSINFO_GPUS_MAX 8

typedef enum {
    SYSINFO_GPU_UNKNOWN,
    SYSINFO_GPU_INTEGRATED,   /* shares system memory */
    SYSINFO_GPU_DISCRETE,     /* its own VRAM */
    SYSINFO_GPU_VIRTUAL,      /* VM or software adapter */
} sysinfo_gpu_kind;

typedef struct {
    char     vendor[32];      /* "NVIDIA", "AMD", "Intel", "Apple", ... */
    char     model[128];      /* marketing name when known */
    sysinfo_gpu_kind kind;
    int      kind_guessed;    /* kind inferred from vendor/VRAM, not reported */
    uint64_t vram_bytes;      /* dedicated memory; 0 if unknown or shared */
    char     driver[64];      /* driver name and/or version when known */
    uint16_t pci_vendor;      /* 0 for non-PCI GPUs (SoCs, Apple Silicon) */
    uint16_t pci_device;
    char     bus_id[32];      /* "0000:01:00.0" on Linux, else empty */
} sysinfo_gpu;

typedef enum {
    SYSINFO_POWER_UNKNOWN,    /* or a desktop with no battery */
    SYSINFO_POWER_AC,
    SYSINFO_POWER_BATTERY,
} sysinfo_power;

typedef struct {
    char     os_name[32];     /* "Linux", "macOS", "Windows" */
    char     os_version[96];  /* "Debian GNU/Linux 12 (bookworm)", "14.4.1", ... */
    char     kernel[64];      /* kernel release / build */
    char     arch[16];        /* "x86_64", "arm64", ... */
    char     hostname[64];

    char     cpu_model[128];
    int      cpu_physical;    /* cores */
    int      cpu_logical;     /* hardware threads */

    uint64_t ram_total;       /* bytes */
    uint64_t ram_available;   /* bytes the OS could hand out now */

    sysinfo_power power;
    int      battery_percent; /* -1 if no battery */

    sysinfo_gpu gpus[SYSINFO_GPUS_MAX];
    int      ngpus;
} sysinfo;

/* Fill *out. Returns 0; fields the platform can't provide stay empty. */
int sysinfo_query(sysinfo *out);

/* Cheap: logical CPU count, at least 1. */
int sysinfo_cpu_logical(void);

/* A stable ID for this machine, derived from the OS's own machine ID
 * (/etc/machine-id, IOPlatformUUID, MachineGuid) by HMAC-SHA-256 keyed
 * with `app`. Different apps get unrelated IDs and the OS ID itself
 * never leaves the machine. Writes 32 hex characters plus NUL into
 * out[33]. Returns 0, or -1 if the OS has no machine ID to read. */
int sysinfo_machine_id(const char *app, char out[33]);

const char *sysinfo_gpu_kind_name(sysinfo_gpu_kind k);
const char *sysinfo_power_name(sysinfo_power p);

/* Format bytes as "15.6 GiB" / "512 MiB". Returns buf. */
char *sysinfo_format_bytes(uint64_t bytes, char *buf, size_t size);

#endif /* SYSINFO_H */
