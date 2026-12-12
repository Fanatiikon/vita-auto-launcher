#include <vitasdk.h>
#include <taihen.h>
#include <libk/string.h>
#include <libk/stdio.h>
#include <psp2/vshbridge.h>
#include "../kernel/valcover.h"
#include "../kernel/valmenu.h"

// ValCover.skprx is optional. Calling into it when it isn't installed crashes, which
// here means crashing the home screen, so every call looks for it first.
static int cover_installed(void) {
    static int installed = -1;
    if (installed < 0) {
        int found[2] = { 0, 0 };
        installed = _vshKernelSearchModuleByName("ValCover", found) >= 0;
    }
    return installed;
}
static int cover_version;       // 0: none, or an older one

#define valCoverSetShell() (cover_installed() ? valCoverSetShell() : -1)
#define valCoverShow(ms) (cover_installed() ? valCoverShow(ms) : -1)
#define valCoverBoot(ms) (cover_installed() ? valCoverBoot(ms) : -1)
#define valCoverHide() (cover_installed() ? valCoverHide() : -1)
#define valCoverWatch(pid) (cover_installed() ? valCoverWatch(pid) : -1)

#define CONFIG_PATH    "ux0:/data/VitaAutoLauncher/config.txt"
#define DISABLE_PATH   "ux0:/data/VitaAutoLauncher/disabled"
#define BOOT_NOTE_DIR  "ux0:/data/VitaAutoLauncher/boot"
#define RETURN_PATH    "ux0:/data/VitaAutoLauncher/return"
#define NO_COVER_PATH  "ux0:/data/VitaAutoLauncher/nocover"
#define LAUNCHED_PATH  "ux0:/data/VitaAutoLauncher/launched"
#define PLAYED_PATH    "ux0:/data/VitaAutoLauncher/played.txt"
#define TIMING_PATH    "ux0:/data/VitaAutoLauncher/timing"
#define PLAYED_SAVE_US 30000000  // how often play time is written down (30 s)

#define COVER_MAX_MS   3000      // the black cover never stays longer than this
#define LIVEAREA_BUDDY "NPXS10079"
#define TITLEID_LEN    9
#define MAX_RUNNING    8

#define POLL_US          100000  // how often the foreground app is checked (100 ms)
#define EXIT_WAIT_POLLS  18      // checks on an empty LiveArea before redirecting (1.8 s):
                                 // closing a game to open another leaves it empty for 1 s
#define LAUNCHED_POLLS   300     // how long to wait for an announced app to appear (30 s)
#define JUST_STARTED_US  10000000 // an app this new is given longer to come back (10 s)
#define RESTART_POLLS    40      // checks on an empty LiveArea for such an app (4 s)

#define BTN_SKIP       SCE_CTRL_SELECT
#define BTN_DISABLE    (SCE_CTRL_LTRIGGER | SCE_CTRL_RTRIGGER)

typedef enum {
    STATE_INIT,
    STATE_LAUNCHER_ACTIVE,
    STATE_IN_GAME,
} State;

static volatile int stop_requested = 0;
static SceUID launcher_thread_id = -1;
static int    session_disabled = 0;
static char   fg_game[10]      = {0};
static SceUID fg_pid           = -1; // PID of tracked game; -1 when unknown
static SceUID launcher_pid     = -1; // PID of configured launcher; -1 when unknown
static int    livearea_stable  = 0;  // consecutive stable polls (fallback only)

typedef struct {
    uint8_t data[0x80];
} AppMgrStatusProbe;

typedef struct {
    uint32_t app_name_size;
    uint32_t app_status_size;
    uint32_t reserved[2];
} AppMgrStatusNameOpt;

extern int _sceAppMgrGetStatusByName(
    const char *app_name,
    AppMgrStatusProbe *app_status,
    const AppMgrStatusNameOpt *opt
);


static uint32_t buttons_held(void) {
    SceCtrlData ctrl;
    sceCtrlPeekBufferPositive(0, &ctrl, 1);
    return ctrl.buttons;
}

static int disabled_flag_exists(void) {
    SceUID fd = sceIoOpen(DISABLE_PATH, SCE_O_RDONLY, 0);
    if (fd < 0) return 0;
    sceIoClose(fd);
    return 1;
}

static int read_config(char *dst) {
    SceUID fd = sceIoOpen(CONFIG_PATH, SCE_O_RDONLY, 0);
    if (fd < 0) return 0;
    char buf[16];
    int n = sceIoRead(fd, buf, sizeof(buf) - 1);
    sceIoClose(fd);
    if (n < TITLEID_LEN) return 0;
    memcpy(dst, buf, TITLEID_LEN);
    dst[TITLEID_LEN] = 0;
    return 1;
}

// How long to see an empty LiveArea before deciding the game has quit. Some apps close
// and reopen themselves as they start (VitaDeploy does), so a new one gets longer.
static int exit_wait_polls(void) {
    static char name[10];
    static SceUInt64 since;
    SceUInt64 now = sceKernelGetSystemTimeWide();
    if (strcmp(name, fg_game) != 0) {
        memcpy(name, fg_game, sizeof(name));
        since = now;
    }
    return now - since < JUST_STARTED_US ? RESTART_POLLS : EXIT_WAIT_POLLS;
}

