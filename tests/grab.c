/* Test helper: copies a rectangle of the X screen to a binary PPM file, so
   the GUI test can look at what the desk actually drew.
   Usage: grab X Y WIDTH HEIGHT OUT.ppm */
#include <gdk/gdk.h>
#include <stdio.h>
#include <stdlib.h>

int main(int argc, char **argv)
{
    if (argc != 6) {
        fprintf(stderr, "usage: grab X Y WIDTH HEIGHT OUT.ppm\n");
        return 2;
    }
    if (!gdk_init_check(&argc, &argv)) {
        fprintf(stderr, "grab: could not open the display\n");
        return 1;
    }
    int x = atoi(argv[1]), y = atoi(argv[2]), w = atoi(argv[3]), h = atoi(argv[4]);
    GdkPixbuf *pb = gdk_pixbuf_get_from_window(gdk_get_default_root_window(), x, y, w, h);
    if (!pb) {
        fprintf(stderr, "grab: could not read the screen\n");
        return 1;
    }
    FILE *f = fopen(argv[5], "wb");
    if (!f) {
        perror(argv[5]);
        return 1;
    }
    int channels = gdk_pixbuf_get_n_channels(pb), stride = gdk_pixbuf_get_rowstride(pb);
    const guchar *pixels = gdk_pixbuf_read_pixels(pb);
    fprintf(f, "P6\n%d %d\n255\n", gdk_pixbuf_get_width(pb), gdk_pixbuf_get_height(pb));
    for (int row = 0; row < gdk_pixbuf_get_height(pb); row++)
        for (int col = 0; col < gdk_pixbuf_get_width(pb); col++)
            fwrite(pixels + row * stride + col * channels, 1, 3, f);
    int failed = ferror(f);
    failed |= fclose(f);
    g_object_unref(pb);
    return failed ? 1 : 0;
}
