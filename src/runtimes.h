/* runtimes.h — engines and their versions, side by side, like nvm (docs/RUNTIMES.md).
 *
 *   ~/.local/share/lordos-bridge/runtimes/<engine>/<version>/   one version of an engine (wine, proton, android…)
 *   ~/.config/lordos-bridge/defaults.json                       { "wine": "10.0", "proton": "GE-Proton10-4" }
 *   ~/.config/lordos-bridge/apps/<app>.json                     an app's own pin: { "engine": "wine", "version": "9.0" }
 *
 * The version an app runs: its pin, else the engine's default, else the newest installed, else the system's own
 * (Debian's wine, Steam's Proton) as version "system". Engine and version names are checked (lb_name_ok) before they
 * become a path: letters, digits, '.', '-', '_' and '+', at most 64 bytes, never "." or "..". */
#ifndef LB_RUNTIMES_H
#define LB_RUNTIMES_H

#include <stddef.h>

#define LB_ENGINES { "wine", "proton", "android", NULL }

int lb_name_ok(const char *s);
int lb_engine_ok(const char *e);
/* the base folders (XDG_DATA_HOME / XDG_CONFIG_HOME, else ~/.local/share, ~/.config); 0 ok */
int lb_dirs(char *data, size_t dn, char *conf, size_t cn);
/* fn(version, ud) for each installed version of an engine, sorted newest first; returns how many */
int lb_runtime_list(const char *engine, void (*fn)(const char *version, void *ud), void *ud);
/* the default version of an engine ("" if none); 0 ok */
int lb_default_get(const char *engine, char *out, size_t n);
int lb_default_set(const char *engine, const char *version);
/* compare two version names the way people read them: 9.0 < 10.0, GE-Proton9-27 < GE-Proton10-4 */
int lb_version_cmp(const char *a, const char *b);

#endif
