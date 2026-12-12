#include <vitasdk.h>
#include <vita2d.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "online.h"
#include "setup.h"
#include "buttons.h"
#include "taiconfig.h"

#define TAI_DIR      "ur0:tai"
#define UR0_CONFIG   "ur0:tai/config.txt"
#define UX0_CONFIG   "ux0:tai/config.txt"      // taiHEN reads this one instead, if it exists
#define BUNDLED      "app0:plugins/"
#define CONFIG_MAX   (64 * 1024)

// ---------------------------------------------------------------- files

// The whole file, with a 0 after it. NULL if it can't be read.
static unsigned char *read_file(const char *path, int *size) {
    SceUID fd = sceIoOpen(path, SCE_O_RDONLY, 0);
    if (fd < 0)
        return NULL;
    int length = sceIoLseek32(fd, 0, SCE_SEEK_END);
    sceIoLseek32(fd, 0, SCE_SEEK_SET);
    unsigned char *data = length >= 0 && length < 4 * 1024 * 1024 ? malloc(length + 1) : NULL;
    if (data && sceIoRead(fd, data, length) != length) {
        free(data);
        data = NULL;
    }
    sceIoClose(fd);
    if (data) {
        data[length] = 0;
        if (size)
            *size = length;
    }
    return data;
}

static int exists(const char *path) {
    SceIoStat st;
    return sceIoGetstat(path, &st) >= 0;
}

static int holds(const char *path, const void *data, int size) {
    int length = 0;
    unsigned char *now = read_file(path, &length);
    int same = now && length == size && memcmp(now, data, size) == 0;
    free(now);
    return same;
}

// Writes beside the file, checks what was written, and only then swaps it in, so a
// failure leaves the old file as it was.
static int write_file(const char *path, const void *data, int size) {
    char fresh[128], old[128];
    snprintf(fresh, sizeof(fresh), "%s.new", path);
    snprintf(old, sizeof(old), "%s.old", path);
    SceUID fd = sceIoOpen(fresh, SCE_O_WRONLY | SCE_O_CREAT | SCE_O_TRUNC, 0777);
    if (fd < 0)
        return 0;
    int written = sceIoWrite(fd, data, size);
    if (sceIoClose(fd) < 0 || written != size || !holds(fresh, data, size)) {
        sceIoRemove(fresh);
        return 0;
    }
    sceIoRemove(old);
    int had = exists(path);
    if (had && sceIoRename(path, old) < 0) {
        sceIoRemove(fresh);
        return 0;
    }
    if (sceIoRename(fresh, path) < 0) {
        if (had)
            sceIoRename(old, path);
        return 0;
    }
    sceIoRemove(old);
    return 1;
}

// ---------------------------------------------------------------- the Vita's settings

static const char *active_config(void) {
    return exists(UX0_CONFIG) ? UX0_CONFIG : UR0_CONFIG;
}

static int loads(const char *file) {
    char *config = (char *)read_file(active_config(), NULL);
    int result = config && tai_loads(config, file);
    free(config);
    return result;
}

int setup_installed(void) {
    return loads(PLUGIN_FILE) && exists(TAI_DIR "/" PLUGIN_FILE);
}

// Changes one config file, keeping a copy of how it was.
static int change_config(const char *path, int plugin, int cover) {
    int size = 0;
    char *before = (char *)read_file(path, &size);
    if (!before || size >= CONFIG_MAX || (int)strlen(before) != size) {
        free(before);
        return 0;               // never replace settings we couldn't read properly
    }
    static char after[CONFIG_MAX + 256];
    int length = tai_edit(before, plugin, cover, after, sizeof(after));
    int ok = length >= 0;
    if (ok && (length != size || memcmp(before, after, size) != 0)) {
        char backup[128];
        snprintf(backup, sizeof(backup), "%s.val-backup", path);
        ok = write_file(backup, before, size) && write_file(path, after, length);
    }
    free(before);
    return ok;
}

static int change_settings(int plugin, int cover) {
    if (!exists(UR0_CONFIG) && !exists(UX0_CONFIG))
        return 0;
    // both, so it doesn't matter which one taiHEN ends up reading
    if (exists(UR0_CONFIG) && !change_config(UR0_CONFIG, plugin, cover))
        return 0;
    if (exists(UX0_CONFIG) && !change_config(UX0_CONFIG, plugin, cover))
        return 0;
    return 1;
}

// ---------------------------------------------------------------- install, update, remove

