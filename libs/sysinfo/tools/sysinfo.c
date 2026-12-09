/* sysinfo: print what libs/sysinfo sees on this machine. */
#include <stdio.h>
#include <string.h>

#include "sysinfo.h"

int main(void) {
    sysinfo s;
    sysinfo_query(&s);
    char a[32], b[32];

    printf("os        %s %s (kernel %s, %s)\n", s.os_name, s.os_version, s.kernel, s.arch);
    printf("host      %s\n", s.hostname);
    printf("cpu       %s, %d cores / %d threads\n",
           s.cpu_model[0] ? s.cpu_model : "(unknown)", s.cpu_physical, s.cpu_logical);
    printf("ram       %s total, %s available\n",
           sysinfo_format_bytes(s.ram_total, a, sizeof a),
           sysinfo_format_bytes(s.ram_available, b, sizeof b));
    if (s.power == SYSINFO_POWER_BATTERY)
        printf("power     on battery, %d%%\n", s.battery_percent);
    else if (s.battery_percent >= 0)
        printf("power     on AC, battery %d%%\n", s.battery_percent);
    else
        printf("power     %s\n", s.power == SYSINFO_POWER_AC ? "on AC" : "unknown (no battery)");

    if (s.ngpus == 0) printf("gpu       (none found)\n");
    for (int i = 0; i < s.ngpus; i++) {
        const sysinfo_gpu *g = &s.gpus[i];
        /* Skip the vendor when the model already starts with it. */
        size_t vl = strlen(g->vendor);
        int dup = vl && strncmp(g->model, g->vendor, vl) == 0;
        printf("gpu %d     %s%s%s, %s%s", i, dup ? "" : (g->vendor[0] ? g->vendor : "?"),
               dup ? "" : " ", g->model[0] ? g->model : "(unknown model)",
               sysinfo_gpu_kind_name(g->kind), g->kind_guessed ? " (guessed)" : "");
        if (g->vram_bytes) printf(", %s VRAM", sysinfo_format_bytes(g->vram_bytes, a, sizeof a));
        printf("\n");
        if (g->pci_vendor) printf("          pci %04x:%04x", g->pci_vendor, g->pci_device);
        else printf("          not pci");
        if (g->bus_id[0]) printf(" at %s", g->bus_id);
        if (g->driver[0]) printf(", driver %s", g->driver);
        printf("\n");
    }

    char id[33];
    if (sysinfo_machine_id("sysinfo", id) == 0) printf("machine   %s (for app \"sysinfo\")\n", id);
    else printf("machine   (no OS machine ID)\n");
    return 0;
}
