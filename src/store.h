/* Remembers, per user, where the edges of each pattern file were left. */
#ifndef SEAM_STORE_H
#define SEAM_STORE_H

#include <glib.h>

#include "pattern.h"

typedef struct {
    Vec offset[PIECE_COUNT];
    gboolean flipped[PIECE_COUNT];
    int selected;
} SavedLayout;

/* The file the layouts are kept in (caller frees). */
char *store_file(void);
/* TRUE and *out filled in when a usable layout was saved for this pattern. */
gboolean store_load(const char *pattern_path, SavedLayout *out);
/* Records the layout for this pattern, keeping the other patterns' entries. */
gboolean store_save(const char *pattern_path, const SavedLayout *layout, GError **error);

#endif