static const char *install(const unsigned char *plugin, int plugin_size,
                           const unsigned char *cover, int cover_size, int want_cover) {
    sceIoMkdir(TAI_DIR, 0777);
    if (!write_file(TAI_DIR "/" PLUGIN_FILE, plugin, plugin_size))
        return "Couldn't copy the plugin. Nothing was switched on.";
    if (want_cover && !write_file(TAI_DIR "/" COVER_FILE, cover, cover_size))
        return "Couldn't copy the black cover. Your settings were not changed.";
    if (!change_settings(1, want_cover))
        return "Couldn't change your plugin settings (ur0:tai/config.txt).";
    if (!want_cover)
        sceIoRemove(TAI_DIR "/" COVER_FILE);
    return NULL;
}

static const char *install_bundled(int want_cover) {
    int plugin_size = 0, cover_size = 0;
    unsigned char *plugin = read_file(BUNDLED PLUGIN_FILE, &plugin_size);
    unsigned char *cover = read_file(BUNDLED COVER_FILE, &cover_size);
    const char *problem = plugin && cover ? install(plugin, plugin_size, cover, cover_size, want_cover)
                                          : "This app is damaged. Install it again.";
    free(plugin);
    free(cover);
    return problem;
}

static const char *install_online(const Release *plugin, const Release *cover, int want_cover) {
    Download p = { 0 }, c = { 0 };
    // both downloads before anything is changed
    const char *problem = "The download failed. Nothing was changed.";
    if (online_get(plugin, PLUGIN_FILE, &p) && (!want_cover || online_get(cover, COVER_FILE, &c)))
        problem = install(p.data, (int)p.size, c.data, (int)c.size, want_cover);
    free(p.data);
    free(c.data);
    return problem;
}

static const char *uninstall(void) {
    // out of the settings first: a plugin that is listed but missing is untidy
    if (!change_settings(0, 0))
        return "Couldn't change your plugin settings. Nothing was removed.";
    sceIoRemove(TAI_DIR "/" PLUGIN_FILE);
    sceIoRemove(TAI_DIR "/" COVER_FILE);
    return NULL;
}

static int matches_bundled(const char *file) {
    char mine[64], theirs[64];
    snprintf(mine, sizeof(mine), BUNDLED "%s", file);
    snprintf(theirs, sizeof(theirs), TAI_DIR "/%s", file);
    int size = 0;
    unsigned char *data = read_file(mine, &size);
    int same = data && holds(theirs, data, size);
    free(data);
    return same;
}

// ---------------------------------------------------------------- the screen

#define WHITE  RGBA8(0xFF, 0xFF, 0xFF, 0xFF)
#define GRAY   RGBA8(0xAA, 0xAA, 0xAA, 0xFF)
#define DIM    RGBA8(0x66, 0x66, 0x66, 0xFF)
#define GREEN  RGBA8(0x44, 0xFF, 0x88, 0xFF)
#define AMBER  RGBA8(0xFF, 0xC0, 0x40, 0xFF)
#define HEADER RGBA8(0x16, 0x21, 0x3E, 0xFF)
#define CHOSEN RGBA8(0x0F, 0x3A, 0x7F, 0xFF)

enum { ROW_INSTALL, ROW_COVER, ROW_ONLINE, ROW_REMOVE, ROWS };
enum { ASK_NOTHING, ASK_REMOVE, ASK_DOWNLOAD, ASK_RESTART };

static struct {
    int installed, cover_on, current;       // how things are now
    int want_cover;
    int row, ask;
    char message[160];
    Release plugin, cover;                  // the newer version found online
} s;

static void look(void) {
    s.installed = setup_installed();
    s.cover_on = s.installed && loads(COVER_FILE) && exists(TAI_DIR "/" COVER_FILE);
    s.current = s.installed && matches_bundled(PLUGIN_FILE) && (!s.cover_on || matches_bundled(COVER_FILE));
}

