/* SPDX-License-Identifier: BSD-2-Clause-Patent */
#define _POSIX_C_SOURCE 200809L
#define _GNU_SOURCE

#include <poll.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <syslog.h>
#include <termios.h>
#include <time.h>
#include <unistd.h>
#ifdef __linux__
#include <fcntl.h>
#include <linux/fb.h>
#include <linux/kd.h>
#include <linux/reboot.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/syscall.h>
#endif

#include "../../edk2/OpenArmBootPkg/Include/Library/OpenArmBootGraphics.h"
#define OAB_CM5_LINUX_CONSOLE
#include "oab_cm5_profile.h"

#define CM5_ENTRY_COUNT (sizeof(oab_cm5_entries) / sizeof(oab_cm5_entries[0]))

struct console {
    uint8_t control[OABC_V1_SIZE];
    const struct oab_entry *selected;
    int shown;
    int early;
    bool graphical;
    enum oab_graphics_action action;
    struct oab_graphics graphics;
#ifdef __linux__
    void *mapping;
    size_t mapping_size;
    int saved_kd_mode;
    uint8_t icon_pixels[CM5_ENTRY_COUNT][OAB_BOOT_ICON_BYTES];
    struct oab_boot_icon icons[CM5_ENTRY_COUNT];
#endif
};

static void record_status(const struct console *console, const char *message)
{
    if (console->early) {
        FILE *log = fopen("/run/openarmboot-early.log", "a");
        if (log != NULL) {
            fprintf(log, "%s\n", message);
            fclose(log);
        }
    } else {
        syslog(LOG_INFO, "%s", message);
    }
}

static void open_framebuffer(struct console *console, const struct oab_manifest *manifest)
{
#ifdef __linux__
    const char *tty = ttyname(STDIN_FILENO);
    if (!console->early || tty == NULL || strcmp(tty, "/dev/tty1") != 0) return;

    int fd = open("/dev/fb0", O_RDWR | O_CLOEXEC);
    if (fd == -1) return;
    struct fb_fix_screeninfo fixed;
    struct fb_var_screeninfo var;
    if (ioctl(fd, FBIOGET_FSCREENINFO, &fixed) == -1 ||
        ioctl(fd, FBIOGET_VSCREENINFO, &var) == -1 ||
        fixed.type != FB_TYPE_PACKED_PIXELS || fixed.visual != FB_VISUAL_TRUECOLOR ||
        var.bits_per_pixel != 32 || var.nonstd || var.grayscale ||
        var.red.length != 8 || var.green.length != 8 || var.blue.length != 8 ||
        var.red.msb_right || var.green.msb_right || var.blue.msb_right ||
        var.green.offset != 8 || !((var.red.offset == 16 && var.blue.offset == 0) ||
                                  (var.red.offset == 0 && var.blue.offset == 16)) ||
        (var.transp.length && (var.transp.length != 8 || var.transp.offset != 24)) ||
        !fixed.line_length || var.xoffset > fixed.line_length / 4u ||
        var.xres > fixed.line_length / 4u - var.xoffset ||
        var.yoffset > fixed.smem_len / fixed.line_length ||
        ioctl(STDIN_FILENO, KDGETMODE, &console->saved_kd_mode) == -1) {
        close(fd);
        return;
    }

    size_t offset = (size_t)var.yoffset * fixed.line_length;
    if ((size_t)var.xoffset * 4u >= fixed.smem_len - offset) {
        close(fd);
        return;
    }
    offset += (size_t)var.xoffset * 4u;
    void *pixels = mmap(NULL, fixed.smem_len, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    close(fd);
    if (pixels == MAP_FAILED) return;
    const struct oab_framebuffer surface = {
        .pixels = (uint8_t *)pixels + offset,
        .bytes = fixed.smem_len - offset,
        .stride = fixed.line_length,
        .width = var.xres,
        .height = var.yres,
        .rgb = var.red.offset == 0,
    };

    const unsigned options = OAB_GFX_OPTION(OAB_GFX_RESTART) |
                             OAB_GFX_OPTION(OAB_GFX_SHUTDOWN) | OAB_GFX_OPTION(OAB_GFX_TEXT);
    if (!oab_graphics_init(&console->graphics, &surface, options) ||
        ioctl(STDIN_FILENO, KDSETMODE, KD_GRAPHICS) == -1) {
        munmap(pixels, fixed.smem_len);
        return;
    }
    console->mapping = pixels;
    console->mapping_size = fixed.smem_len;
    console->graphical = true;
    size_t count = 0;
    for (size_t i = 0; i < manifest->entry_count; ++i) {
        const char *id = manifest->entries[i].id;
        char path[64];
        snprintf(path, sizeof(path), "/usr/share/openarmboot/icons/%s.rgba", id);
        FILE *file = fopen(path, "rb");
        if (file == NULL) continue;
        if (fread(console->icon_pixels[count], 1, OAB_BOOT_ICON_BYTES, file) == OAB_BOOT_ICON_BYTES &&
            fgetc(file) == EOF && !ferror(file)) {
            console->icons[count] = (struct oab_boot_icon){ id, console->icon_pixels[count] };
            ++count;
        }
        fclose(file);
    }
    oab_graphics_set_icons(&console->graphics, console->icons, count);
    if (count != 0) record_status(console, "Loaded distribution icons");
#else
    (void)console;
    (void)manifest;
#endif
}

static void close_framebuffer(struct console *console)
{
#ifdef __linux__
    if (console->graphical) {
        (void)ioctl(STDIN_FILENO, KDSETMODE, console->saved_kd_mode);
        munmap(console->mapping, console->mapping_size);
    }
#endif
    console->graphical = false;
}

static int read_control(void *ctx, uint8_t raw[OABC_V1_SIZE])
{
    struct console *console = ctx;
    memcpy(raw, console->control, OABC_V1_SIZE);
    return 0;
}

static int write_control(void *ctx, const uint8_t raw[OABC_V1_SIZE])
{
    struct console *console = ctx;
    memcpy(console->control, raw, OABC_V1_SIZE);
    return memcmp(console->control, raw, OABC_V1_SIZE);
}

static int select_entry(void *ctx, const struct oab_entry *entry)
{
    struct console *console = ctx;
    char message[64];
    console->selected = entry;
    snprintf(message, sizeof(message), "Selected %s", entry->title);
    record_status(console, message);
    return 0;
}

static void draw_frame(void *ctx, const struct oab_picker_view *view)
{
    struct console *console = ctx;
    if (console->graphical) {
        oab_graphics_draw(&console->graphics, view);
        if (!console->shown) {
            record_status(console, "OpenArmBoot graphical menu displayed on the framebuffer");
            console->shown = 1;
        }
        return;
    }
    printf("\033[2J\033[H\n  \033[1mOpenArmBoot\033[0m\n\n");
    for (size_t i = 0; i < view->count; ++i) {
        printf("  %s %zu  %s\n", view->focus == i ? ">" : " ",
               i + 1u, view->entries[i]->title);
    }
    printf("\n  1-%zu: choose     Arrows and Enter: choose\n", view->count);
    if (view->countdown_active) {
        printf("\n  Starting Raspberry Pi OS automatically...\n");
    }
    fflush(stdout);
    if (!console->shown) {
        record_status(console, "OpenArmBoot menu displayed on the Linux console");
        console->shown = 1;
    }
}

static uint32_t now_ms(void)
{
    struct timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);
    return (uint32_t)((uint64_t)now.tv_sec * 1000u + (uint64_t)now.tv_nsec / 1000000u);
}