// Returns 1 if found, 0 if a complete scan confirms absence,
// or -1 if the process list or any lookup was inconclusive.
static int scan_app_name(const char *target) {
    SceInt32 appIds[MAX_RUNNING] = {0};
    int count = sceAppMgrGetRunningAppIdListForShell(appIds, MAX_RUNNING);

    if (count < 0 || count >= MAX_RUNNING)
        return -1;

    int incomplete = 0;

    for (int i = 0; i < count; i++) {
        if (appIds[i] == 0) {
            incomplete = 1;
            continue;
        }

        SceUID pid = sceAppMgrGetProcessIdByAppIdForShell(appIds[i]);
        if (pid <= 0) {
            incomplete = 1;
            continue;
        }

        char name[16] = {0};
        if (sceAppMgrGetNameById(pid, name) < 0 || name[0] == 0) {
            incomplete = 1;
            continue;
        }

        if (strcmp(name, target) == 0)
            return 1;
    }

    return incomplete ? -1 : 0;
}

// Returns 1 if another non-system app is found, 0 if a complete
// scan finds none, or -1 if the scan is inconclusive.
static int find_other_running(char *name_out, SceUID *pid_out) {
    if (name_out) name_out[0] = 0;
    if (pid_out)  *pid_out = -1;

    SceInt32 appIds[MAX_RUNNING] = {0};
    int count = sceAppMgrGetRunningAppIdListForShell(appIds, MAX_RUNNING);

    if (count < 0 || count >= MAX_RUNNING)
        return -1;

    int incomplete = 0;

    for (int i = 0; i < count; i++) {
        if (appIds[i] == 0) {
            incomplete = 1;
            continue;
        }

        SceUID p = sceAppMgrGetProcessIdByAppIdForShell(appIds[i]);
        if (p <= 0) {
            incomplete = 1;
            continue;
        }

        char name[16] = {0};
        if (sceAppMgrGetNameById(p, name) < 0 || name[0] == 0) {
            incomplete = 1;
            continue;
        }

        if (strncmp(name, "NPXS", 4) == 0) continue;
        if (fg_game[0] && strcmp(name, fg_game) == 0) continue;

        if (name_out) memcpy(name_out, name, 10);
        if (pid_out) *pid_out = p;
        return 1;
    }

    return incomplete ? -1 : 0;
}

static int is_fg_game_alive(void) {
    if (fg_game[0] == 0) return -1;

    // AppMgr status includes suspended titles missing from the running list.
    AppMgrStatusProbe status;
    AppMgrStatusNameOpt opt;
    memset(&status, 0, sizeof(status));
    memset(&opt, 0, sizeof(opt));

    int rc = _sceAppMgrGetStatusByName(fg_game, &status, &opt);
    if (rc == 0) {
        unsigned int active = status.data[0x38];
        unsigned int running = status.data[0x39];

        if (active != 0 || running != 0)
            return 1;

        uint32_t status_pid = 0;
        memcpy(&status_pid, &status.data[0x34], sizeof(status_pid));

        // Refresh the tracked PID when a suspended title resumes.
        if (status_pid != 0) {
            fg_pid = (SceUID)status_pid;
            return 1;
        }

        return 0;
    }

    // An API failure is inconclusive, not proof that the game exited.
    if (fg_pid >= 0) {
        char name[16] = {0};
        if (sceAppMgrGetNameById(fg_pid, name) == 0 && name[0] != 0 &&
            strcmp(name, fg_game) == 0)
            return 1;
    }

    return scan_app_name(fg_game);
}

static int is_app_running(const char *name) {
    return scan_app_name(name);
}

static int launch_titleid(const char *titleid) {
    char uri[32];
    sprintf(uri, "psgm:play?titleid=%s", titleid);
    for (int i = 0; i < 50; i++) {
        if (sceAppMgrLaunchAppByUri(0x20000, uri) == 0)
            return 1;
        sceKernelDelayThread(100000);
    }
    return 0;
}

static int maybe_redirect(void) {
    if (session_disabled) return 0;
    uint32_t btns = buttons_held();
    if ((btns & BTN_DISABLE) == BTN_DISABLE) { session_disabled = 1; return 0; }
    if (btns & BTN_SKIP) return 0;
    if (disabled_flag_exists()) return 0;
    char titleid[10];
    if (!read_config(titleid)) return 0;
    return launch_titleid(titleid) ? 1 : -1;
}

// Tells the configured launcher that the Vita has just started: an empty file named
// after its title ID, which the launcher can look for and delete.
static void leave_boot_note(void) {
    char titleid[10];
    if (!read_config(titleid)) return;
    char path[64];
    sprintf(path, "%s/%s", BOOT_NOTE_DIR, titleid);
    sceIoMkdir(BOOT_NOTE_DIR, 0777);
    SceUID fd = sceIoOpen(path, SCE_O_WRONLY | SCE_O_CREAT | SCE_O_TRUNC, 0666);
    if (fd >= 0)
        sceIoClose(fd);
}

// ---- black cover over LiveArea while returning to the launcher ----
// The painting is done by the optional kernel plugin, ValCover.skprx. Without it
// these calls just fail and everything else works as before.

