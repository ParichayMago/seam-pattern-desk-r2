#include "store.h"

#include <errno.h>
#include <math.h>
#include <stdlib.h>

/* Placements further out than this are treated as damaged data. */
#define MAX_OFFSET_MM 1e6

char *store_file(void)
{
    return g_build_filename(g_get_user_state_dir(), "seam-desk", "layouts.ini", NULL);
}

/* Key-file group for a pattern: the same file reached by another route (a
   relative path, a symlink) maps to the same group. */
static char *group_for(const char *pattern_path, char **canonical)
{
    char *real = realpath(pattern_path, NULL);
    char *canon = real ? g_strdup(real) : g_canonicalize_filename(pattern_path, NULL);
    free(real);
    char *sum = g_compute_checksum_for_string(G_CHECKSUM_SHA256, canon, -1);
    char *group = g_strdup_printf("pattern-%.16s", sum);
    g_free(sum);
    if (canonical)
        *canonical = canon;
    else
        g_free(canon);
    return group;
}

gboolean store_load(const char *pattern_path, SavedLayout *out)
{
    char *file = store_file();
    char *group = group_for(pattern_path, NULL);
    GKeyFile *kf = g_key_file_new();
    gboolean ok = g_key_file_load_from_file(kf, file, G_KEY_FILE_NONE, NULL);

    for (int i = 0; ok && i < PIECE_COUNT; i++) {
        char key[24];
        gsize n = 0;
        g_snprintf(key, sizeof key, "edge%d", i + 1);
        double *xy = g_key_file_get_double_list(kf, group, key, &n, NULL);
        ok = xy && n == 2 && isfinite(xy[0]) && isfinite(xy[1]) &&
             fabs(xy[0]) <= MAX_OFFSET_MM && fabs(xy[1]) <= MAX_OFFSET_MM;
        if (ok)
            out->offset[i] = (Vec){ xy[0], xy[1] };
        g_free(xy);
        /* Absent in layouts saved before edges could be turned over. */
        g_snprintf(key, sizeof key, "edge%d-flipped", i + 1);
        out->flipped[i] = g_key_file_get_boolean(kf, group, key, NULL);
    }
    if (ok) {
        int selected = g_key_file_get_integer(kf, group, "selected", NULL) - 1;
        out->selected = selected >= 0 && selected < PIECE_COUNT ? selected : 0;
        /* Absent in layouts saved before there was a seam allowance. */
        double allowance = g_key_file_get_double(kf, group, "allowance", NULL);
        out->allowance = isfinite(allowance) && allowance > 0.0 ? fmin(allowance, MAX_ALLOWANCE_MM) : 0.0;
        out->allowance_swapped = g_key_file_get_boolean(kf, group, "allowance-swapped", NULL);
    }
    g_key_file_free(kf);
    g_free(group);
    g_free(file);
    return ok;
}

gboolean store_save(const char *pattern_path, const SavedLayout *layout, GError **error)
{
    char *file = store_file();
    char *dir = g_path_get_dirname(file);
    char *canonical = NULL;
    char *group = group_for(pattern_path, &canonical);
    char *shown = g_filename_display_name(canonical);
    GKeyFile *kf = g_key_file_new();

    /* Start from what is there so other patterns keep their layouts; a
       missing or unreadable file just means starting afresh. */
    g_key_file_load_from_file(kf, file, G_KEY_FILE_KEEP_COMMENTS, NULL);
    g_key_file_set_string(kf, group, "file", shown);
    for (int i = 0; i < PIECE_COUNT; i++) {
        char key[24];
        double xy[2] = { layout->offset[i].x, layout->offset[i].y };
        g_snprintf(key, sizeof key, "edge%d", i + 1);
        g_key_file_set_double_list(kf, group, key, xy, 2);
        g_snprintf(key, sizeof key, "edge%d-flipped", i + 1);
        g_key_file_set_boolean(kf, group, key, layout->flipped[i]);
    }
    g_key_file_set_integer(kf, group, "selected", layout->selected + 1);
    g_key_file_set_double(kf, group, "allowance", layout->allowance);
    g_key_file_set_boolean(kf, group, "allowance-swapped", layout->allowance_swapped);

    gboolean ok = TRUE;
    if (g_mkdir_with_parents(dir, 0700) != 0) {
        int code = errno;
        g_set_error(error, G_FILE_ERROR, g_file_error_from_errno(code), "%s: %s", dir,
                    g_strerror(code));
        ok = FALSE;
    } else {
        ok = g_key_file_save_to_file(kf, file, error);
    }

    g_key_file_free(kf);
    g_free(shown);
    g_free(group);
    g_free(canonical);
    g_free(dir);
    g_free(file);
    return ok;
}
