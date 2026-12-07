/* doctor.c — what this computer has for each engine, and what's missing (lordos-bridge doctor). Reads only: files,
 * /proc and /sys; never runs a program, never loads a module. */
#include "doctor.h"
#include "detect.h"

#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/utsname.h>
#include <unistd.h>

static int exe(const char *name, char *where, size_t n) {
    const char *dirs[] = { "/usr/bin", "/usr/local/bin", "/usr/games", "/bin", NULL };
    for (int i = 0; dirs[i]; i++) {
        snprintf(where, n, "%s/%s", dirs[i], name);
        if (!access(where, X_OK)) return 1;
    }
    char home[512];
    const char *h = getenv("HOME");
    if (h) { snprintf(home, sizeof home, "%s/.local/bin/%s", h, name); if (!access(home, X_OK)) { snprintf(where, n, "%s", home); return 1; } }
    where[0] = 0;
    return 0;
}

static int has_text(const char *path, const char *needle) {
    FILE *f = fopen(path, "re");
    if (!f) return 0;
    char line[512];
    int hit = 0;
    while (!hit && fgets(line, sizeof line, f)) hit = strstr(line, needle) != NULL;
    fclose(f);
    return hit;
}

static int module_file(const char *name) {
    struct utsname u;
    if (uname(&u)) return 0;
    char p[512];
    snprintf(p, sizeof p, "/lib/modules/%s/kernel/drivers/android/%s.ko.xz", u.release, name);
    if (!access(p, R_OK)) return 1;
    snprintf(p, sizeof p, "/lib/modules/%s/kernel/drivers/android/%s.ko", u.release, name);
    return !access(p, R_OK);
}

static int vulkan_icds(char *list, size_t n) {
    DIR *d = opendir("/usr/share/vulkan/icd.d");
    list[0] = 0;
    if (!d) return 0;
    int k = 0;
    for (struct dirent *e; (e = readdir(d));) {
        if (e->d_name[0] == '.') continue;
        size_t l = strlen(list);
        if (l + strlen(e->d_name) + 3 < n) snprintf(list + l, n - l, "%s%s", k ? ", " : "", e->d_name);
        k++;
    }
    closedir(d);
    return k;
}

static void line(LbCheck *c, int *n, int max, const char *area, int ok, const char *fmt, const char *arg) {
    if (*n >= max) return;
    LbCheck *x = &c[(*n)++];
    snprintf(x->area, sizeof x->area, "%s", area);
    x->ok = ok;
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wformat-nonliteral"   /* fmt: one of this file's own literals */
    snprintf(x->text, sizeof x->text, fmt, arg ? arg : "");
#pragma GCC diagnostic pop
}

int lb_doctor(LbCheck *c, int max) {
    int n = 0;
    char w[600], icds[400];
    struct utsname u;
    uname(&u);
    line(c, &n, max, "system", 1, "kernel %s", u.release);
    line(c, &n, max, "system", 1, "CPU %s", lb_arch_name(lb_host_arch()));
    line(c, &n, max, "system", getenv("LORDOS_SESSIOND") != NULL, "%s", getenv("LORDOS_SESSIOND") ? "inside a LordOS session" : "not inside a LordOS session");
    { int ok_ = exe("Xwayland", w, sizeof w); line(c, &n, max, "graphics", ok_, "Xwayland %s", ok_ ? w : "missing (Windows programs need it)"); }
    int vk = vulkan_icds(icds, sizeof icds);
    line(c, &n, max, "graphics", vk > 0, "Vulkan drivers: %s", vk ? icds : "none (games and DXVK need one)");
    line(c, &n, max, "graphics", has_text("/var/lib/dpkg/arch", "i386"), "%s", has_text("/var/lib/dpkg/arch", "i386") ? "32-bit libraries enabled (i386)" : "no 32-bit libraries (old Windows programs, Steam)");
    { int ok_ = exe("wine", w, sizeof w); line(c, &n, max, "wine", ok_, "wine %s", ok_ ? w : "not installed (system); versions can be added per user"); }
    { int ok_ = exe("winetricks", w, sizeof w); line(c, &n, max, "wine", ok_, "winetricks %s", ok_ ? w : "not installed (optional)"); }
    { int ok_ = exe("steam", w, sizeof w); line(c, &n, max, "proton", ok_, "Steam %s", ok_ ? w : "not installed"); }
    { int ok_ = exe("umu-run", w, sizeof w); line(c, &n, max, "proton", ok_, "umu-run %s", ok_ ? w : "not installed (Proton outside Steam)"); }
    int binder_mod = module_file("binder_linux"), binder_dev = !access("/dev/binder", F_OK) || !access("/dev/binderfs", F_OK);
    line(c, &n, max, "android", binder_mod || binder_dev, "%s", binder_dev ? "binder devices present" : binder_mod ? "binder_linux module available (not loaded)" : "no binder in this kernel");
    { int ok_ = exe("waydroid", w, sizeof w); line(c, &n, max, "android", ok_, "waydroid %s", ok_ ? w : "not installed"); }
    { int ok_ = exe("lxc-start", w, sizeof w); line(c, &n, max, "android", ok_, "lxc %s", ok_ ? w : "not installed (Waydroid needs it)"); }
    struct stat st;
    line(c, &n, max, "isolation", !stat("/proc/self/ns/user", &st), "%s", !stat("/proc/self/ns/user", &st) ? "user namespaces available" : "no user namespaces");
    line(c, &n, max, "isolation", has_text("/sys/kernel/security/lsm", "landlock"), "%s", has_text("/sys/kernel/security/lsm", "landlock") ? "Landlock enabled" : "Landlock not enabled");
    return n;
}
