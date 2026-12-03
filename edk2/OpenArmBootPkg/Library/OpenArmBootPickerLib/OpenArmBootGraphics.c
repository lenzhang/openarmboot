/* SPDX-License-Identifier: BSD-2-Clause-Patent */
#include "../../Include/Library/OpenArmBootGraphics.h"

/* The layout follows the Piano picker: centered volumes, a dark focus rim,
 * an independent Options page and a small countdown beneath the volume row. */
enum { CANVAS_W = 1024, CANVAS_H = 768, PAGE_SIZE = 5 };
enum { PAPER = 0xf5f5f7, MUTED = 0x9b9ba0, HINT = 0xa9a9ae, CARD = 0x1c1c1e, RIM = 0x3a3a3c };

/* Original, compact 5x7 ASCII glyphs for machines without a firmware font. */
static const uint8_t letters[][7] = {
    {14,17,17,31,17,17,17}, {30,17,17,30,17,17,30}, {14,17,16,16,16,17,14},
    {30,17,17,17,17,17,30}, {31,16,16,30,16,16,31}, {31,16,16,30,16,16,16},
    {14,17,16,23,17,17,15}, {17,17,17,31,17,17,17}, {14,4,4,4,4,4,14},
    {7,2,2,2,18,18,12}, {17,18,20,24,20,18,17}, {16,16,16,16,16,16,31},
    {17,27,21,21,17,17,17}, {17,25,21,19,17,17,17}, {14,17,17,17,17,17,14},
    {30,17,17,30,16,16,16}, {14,17,17,17,21,18,13}, {30,17,17,30,20,18,17},
    {15,16,16,14,1,1,30}, {31,4,4,4,4,4,4}, {17,17,17,17,17,17,14},
    {17,17,17,17,17,10,4}, {17,17,17,21,21,27,17}, {17,17,10,4,10,17,17},
    {17,17,10,4,4,4,4}, {31,1,2,4,8,16,31},
};

static const uint8_t digits[][7] = {
    {14,17,19,21,25,17,14}, {4,12,4,4,4,4,14}, {14,17,1,2,4,8,31},
    {30,1,1,14,1,1,30}, {2,6,10,18,31,2,2}, {31,16,16,30,1,1,30},
    {14,16,16,30,17,17,14}, {31,1,2,4,8,8,8}, {14,17,17,14,17,17,14},
    {14,17,17,15,1,1,14},
};

static unsigned glyph(char c, unsigned row)
{
    if (c >= 'a' && c <= 'z') c -= 'a' - 'A';
    if (c >= 'A' && c <= 'Z') return letters[c - 'A'][row];
    if (c >= '0' && c <= '9') return digits[c - '0'][row];
    if (c == '/') return 1u << (row * 4u / 6u);
    if (c == '-') return row == 3 ? 14u : 0u;
    if (c == '.') return row == 6 ? 4u : 0u;
    if (c == ':') return (row == 2 || row == 5) ? 4u : 0u;
    return 0;
}

static void span(const struct oab_framebuffer *s, unsigned y, unsigned x,
                 unsigned end, uint32_t color)
{
    uint8_t *pixel = s->pixels + (size_t)y * s->stride + 4u * x;
    const uint8_t r = (uint8_t)(color >> 16), b = (uint8_t)color;
    for (; x < end; ++x, pixel += 4) {
        pixel[0] = s->rgb ? r : b;
        pixel[1] = (uint8_t)(color >> 8);
        pixel[2] = s->rgb ? b : r;
        pixel[3] = 255;
    }
}

static unsigned sx(const struct oab_graphics *g, unsigned value)
{
    return g->margin_x + value * g->canvas_width / CANVAS_W;
}

static unsigned sy(const struct oab_graphics *g, unsigned value)
{
    return g->margin_y + value * g->canvas_height / CANVAS_H;
}

/* All drawing rectangles are expressed in the bounded design grid. */
static void box(const struct oab_graphics *g, unsigned x, unsigned y,
                unsigned w, unsigned h, unsigned radius, uint32_t color)
{
    const unsigned x0 = sx(g, x), x1 = sx(g, x + w);
    const unsigned y0 = sy(g, y), y1 = sy(g, y + h);
    unsigned r = radius * g->canvas_height / CANVAS_H;
    if (r > (x1 - x0) / 2) r = (x1 - x0) / 2;
    if (r > (y1 - y0) / 2) r = (y1 - y0) / 2;
    for (unsigned row = y0; row < y1; ++row) {
        unsigned edge = row - y0;
        if (edge > y1 - 1 - row) edge = y1 - 1 - row;
        unsigned inset = 0;
        if (edge < r) {
            const unsigned dy = r - edge;
            unsigned dx = r;
            while (dx * dx + dy * dy > r * r) --dx;
            inset = r - dx;
        }
        span(&g->surface, row, x0 + inset, x1 - inset, color);
    }
}