static void feed(struct console *console, struct oab_picker_session *session,
                 enum oab_picker_event event, uint32_t stamp)
{
    if (!console->graphical) {
        oab_picker_feed(session, event, stamp);
        return;
    }
    const enum oab_graphics_action action = oab_graphics_feed(&console->graphics, session, event, stamp);
    if (action == OAB_GFX_TEXT) {
        close_framebuffer(console);
        draw_frame(console, &session->view);
    } else if (action == OAB_GFX_RESTART || action == OAB_GFX_SHUTDOWN) {
        console->action = action;
        record_status(console, action == OAB_GFX_RESTART ? "Selected restart" : "Selected power off");
    }
}

static void handle_key(struct console *console, struct oab_picker_session *session,
                       unsigned char byte, int *escape)
{
    const uint32_t stamp = now_ms();
    if (*escape == 2) {
        *escape = 0;
        if (byte == 'A' || byte == 'D') {
            feed(console, session, OAB_EVT_PREV, stamp);
        } else if (byte == 'B' || byte == 'C') {
            feed(console, session, OAB_EVT_NEXT, stamp);
        }
        return;
    }
    if (*escape == 1 && (byte == '[' || byte == 'O')) {
        *escape = 2;
        return;
    }
    *escape = byte == '\033';
    if (byte >= '1' && (size_t)(byte - '1') < session->view.count &&
        (!console->graphical || !console->graphics.in_options)) {
        if (console->graphical) console->graphics.options_tile = false;
        size_t steps = ((size_t)(byte - '1') + session->view.count - session->view.focus)
                       % session->view.count;
        for (; steps > 0; --steps) {
            oab_picker_feed(session, OAB_EVT_NEXT, stamp);
        }
        oab_picker_feed(session, OAB_EVT_CONFIRM, stamp);
    } else if (byte == '\r' || byte == '\n' || byte == ' ') {
        feed(console, session, OAB_EVT_CONFIRM, stamp);
    } else if (console->graphical && (byte == '\b' || byte == '\177')) {
        feed(console, session, OAB_EVT_BACK, stamp);
    }
}

