/* SPDX-License-Identifier: BSD-2-Clause-Patent */
#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "../../edk2/OpenArmBootPkg/Include/Library/OpenArmBootGraphics.h"
#include "../../boards/raspberrypi-cm5/oab_cm5_profile.h"

enum { WIDTH = 320, HEIGHT = 240, STRIDE = WIDTH * 4 + 13 };
static uint8_t pixels[HEIGHT * STRIDE];

struct fixture {
    struct oab_graphics graphics;
    uint8_t control[OABC_V1_SIZE];
    const char *selected;
};

static int read_control(void *ctx, uint8_t raw[OABC_V1_SIZE])
{
    struct fixture *fixture = ctx;
    memcpy(raw, fixture->control, OABC_V1_SIZE);
    return 0;
}

static int write_control(void *ctx, const uint8_t raw[OABC_V1_SIZE])
{
    struct fixture *fixture = ctx;
    memcpy(fixture->control, raw, OABC_V1_SIZE);
    return 0;
}

static int launch(void *ctx, const struct oab_entry *entry)
{
    struct fixture *fixture = ctx;
    fixture->selected = entry->id;
    return 0;
}

static void draw(void *ctx, const struct oab_picker_view *view)
{
    struct fixture *fixture = ctx;
    oab_graphics_draw(&fixture->graphics, view);
}

int main(void)
{
    struct fixture fixture = {0};
    struct oab_picker_session session;
    struct oab_framebuffer surface = { pixels, 42, STRIDE, WIDTH, HEIGHT, false };
    const unsigned options = OAB_GFX_OPTION(OAB_GFX_TEXT) | OAB_GFX_OPTION(OAB_GFX_RESTART) |
                             OAB_GFX_OPTION(OAB_GFX_SHUTDOWN);
    assert(!oab_graphics_init(&fixture.graphics, &surface, options));
    surface.bytes = sizeof(pixels);
    assert(oab_graphics_init(&fixture.graphics, &surface, options));
    memset(pixels, 0x5a, sizeof(pixels));

    const struct oab_backend_ops backend = {
        .ctx = &fixture, .control_read = read_control,
        .control_write_verified = write_control, .launch = launch,
    };
    const struct oab_ui_ops ui = { .ctx = &fixture, .draw_frame = draw };
    const struct oab_picker_config config = {
        .manifest = &oab_cm5_manifest, .flavor = OAB_CTRL_FLAVOR_OABC_V1, .countdown_sec = -1,
    };
    assert(oab_picker_init(&session, &config, &backend, &ui) == OAB_PICK_OK);
    assert(pixels[0] == 0 && pixels[3] == 255);
    assert(oab_picker_poll(&session, 0) == OAB_PR_RUNNING);
    assert(oab_graphics_feed(&fixture.graphics, &session, OAB_EVT_PREV, 50) == OAB_GFX_NONE);
    assert(fixture.graphics.options_tile && session.view.focus == 0);
    assert(!session.view.countdown_active);
    assert(oab_graphics_feed(&fixture.graphics, &session, OAB_EVT_CONFIRM, 100) == OAB_GFX_NONE);
    assert(fixture.graphics.in_options && fixture.graphics.option_focus == 0);
    assert(oab_graphics_feed(&fixture.graphics, &session, OAB_EVT_NEXT, 150) == OAB_GFX_NONE);
    assert(oab_graphics_feed(&fixture.graphics, &session, OAB_EVT_NEXT, 200) == OAB_GFX_NONE);
    assert(oab_graphics_feed(&fixture.graphics, &session, OAB_EVT_CONFIRM, 250) == OAB_GFX_RESTART);
    assert(!fixture.graphics.in_options && fixture.selected == NULL);
    assert(oab_graphics_feed(&fixture.graphics, &session, OAB_EVT_NEXT, 300) == OAB_GFX_NONE);
    assert(oab_graphics_feed(&fixture.graphics, &session, OAB_EVT_CONFIRM, 350) == OAB_GFX_NONE);
    assert(fixture.selected != NULL && strcmp(fixture.selected, "ubuntu") == 0);
    oab_picker_deinit(&session);

    for (unsigned y = 0; y < HEIGHT; ++y) {
        for (unsigned x = WIDTH * 4; x < STRIDE; ++x) assert(pixels[y * STRIDE + x] == 0x5a);
    }
    puts("Graphical picker: framebuffer bounds, Options navigation and OS selection passed");
    return 0;
}
