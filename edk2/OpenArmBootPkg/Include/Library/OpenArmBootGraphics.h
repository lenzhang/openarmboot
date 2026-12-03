/* SPDX-License-Identifier: BSD-2-Clause-Patent */
#ifndef OPENARMBOOT_GRAPHICS_H
#define OPENARMBOOT_GRAPHICS_H

#include "OpenArmBootPickerLib.h"

struct oab_framebuffer {
    uint8_t *pixels;
    size_t bytes;
    size_t stride;
    unsigned width;
    unsigned height;
    bool rgb;
};

enum { OAB_BOOT_ICON_SIZE = 96, OAB_BOOT_ICON_BYTES = OAB_BOOT_ICON_SIZE * OAB_BOOT_ICON_SIZE * 4 };

struct oab_boot_icon {
    const char *id;
    const uint8_t *rgba; /* OAB_BOOT_ICON_BYTES bytes, straight alpha */
};

enum oab_graphics_action {
    OAB_GFX_NONE,
    OAB_GFX_RESTART,
    OAB_GFX_SHUTDOWN,
    OAB_GFX_TEXT,
    OAB_GFX_ADVANCED,
    OAB_GFX_BACK,
};

/* Action availability is set by the platform. Back is always available. */
#define OAB_GFX_OPTION(action) (1u << (unsigned)(action))

struct oab_graphics {
    struct oab_framebuffer surface;
    const struct oab_boot_icon *icons;
    size_t icon_count;
    unsigned options;
    unsigned canvas_width;
    unsigned canvas_height;
    unsigned margin_x;
    unsigned margin_y;
    unsigned option_focus;
    bool options_tile;
    bool in_options;
    bool painted;
    bool last_options;
    size_t last_first;
    size_t last_count;
    size_t last_focus;
    const struct oab_entry *const *last_entries;
    unsigned timer_start;
};

/* Accepts packed 32-bit RGBX or BGRX, including padded scanlines. */
bool oab_graphics_init(struct oab_graphics *graphics,
                       const struct oab_framebuffer *surface, unsigned options);
void oab_graphics_set_icons(struct oab_graphics *graphics,
                           const struct oab_boot_icon *icons, size_t count);
void oab_graphics_draw(struct oab_graphics *graphics, const struct oab_picker_view *view);

/* Navigation and Back are handled here, OS launches remain picker actions.
 * A returned platform action is executed by the caller. */
enum oab_graphics_action oab_graphics_feed(struct oab_graphics *graphics,
                                          struct oab_picker_session *session,
                                          enum oab_picker_event event, uint32_t now_ms);

#endif
