/* main.c — the lordos-bridge command (docs/CLI.md). Phase 0: it inspects and plans; it runs nothing yet.
 *
 *   lordos-bridge detect <file>…          what each file is and which engine would run it (--json for scripts)
 *   lordos-bridge doctor                  what this computer has for each engine
 *   lordos-bridge runtime list [engine]   the versions installed side by side (~/.local/share/lordos-bridge/runtimes)
 *   lordos-bridge runtime use <engine> <version>   the default version, like `nvm use`
 *   lordos-bridge android …               Android: the opt-in switch, images, Google Play, translation (android.h)
 *   lordos-bridge version */
#include "android.h"
#include "detect.h"
#include "doctor.h"
#include "runtimes.h"

#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#define LB_VERSION "0.0.2"

static void json_str(const char *s) {
    putchar('"');
    for (; *s; s++) {
        unsigned char c = (unsigned char)*s;
        if (c == '"' || c == '\\') printf("\\%c", c);
        else if (c < 0x20) printf("\\u%04x", c);
        else putchar(c);
    }
    putchar('"');
}

static int cmd_detect(int argc, char **argv) {
    int json = 0, rc = 0;
    for (int i = 0; i < argc; i++) if (!strcmp(argv[i], "--json")) json = 1;
    if (json) printf("[");
    int first = 1;
    static char safe[4 * 4096 + 8];                      /* the name as shown in text mode and on stderr (lb_safe_name) */
    for (int i = 0; i < argc; i++) {
        if (!strcmp(argv[i], "--json")) continue;
        int fd = open(argv[i], O_RDONLY | O_CLOEXEC | O_NOCTTY);
        LbReport r;
        if (fd < 0 || lb_detect(fd, &r)) {
            if (fd >= 0) close(fd);
            fprintf(stderr, "lordos-bridge: %s: can't read it\n", lb_safe_name(argv[i], safe, sizeof safe));
            rc = 1;
            continue;
        }
        close(fd);
        const char *eng = lb_engine_for(&r, lb_host_arch());
        if (json) {
            printf("%s{\"file\":", first ? "" : ",");
            json_str(argv[i]);
            printf(",\"format\":\"%s\",\"arch\":\"%s\",\"engine\":\"%s\",\"gui\":%d,\"dll\":%d,\"dotnet\":%d,\"note\":", lb_format_name(r.format), lb_arch_name(r.arch), eng, r.gui, r.dll, r.dotnet);
            json_str(r.note);
            printf("}");
        } else printf("%s: %s → %s\n", lb_safe_name(argv[i], safe, sizeof safe), r.note, eng);
        first = 0;
    }
    if (json) printf("]\n");
    return rc;
}

static void print_version(const char *v, void *ud) {
    const char *def = ud;
    printf("  %s %s\n", !strcmp(v, def) ? "*" : " ", v);
}

static int cmd_runtime(int argc, char **argv) {
    static const char *const k[] = LB_ENGINES;
    if (argc >= 1 && !strcmp(argv[0], "list")) {
        for (int i = 0; k[i]; i++) {
            if (argc >= 2 && strcmp(argv[1], k[i])) continue;
            char def[80];
            lb_default_get(k[i], def, sizeof def);
            printf("%s%s\n", k[i], def[0] ? "" : " (default: system)");
            if (!lb_runtime_list(k[i], print_version, def)) printf("    (none installed)\n");
        }
        return 0;
    }
    if (argc >= 3 && !strcmp(argv[0], "use")) {
        if (!lb_engine_ok(argv[1]) || !lb_name_ok(argv[2])) { fprintf(stderr, "lordos-bridge: unknown engine or bad version name\n"); return 2; }
        if (lb_default_set(argv[1], argv[2])) { fprintf(stderr, "lordos-bridge: could not save the default\n"); return 1; }
        printf("%s: default %s\n", argv[1], argv[2]);
        return 0;
    }
    fprintf(stderr, "usage: lordos-bridge runtime list [engine] | use <engine> <version>\n");
    return 2;
}

int main(int argc, char **argv) {
    if (argc >= 2 && !strcmp(argv[1], "detect") && argc >= 3) return cmd_detect(argc - 2, argv + 2);
    if (argc >= 2 && !strcmp(argv[1], "doctor")) {
        LbCheck c[32];
        int n = lb_doctor(c, 32);
        for (int i = 0; i < n; i++) printf("%-10s %s %s\n", c[i].area, c[i].ok ? "✓" : "·", c[i].text);
        return 0;
    }
    if (argc >= 2 && !strcmp(argv[1], "runtime")) return cmd_runtime(argc - 2, argv + 2);
    if (argc >= 2 && !strcmp(argv[1], "android")) return lb_android_main(argc - 2, argv + 2);
    if (argc >= 2 && !strcmp(argv[1], "version")) { printf("lordos-bridge %s\n", LB_VERSION); return 0; }
    fprintf(stderr, "usage: lordos-bridge detect <file>… [--json] | doctor | runtime list|use | android … | version\n");
    return 2;
}