int main(int argc, char **argv)
{
    struct termios saved;
    const bool early = argc >= 2 && strcmp(argv[1], "--early") == 0;
    bool omarchy = false;
    bool gpt = false;
    if (early) {
        for (int i = 2; i < argc; ++i) {
            if (strcmp(argv[i], "--omarchy") == 0) omarchy = true;
            if (strcmp(argv[i], "--gpt") == 0) gpt = true;
        }
    }
    struct console console = { .early = early };
    struct oab_manifest manifest = oab_cm5_manifest;
    if (!gpt || !omarchy) --manifest.entry_count;
    struct oab_picker_session session;
    const struct oab_backend_ops backend = {
        .ctx = &console,
        .control_read = read_control,
        .control_write_verified = write_control,
        .launch = select_entry,
    };
    const struct oab_ui_ops ui = { .ctx = &console, .draw_frame = draw_frame };
    const struct oab_picker_config config = {
        .manifest = &manifest,
        .flavor = OAB_CTRL_FLAVOR_OABC_V1,
        .countdown_sec = -1,
    };

    if (tcgetattr(STDIN_FILENO, &saved) != 0) {
        if (console.early) {
            perror("OpenArmBoot: cannot read terminal settings");
        }
        return 0;
    }
    struct termios input = saved;
    input.c_lflag &= (tcflag_t)~(ICANON | ECHO);
    input.c_cc[VMIN] = 1;
    input.c_cc[VTIME] = 0;
    if (tcsetattr(STDIN_FILENO, TCSAFLUSH, &input) != 0) {
        if (console.early) {
            perror("OpenArmBoot: cannot set terminal mode");
        }
        return 0;
    }

    open_framebuffer(&console, &manifest);
    if (oab_picker_init(&session, &config, &backend, &ui) == OAB_PICK_OK) {
        struct pollfd fd = { .fd = STDIN_FILENO, .events = POLLIN };
        uint32_t last_input = now_ms();
        int escape = 0;
        while (now_ms() - last_input < 90000u && console.selected == NULL &&
               console.action == OAB_GFX_NONE) {
            (void)oab_picker_poll(&session, now_ms());
            if (console.selected != NULL) break;
            if (poll(&fd, 1, 100) > 0) {
                unsigned char byte;
                if ((fd.revents & POLLIN) == 0 || read(fd.fd, &byte, 1) != 1) {
                    break;
                }
                last_input = now_ms();
                handle_key(&console, &session, byte, &escape);
            } else if (escape) {
                if (escape == 1 && console.graphical) {
                    feed(&console, &session, OAB_EVT_BACK, now_ms());
                }
                escape = 0;
            }
        }
        oab_picker_deinit(&session);
    }

    close_framebuffer(&console);
    (void)tcsetattr(STDIN_FILENO, TCSAFLUSH, &saved);
    printf("\033[2J\033[H\n");
    if (console.action != OAB_GFX_NONE) {
#ifdef __linux__
        const int command = console.action == OAB_GFX_SHUTDOWN ?
                            LINUX_REBOOT_CMD_POWER_OFF : LINUX_REBOOT_CMD_RESTART;
        (void)syscall(SYS_reboot, LINUX_REBOOT_MAGIC1, LINUX_REBOOT_MAGIC2, command, NULL);
#endif
        perror("OpenArmBoot: power action failed");
        return 1;
    }
    if (console.selected != NULL && strcmp(console.selected->id, "raspios") != 0) {
        /* On GPT the Pi EEPROM counts EFI System partitions in order. */
        const char *partition = gpt && strcmp(console.selected->id, "ubuntu") == 0 ? "2" : "3";
        printf("  OpenArmBoot: starting %s...\n", console.selected->title);
        fflush(stdout);
        if (console.early) {
#ifdef __linux__
            (void)syscall(SYS_reboot, LINUX_REBOOT_MAGIC1, LINUX_REBOOT_MAGIC2,
                          LINUX_REBOOT_CMD_RESTART2, partition);
#endif
        } else {
            execl("/usr/bin/systemctl", "systemctl", "reboot", "--reboot-argument", partition, (char *)NULL);
        }
        perror("OpenArmBoot: could not request alternate OS boot");
        return 1;
    }
    printf("  OpenArmBoot: continuing to Raspberry Pi OS...\n");
    return 0;
}