// Whether a redirect would happen, so that covering the screen makes sense.
static int cover_wanted(void) {
    if (session_disabled || disabled_flag_exists()) return 0;
    char titleid[10];
    if (!read_config(titleid)) return 0;
    SceUID fd = sceIoOpen(NO_COVER_PATH, SCE_O_RDONLY, 0);
    if (fd >= 0) {                      // switched off by the user
        sceIoClose(fd);
        return 0;
    }
    return 1;
}

// The first PSP app after the Vita starts has its cover held until it has stayed open:
// cover_stop does nothing meanwhile, and cover_release ends it.
static int psp_hold;
static uint32_t psp_hold_since;
#define PSP_HOLD_MAX_US 40000000    // never longer than this

static void cover_stop(void) {
    if (!psp_hold)
        valCoverHide();
}

static void cover_release(void) {
    psp_hold = 0;
    valCoverHide();
}

#define OTHER_COVER_MS 5000     // the longest the kernel plugin allows

// While the Vita starts, PS5ita gets its logo; any other launcher gets plain black.
static void cover_boot(unsigned int ms) {
    char titleid[10] = {0};
    if (read_config(titleid) && strcmp(titleid, "PS5ITA001") == 0)
        valCoverBoot(ms);
    else    // others can take longer to open (it lifts as soon as they draw)
        valCoverShow(ms == COVER_MAX_MS ? OTHER_COVER_MS : ms);
}

static void cover_start(void) {
    uint32_t btns = buttons_held();
    if ((btns & BTN_SKIP) || (btns & BTN_DISABLE) == BTN_DISABLE || !cover_wanted()) {
        cover_stop();
        return;
    }
    // Plain black, even for PS5ita: another app may be coming instead (a game closed to
    // make way for it), and the logo would stay on top of that one.
    valCoverShow(COVER_MAX_MS);
}

// Asks the kernel to cover the screen the instant this game ends, without waiting
// for us to notice.
static SceUID watching = -1;

// The launcher is on screen: a game ending behind it needs no cover, there is nothing of
// LiveArea to hide. It is watched again once it is on screen.
static void cover_unwatch(void) {
    if (watching == 0) return;
    watching = 0;
    valCoverWatch(0);
}

static void cover_watch(SceUID pid) {
    if (pid == watching) return;
    watching = pid;
    char configured[10] = {0};
    int is_launcher = read_config(configured) && strcmp(fg_game, configured) == 0;
    valCoverWatch(!is_launcher && cover_wanted() ? pid : 0);
}

// ---- cover as soon as LiveArea asks for the game to be closed ----
// LiveArea starts animating before the game has finished shutting down, so waiting
// for that shows a glimpse of it. These hooks see the request itself.

#define CLOSE_HOOKS 6

static const uint32_t close_nids[CLOSE_HOOKS] = {
    0x54368A0B,     // sceAppMgrDestroyAppByAppId
    0xEB318002,     // _sceAppMgrDestroyAppByName
    0x4570DC15,     // sceAppMgrDestroyAppByName
    0x3EF143BF,     // sceAppMgrDestroyOtherApp
    0xDC70C5F7,     // sceAppMgrDestroyOtherAppByAppIdForShell
    0x5420D23C,     // sceAppMgrDestroyOtherAppByPidForShell
};
static SceUID close_hooks[CLOSE_HOOKS] = { -1, -1, -1, -1, -1, -1 };
static tai_hook_ref_t close_refs[CLOSE_HOOKS];

// Whether this process is something other than the tracked game. 0 if it can't be told.
static int is_other_process(SceUID pid) {
    char name[16] = {0};
    if (pid <= 0 || sceAppMgrGetNameById(pid, name) < 0 || name[0] == 0)
        return 0;
    return strcmp(name, fg_game) != 0;
}

// which: the hooked function, numbered as in close_nids. target: its first argument,
// which says what is being closed.
static void app_closing(int which, int target) {
    char configured[10] = {0};
    if (fg_pid <= 0 || !read_config(configured) || strcmp(fg_game, configured) == 0)
        return;                     // not closing a game

    // Other apps can be open beside a paused game (system apps, or a launcher that is
    // one). Closing those must not cover the screen.
    switch (which) {
    case 0: case 4:                 // by app ID
        if (is_other_process(sceAppMgrGetProcessIdByAppIdForShell(target)))
            return;
        break;
    case 1: case 2:                 // by title ID
        if (target && strncmp((const char *)target, fg_game, TITLEID_LEN) != 0)
            return;
        break;
    case 5:                         // by process ID
        if (is_other_process(target))
            return;
        break;
    case 3:                         // every other app, the game included
        // A system app such as the browser does this to make room as it starts.
        if (strncmp(fg_game, "NPXS", 4) == 0)
            return;
        break;
    }
    cover_start();
}

#define CLOSE_HOOK(n) \
    static int close_hook_##n(int a, int b, int c, int d) { \
        app_closing(n, a); \
        return TAI_CONTINUE(int, close_refs[n], a, b, c, d); \
    }
CLOSE_HOOK(0) CLOSE_HOOK(1) CLOSE_HOOK(2) CLOSE_HOOK(3) CLOSE_HOOK(4) CLOSE_HOOK(5)

