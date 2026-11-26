#ifndef SYSINFO_INTERNAL_H
#define SYSINFO_INTERNAL_H

/* Shared between the platform files and the tests; not public API. */

#include <stddef.h>
#include <stdint.h>

#include "sysinfo.h"

/* ---- SHA-256 / HMAC (sysinfo_sha256.c) ---- */

void sysinfo_sha256(const void *data, size_t len, uint8_t out[32]);
void sysinfo_hmac_sha256(const void *key, size_t key_len,
                         const void *msg, size_t msg_len, uint8_t out[32]);

/* ---- common helpers (sysinfo.c) ---- */

/* Copy with truncation, always NUL-terminated; trims surrounding
 * whitespace and collapses runs of spaces. */
void sysinfo_copy_clean(char *dst, size_t size, const char *src);

/* Vendor name for a PCI vendor ID ("NVIDIA", "AMD", "Intel", ...), or
 * NULL if not a common GPU vendor. */
const char *sysinfo_pci_vendor_name(uint16_t vendor);

/* Fill kind (and kind_guessed) from what is known about the GPU, when
 * the platform didn't report it. */
void sysinfo_classify_gpu(sysinfo_gpu *g);

/* Platform entry points (exactly one is real per build). */
void sysinfo_platform_query(sysinfo *out);
int  sysinfo_platform_cpu_logical(void);
int  sysinfo_platform_machine_id(char *buf, size_t size);   /* raw OS ID */

/* ---- Linux parsers, exposed for tests with fixture text/dirs ---- */

/* "model name" (x86) or "Model"/"Hardware" (ARM) from /proc/cpuinfo,
 * and physical cores counted from unique (physical id, core id) pairs
 * (0 if the file doesn't say). */
void sysinfo_parse_cpuinfo(const char *text, char *model, size_t model_size,
                           int *physical);
/* MemTotal / MemAvailable in bytes (0 if missing). */
void sysinfo_parse_meminfo(const char *text, uint64_t *total, uint64_t *available);
/* PRETTY_NAME from os-release, unquoted. Returns 0 if found. */
int  sysinfo_parse_os_release(const char *text, char *out, size_t size);
/* Look up names in pci.ids text. Either output may be NULL. Returns 1 if
 * the device was found, 0 if only the vendor was, -1 if neither. */
int  sysinfo_pci_ids_lookup(const char *text, uint16_t vendor, uint16_t device,
                            char *vendor_out, size_t vendor_size,
                            char *device_out, size_t device_size);
/* Walk <root>/sys/class/drm and <root>/sys/class/power_supply ("" in
 * production, a fixture tree in tests). */
int  sysinfo_linux_gpus(const char *root, sysinfo_gpu *gpus, int max);
void sysinfo_linux_power(const char *root, sysinfo_power *power, int *percent);

#endif /* SYSINFO_INTERNAL_H */
