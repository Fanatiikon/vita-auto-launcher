#include <vitasdk.h>
#include <taihen.h>
#include <libk/string.h>
#include <libk/stdio.h>

#define CONFIG_PATH    "ux0:/data/VitaAutoLauncher/config.txt"
#define DISABLE_PATH   "ux0:/data/VitaAutoLauncher/disabled"
#define LIVEAREA_BUDDY "NPXS10079"
#define TITLEID_LEN    9
#define MAX_RUNNING    8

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

static int launcher_thread(SceSize args, void *argp) {
    State state = STATE_INIT;
    SceInt32 appId = 0;
    char appName[16];
    SceUID pid;

    while (!stop_requested) {
        sceKernelDelayThread(200000);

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

        switch (state) {
        case STATE_INIT:
            if (strcmp(appName, LIVEAREA_BUDDY) == 0) {
                if (maybe_redirect() >= 0)
                    state = STATE_LAUNCHER_ACTIVE;
            }
            break;

        case STATE_LAUNCHER_ACTIVE: {
            if (strcmp(appName, LIVEAREA_BUDDY) != 0 &&
                strncmp(appName, "NPXS", 4) != 0) {

                char configured[10] = {0};

                if (read_config(configured) &&
                    strcmp(appName, configured) == 0) {
                    // This is the launcher itself, not a game.
                    if (launcher_pid < 0)
                        launcher_pid = pid;
                    break;
                }

                // Track applications launched by the launcher.
                if (is_app_running(appName) == 1) {
                    memcpy(fg_game, appName, sizeof(fg_game));
                    fg_pid = pid;
                    state = STATE_IN_GAME;
                }
            }
            break;
        }

        case STATE_IN_GAME: {
            if (strcmp(appName, fg_game) == 0) {
                // fg_game is still the foreground app — reset stability counter.
                livearea_stable = 0;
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
                // GetNameById. If it's alive it will resume — no redirect needed.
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

                    if (launcher_status == 1) {
                        // The configured launcher is still running/suspended.
                        livearea_stable = 0;
                        state = STATE_LAUNCHER_ACTIVE;
                        fg_game[0] = 0;
                        fg_pid = -1;
                        break;
                    }

                    if (launcher_status < 0) {
                        // Inconclusive: keep the PID and wait for another poll.
                        livearea_stable = 0;
                        break;
                    }

                    launcher_pid = -1; // complete scan confirms it is gone
                }

                // Check if another app is already in the process list
                // (e.g. the launcher immediately started the next game).
                char other[10] = {0};
                SceUID other_pid = -1;
                int other_status = find_other_running(other, &other_pid);

                if (other_status == 1) {
                    livearea_stable = 0;
                    memcpy(fg_game, other, sizeof(fg_game));
                    fg_pid = other_pid;
                } else if (other_status < 0) {
                    // An incomplete scan cannot justify a redirect.
                    livearea_stable = 0;
                } else {
                    // Complete scan found no other app. Wait briefly in case
                    // a new launch is still in flight.
                    livearea_stable++;
                    if (livearea_stable >= 5) { // 5 × 200ms = 1 second
                        livearea_stable = 0;
                        int redirect_result = maybe_redirect();
                        if (redirect_result >= 0) {
                            state = STATE_LAUNCHER_ACTIVE;
                            fg_game[0] = 0;
                            fg_pid = -1;
                        }
                    }
                }
            } else if (strncmp(appName, "NPXS", 4) != 0) {
                // A different non-system app is now foreground — track it.
                livearea_stable = 0;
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

    return SCE_KERNEL_STOP_SUCCESS;
}