static void install_close_hooks(void) {
    const void *funcs[CLOSE_HOOKS] = { close_hook_0, close_hook_1, close_hook_2,
                                       close_hook_3, close_hook_4, close_hook_5 };
    for (int i = 0; i < CLOSE_HOOKS; i++) {
        close_hooks[i] = taiHookFunctionImport(&close_refs[i], "SceShell", TAI_ANY_LIBRARY,
                                               close_nids[i], funcs[i]);
    }
}

static void release_close_hooks(void) {
    for (int i = 0; i < CLOSE_HOOKS; i++) {
        if (close_hooks[i] >= 0)
            taiHookRelease(close_hooks[i], close_refs[i]);
        close_hooks[i] = -1;
    }
}

// ---- PS pressed once ----
// (twice is left to the system, which shows LiveArea)
// Brings the launcher up from anywhere. A game that is open stays paused behind it.
// Needs ValCover.skprx, which watches the button.

static int menu_waiting = 0;

// Whether a game asks for the extra memory that can only be had by closing apps such as
// the launcher. Its param.sfo says so, in ATTRIBUTE2.
static int needs_all_memory(const char *titleid) {
    static unsigned char sfo[4096];
    char path[64];
    sprintf(path, "ux0:app/%s/sce_sys/param.sfo", titleid);
    SceUID fd = sceIoOpen(path, SCE_O_RDONLY, 0);
    if (fd < 0)
        return 0;
    int size = sceIoRead(fd, sfo, sizeof(sfo));
    sceIoClose(fd);
    if (size < 20 || memcmp(sfo, "\0PSF", 4) != 0)
        return 0;
    uint32_t keys, values, count;
    memcpy(&keys, sfo + 8, 4);
    memcpy(&values, sfo + 12, 4);
    memcpy(&count, sfo + 16, 4);
    for (uint32_t i = 0; i < count && 20 + 16 * (i + 1) <= (uint32_t)size; i++) {
        uint16_t key;
        uint32_t at, value;
        memcpy(&key, sfo + 20 + 16 * i, 2);
        memcpy(&at, sfo + 20 + 16 * i + 12, 4);
        if (keys + key + 11 > (uint32_t)size || memcmp(sfo + keys + key, "ATTRIBUTE2", 11) != 0)
            continue;
        if (values + at + 4 > (uint32_t)size)
            return 0;
        memcpy(&value, sfo + values + at, 4);
        return (value & 0x0C) != 0;
    }
    return 0;
}

// Whether the launcher is certainly closed. Paused behind a game it is missing from the
// list of running apps, so ask the way we do about a paused game.
static int launcher_closed(const char *titleid) {
    char game[10];
    SceUID game_pid = fg_pid;
    memcpy(game, fg_game, sizeof(game));
    memcpy(fg_game, titleid, sizeof(fg_game));
    fg_pid = launcher_pid;
    int alive = is_fg_game_alive();
    memcpy(fg_game, game, sizeof(fg_game));
    fg_pid = game_pid;
    return alive == 0;
}

// Has the screen covered when the launcher starts a game, if it doesn't do that itself.
// PS5ita does, and knows when not to.
static void cover_launches(void) {
    if (cover_version < VALCOVER_HAS_LAUNCHER)
        return;
    char titleid[10] = {0};
    int wanted = launcher_pid > 0 && read_config(titleid) &&
                 strcmp(titleid, "PS5ITA001") != 0 && cover_wanted() &&
                 !session_disabled && !disabled_flag_exists();
    valCoverLauncher(wanted ? launcher_pid : 0);
}

// Apps can lock the PS button, and most do while starting. We still see it pressed, but
// the system does nothing, so the app is still on screen instead of LiveArea.
static int app_still_in_front(void) {
    SceInt32 appId = 0;
    return sceAppMgrGetRunningAppIdListForShell(&appId, 1) > 0 && appId != 0;
}

// The first request for the launcher can get lost while the system is still busy with the
// PS press (seen with PSP games): ask again until it comes up.
#define PS_RETRY_FIRST_US 1000000
#define PS_RETRY_US       1200000
#define PS_RETRIES        4
static SceUInt64 ps_retry_at;
static int ps_retries;

static void ps_twice(void) {
    if (cover_version < VALCOVER_HAS_PS_TWICE || valCoverPsTwice() != 1 || session_disabled || disabled_flag_exists())
        return;
    if (app_still_in_front())
        return;
    char titleid[10];
    if (!read_config(titleid))
        return;
    // Opening the launcher may close the game, so ask what to do. PS5ita stays open
    // beside a game, so for it that is only needed when the game is so big that it closed
    // PS5ita. (If you closed it yourself and the game is an ordinary one, it is simply
    // opened.)
    if (cover_version >= VALCOVER_HAS_MENU && fg_game[0] && strcmp(fg_game, titleid) != 0 &&
        is_fg_game_alive() == 1 &&
        (strcmp(titleid, "PS5ITA001") != 0 ||
         (needs_all_memory(fg_game) && launcher_closed(titleid)))) {
        valCoverMenu(fg_game);
        menu_waiting = 1;
        return;
    }
    if (cover_wanted())
        cover_boot(COVER_MAX_MS);       // so LiveArea isn't seen on the way
    if (!launch_titleid(titleid)) {
        cover_stop();
        return;
    }
    ps_retries = PS_RETRIES;
    ps_retry_at = sceKernelGetSystemTimeWide() + PS_RETRY_FIRST_US;
}