static void draw(vita2d_pgf *pgf) {
    vita2d_start_drawing();
    vita2d_clear_screen();
    vita2d_draw_rectangle(0, 0, 960, 80, HEADER);
    vita2d_pgf_draw_text(pgf, 24, 40, WHITE, 1.2f, "Install / Update");

    const char *state = !s.installed ? "Plugins not installed"
                      : s.current ? "Plugins installed, version " VAL_VERSION
                                  : "Plugins installed, but not the version in this app";
    vita2d_pgf_draw_text(pgf, 24, 68, s.current ? GREEN : AMBER, 0.8f, state);

    char first[80], second[80];
    snprintf(first, sizeof(first), "%s version " VAL_VERSION,
             !s.installed ? "Install" : s.current ? "Reinstall" : "Update to");
    snprintf(second, sizeof(second), "Black cover over LiveArea: %s", s.want_cover ? "ON" : "OFF");
    const char *rows[ROWS] = { first, second, "Check online for a newer version", "Uninstall" };
    for (int i = 0; i < ROWS; i++) {
        int y = 130 + i * 56;
        if (i == s.row)
            vita2d_draw_rectangle(0, y - 34, 960, 50, CHOSEN);
        int usable = i != ROW_REMOVE || s.installed;
        vita2d_pgf_draw_text(pgf, 24, y, !usable ? DIM : i == s.row ? WHITE : GRAY, 1.0f, rows[i]);
    }

    if (s.row == ROW_COVER)
    {
        char hint[96];
        snprintf(hint, sizeof(hint), "Press %s to change it, then choose Install or Update to apply.", NAME_CONFIRM);
        vita2d_pgf_draw_text(pgf, 24, 390, DIM, 0.85f, hint);
    }
    vita2d_pgf_draw_text(pgf, 24, 440, s.ask ? AMBER : WHITE, 1.0f, s.message);
    char footer[80];
    snprintf(footer, sizeof(footer), "Up/Down: Move   %s: Select   %s: Back", NAME_CONFIRM, NAME_CANCEL);
    vita2d_pgf_draw_text(pgf, 24, 534, DIM, 0.75f, footer);
    vita2d_end_drawing();
    vita2d_swap_buffers();
}

// Shows a message before something that takes a while.
static void busy(vita2d_pgf *pgf, const char *message) {
    snprintf(s.message, sizeof(s.message), "%s", message);
    s.ask = ASK_NOTHING;
    for (int i = 0; i < 2; i++)
        draw(pgf);
}

static void finished(const char *problem, const char *done) {
    look();
    if (problem) {
        snprintf(s.message, sizeof(s.message), "%s", problem);
        s.ask = ASK_NOTHING;
    } else {
        snprintf(s.message, sizeof(s.message), "%s Press %s to restart your Vita.", done, NAME_CONFIRM);
        s.ask = ASK_RESTART;
    }
}

static void choose(vita2d_pgf *pgf) {
    s.message[0] = 0;
    if (s.row == ROW_INSTALL) {
        busy(pgf, "Installing...");
        finished(install_bundled(s.want_cover), "Installed.");
    } else if (s.row == ROW_COVER) {
        s.want_cover = !s.want_cover;
    } else if (s.row == ROW_ONLINE) {
        busy(pgf, "Checking...");
        int found = online_check(&s.plugin, &s.cover);
        if (found == ONLINE_NEWER) {
            snprintf(s.message, sizeof(s.message), "Version %s is out. Press %s to download and install it.",
                     s.plugin.tag + (s.plugin.tag[0] == 'v'), NAME_CONFIRM);
            s.ask = ASK_DOWNLOAD;
        } else {
            snprintf(s.message, sizeof(s.message), "%s",
                     found == ONLINE_CURRENT ? "There is no newer version."
                     : found == ONLINE_OFFLINE ? "Connect to Wi-Fi first."
                                               : "Couldn't check. Try again later.");
        }
    } else if (s.installed) {
        snprintf(s.message, sizeof(s.message), "Remove Vita Auto Launcher? Press %s again to remove it.", NAME_CONFIRM);
        s.ask = ASK_REMOVE;
    }
}

void setup_screen(vita2d_pgf *pgf) {
    memset(&s, 0, sizeof(s));
    look();
    s.want_cover = !s.installed || s.cover_on;

    SceCtrlData pad, old;
    sceCtrlPeekBufferPositive(0, &old, 1);
    while (1) {
        sceCtrlPeekBufferPositive(0, &pad, 1);
        unsigned pressed = pad.buttons & ~old.buttons;
        old = pad;

        if (pressed & BTN_CANCEL) {
            if (!s.ask)
                return;
            s.ask = ASK_NOTHING;                // "no"
            s.message[0] = 0;
        } else if (pressed & (SCE_CTRL_UP | SCE_CTRL_DOWN)) {
            s.row = (s.row + ((pressed & SCE_CTRL_UP) ? ROWS - 1 : 1)) % ROWS;
            s.ask = ASK_NOTHING;
            s.message[0] = 0;
        } else if (pressed & BTN_CONFIRM) {
            if (s.ask == ASK_RESTART) {
                scePowerRequestColdReset();
            } else if (s.ask == ASK_REMOVE) {
                busy(pgf, "Removing...");
                finished(uninstall(), "Removed.");
            } else if (s.ask == ASK_DOWNLOAD) {
                busy(pgf, "Downloading...");
                finished(install_online(&s.plugin, &s.cover, s.want_cover), "Updated.");
            } else {
                choose(pgf);
            }
            sceCtrlPeekBufferPositive(0, &old, 1);      // forget presses made while busy
        }
        draw(pgf);
    }
}
