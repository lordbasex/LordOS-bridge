/* lord-droid — LordOS's Android container launcher (prototype; test virtual machines only).
 *
 *   lord-droid start  [--gpu] [--multiwin] [--no-net] [--mic] [--mem MiB] <uid>   start Android for that person
 *   lord-droid stop   <uid>
 *   lord-droid mic-on|mic-off <uid>       allow or take back Android's microphone while it runs (the person's
 *                                         switch; off by default; off closes any recording at once)
 *   lord-droid status <uid>
 *   lord-droid logs   <uid>                 the supervisor's journal (Android's kernel log included)
 *   lord-droid shell  <uid> [cmd ...]       a root shell inside Android's namespaces (test VMs only)
 *   lord-droid props  <uid>                 print the waydroid.prop it would write
 *   lord-droid run    <uid> [...]           what `start` runs inside lordos-android-<uid>.service
 *
 * Everything except `props` needs root. In LordOS this becomes admin.c's `android-start` / `android-stop`
 * (the uid comes from the caller's session, never from an argument). */
#include "droid.h"
#include <errno.h>
#include <fcntl.h>
#include <pwd.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

static int usage(void) {
    fputs("usage: lord-droid start|stop|status|logs|shell|props|run|mic-on|mic-off [--gpu] [--multiwin] [--no-net] [--mic] [--mem MiB] <uid>\n",
          stderr);
    return 2;
}

static int run_wait(char *const argv[]) {
    pid_t p = fork();
    if (p == 0) { execv(argv[0], argv); _exit(127); }
    int st = 0;
    if (p < 0 || waitpid(p, &st, 0) < 0) return -1;
    return WIFEXITED(st) ? WEXITSTATUS(st) : -1;
}

static int read_state(const DroidCfg *c, int *pid, double *launcher, char *cg, size_t cgn) {
    char p[300], line[512];
    snprintf(p, sizeof p, "%s/state", c->run);
    FILE *f = fopen(p, "re");
    if (!f) return -1;
    *pid = 0; *launcher = -1; cg[0] = 0;
    while (fgets(line, sizeof line, f)) {
        line[strcspn(line, "\n")] = 0;
        if (!strncmp(line, "pid=", 4)) *pid = atoi(line + 4);
        else if (!strncmp(line, "launcher_s=", 11)) *launcher = atof(line + 11);
        else if (!strncmp(line, "cgroup=", 7)) snprintf(cg, cgn, "%s", line + 7);
    }
    fclose(f);
    return *pid > 0 ? 0 : -1;
}
static long read_num(const char *dir, const char *file) {
    char p[700], v[64] = "";
    snprintf(p, sizeof p, "%s/%s", dir, file);
    FILE *f = fopen(p, "re");
    if (!f) return -1;
    if (!fgets(v, sizeof v, f)) v[0] = 0;
    fclose(f);
    return atol(v);
}