// Called on every check with what is on screen.
static void ps_retry(const char *front) {
    if (!ps_retries || sceKernelGetSystemTimeWide() < ps_retry_at)
        return;
    char titleid[10];
    int on_system = strcmp(front, LIVEAREA_BUDDY) == 0 || strncmp(front, "NPXS", 4) == 0;
    if (!on_system || !read_config(titleid)) {      // it came up, or something else did
        ps_retries = 0;
        return;
    }
    ps_retries--;
    ps_retry_at = sceKernelGetSystemTimeWide() + PS_RETRY_US;
    launch_titleid(titleid);
}

// What was chosen in the menu.
static void switch_game(int which);

static void menu_answer(void) {
    if (!menu_waiting)
        return;
    int choice = valCoverMenuResult();
    if (choice == VALCOVER_MENU_WAITING)
        return;
    menu_waiting = 0;
    if (choice == VALCOVER_MENU_RESUME) {
        valCoverResume();
        if (!fg_game[0] || !launch_titleid(fg_game))
            cover_stop();
    } else if (choice >= VALCOVER_MENU_GAME) {
        switch_game(choice - VALCOVER_MENU_GAME);
    } else if (choice == VALCOVER_MENU_CLOSE) {
        // once it is gone, the launcher is opened as after any closed game
        if (!fg_game[0] || sceAppMgrDestroyAppByName(fg_game) < 0)
            cover_stop();
    }
}

// Closes the paused game and starts another one from the menu's picture.
static void switch_game(int which) {
    ValMenuHeader menu;
    char next[10] = {0};
    SceUID fd = sceIoOpen(VALMENU_PATH, SCE_O_RDONLY, 0);
    if (fd >= 0) {
        if (sceIoRead(fd, &menu, sizeof(menu)) == sizeof(menu) && which >= 0 &&
            which < VALMENU_GAMES && which < (int)menu.count)
            memcpy(next, menu.ids[which], TITLEID_LEN);
        sceIoClose(fd);
    }
    if (!next[0] || !fg_game[0] || sceAppMgrDestroyAppByName(fg_game) < 0) {
        cover_stop();
        return;
    }
    for (int i = 0; i < 50 && is_fg_game_alive() != 0; i++)     // wait until it has gone
        sceKernelDelayThread(100000);
    if (cover_wanted())
        valCoverShow(COVER_MAX_MS);
    memcpy(fg_game, next, sizeof(fg_game));
    fg_pid = -1;
    if (!launch_titleid(next)) {
        cover_stop();               // the launcher is opened, as after any closed game
        return;
    }
    for (int i = 0; i < 50 && is_fg_game_alive() != 1; i++)     // and until the new one is there
        sceKernelDelayThread(100000);
}

// ---- black cover at startup ----
// With the lock screen disabled, LiveArea is on show from startup until the launcher
// opens. With a lock screen we must not cover anything: it has to be seen.

#define BOOT_COVER_POLLS 150     // give up after 15 s, whatever happens
#define BOOT_LAUNCH_MS   5000

static int boot_covering = 0;

static int lock_screen_disabled(void) {
    tai_module_info_t info;
    info.size = sizeof(info);
    if (taiGetModuleInfo("nolockscreen", &info) >= 0) return 1;
    info.size = sizeof(info);
    return taiGetModuleInfo("NoLockScreen", &info) >= 0;
}

// Called on every check until the launcher has been started.
static void boot_cover(void) {
    static int polls = 0;
    if (polls > BOOT_COVER_POLLS) return;
    uint32_t btns = buttons_held();
    if (++polls > BOOT_COVER_POLLS ||
        (btns & BTN_SKIP) || (btns & BTN_DISABLE) == BTN_DISABLE) {
        polls = BOOT_COVER_POLLS + 1;       // stay off from now on
        if (boot_covering) cover_stop();
        boot_covering = 0;
        return;
    }
    if (lock_screen_disabled() && cover_wanted()) {
        cover_boot(1000);
        boot_covering = 1;
    }
}

// ---- play time ----
// How long each app is on screen. We are always running, so nothing is missed when a
// launcher gets closed to make room for a big game. Lines of "titleid seconds" are added
// to PLAYED_PATH, for the launcher to read and delete.

static void save_played(const char *name, unsigned seconds) {
    char line[32];
    sprintf(line, "%s %u\n", name, seconds);
    SceUID fd = sceIoOpen(PLAYED_PATH, SCE_O_WRONLY | SCE_O_CREAT | SCE_O_APPEND, 0666);
    if (fd >= 0) {
        sceIoWrite(fd, line, strlen(line));
        sceIoClose(fd);
    }
}

// Called on every check with what is on screen.
static void count_play_time(const char *front) {
    static char playing[10];
    static SceUInt64 last, owed;
    SceUInt64 now = sceKernelGetSystemTimeWide();
    SceUInt64 passed = last ? now - last : 0;
    last = now;
    if (passed > 2000000)               // we were held up: not time spent playing
        passed = 0;
    if (playing[0])
        owed += passed;

    char configured[10] = {0};
    int counts = strlen(front) == TITLEID_LEN && strncmp(front, "NPXS", 4) != 0 &&
                 !(read_config(configured) && strcmp(front, configured) == 0);
    int changed = strcmp(playing, counts ? front : "") != 0;

    if (playing[0] && owed >= 1000000 && (changed || owed >= PLAYED_SAVE_US)) {
        unsigned seconds = (unsigned)(owed / 1000000);
        save_played(playing, seconds);
        owed -= (SceUInt64)seconds * 1000000;
    }
    if (changed) {
        owed = 0;
        memset(playing, 0, sizeof(playing));
        if (counts)
            memcpy(playing, front, TITLEID_LEN);
    }
}