static void text(const struct oab_graphics *g, unsigned center, unsigned y,
                 unsigned space, unsigned size, const char *label, uint32_t color)
{
    const unsigned limit = space / (6 * size);
    unsigned n = 0;
    while (n < limit && label[n] != '\0') ++n;
    if (!n) return;
    const unsigned x0 = center - (6 * n - 1) * size / 2;
    for (unsigned i = 0; i < n; ++i) {
        const char c = i == n - 1 && label[n] != '\0' ? '.' : label[i];
        for (unsigned row = 0; row < 7; ++row) {
            const unsigned bits = glyph(c, row);
            for (unsigned col = 0; col < 5; ++col) {
                if (bits & (16u >> col))
                    box(g, x0 + (6 * i + col) * size, y + row * size, size, size, 0, color);
            }
        }
    }
}

static bool equal(const char *a, const char *b)
{
    if (a == 0) return false;
    while (*a && *a == *b) { ++a; ++b; }
    return *a == *b;
}

static void bitmap(const struct oab_graphics *g, unsigned x, unsigned y,
                   unsigned size, const uint8_t *rgba, uint32_t background)
{
    const unsigned x0 = sx(g, x), x1 = sx(g, x + size);
    const unsigned y0 = sy(g, y), y1 = sy(g, y + size);
    for (unsigned row = y0; row < y1; ++row) {
        const unsigned from_y = (row - y0) * OAB_BOOT_ICON_SIZE / (y1 - y0);
        for (unsigned col = x0; col < x1; ++col) {
            const unsigned from_x = (col - x0) * OAB_BOOT_ICON_SIZE / (x1 - x0);
            const uint8_t *p = rgba + 4u * (from_y * OAB_BOOT_ICON_SIZE + from_x);
            if (p[3] == 0) continue;
            const unsigned a = p[3], inverse = 255 - a;
            const unsigned r = (p[0] * a + ((background >> 16) & 255u) * inverse + 127) / 255;
            const unsigned green = (p[1] * a + ((background >> 8) & 255u) * inverse + 127) / 255;
            const unsigned b = (p[2] * a + (background & 255u) * inverse + 127) / 255;
            span(&g->surface, row, col, col + 1, (r << 16) | (green << 8) | b);
        }
    }
}

/* Neutral, original shapes, with no platform logo or font dependencies. */
static void icon(const struct oab_graphics *g, unsigned x, unsigned y,
                 unsigned size, const struct oab_entry *entry, bool focused)
{
    if (entry != 0) {
        for (size_t i = 0; i < g->icon_count; ++i) {
            if (g->icons[i].rgba != 0 && equal(g->icons[i].id, entry->id)) {
                bitmap(g, x, y, size, g->icons[i].rgba, focused ? CARD : 0);
                return;
            }
        }
    }
    const unsigned gap = size / 12, half = (size - gap) / 2;
    if (entry == 0 || entry->type == OAB_ENTRY_WINDOWS) {
        const uint32_t color = entry == 0 ? 0x9b9ba0 : 0x81a9e1;
        box(g, x, y, half, half, gap, color);
        box(g, x + half + gap, y, half, half, gap, color);
        box(g, x, y + half + gap, half, half, gap, color);
        box(g, x + half + gap, y + half + gap, half, half, gap, color);
    } else if (equal(entry->id, "ubuntu")) {
        for (unsigned line = 0; line < size; ++line) {
            const unsigned width = line < size / 2 ? line : line - size / 10;
            if (line < size / 2 || line >= size * 3 / 5)
                box(g, x + (size - width) / 2, y + line, width, 1, 0,
                    line < size / 2 ? 0xf4a36a : 0xc87b51);
        }
    } else if (entry->type == OAB_ENTRY_XNU) {
        for (unsigned line = 0; line < size; ++line) {
            const unsigned half_width = line < size / 2 ? line : size - line;
            box(g, x + size / 2 - half_width, y + line, half_width, 1, 0, 0x95bff4);
            box(g, x + size / 2, y + line, half_width, 1, 0, 0x689cde);
        }
    } else if (entry->type == OAB_ENTRY_ANDROID || equal(entry->id, "android")) {
        for (unsigned i = 0; i < 3; ++i) {
            const unsigned height = (i + 2) * size / 4;
            box(g, x + i * size / 3, y + size - height, size / 4, height, gap, 0x82cfb6);
        }
    } else {
        box(g, x, y + size / 8, size, size * 3 / 4, gap, 0x69b9a1);
        box(g, x + size / 4, y + size / 4, size / 2, size / 2, gap, 0x233a36);
        box(g, x + size * 3 / 8, y + size * 3 / 8, size / 4, size / 4, gap / 2, 0xb9e1d2);
    }
}

