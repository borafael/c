#include <check.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "sysinfo.h"
#include "sysinfo_internal.h"

#ifndef _WIN32
#  include <sys/stat.h>
#  include <unistd.h>
#endif

static void hex(const uint8_t *b, size_t n, char *out) {
    static const char h[] = "0123456789abcdef";
    for (size_t i = 0; i < n; i++) { out[2 * i] = h[b[i] >> 4]; out[2 * i + 1] = h[b[i] & 15]; }
    out[2 * n] = 0;
}

/* ---- hashing ---- */

START_TEST(test_sha256_vectors)
{
    uint8_t d[32];
    char s[65];
    sysinfo_sha256("", 0, d);
    hex(d, 32, s);
    ck_assert_str_eq(s, "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855");
    sysinfo_sha256("abc", 3, d);
    hex(d, 32, s);
    ck_assert_str_eq(s, "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
    const char *two = "abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq";
    sysinfo_sha256(two, strlen(two), d);
    hex(d, 32, s);
    ck_assert_str_eq(s, "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1");

    /* One million 'a's: many blocks, crossing the length encoding. */
    char *a = malloc(1000000);
    memset(a, 'a', 1000000);
    sysinfo_sha256(a, 1000000, d);
    free(a);
    hex(d, 32, s);
    ck_assert_str_eq(s, "cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0");
}
END_TEST

START_TEST(test_hmac_rfc4231)
{
    uint8_t mac[32];
    char s[65];

    uint8_t key1[20];
    memset(key1, 0x0b, sizeof key1);
    sysinfo_hmac_sha256(key1, sizeof key1, "Hi There", 8, mac);
    hex(mac, 32, s);
    ck_assert_str_eq(s, "b0344c61d8db38535ca8afceaf0bf12b881dc200c9833da726e9376c2e32cff7");

    const char *msg2 = "what do ya want for nothing?";
    sysinfo_hmac_sha256("Jefe", 4, msg2, strlen(msg2), mac);
    hex(mac, 32, s);
    ck_assert_str_eq(s, "5bdcc146bf60754e6a042426089575c75a003f089d2739839dec58b964ec3843");

    uint8_t key6[131];                                     /* longer than a block */
    memset(key6, 0xaa, sizeof key6);
    const char *msg6 = "Test Using Larger Than Block-Size Key - Hash Key First";
    sysinfo_hmac_sha256(key6, sizeof key6, msg6, strlen(msg6), mac);
    hex(mac, 32, s);
    ck_assert_str_eq(s, "60e431591ee0b67f0d8a26aacbf5b77f8e0bc6213728c5140546040f0ee37f54");
}
END_TEST

/* ---- helpers ---- */

START_TEST(test_copy_clean)
{
    char b[16];
    sysinfo_copy_clean(b, sizeof b, "  Intel(R)   Core(TM)\ti7 \n");
    ck_assert_str_eq(b, "Intel(R) Core(T");                /* truncated to 15 */
    sysinfo_copy_clean(b, sizeof b, "   ");
    ck_assert_str_eq(b, "");
    sysinfo_copy_clean(b, 4, "ab cd");
    ck_assert_str_eq(b, "ab");                             /* no dangling space */
}
END_TEST

START_TEST(test_format_bytes)
{
    char b[32];
    ck_assert_str_eq(sysinfo_format_bytes(16ull << 30, b, sizeof b), "16.0 GiB");
    ck_assert_str_eq(sysinfo_format_bytes(512ull << 20, b, sizeof b), "512 MiB");
    ck_assert_str_eq(sysinfo_format_bytes(100, b, sizeof b), "100 B");
}
END_TEST

START_TEST(test_classify)
{
    struct { uint16_t v, d; uint64_t vram; sysinfo_gpu_kind want; int guessed; } cases[] = {
        { 0x10DE, 0x2484, 8ull << 30,   SYSINFO_GPU_DISCRETE,   1 },  /* RTX 3070 */
        { 0x8086, 0x3E9B, 0,            SYSINFO_GPU_INTEGRATED, 1 },  /* UHD 630 */
        { 0x8086, 0x56A0, 16ull << 30,  SYSINFO_GPU_DISCRETE,   1 },  /* Arc A770 */
        { 0x1002, 0x73BF, 16ull << 30,  SYSINFO_GPU_DISCRETE,   1 },  /* RX 6800 */
        { 0x1002, 0x1638, 512ull << 20, SYSINFO_GPU_INTEGRATED, 1 },  /* Ryzen APU */
        { 0x1AF4, 0x1050, 0,            SYSINFO_GPU_VIRTUAL,    1 },  /* virtio-gpu */
        { 0x0000, 0x0000, 0,            SYSINFO_GPU_INTEGRATED, 1 },  /* SoC */
        { 0x1A03, 0x2000, 0,            SYSINFO_GPU_UNKNOWN,    0 },  /* ASPEED BMC */
    };
    for (size_t i = 0; i < sizeof cases / sizeof cases[0]; i++) {
        sysinfo_gpu g;
        memset(&g, 0, sizeof g);
        g.pci_vendor = cases[i].v;
        g.pci_device = cases[i].d;
        g.vram_bytes = cases[i].vram;
        sysinfo_classify_gpu(&g);
        ck_assert_msg(g.kind == cases[i].want, "case %zu: kind %d", i, (int)g.kind);
        ck_assert_int_eq(g.kind_guessed, cases[i].guessed);
    }
    /* A kind the platform reported is left alone. */
    sysinfo_gpu g;
    memset(&g, 0, sizeof g);
    g.pci_vendor = 0x10DE;
    g.kind = SYSINFO_GPU_INTEGRATED;
    sysinfo_classify_gpu(&g);
    ck_assert_int_eq(g.kind, SYSINFO_GPU_INTEGRATED);
    ck_assert_int_eq(g.kind_guessed, 0);
}
END_TEST

/* ---- Linux text parsers (pure, run everywhere) ---- */

START_TEST(test_parse_cpuinfo_x86)
{
    /* 2 cores x 2 threads, plus a processor block with no trailing
     * newline at the end of the file. */
    const char *text =
        "processor\t: 0\nmodel name\t: Intel(R) Core(TM) i5-7200U CPU @ 2.50GHz\nphysical id\t: 0\ncore id\t\t: 0\n\n"
        "processor\t: 1\nmodel name\t: Intel(R) Core(TM) i5-7200U CPU @ 2.50GHz\nphysical id\t: 0\ncore id\t\t: 1\n\n"
        "processor\t: 2\nmodel name\t: Intel(R) Core(TM) i5-7200U CPU @ 2.50GHz\nphysical id\t: 0\ncore id\t\t: 0\n\n"
        "processor\t: 3\nmodel name\t: Intel(R) Core(TM) i5-7200U CPU @ 2.50GHz\nphysical id\t: 0\ncore id\t\t: 1";
    char model[128];
    int phys = -1;
    sysinfo_parse_cpuinfo(text, model, sizeof model, &phys);
    ck_assert_str_eq(model, "Intel(R) Core(TM) i5-7200U CPU @ 2.50GHz");
    ck_assert_int_eq(phys, 2);

    /* Two sockets with the same core ids are different cores. */
    const char *dual =
        "physical id\t: 0\ncore id\t: 0\n\nphysical id\t: 1\ncore id\t: 0\n\n";
    sysinfo_parse_cpuinfo(dual, model, sizeof model, &phys);
    ck_assert_int_eq(phys, 2);
    ck_assert_str_eq(model, "");
}
END_TEST

START_TEST(test_parse_cpuinfo_arm)
{
    const char *pi =
        "processor\t: 0\nBogoMIPS\t: 108.00\nCPU part\t: 0xd08\n\n"
        "processor\t: 1\nBogoMIPS\t: 108.00\n\n"
        "Hardware\t: BCM2835\nRevision\t: c03114\nModel\t\t: Raspberry Pi 4 Model B Rev 1.4\n";
    char model[128];
    int phys = -1;
    sysinfo_parse_cpuinfo(pi, model, sizeof model, &phys);
    ck_assert_str_eq(model, "BCM2835");
    ck_assert_int_eq(phys, 0);                             /* unknown: caller falls back */

    sysinfo_parse_cpuinfo("Model\t: Raspberry Pi 5\n", model, sizeof model, &phys);
    ck_assert_str_eq(model, "Raspberry Pi 5");
}
END_TEST

START_TEST(test_parse_meminfo)
{
    uint64_t total, avail;
    sysinfo_parse_meminfo("MemTotal:       16303088 kB\nMemFree:  1 kB\nMemAvailable:    9123456 kB\n",
                          &total, &avail);
    ck_assert_uint_eq(total, 16303088ull * 1024);
    ck_assert_uint_eq(avail, 9123456ull * 1024);
    sysinfo_parse_meminfo("garbage\n", &total, &avail);
    ck_assert_uint_eq(total, 0);
}
END_TEST

START_TEST(test_parse_os_release)
{
    char v[96];
    ck_assert_int_eq(sysinfo_parse_os_release(
        "NAME=\"Debian GNU/Linux\"\nPRETTY_NAME=\"Debian GNU/Linux 12 (bookworm)\"\nID=debian\n",
        v, sizeof v), 0);
    ck_assert_str_eq(v, "Debian GNU/Linux 12 (bookworm)");
    ck_assert_int_eq(sysinfo_parse_os_release("NAME=Alpine\n", v, sizeof v), 0);
    ck_assert_str_eq(v, "Alpine");
    ck_assert_int_eq(sysinfo_parse_os_release("ID=x\n", v, sizeof v), -1);
}
END_TEST

static const char *PCI_IDS =
    "# comment\n"
    "1002  Advanced Micro Devices, Inc. [AMD/ATI]\n"
    "\t73bf  Navi 21 [Radeon RX 6800/6800 XT / 6900 XT]\n"
    "\t\t1002 0e3a  Radeon RX 6900 XT\n"
    "8086  Intel Corporation\n"
    "\t3e9b  CoffeeLake-H GT2 [UHD Graphics 630]\n"
    "\t9a49  TigerLake-LP GT2 Iris Xe Graphics\n"
    "10de  NVIDIA Corporation\n"
    "\t1c8d  GP107M [GeForce GTX 1050 Mobile]\n"
    "C 03  Display controller\n"
    "\t00  VGA compatible controller\n";

START_TEST(test_pci_ids_lookup)
{
    char v[64], d[128];
    ck_assert_int_eq(sysinfo_pci_ids_lookup(PCI_IDS, 0x8086, 0x3e9b, v, sizeof v, d, sizeof d), 1);
    ck_assert_str_eq(v, "Intel Corporation");
    ck_assert_str_eq(d, "UHD Graphics 630");               /* bracket = product name */
    ck_assert_int_eq(sysinfo_pci_ids_lookup(PCI_IDS, 0x8086, 0x9a49, v, sizeof v, d, sizeof d), 1);
    ck_assert_str_eq(d, "TigerLake-LP GT2 Iris Xe Graphics");
    ck_assert_int_eq(sysinfo_pci_ids_lookup(PCI_IDS, 0x1002, 0x73bf, NULL, 0, d, sizeof d), 1);
    ck_assert_str_eq(d, "Radeon RX 6800/6800 XT / 6900 XT");
    /* Subsystem lines aren't devices; class section isn't vendors. */
    ck_assert_int_eq(sysinfo_pci_ids_lookup(PCI_IDS, 0x1002, 0x0e3a, v, sizeof v, d, sizeof d), 0);
    ck_assert_int_eq(sysinfo_pci_ids_lookup(PCI_IDS, 0x0003, 0x0000, v, sizeof v, d, sizeof d), -1);
    ck_assert_str_eq(d, "");
}
END_TEST

/* ---- Linux sysfs walkers on fixture trees (POSIX only) ---- */

#ifndef _WIN32

static char fixture_root[256];

static void put(const char *rel, const char *content, size_t len) {
    char path[512];
    snprintf(path, sizeof path, "%s/%s", fixture_root, rel);
    /* mkdir -p the parent */
    for (char *p = path + strlen(fixture_root) + 1; *p; p++) {
        if (*p == '/') { *p = 0; mkdir(path, 0755); *p = '/'; }
    }
    FILE *f = fopen(path, "wb");
    ck_assert_ptr_nonnull(f);
    fwrite(content, 1, len, f);
    fclose(f);
}
#define PUT(rel, text) put(rel, text, strlen(text))

static void make_root(void) {
    const char *tmp = getenv("TMPDIR");
    if (!tmp || !tmp[0]) tmp = "/tmp";
    snprintf(fixture_root, sizeof fixture_root, "%s/check_sysinfo_XXXXXX", tmp);
    ck_assert_ptr_nonnull(mkdtemp(fixture_root));
}

static void remove_root(void) {
    char cmd[300];
    snprintf(cmd, sizeof cmd, "rm -rf '%s'", fixture_root);
    ck_assert_int_eq(system(cmd), 0);
}

START_TEST(test_linux_gpus_optimus_laptop)
{
    /* Intel iGPU + NVIDIA dGPU (proprietary driver), plus things that
     * must not be listed: a connector, a render node, a firmware
     * framebuffer, and the same PCI device exposed twice. */
    make_root();
    PUT("usr/share/misc/pci.ids", PCI_IDS);
    PUT("sys/class/drm/card0/device/uevent", "DRIVER=i915\nPCI_SLOT_NAME=0000:00:02.0\n");
    PUT("sys/class/drm/card0/device/vendor", "0x8086\n");
    PUT("sys/class/drm/card0/device/device", "0x3e9b\n");
    PUT("sys/class/drm/card0-eDP-1/status", "connected\n");
    PUT("sys/class/drm/renderD128/dev", "226:128\n");
    PUT("sys/class/drm/card1/device/uevent", "DRIVER=nvidia\nPCI_SLOT_NAME=0000:01:00.0\n");
    PUT("sys/class/drm/card1/device/vendor", "0x10de\n");
    PUT("sys/class/drm/card1/device/device", "0x1c8d\n");
    PUT("proc/driver/nvidia/gpus/0000:01:00.0/information",
        "Model: \t\t NVIDIA GeForce GTX 1050 with Max-Q Design\nIRQ:  130\n");
    PUT("sys/class/drm/card2/device/uevent", "DRIVER=simple-framebuffer\n");
    PUT("sys/class/drm/card10/device/uevent", "DRIVER=i915\nPCI_SLOT_NAME=0000:00:02.0\n");

    sysinfo_gpu g[SYSINFO_GPUS_MAX];
    int n = sysinfo_linux_gpus(fixture_root, g, SYSINFO_GPUS_MAX);
    ck_assert_int_eq(n, 2);
    ck_assert_uint_eq(g[0].pci_vendor, 0x8086);
    ck_assert_str_eq(g[0].model, "UHD Graphics 630");
    ck_assert_str_eq(g[0].driver, "i915");
    ck_assert_str_eq(g[0].bus_id, "0000:00:02.0");
    ck_assert_uint_eq(g[1].pci_vendor, 0x10de);
    ck_assert_str_eq(g[1].model, "NVIDIA GeForce GTX 1050 with Max-Q Design");
    ck_assert_str_eq(g[1].driver, "nvidia");

    sysinfo_classify_gpu(&g[0]);
    sysinfo_classify_gpu(&g[1]);
    ck_assert_int_eq(g[0].kind, SYSINFO_GPU_INTEGRATED);
    ck_assert_int_eq(g[1].kind, SYSINFO_GPU_DISCRETE);

    /* The limit is respected. */
    ck_assert_int_eq(sysinfo_linux_gpus(fixture_root, g, 1), 1);
    remove_root();
}
END_TEST

START_TEST(test_linux_gpus_amd_and_soc)
{
    make_root();
    PUT("usr/share/hwdata/pci.ids", PCI_IDS);              /* the Fedora path */
    PUT("sys/class/drm/card0/device/uevent", "DRIVER=amdgpu\nPCI_SLOT_NAME=0000:03:00.0\n");
    PUT("sys/class/drm/card0/device/vendor", "0x1002\n");
    PUT("sys/class/drm/card0/device/device", "0x73bf\n");
    PUT("sys/class/drm/card0/device/mem_info_vram_total", "17163091968\n");
    /* Raspberry Pi 4 render GPU: not PCI, described by devicetree. */
    put("sys/class/drm/card1/device/of_node/compatible", "brcm,2711-v3d\0brcm,v3d\0", 24);
    PUT("sys/class/drm/card1/device/uevent", "DRIVER=v3d\nOF_NAME=v3d\n");

    sysinfo_gpu g[SYSINFO_GPUS_MAX];
    int n = sysinfo_linux_gpus(fixture_root, g, SYSINFO_GPUS_MAX);
    ck_assert_int_eq(n, 2);
    ck_assert_str_eq(g[0].model, "Radeon RX 6800/6800 XT / 6900 XT");
    ck_assert_uint_eq(g[0].vram_bytes, 17163091968ull);
    sysinfo_classify_gpu(&g[0]);
    ck_assert_int_eq(g[0].kind, SYSINFO_GPU_DISCRETE);

    ck_assert_uint_eq(g[1].pci_vendor, 0);
    ck_assert_str_eq(g[1].vendor, "Broadcom");
    ck_assert_str_eq(g[1].model, "brcm,2711-v3d");
    ck_assert_str_eq(g[1].driver, "v3d");
    sysinfo_classify_gpu(&g[1]);
    ck_assert_int_eq(g[1].kind, SYSINFO_GPU_INTEGRATED);
    remove_root();
}
END_TEST

START_TEST(test_linux_gpus_none)
{
    make_root();                                           /* e.g. a container */
    sysinfo_gpu g[SYSINFO_GPUS_MAX];
    ck_assert_int_eq(sysinfo_linux_gpus(fixture_root, g, SYSINFO_GPUS_MAX), 0);
    remove_root();
}
END_TEST

START_TEST(test_linux_power)
{
    sysinfo_power p;
    int pct;

    /* Laptop unplugged; a wireless mouse battery is ignored. */
    make_root();
    PUT("sys/class/power_supply/BAT0/type", "Battery\n");
    PUT("sys/class/power_supply/BAT0/status", "Discharging\n");
    PUT("sys/class/power_supply/BAT0/capacity", "57\n");
    PUT("sys/class/power_supply/AC/type", "Mains\n");
    PUT("sys/class/power_supply/AC/online", "0\n");
    PUT("sys/class/power_supply/hidpp_battery_0/type", "Battery\n");
    PUT("sys/class/power_supply/hidpp_battery_0/scope", "Device\n");
    PUT("sys/class/power_supply/hidpp_battery_0/capacity", "5\n");
    PUT("sys/class/power_supply/hidpp_battery_0/status", "Discharging\n");
    sysinfo_linux_power(fixture_root, &p, &pct);
    ck_assert_int_eq(p, SYSINFO_POWER_BATTERY);
    ck_assert_int_eq(pct, 57);

    /* Plugged in. */
    PUT("sys/class/power_supply/AC/online", "1\n");
    PUT("sys/class/power_supply/BAT0/status", "Charging\n");
    sysinfo_linux_power(fixture_root, &p, &pct);
    ck_assert_int_eq(p, SYSINFO_POWER_AC);
    remove_root();

    /* Desktop: nothing at all. */
    make_root();
    sysinfo_linux_power(fixture_root, &p, &pct);
    ck_assert_int_eq(p, SYSINFO_POWER_UNKNOWN);
    ck_assert_int_eq(pct, -1);
    remove_root();
}
END_TEST

#endif /* !_WIN32 */

/* ---- the real machine ---- */

START_TEST(test_query_sane)
{
    sysinfo s;
    ck_assert_int_eq(sysinfo_query(&s), 0);
    ck_assert(s.os_name[0]);
    ck_assert(s.arch[0]);
    ck_assert_int_ge(s.cpu_logical, 1);
    ck_assert_int_ge(s.cpu_physical, 1);
    ck_assert_int_le(s.cpu_physical, s.cpu_logical);
    ck_assert_int_eq(s.cpu_logical, sysinfo_cpu_logical());
    ck_assert_uint_gt(s.ram_total, 64ull << 20);
    ck_assert_uint_le(s.ram_available, s.ram_total);
    ck_assert_int_ge(s.ngpus, 0);
    ck_assert_int_le(s.ngpus, SYSINFO_GPUS_MAX);
    ck_assert(s.battery_percent >= -1 && s.battery_percent <= 100);
}
END_TEST

START_TEST(test_machine_id)
{
    char a[33], a2[33], b[33];
    if (sysinfo_machine_id("rtworker", a) != 0) {
        /* Containers often have no /etc/machine-id: allowed, but then
         * the output must be empty. */
        ck_assert_str_eq(a, "");
        return;
    }
    ck_assert_uint_eq(strlen(a), 32);
    for (int i = 0; i < 32; i++) ck_assert(strchr("0123456789abcdef", a[i]));
    ck_assert_int_eq(sysinfo_machine_id("rtworker", a2), 0);
    ck_assert_str_eq(a, a2);                               /* stable */
    ck_assert_int_eq(sysinfo_machine_id("rtscan", b), 0);
    ck_assert_str_ne(a, b);                                /* per app */
}
END_TEST

static Suite *sysinfo_suite(void) {
    Suite *s = suite_create("sysinfo");
    TCase *pure = tcase_create("pure");
    tcase_add_test(pure, test_sha256_vectors);
    tcase_add_test(pure, test_hmac_rfc4231);
    tcase_add_test(pure, test_copy_clean);
    tcase_add_test(pure, test_format_bytes);
    tcase_add_test(pure, test_classify);
    tcase_add_test(pure, test_parse_cpuinfo_x86);
    tcase_add_test(pure, test_parse_cpuinfo_arm);
    tcase_add_test(pure, test_parse_meminfo);
    tcase_add_test(pure, test_parse_os_release);
    tcase_add_test(pure, test_pci_ids_lookup);
    suite_add_tcase(s, pure);
#ifndef _WIN32
    TCase *fx = tcase_create("fixtures");
    tcase_add_test(fx, test_linux_gpus_optimus_laptop);
    tcase_add_test(fx, test_linux_gpus_amd_and_soc);
    tcase_add_test(fx, test_linux_gpus_none);
    tcase_add_test(fx, test_linux_power);
    suite_add_tcase(s, fx);
#endif
    TCase *real = tcase_create("this machine");
    tcase_add_test(real, test_query_sane);
    tcase_add_test(real, test_machine_id);
    suite_add_tcase(s, real);
    return s;
}

int main(void) {
    SRunner *sr = srunner_create(sysinfo_suite());
    srunner_run_all(sr, CK_NORMAL);
    int failed = srunner_ntests_failed(sr);
    srunner_free(sr);
    return failed == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
}