static void psp_first_cover(const char *id);

static char expected[10];       // the app a launcher last said it was starting

// PS while it was still loading sends it to the background before it has appeared: ask
// for it again until it is on screen. Once isn't always enough, as the system may still
// be busy with the press.
#define AGAIN_FIRST_US 500000
#define AGAIN_US       1500000
#define AGAIN_TRIES    5

static void start_ps(void) {
    static SceUInt64 next;
    static int tries;
    if (cover_version >= VALCOVER_HAS_START_PS && valCoverStartPress() == 1 && expected[0]) {
        tries = AGAIN_TRIES;
        next = sceKernelGetSystemTimeWide() + AGAIN_FIRST_US;
    }
    if (!tries || sceKernelGetSystemTimeWide() < next)
        return;
    if (app_still_in_front() && tries < AGAIN_TRIES) {
        tries = 0;                          // it is here
        return;
    }
    launch_titleid(expected);
    next = sceKernelGetSystemTimeWide() + AGAIN_US;
    if (!--tries)
        cover_stop();                       // give up: show what there is
}

// A launcher can name the app it is about to start, by writing its title ID to
// LAUNCHED_PATH. Without that, an app sent to the background while still loading is
// never seen on screen, and closing it goes unnoticed. Returns 1 once that app is
// running, having made it the tracked game.
static int adopt_launched(void) {
    static int polls_left = 0;

    SceUID fd = sceIoOpen(LAUNCHED_PATH, SCE_O_RDONLY, 0);
    if (fd >= 0) {
        char id[10] = {0};
        int n = sceIoRead(fd, id, TITLEID_LEN);
        sceIoClose(fd);
        sceIoRemove(LAUNCHED_PATH);
        // tells the launcher that we do the timing, so it doesn't count it twice
        SceUID mark = sceIoOpen(TIMING_PATH, SCE_O_WRONLY | SCE_O_CREAT, 0666);
        if (mark >= 0)
            sceIoClose(mark);
        if (n == TITLEID_LEN) {
            memcpy(expected, id, sizeof(expected));
            polls_left = LAUNCHED_POLLS;
            psp_first_cover(id);
        }
    }
    if (polls_left <= 0) return 0;
    polls_left--;

    char old_game[10];
    SceUID old_pid = fg_pid;
    memcpy(old_game, fg_game, sizeof(old_game));
    memcpy(fg_game, expected, sizeof(fg_game));
    fg_pid = -1;
    if (is_fg_game_alive() == 1) {
        polls_left = 0;
        return 1;
    }
    memcpy(fg_game, old_game, sizeof(fg_game));
    fg_pid = old_pid;
    return 0;
}

// Adrenaline, and the PSP games made into bubbles for it, close at once the first time after
// the Vita starts, as it loads itself, and open again by themselves. Wait for that behind the
// cover, instead of taking the user to the launcher. If it does not, ask for it ourselves.
#define PSP_EARLY_US 5000000
static char started_name[10];       // the game we last noted the start of
static SceUInt64 started_at;
static int tried_again;
static int noted_start;           // the start of the game we are in has been noted
static int psp_first = 1;         // the first PSP app since the Vita started may close and reopen
static int died_early;            // it did, and we are waiting for it to come back
#define PSP_STABLE_US 5000000     // open this long, it has finished loading
static int again_left;            // requests to reopen it that are still to be made
static SceUInt64 again_at;
#define PSP_AGAIN_FIRST_US 3000000      // it normally reopens itself in this time
#define PSP_AGAIN_US       2500000
#define PSP_AGAINS         2


// The first PSP app after the Vita starts draws frames that look like the wallpaper, then
// closes and opens again. Cover it from before it starts, until it has stayed open.
static void psp_first_cover(const char *id) {
    if (!psp_first || strncmp(id, "PSPEMU", 6) != 0 || cover_version < VALCOVER_HAS_AGAIN || !cover_wanted())
        return;
    if (!psp_hold) {
        psp_hold = 1;
        psp_hold_since = sceKernelGetSystemTimeWide();
    }
    valCoverAgain();
}