static const struct {
    enum oab_graphics_action action;
    const char *title;
} settings[] = {
    { OAB_GFX_BACK, "Return" }, { OAB_GFX_ADVANCED, "Boot entries" },
    { OAB_GFX_TEXT, "Text mode" }, { OAB_GFX_RESTART, "Restart" },
    { OAB_GFX_SHUTDOWN, "Power off" },
};

static unsigned settings_count(const struct oab_graphics *g)
{
    unsigned n = 0;
    for (unsigned i = 0; i < sizeof(settings) / sizeof(settings[0]); ++i)
        if (g->options & OAB_GFX_OPTION(settings[i].action)) ++n;
    return n;
}

static unsigned setting_index(const struct oab_graphics *g, unsigned index)
{
    for (unsigned i = 0; i < sizeof(settings) / sizeof(settings[0]); ++i) {
        if (!(g->options & OAB_GFX_OPTION(settings[i].action))) continue;
        if (index == 0) return i;
        --index;
    }
    return 0;
}

bool oab_graphics_init(struct oab_graphics *g, const struct oab_framebuffer *s,
                       unsigned options)
{
    if (g == 0 || s == 0 || s->pixels == 0 || s->width < 320 || s->height < 240 ||
        s->width > 32768 || s->height > 32768) return false;
    const size_t row = (size_t)s->width * 4u;
    if (s->stride < row || s->bytes < row ||
        s->stride > (s->bytes - row) / (s->height - 1u)) return false;

    g->surface = *s;
    g->canvas_width = s->width;
    g->canvas_height = s->width * CANVAS_H / CANVAS_W;
    if (g->canvas_height > s->height) {
        g->canvas_height = s->height;
        g->canvas_width = s->height * CANVAS_W / CANVAS_H;
    }
    g->margin_x = (s->width - g->canvas_width) / 2;
    g->margin_y = (s->height - g->canvas_height) / 2;
    g->options = options | OAB_GFX_OPTION(OAB_GFX_BACK);
    g->icons = 0;
    g->icon_count = 0;
    g->options_tile = false;
    g->in_options = false;
    g->option_focus = 0;
    g->painted = false;
    g->timer_start = 0;
    return true;
}

void oab_graphics_set_icons(struct oab_graphics *g, const struct oab_boot_icon *icons, size_t count)
{
    g->icons = icons;
    g->icon_count = icons == 0 ? 0 : count;
    g->painted = false;
}

