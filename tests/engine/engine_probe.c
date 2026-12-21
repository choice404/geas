/* engine_probe: a preloaded object that says which libgeasrt a process ran
 * on. At exit it reads /proc/self/maps, finds every mapped file named
 * libgeasrt.so*, and holds each one's directory to GEAS_ENGINE_EXPECT, so a
 * gate fails when its host, its module, or its Python package reached a
 * libgeasrt from any other directory, target/geas-out/c under a default
 * make or target/geas-out under make ENGINE=c, or no libgeasrt at all. A
 * process that holds the expected engine prints one line naming it and
 * keeps its own exit status; any other ends with status 1. The variables
 * are read and cleared before main, so a child the process starts runs
 * without the probe. It adds no symbol to the runtime and reads nothing
 * but the map.
 *
 *   LD_PRELOAD=engine_probe.so GEAS_ENGINE_EXPECT=DIR host ... */
#define _GNU_SOURCE
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

/* The directory of path resolved, in out; 0 when it does not resolve */
static int real_dir(const char* path, char* out) {
    char resolved[PATH_MAX];
    if (!realpath(path, resolved)) return 0;
    char* slash = strrchr(resolved, '/');
    if (!slash) return 0;
    *slash = 0;
    snprintf(out, PATH_MAX, "%s", resolved);
    return 1;
}

/* The file a maps line names, NULL for an anonymous mapping */
static const char* mapped_path(char* line) {
    line[strcspn(line, "\n")] = 0;
    char* path = strchr(line, '/');
    return path;
}

static int is_runtime(const char* path) {
    const char* base = strrchr(path, '/');
    return base && strncmp(base + 1, "libgeasrt.so", 12) == 0;
}

/* Counts the runtime mappings in and out of the expected directory */
static void scan(const char* expect, int* inside, int* outside, char* stray) {
    FILE* maps = fopen("/proc/self/maps", "r");
    if (!maps) return;
    char line[PATH_MAX + 128];
    while (fgets(line, sizeof(line), maps)) {
        const char* path = mapped_path(line);
        char dir[PATH_MAX];
        if (!path || !is_runtime(path)) continue;
        if (real_dir(path, dir) && strcmp(dir, expect) == 0) {
            (*inside)++;
            continue;
        }
        (*outside)++;
        snprintf(stray, PATH_MAX, "%s", path);
    }
    fclose(maps);
}

static char g_expect[PATH_MAX];
static int g_has_expect;

__attribute__((constructor)) static void engine_probe_arm(void) {
    const char* want = getenv("GEAS_ENGINE_EXPECT");
    g_has_expect = want && realpath(want, g_expect);
    unsetenv("GEAS_ENGINE_EXPECT");
    unsetenv("LD_PRELOAD");
}

__attribute__((destructor)) static void engine_probe(void) {
    const char* expect = g_expect;
    if (!g_has_expect) {
        fprintf(stderr, "[engine-probe] GEAS_ENGINE_EXPECT names no directory\n");
        _exit(1);
    }
    int inside = 0;
    int outside = 0;
    char stray[PATH_MAX] = "";
    scan(expect, &inside, &outside, stray);
    if (outside > 0) {
        fprintf(stderr, "[engine-probe] another libgeasrt is mapped: %s\n", stray);
        _exit(1);
    }
    if (inside == 0) {
        fprintf(stderr, "[engine-probe] no libgeasrt from %s was mapped\n", expect);
        _exit(1);
    }
    const char* base = strrchr(expect, '/');
    fprintf(stderr, "[engine-probe] libgeasrt.so.0 from %s\n", base ? base + 1 : expect);
}