static int launcher_thread(SceSize args, void *argp) {
    int boot_noted = 0;
    cover_version = valCoverSetShell();
    install_close_hooks();
    sceIoRemove(RETURN_PATH);       // a leftover from before the reboot
    sceIoRemove(LAUNCHED_PATH);
    State state = STATE_INIT;
    SceInt32 appId = 0;
    char appName[16];
    SceUID pid;

    while (!stop_requested) {
        sceKernelDelayThread(POLL_US);

        if (state != STATE_INIT) {
            cover_launches();
            start_ps();
            ps_twice();
            menu_answer();
        }

        if (state == STATE_INIT) {
            boot_cover();
        } else if (adopt_launched()) {
            state = STATE_IN_GAME;
            livearea_stable = 0;
            cover_watch(fg_pid);
        }

        exit_wait_polls();              // notes when a new game is first tracked

        if (psp_hold) {                 // the first PSP app: keep it covered all the way
            if (!psp_first || sceKernelGetSystemTimeWide() - psp_hold_since > PSP_HOLD_MAX_US)
                cover_release();
            else
                valCoverAgain();
        }

        appId = 0;
        int foreground_count = sceAppMgrGetRunningAppIdListForShell(&appId, 1);

        // A failed query is not evidence that LiveArea is foreground.
        if (foreground_count < 0)
            continue;

        if (foreground_count == 0) {
            if (state == STATE_INIT)
                continue;
            strcpy(appName, LIVEAREA_BUDDY);
            pid = -1;
        } else {
            if (appId == 0)
                continue;

            pid = sceAppMgrGetProcessIdByAppIdForShell(appId);
            if (pid <= 0)
                continue;

            memset(appName, 0, sizeof(appName));
            if (sceAppMgrGetNameById(pid, appName) < 0 || appName[0] == 0)
                continue;
        }

        count_play_time(appName);
        ps_retry(appName);
        if (state != STATE_INIT && strncmp(appName, "PSPEMU", 6) == 0)
            psp_first_cover(appName);   // the first PSP app is kept covered from its first sight

        switch (state) {
        case STATE_INIT:
            if (strcmp(appName, LIVEAREA_BUDDY) == 0) {
                if (!boot_noted) {          // once, even if the launch has to be retried
                    leave_boot_note();
                    boot_noted = 1;
                }
                if (boot_covering)          // last until the launcher draws
                    cover_boot(BOOT_LAUNCH_MS);
                int result = maybe_redirect();
                if (result != 1 && boot_covering)
                    cover_stop();
                if (result >= 0)
                    state = STATE_LAUNCHER_ACTIVE;
            }
            break;

        case STATE_LAUNCHER_ACTIVE: {
            noted_start = 0;
            // System apps are normally ignored. If the launcher opened one and left
            // the return note, track it like a game. Removing the note succeeds once.
            if (strncmp(appName, "NPXS", 4) == 0 &&
                strcmp(appName, LIVEAREA_BUDDY) != 0 &&
                sceIoRemove(RETURN_PATH) >= 0) {
                memcpy(fg_game, appName, sizeof(fg_game));
                fg_pid = pid;
                livearea_stable = 0;
                state = STATE_IN_GAME;
                break;
            }

            if (strcmp(appName, LIVEAREA_BUDDY) != 0 &&
                strncmp(appName, "NPXS", 4) != 0) {

                char configured[10] = {0};

                if (read_config(configured) &&
                    strcmp(appName, configured) == 0) {
                    // This is the launcher itself, not a game.
                    launcher_pid = pid;         // a new one, if it was closed and reopened
                    break;
                }

                // Track applications launched by the launcher.
                if (is_app_running(appName) == 1) {
                    memcpy(fg_game, appName, sizeof(fg_game));
                    fg_pid = pid;
                    state = STATE_IN_GAME;
                    if (strncmp(appName, "PSPEMU", 6) == 0)     // may close at once: cover that
                        cover_watch(pid);
                }
            }
            break;
        }

        case STATE_IN_GAME: {
            if (!noted_start || strcmp(fg_game, started_name) != 0) {       // a new one
                noted_start = 1;
                again_left = 0;
                memcpy(started_name, fg_game, sizeof(started_name));
                started_at = sceKernelGetSystemTimeWide();
                tried_again = 0;
            }
            if (strcmp(appName, fg_game) == 0) {
                if (again_left > 0 || died_early) {
                    died_early = 0;
                    started_at = sceKernelGetSystemTimeWide();      // counted from now
                }
                again_left = 0;
                if (psp_first && strncmp(fg_game, "PSPEMU", 6) == 0 &&
                    sceKernelGetSystemTimeWide() - started_at > PSP_STABLE_US) {
                    psp_first = 0;              // it has stayed open: the cover can go
                    cover_release();
                }
                // fg_game is still the foreground app — reset stability counter.
                livearea_stable = 0;
                cover_watch(fg_pid);
                break;
            }
            if (strcmp(appName, LIVEAREA_BUDDY) == 0) {

                int game_status = is_fg_game_alive();

                if (game_status != 0) {
                    // Still running, or the lookup was inconclusive.
                    // Never treat an API failure as proof that the game exited.
                    livearea_stable = 0;
                    break;
                }

                // AppMgr status or fallback checks confirm fg_game is gone.
                char configured[10] = {0};
                int have_config = read_config(configured);

                // Was the exited app the configured launcher itself?
                // User intentionally quit it — return to LAUNCHER_ACTIVE, no redirect.
                if (have_config && strcmp(fg_game, configured) == 0) {
                    livearea_stable = 0;
                    launcher_pid = -1;
                    state = STATE_LAUNCHER_ACTIVE;
                    fg_game[0] = 0;
                    fg_pid = -1;
                    break;
                }

                // Is the configured launcher still alive (suspended)?
                // Suspended processes retain their PID and return a name via
                // GetNameById. A launcher that runs as a system app stays open
                // beside the game, but is not brought back by itself: it has to be
                // asked for, the same as one that has to be started again.
                int launcher_waiting = 0;
                if (launcher_pid >= 0 && have_config) {
                    int launcher_status = -1;

                    // Prefer the recorded launcher PID, including while suspended.
                    if (launcher_pid >= 0) {
                        char lname[16] = {0};
                        if (sceAppMgrGetNameById(launcher_pid, lname) == 0 &&
                            lname[0] != 0 && strcmp(lname, configured) == 0)
                            launcher_status = 1;
                    }

                    // If the PID lookup did not confirm it, cross-check by title ID.
                    if (launcher_status != 1)
                        launcher_status = scan_app_name(configured);

                    if (launcher_status == 1)
                        launcher_waiting = 1;

                    if (launcher_status < 0) {
                        // Inconclusive: keep the PID and wait for another poll.
                        livearea_stable = 0;
                        break;
                    }

                    if (!launcher_waiting)
                        launcher_pid = -1; // complete scan confirms it is gone
                }

                // Check if another app is already in the process list
                // (e.g. the launcher immediately started the next game).
                char other[10] = {0};
                SceUID other_pid = -1;
                // (A waiting launcher would be mistaken for one, so don't look.)
                int other_status = launcher_waiting ? 0 : find_other_running(other, &other_pid);

                if (other_status == 1) {
                    livearea_stable = 0;
                    cover_stop();
                    memcpy(fg_game, other, sizeof(fg_game));
                    fg_pid = other_pid;
                } else if (other_status < 0) {
                    // An incomplete scan cannot justify a redirect.
                    livearea_stable = 0;
                } else {
                    // Complete scan found no other app. Wait briefly in case
                    // a new launch is still in flight.
                    if (!tried_again && strncmp(fg_game, "PSPEMU", 6) == 0 &&
                        sceKernelGetSystemTimeWide() - started_at < PSP_EARLY_US) {
                        tried_again = 1;
                        died_early = 1;
                        again_left = PSP_AGAINS;
                        again_at = sceKernelGetSystemTimeWide() + PSP_AGAIN_FIRST_US;
                        if (cover_version >= VALCOVER_HAS_AGAIN && cover_wanted())
                            valCoverAgain();
                        else
                            cover_start();
                    }
                    if (again_left > 0) {           // the system may still be busy: ask again
                        livearea_stable = 0;
                        if (sceKernelGetSystemTimeWide() >= again_at) {
                            again_left--;
                            again_at = sceKernelGetSystemTimeWide() + PSP_AGAIN_US;
                            launch_titleid(fg_game);
                        }
                        break;
                    }
                    livearea_stable++;
                    if (livearea_stable == 1)
                        cover_start();      // hide LiveArea from here on
                    if (livearea_stable >= exit_wait_polls()) {
                        livearea_stable = 0;
                        if (tried_again)        // the one that covers the app's own frames: let go
                            cover_release();
                        if (cover_wanted())     // nothing else came: it is the launcher's turn
                            cover_boot(COVER_MAX_MS);
                        int redirect_result = maybe_redirect();
                        if (redirect_result != 1)
                            cover_stop();   // nothing is coming: show LiveArea
                        if (redirect_result >= 0) {
                            state = STATE_LAUNCHER_ACTIVE;
                            fg_game[0] = 0;
                            fg_pid = -1;
                        }
                    }
                }
            } else if (strncmp(appName, "NPXS", 4) != 0) {
                char configured[10] = {0};
                if (read_config(configured) && strcmp(appName, configured) == 0 &&
                    strcmp(fg_game, configured) != 0) {
                    // The launcher, brought up over the game. It is not a new game:
                    // keep tracking the one paused behind it, and leave the cover
                    // alone, as the launcher may be on its way back to that game.
                    livearea_stable = 0;
                    launcher_pid = pid;
                    cover_unwatch();
                    if (is_fg_game_alive() == 0) {      // closed from the launcher
                        state = STATE_LAUNCHER_ACTIVE;
                        fg_game[0] = 0;
                        fg_pid = -1;
                    }
                    break;
                }
                // A different non-system app is now foreground — track it.
                livearea_stable = 0;
                cover_stop();
                memcpy(fg_game, appName, sizeof(fg_game));
                fg_pid = pid;
            }
            break;
        }
        }
    }

    return 0;
}

void _start() __attribute__((weak, alias("module_start")));

int module_start(SceSize argc, const void *args) {
    stop_requested = 0;

    launcher_thread_id = sceKernelCreateThread(
        "val_thread", launcher_thread, 0x40, 0x40000, 0, 0, NULL
    );

    if (launcher_thread_id < 0)
        return SCE_KERNEL_START_FAILED;

    int ret = sceKernelStartThread(launcher_thread_id, 0, NULL);
    if (ret < 0) {
        sceKernelDeleteThread(launcher_thread_id);
        launcher_thread_id = -1;
        return SCE_KERNEL_START_FAILED;
    }

    return SCE_KERNEL_START_SUCCESS;
}

int module_stop(SceSize argc, const void *args) {
    if (launcher_thread_id >= 0) {
        stop_requested = 1;
        sceKernelWaitThreadEnd(launcher_thread_id, NULL, NULL);
        sceKernelDeleteThread(launcher_thread_id);
        launcher_thread_id = -1;
    }
    release_close_hooks();

    return SCE_KERNEL_STOP_SUCCESS;
}