void oab_graphics_draw(struct oab_graphics *g, const struct oab_picker_view *v)
{
    const bool settings_page = g->in_options;
    const bool has_options = !v->full_menu && !settings_page;
    const size_t available = settings_page ? settings_count(g) : v->count + has_options;
    const size_t focus = settings_page ? g->option_focus : g->options_tile && has_options ? v->count : v->focus;
    const size_t first = focus / PAGE_SIZE * PAGE_SIZE;
    size_t count = available > first ? available - first : 0;
    if (count > PAGE_SIZE) count = PAGE_SIZE;

    const bool reset = !g->painted || g->last_options != settings_page ||
                       g->last_first != first || g->last_count != count || g->last_entries != v->entries;
    if (reset) {
        for (unsigned y = 0; y < g->surface.height; ++y) span(&g->surface, y, 0, g->surface.width, 0);
        if (settings_page) {
            icon(g, CANVAS_W / 2 - 34, 207, 68, 0, false);
            text(g, CANVAS_W / 2, 297, 300, 3, "Options", PAPER);
        }
        text(g, CANVAS_W / 2, 718, 940, 2,
             settings_page || v->full_menu ? "ARROWS SELECT   ENTER CONFIRM   ESC BACK" :
             "ARROWS SELECT   ENTER BOOT   ESC OPTIONS", HINT);
    }

    if (count != 0) {
        const unsigned pitch = count > 3 ? 920u / (unsigned)count : 243u;
        const unsigned width = pitch - 16u;
        const unsigned left = (CANVAS_W - (unsigned)count * pitch) / 2;
        for (size_t i = 0; i < count; ++i) {
            const size_t item = first + i;
            if (!reset && (focus == g->last_focus || (item != focus && item != g->last_focus))) continue;
            const unsigned middle = left + (unsigned)i * pitch + pitch / 2;
            const unsigned y = settings_page ? 384u : 270u;
            const unsigned height = settings_page ? 62u : 183u;
            const unsigned radius = settings_page ? 20u : 22u;
            box(g, middle - width / 2, y, width, height, 0, 0);
            if (focus == item) {
                box(g, middle - width / 2, y, width, height, radius, RIM);
                box(g, middle - width / 2 + 1, y + 1, width - 2, height - 2, radius - 1, CARD);
            }
            const struct oab_entry *entry = settings_page || item >= v->count ? 0 : v->entries[item];
            if (!settings_page) icon(g, middle - 44, 293, 88, entry, focus == item);
            const char *label = settings_page ? settings[setting_index(g, (unsigned)item)].title :
                                entry != 0 ? entry->title : "Options";
            text(g, middle, settings_page ? 408u : 405u, width - 12, 2, label, focus == item ? PAPER : MUTED);
        }
    }

    box(g, 0, 490, CANVAS_W, 111, 0, 0);
    if (v->countdown_active && !settings_page) {
        unsigned seconds = v->countdown_left_s > 0 ? (unsigned)v->countdown_left_s : 0;
        if (seconds > g->timer_start) g->timer_start = seconds;
        char number[11];
        unsigned position = sizeof(number) - 1, remaining = seconds;
        number[position] = '\0';
        do {
            number[--position] = (char)('0' + remaining % 10u);
            remaining /= 10u;
        } while (remaining);
        text(g, CANVAS_W / 2, 506, 160, 2, number + position, HINT);
        box(g, 434, 535, 156, 2, 0, CARD);
        if (g->timer_start != 0)
            box(g, 434, 535, (unsigned)(156ull * seconds / g->timer_start), 2, 0, HINT);
    }
    if (v->banner != 0) text(g, CANVAS_W / 2, 570, 940, 2, v->banner, 0xffbd86);
    g->painted = true;
    g->last_options = settings_page;
    g->last_first = first;
    g->last_count = count;
    g->last_focus = focus;
    g->last_entries = v->entries;
}

enum oab_graphics_action oab_graphics_feed(struct oab_graphics *g,
                                          struct oab_picker_session *s,
                                          enum oab_picker_event event, uint32_t now_ms)
{
    if (event == OAB_EVT_NONE || event == OAB_EVT_TICK) return OAB_GFX_NONE;
    if (g->in_options) {
        const unsigned n = settings_count(g);
        if (event == OAB_EVT_NEXT) g->option_focus = (g->option_focus + 1) % n;
        if (event == OAB_EVT_PREV) g->option_focus = (g->option_focus + n - 1) % n;
        if (event == OAB_EVT_BACK || event == OAB_EVT_CONFIRM) {
            const enum oab_graphics_action action = event == OAB_EVT_BACK ? OAB_GFX_BACK :
                                                    settings[setting_index(g, g->option_focus)].action;
            g->in_options = false;
            g->options_tile = false;
            if (action == OAB_GFX_ADVANCED) oab_picker_feed(s, OAB_EVT_BACK, now_ms);
            oab_graphics_draw(g, &s->view);
            return action;
        }
    } else if (s->view.full_menu) {
        oab_picker_feed(s, event, now_ms);
    } else if (event == OAB_EVT_BACK || (g->options_tile && event == OAB_EVT_CONFIRM)) {
        g->in_options = true;
        g->option_focus = 0;
        oab_picker_feed(s, OAB_EVT_PAUSE, now_ms);
    } else if (g->options_tile && (event == OAB_EVT_NEXT || event == OAB_EVT_PREV)) {
        g->options_tile = false;
        const size_t desired = event == OAB_EVT_NEXT ? 0 : s->view.count - 1;
        if (s->view.focus != desired) oab_picker_feed(s, event, now_ms);
    } else if ((event == OAB_EVT_NEXT && s->view.focus + 1 == s->view.count) ||
               (event == OAB_EVT_PREV && s->view.focus == 0)) {
        g->options_tile = true;
        oab_picker_feed(s, OAB_EVT_PAUSE, now_ms);
    } else {
        oab_picker_feed(s, event, now_ms);
    }
    if (!s->dispatch_terminal) oab_graphics_draw(g, &s->view);
    return OAB_GFX_NONE;
}