int main(int argc, char **argv) {
    if (argc < 3) return usage();
    const char *cmd = argv[1];
    DroidCfg c;
    memset(&c, 0, sizeof c);
    c.net = 1;
    c.mem_max_mb = 4096;
    int i = 2;
    for (; i < argc && argv[i][0] == '-'; i++) {
        if (!strcmp(argv[i], "--gpu")) c.gpu = 1;
        else if (!strcmp(argv[i], "--multiwin")) c.multiwin = 1;
        else if (!strcmp(argv[i], "--no-net")) c.net = 0;
        else if (!strcmp(argv[i], "--mic")) c.mic = 1;
        else if (!strcmp(argv[i], "--mem") && i + 1 < argc) {
            c.mem_max_mb = strtoul(argv[++i], NULL, 10);
            if (c.mem_max_mb < 1024 || c.mem_max_mb > 65536) return usage();
        } else return usage();
    }
    if (i >= argc) return usage();
    char *end;
    errno = 0;
    unsigned long uid = strtoul(argv[i], &end, 10);
    if (errno || *end || !droid_uid_ok(uid)) { fprintf(stderr, "lord-droid: uid out of range\n"); return 2; }
    struct passwd *pw = getpwuid((uid_t)uid);
    if (!pw || !droid_name_ok(pw->pw_name, sizeof c.user)) { fprintf(stderr, "lord-droid: no such person\n"); return 2; }
    c.uid = (uid_t)uid;
    c.gid = pw->pw_gid;
    snprintf(c.user, sizeof c.user, "%s", pw->pw_name);
    if (droid_cfg_paths(&c)) return 2;
    char unit[64];
    snprintf(unit, sizeof unit, "lordos-android-%u.service", (unsigned)c.uid);

    if (!strcmp(cmd, "props")) {
        char b[2048];
        if (droid_props(b, sizeof b, &c) < 0) return 1;
        fputs(b, stdout);
        return 0;
    }
    if (geteuid() != 0) { fprintf(stderr, "lord-droid: needs root (LordOS: admin.c android-start/stop)\n"); return 1; }

    if (!strcmp(cmd, "run")) return droid_run(&c);
    if (!strcmp(cmd, "start")) {
        char self[512], mem[64], uidb[16];
        ssize_t n = readlink("/proc/self/exe", self, sizeof self - 1);
        if (n <= 0) return 1;
        self[n] = 0;
        snprintf(mem, sizeof mem, "MemoryMax=%luM", c.mem_max_mb);
        snprintf(uidb, sizeof uidb, "%u", (unsigned)c.uid);
        char unitarg[96];
        snprintf(unitarg, sizeof unitarg, "--unit=%s", unit);
        char *av[64];
        int k = 0;
        av[k++] = "/usr/bin/systemd-run";
        av[k++] = unitarg;
        av[k++] = "--description=LordOS Android";
        av[k++] = "--collect";
        av[k++] = "--service-type=exec";
        static char *const props[] = {
            "Delegate=yes", "TasksMax=8192", "KillMode=control-group", "TimeoutStopSec=25",
            /* hard limits Android's init raises to: it can't raise them itself in a user namespace */
            "LimitMEMLOCK=1G", "LimitRTPRIO=10", "LimitNICE=40",
            "DevicePolicy=closed",
            "DeviceAllow=/dev/binder rwm", "DeviceAllow=/dev/hwbinder rwm", "DeviceAllow=/dev/vndbinder rwm",
            "DeviceAllow=/dev/fuse rwm", "DeviceAllow=char-pts rw", "DeviceAllow=/dev/net/tun rw",
            "DeviceAllow=/dev/loop-control rw", "DeviceAllow=block-loop r",
            NULL };
        for (int j = 0; props[j]; j++) { av[k++] = "-p"; av[k++] = props[j]; }
        av[k++] = "-p"; av[k++] = mem;
        if (c.gpu) { av[k++] = "-p"; av[k++] = "DeviceAllow=/dev/dri/renderD128 rwm"; }
        av[k++] = self;
        av[k++] = "run";
        if (c.gpu) av[k++] = "--gpu";
        if (c.multiwin) av[k++] = "--multiwin";
        if (!c.net) av[k++] = "--no-net";
        if (c.mic) av[k++] = "--mic";
        av[k++] = uidb;
        av[k] = NULL;
        return run_wait(av) ? 1 : 0;
    }
    if (!strcmp(cmd, "mic-on") || !strcmp(cmd, "mic-off")) {
        /* written in place: the sound proxy holds this file open and re-reads its first byte every second */
        char p[300];
        snprintf(p, sizeof p, "%s/mic", c.run);
        int fd = open(p, O_WRONLY | O_CLOEXEC | O_NOFOLLOW);
        if (fd < 0) { fprintf(stderr, "lord-droid: not running\n"); return 1; }
        int ok = pwrite(fd, !strcmp(cmd, "mic-on") ? "1" : "0", 1, 0) == 1;
        close(fd);
        return ok ? 0 : 1;
    }
    if (!strcmp(cmd, "stop")) {
        char *av[] = { "/usr/bin/systemctl", "stop", unit, NULL };
        return run_wait(av) ? 1 : 0;
    }
    if (!strcmp(cmd, "logs")) {
        char *av[] = { "/usr/bin/journalctl", "--no-pager", "-o", "short-monotonic", "-u", unit, NULL };
        return run_wait(av) ? 1 : 0;
    }
    int pid;
    double launcher;
    char cg[512];
    if (!strcmp(cmd, "status")) {
        if (read_state(&c, &pid, &launcher, cg, sizeof cg)) { printf("stopped\n"); return 3; }
        char p[64];
        snprintf(p, sizeof p, "/proc/%d", pid);
        struct stat st;
        if (stat(p, &st)) { printf("stopped\n"); return 3; }
        printf("running\ncontainer_pid=%d\nbase_uid=%u\n", pid, (unsigned)c.base);
        if (launcher >= 0) printf("launcher=up\nlauncher_after_s=%.2f\n", launcher);
        else printf("launcher=not yet\n");
        printf("memory_current_mib=%ld\nmemory_peak_mib=%ld\npids=%ld\n", read_num(cg, "memory.current") / 1048576,
               read_num(cg, "memory.peak") / 1048576, read_num(cg, "pids.current"));
        return 0;
    }
    if (!strcmp(cmd, "shell")) {
        if (read_state(&c, &pid, &launcher, cg, sizeof cg)) { fprintf(stderr, "lord-droid: not running\n"); return 1; }
        char t[16];
        snprintf(t, sizeof t, "%d", pid);
        char *av[64];
        int k = 0;
        av[k++] = "/usr/bin/nsenter";
        av[k++] = "-t"; av[k++] = t;
        av[k++] = "-a";
        av[k++] = "/system/bin/sh";
        if (i + 1 < argc) {
            av[k++] = "-c";
            static char buf[4096];
            size_t o = 0;
            for (int j = i + 1; j < argc && o < sizeof buf - 2; j++)
                o += (size_t)snprintf(buf + o, sizeof buf - o, "%s%s", j > i + 1 ? " " : "", argv[j]);
            av[k++] = buf;
        }
        av[k] = NULL;
        execv(av[0], av);
        return 127;
    }
    return usage();
}
