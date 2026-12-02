/* kz3_config_dir.h: the one place the runtime's settings files (kz3.ini, display.ini, keybinds.ini) are located.
 *
 * Contract:
 *   KZ3_CONFIG_DIR unset or empty -> kz3_config_dir() returns NULL and every caller keeps its own path rule exactly as
 *                                    before (Windows: the exe's folder / the player's data folder; native Linux: the
 *                                    working folder at startup, "./kz3.ini"). Nothing here touches those paths.
 *   KZ3_CONFIG_DIR set             -> that folder, made absolute at the FIRST call (the call is made at startup, before
 *                                    kz3.ini data_dir changes the working folder) and published back into the
 *                                    environment as the absolute path, so every other file of the exe (and the patched
 *                                    toolkit's keybinds code) sees the same folder after a chdir. Every read and every
 *                                    atomic replace (temp file "<name>.tmp" in the same folder) of a settings file uses it.
 * Relative values inside kz3.ini (eboot, data_dir, ...) still resolve against the exe's folder, not this one.
 *
 * Header-only, free of ps3recomp/Windows types: host test tools/smoke/test_config_dir.sh. */
#ifndef KZ3_CONFIG_DIR_H
#define KZ3_CONFIG_DIR_H

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#include <direct.h>
#include <windows.h>
#else
#include <errno.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

#define KZ3_CONFIG_DIR_ENV "KZ3_CONFIG_DIR"

static inline int kz3_config_is_abs(const char* p)
{
    if (p[0] == '/') return 1;
#ifdef _WIN32
    if (p[0] == '\\' || (p[0] && p[1] == ':')) return 1;
#endif
    return 0;
}

/* The override folder (absolute, no trailing separator), or NULL when KZ3_CONFIG_DIR is unset/empty. Resolved once. */
static inline const char* kz3_config_dir(void)
{
    static char dir[1100];
    static int done;
    if (!done) {
        const char* e = getenv(KZ3_CONFIG_DIR_ENV);
        done = 1;
        dir[0] = 0;
        if (e && *e) {
            size_t n;
            if (kz3_config_is_abs(e)) snprintf(dir, sizeof dir, "%s", e);
            else {
                char cwd[900];
#ifdef _WIN32
                if (!_getcwd(cwd, sizeof cwd)) cwd[0] = 0;
#else
                if (!getcwd(cwd, sizeof cwd)) cwd[0] = 0;
#endif
                if (cwd[0]) snprintf(dir, sizeof dir, "%s/%s", cwd, e);
                else snprintf(dir, sizeof dir, "%s", e);   /* no cwd: keep it as given */
            }
            n = strlen(dir);
            while (n > 1 && (dir[n - 1] == '/' || dir[n - 1] == '\\')) dir[--n] = 0;
#ifdef _WIN32
            _putenv_s(KZ3_CONFIG_DIR_ENV, dir);
#else
            setenv(KZ3_CONFIG_DIR_ENV, dir, 1);
#endif
        }
    }
    return dir[0] ? dir : NULL;
}

/* "<folder>/<name>" into out: the override folder when set, else "<fallback_dir>/<name>" (fallback_dir = the caller's
 * old folder; NULL or "" = just <name>, the working folder). 1 = fits. Unset gives the same string the callers built
 * before this header existed. */
static inline int kz3_config_path(const char* fallback_dir, const char* name, char* out, size_t n)
{
    const char* d = kz3_config_dir();
    int r;
    if (!d) d = fallback_dir;
    if (d && *d) r = snprintf(out, n, "%s/%s", d, name);
    else r = snprintf(out, n, "%s", name);
    return r > 0 && (size_t)r < n;
}

/* The temp file of an atomic replace: always beside its target, so the rename stays on one volume. */
static inline int kz3_config_tmp_path(const char* target, char* out, size_t n)
{
    int r = snprintf(out, n, "%s.tmp", target);
    return r > 0 && (size_t)r < n;
}

/* mkdir -p of the override folder before a write (no-op, returns 1, when unset). 0 = it could not be created. */
static inline int kz3_config_ensure_dir(void)
{
    const char* d = kz3_config_dir();
    char b[1100];
    size_t i;
    if (!d) return 1;
    snprintf(b, sizeof b, "%s", d);
    for (i = 1; b[i]; i++) {
        if (b[i] != '/' && b[i] != '\\') continue;
        if (b[i - 1] == ':') continue;
        {
            char c = b[i];
            b[i] = 0;
#ifdef _WIN32
            _mkdir(b);
#else
            mkdir(b, 0777);
#endif
            b[i] = c;
        }
    }
#ifdef _WIN32
    _mkdir(b);
    return GetFileAttributesA(b) != INVALID_FILE_ATTRIBUTES;
#else
    if (mkdir(b, 0777) != 0 && errno != EEXIST) return 0;
    { struct stat st; return stat(b, &st) == 0 && S_ISDIR(st.st_mode); }
#endif
}

#endif
