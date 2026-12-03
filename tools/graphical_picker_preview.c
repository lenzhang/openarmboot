/* SPDX-License-Identifier: BSD-2-Clause-Patent */
#include <stdio.h>

#include "../edk2/OpenArmBootPkg/Include/Library/OpenArmBootGraphics.h"
#include "../boards/raspberrypi-cm5/oab_cm5_profile.h"

enum { WIDTH = 1024, HEIGHT = 768 };
static uint8_t pixels[WIDTH * HEIGHT * 4];

static int save(const char *path)
{
    uint8_t row[WIDTH * 3];
    FILE *file = fopen(path, "wb");
    if (file == NULL) return 1;
    int failed = fprintf(file, "P6\n%d %d\n255\n", WIDTH, HEIGHT) < 0;
    for (size_t y = 0; y < HEIGHT && !failed; ++y) {
        for (size_t x = 0; x < WIDTH; ++x) {
            const uint8_t *p = pixels + (y * WIDTH + x) * 4;
            row[x * 3] = p[0];
            row[x * 3 + 1] = p[1];
            row[x * 3 + 2] = p[2];
        }
        failed = fwrite(row, sizeof(row), 1, file) != 1;
    }
    return fclose(file) != 0 || failed;
}

int main(int argc, char **argv)
{
    if (argc != 3) {
        fputs("Usage: graphical-picker-preview PICKER.ppm OPTIONS.ppm\n", stderr);
        return 2;
    }
    struct oab_graphics graphics;
    const struct oab_framebuffer s = { pixels, sizeof(pixels), WIDTH * 4, WIDTH, HEIGHT, true };
    const struct oab_entry *entries[] = { &oab_cm5_manifest.entries[0], &oab_cm5_manifest.entries[1] };
    struct oab_picker_session session = {0};
    session.view = (struct oab_picker_view){ .entries = entries, .count = 2,
                                             .countdown_active = 1, .countdown_left_s = 9 };
    if (!oab_graphics_init(&graphics, &s, OAB_GFX_OPTION(OAB_GFX_SHUTDOWN) |
                                        OAB_GFX_OPTION(OAB_GFX_RESTART) | OAB_GFX_OPTION(OAB_GFX_TEXT))) return 1;
    oab_graphics_draw(&graphics, &session.view);
    session.view.countdown_left_s = 6;
    oab_graphics_draw(&graphics, &session.view);
    if (save(argv[1]) != 0) return 1;
    (void)oab_graphics_feed(&graphics, &session, OAB_EVT_BACK, 0);
    return save(argv[2]);
}
