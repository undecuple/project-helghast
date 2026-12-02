/* Host test for port/kz3/kz3_config_dir.h (KZ3_CONFIG_DIR): reads and atomic replaces land in the override folder, unset
 * gives today's paths, the temp file sits beside its target, a working-folder change after startup does not move the
 * config. The header resolves the variable once per process, so the script runs this binary once per scenario:
 *   test_config_dir MODE ROOT      MODE = unset | empty | abs | rel      ROOT = a scratch folder (exists)
 * No game data, no GPU. */
#include "../../port/kz3/kz3_config_dir.h"
#include <assert.h>
#include <dirent.h>

static int fails;
static void check(const char* what, int ok) { printf("%s: %s\n", what, ok ? "ok" : "FAIL"); if (!ok) fails++; }

static int exists(const char* p) { FILE* f = fopen(p, "rb"); if (f) fclose(f); return f != NULL; }
static int count_files(const char* dir)
{
    int n = 0;
    DIR* d = opendir(dir);
    struct dirent* e;
    if (!d) return -1;
    while ((e = readdir(d))) if (e->d_name[0] != '.') n++;
    closedir(d);
    return n;
}
static int slurp(const char* p, char* b, size_t cap)
{
    FILE* f = fopen(p, "rb");
    size_t n;
    if (!f) return 0;
    n = fread(b, 1, cap - 1, f); b[n] = 0; fclose(f);
    return 1;
}

/* The save pattern every site uses: path via kz3_config_path, tmp via kz3_config_tmp_path, write, rename. */
static int save(const char* fallback_dir, const char* name, const char* text, char* tmp_out, size_t tn, char* path_out, size_t pn)
{
    FILE* f;
    kz3_config_path(fallback_dir, name, path_out, pn);
    kz3_config_tmp_path(path_out, tmp_out, tn);
    kz3_config_ensure_dir();
    f = fopen(tmp_out, "wb");
    if (!f) return 0;
    fputs(text, f);
    fclose(f);
    return rename(tmp_out, path_out) == 0;
}

static void dirname_of(const char* p, char* d, size_t n)
{
    const char* s = strrchr(p, '/');
    size_t k = s ? (size_t)(s - p) : 0;
    if (k >= n) k = n - 1;
    memcpy(d, p, k); d[k] = 0;
}

int main(int argc, char** argv)
{
    const char* mode = argc > 1 ? argv[1] : "";
    const char* root = argc > 2 ? argv[2] : ".";
    char buf[1100], tmp[1100], path[1100], d1[1100], d2[1100], other[1100], text[256];

    if (!strcmp(mode, "unset") || !strcmp(mode, "empty")) {
        /* today's paths: <fallback>/kz3.ini, byte for byte what the old snprintf built; the variable is ignored when empty */
        check("config dir is NULL", kz3_config_dir() == NULL);
        kz3_config_path(".", "kz3.ini", buf, sizeof buf);
        check("native Linux today: ./kz3.ini", !strcmp(buf, "./kz3.ini"));
        kz3_config_path("/opt/kz3/bin", "kz3.ini", buf, sizeof buf);
        check("exe-dir today: /opt/kz3/bin/kz3.ini", !strcmp(buf, "/opt/kz3/bin/kz3.ini"));
        kz3_config_path(NULL, "display.ini", buf, sizeof buf);
        check("no fallback: bare name", !strcmp(buf, "display.ini"));
        check("ensure_dir is a no-op", kz3_config_ensure_dir() == 1);
        check("environment untouched", !strcmp(mode, "unset") ? getenv(KZ3_CONFIG_DIR_ENV) == NULL
                                                              : (getenv(KZ3_CONFIG_DIR_ENV) && !*getenv(KZ3_CONFIG_DIR_ENV)));
        /* the old save wrote <fallback>/kz3.ini.tmp then renamed: same names here */
        snprintf(d1, sizeof d1, "%s/old", root);
        mkdir(d1, 0777);
        check("save lands in the fallback folder", save(d1, "kz3.ini", "a=1\n", tmp, sizeof tmp, path, sizeof path)
              && !strcmp(path, strcat(strcpy(buf, d1), "/kz3.ini")) && exists(path) && !exists(tmp));
    } else if (!strcmp(mode, "abs") || !strcmp(mode, "rel")) {
        const char* env = getenv(KZ3_CONFIG_DIR_ENV);
        char want[1100];
        const char* d;
        /* the launcher's config folder does not exist yet (first save creates it) */
        d = kz3_config_dir();
        check("config dir is set", d != NULL);
        if (!d) return 1;
        snprintf(want, sizeof want, "%s/xdg/cfg", root);
        check("resolved to the absolute folder", !strcmp(d, want));
        check("published back as absolute", getenv(KZ3_CONFIG_DIR_ENV) && !strcmp(getenv(KZ3_CONFIG_DIR_ENV), want));
        (void)env;

        /* working folder changes after startup (kz3.ini data_dir): the config must not follow */
        snprintf(other, sizeof other, "%s/gamedata-cwd", root);
        mkdir(other, 0777);
        check("chdir to the data folder", chdir(other) == 0);
        check("config dir unchanged after chdir", !strcmp(kz3_config_dir(), want));
        /* negative control: a bare relative name DOES move with the working folder (the old native-Linux behaviour) */
        kz3_config_path(NULL, "kz3.ini", buf, sizeof buf);
        check("path is under the config folder", !strncmp(buf, want, strlen(want)) && !strcmp(buf + strlen(want), "/kz3.ini"));
        {
            char cwd[1100];
            check("control: an unrouted './kz3.ini' would now be in the data folder",
                  getcwd(cwd, sizeof cwd) && !strcmp(cwd + strlen(cwd) - strlen("gamedata-cwd"), "gamedata-cwd"));
        }
        /* a fallback folder is ignored when the override is set */
        kz3_config_path("/should/not/be/used", "kz3.ini", buf, sizeof buf);
        check("fallback folder ignored", !strncmp(buf, want, strlen(want)));

        /* write: folder created, temp beside the target, rename atomic, nothing left behind or elsewhere */
        check("save kz3.ini", save("/should/not/be/used", "kz3.ini", "[input]\nmouse_sensitivity = 3\n", tmp, sizeof tmp, path, sizeof path));
        dirname_of(path, d1, sizeof d1); dirname_of(tmp, d2, sizeof d2);
        check("temp file in the target's folder", !strcmp(d1, d2) && !strcmp(d1, want));
        check("target written, temp gone", exists(path) && !exists(tmp));
        check("config folder holds exactly kz3.ini", count_files(want) == 1);
        check("data folder (cwd) got nothing", count_files(other) == 0);
        check("save display.ini", save(NULL, "display.ini", "mode = windowed\n", tmp, sizeof tmp, path, sizeof path)
              && exists(path) && count_files(want) == 2);
        /* a second save replaces the first: read back sees the new text */
        check("replace", save(NULL, "kz3.ini", "[input]\nmouse_sensitivity = 7\n", tmp, sizeof tmp, path, sizeof path));
        kz3_config_path(NULL, "kz3.ini", buf, sizeof buf);
        check("read back the replaced text", slurp(buf, text, sizeof text) && strstr(text, "= 7") && !strstr(text, "= 3"));
        check("still two files", count_files(want) == 2);
    } else {
        printf("usage: test_config_dir unset|empty|abs|rel ROOT\n");
        return 2;
    }
    return fails ? 1 : 0;
}
