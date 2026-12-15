#include "file.h"

#include <stdlib.h>
#include <SDL3/SDL.h>

#include "util/file.h"
#include "util/log.h"
#include "util/str.h"

bool
sc_automation_write_file(const char *dir, const char *filename,
                         const char *data, size_t len) {
    bool ret = false;
    char *tmp_name = NULL;
    char *tmp_path = NULL;
    char *path = NULL;

    tmp_name = sc_str_concat(filename, ".tmp");
    if (!tmp_name) {
        LOG_OOM();
        goto end;
    }

    tmp_path = sc_file_build_path(dir, tmp_name);
    path = sc_file_build_path(dir, filename);
    if (!tmp_path || !path) {
        LOG_OOM();
        goto end;
    }

    SDL_IOStream *io = SDL_IOFromFile(tmp_path, "wb");
    if (!io) {
        LOGE("Automation: could not open %s: %s", tmp_path, SDL_GetError());
        goto end;
    }

    size_t w = SDL_WriteIO(io, data, len);
    bool ok = SDL_CloseIO(io) && w == len;
    if (!ok) {
        LOGE("Automation: could not write %s: %s", tmp_path, SDL_GetError());
        goto end;
    }

    if (!SDL_RenamePath(tmp_path, path)) {
        LOGE("Automation: could not rename %s: %s", tmp_path, SDL_GetError());
        goto end;
    }

    ret = true;

end:
    free(tmp_name);
    free(tmp_path);
    free(path);
    return ret;
}

bool
sc_automation_file_exists(const char *dir, const char *filename) {
    char *path = sc_file_build_path(dir, filename);
    if (!path) {
        LOG_OOM();
        return false;
    }

    SDL_PathInfo info;
    bool exists = SDL_GetPathInfo(path, &info);
    free(path);
    return exists;
}
