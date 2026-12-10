// ValCover: blacks out LiveArea while Vita Auto Launcher and its launcher switch apps.
//
// LiveArea draws on a display layer of its own, which a user plugin cannot draw over.
// So this watches pictures being handed to the screen and, while covering, paints
// SceShell's black just before they are shown. Other programs' pictures are never
// touched. The cover ends as soon as another app draws, and always times out.
#include <psp2kern/kernel/modulemgr.h>
#include <psp2kern/kernel/threadmgr.h>
#include <psp2kern/kernel/processmgr.h>
#include <psp2kern/kernel/proc_event.h>
#include <psp2kern/kernel/sysmem.h>
#include <psp2kern/kernel/cpu.h>
#include <psp2kern/display.h>
#include <psp2kern/ctrl.h>
#include <psp2kern/kernel/sysclib.h>
#include <taihen.h>
#include "logo.h"

#define MAX_MS         5000
#define AFTER_EXIT_MS  3000

static tai_hook_ref_t set_ref;
static SceUID hook = -1;
static SceUID proc_events = -1;

static volatile SceUID shell_pid = 0;       // whose pictures get painted
static volatile int    covering = 0;
static volatile SceUID asked_by = 0;        // its own pictures don't end the cover
static volatile SceUID gone_pid = 0;        // nor do late ones from a closing app
static volatile uint32_t until;             // microseconds, may wrap around
static volatile SceUID watched = 0, watched_kernel = 0;
static uint32_t black_row[1024];
static uint32_t logo_row[LOGO_W];
static volatile int with_logo = 0;          // only while the Vita is starting
static SceUID ps_thread = -1;
static volatile int stopping = 0;

static void cover(SceUID by, unsigned int ms, int logo) {
    if (!shell_pid)
        return;
    if (ms > MAX_MS)
        ms = MAX_MS;
    with_logo = logo;
    asked_by = by;
    until = (uint32_t)ksceKernelGetSystemTimeWide() + ms * 1000;
    covering = 1;
}

// Black, with the logo in the middle if wanted. The caller has checked that the screen
// is at least 480x272, which the logo fits inside.
static void paint(const SceDisplayFrameBuf *p) {
    unsigned int left = (p->width - LOGO_W) / 2, top = (p->height - LOGO_H) / 2;
    int logo = with_logo;
    for (unsigned int y = 0; y < p->height; y++) {
        uint32_t *row = (uint32_t *)p->base + y * p->pitch;
        if (ksceKernelCopyToUser(row, black_row, p->width * 4) < 0)
            break;
        if (logo && y >= top && y < top + LOGO_H) {
            const unsigned char *from = logo_pixels + (y - top) * LOGO_W;
            for (int x = 0; x < LOGO_W; x++)
                logo_row[x] = logo_colors[from[x]];
            if (ksceKernelCopyToUser(row + left, logo_row, sizeof(logo_row)) < 0)
                break;
        }
    }
}

static int set_framebuf_hook(int head, int index, const SceDisplayFrameBuf *p, int sync) {
    // The size limits keep us inside a normal Vita screen buffer.
    if (covering && head == 0 && p && p->base &&
        p->width >= 480 && p->width <= 960 && p->height >= 272 && p->height <= 544 &&
        p->pitch >= p->width && p->pitch <= 1024) {
        SceUID pid = ksceKernelGetProcessId();
        if ((int32_t)(until - (uint32_t)ksceKernelGetSystemTimeWide()) <= 0) {
            covering = 0;
        } else if (pid == shell_pid) {
            paint(p);
        } else if (pid != asked_by && pid != gone_pid && pid != KERNEL_PID) {
            covering = 0;                   // the next app is on screen
        }
    }
    return TAI_CONTINUE(int, set_ref, head, index, p, sync);
}

// Pressing PS while the screen is covered means you want to see LiveArea.
static int ps_watch_thread(SceSize args, void *argp) {
    while (!stopping) {
        if (covering) {
            SceCtrlData pad;
            memset(&pad, 0, sizeof(pad));
            if (ksceCtrlPeekBufferPositive(0, &pad, 1) > 0 && (pad.buttons & SCE_CTRL_PSBUTTON))
                covering = 0;
        }
        ksceKernelDelayThread(20000);
    }
    return 0;
}

// The watched app has ended: cover at once, before LiveArea is seen.
static int process_gone(SceUID pid, SceProcEventInvokeParam1 *a2, int a3) {
    if (watched && (pid == watched || pid == watched_kernel)) {
        watched = watched_kernel = 0;
        gone_pid = pid;
        cover(shell_pid, AFTER_EXIT_MS, 0);
    }
    return 0;
}

static const SceProcEventHandler handler = {
    .size = sizeof(SceProcEventHandler),
    .exit = process_gone,                   // the app quit by itself
    .kill = process_gone,                   // LiveArea closed it
};

// SceShell calls this once, so we know whose screen to paint.
int valCoverSetShell(void) {
    uint32_t state;
    ENTER_SYSCALL(state);
    shell_pid = ksceKernelGetProcessId();
    EXIT_SYSCALL(state);
    return hook < 0 ? hook : 0;
}

// Black out LiveArea for up to this many milliseconds, or until another app draws.
int valCoverShow(unsigned int ms) {
    uint32_t state;
    ENTER_SYSCALL(state);
    gone_pid = 0;
    cover(ksceKernelGetProcessId(), ms, 0);
    EXIT_SYSCALL(state);
    return 0;
}

// The same, with the logo: for while the Vita is starting.
int valCoverBoot(unsigned int ms) {
    uint32_t state;
    ENTER_SYSCALL(state);
    gone_pid = 0;
    cover(ksceKernelGetProcessId(), ms, 1);
    EXIT_SYSCALL(state);
    return 0;
}

int valCoverHide(void) {
    uint32_t state;
    ENTER_SYSCALL(state);
    covering = 0;
    EXIT_SYSCALL(state);
    return 0;
}

// Cover as soon as this app ends. 0 stops watching.
int valCoverWatch(SceUID pid) {
    uint32_t state;
    ENTER_SYSCALL(state);
    SceUID converted = pid > 0 ? kscePUIDtoGUID(ksceKernelGetProcessId(), pid) : 0;
    watched_kernel = converted > 0 ? converted : 0;
    watched = pid > 0 ? pid : 0;
    EXIT_SYSCALL(state);
    return 0;
}

void _start() __attribute__((weak, alias("module_start")));

int module_start(SceSize argc, const void *args) {
    for (int i = 0; i < 1024; i++)
        black_row[i] = 0xFF000000;
    hook = taiHookFunctionExportForKernel(KERNEL_PID, &set_ref, "SceDisplay",
                                          0x9FED47AC,   // SceDisplayForDriver
                                          0x16466675,   // ksceDisplaySetFrameBufInternal
                                          set_framebuf_hook);
    if (hook >= 0) {
        proc_events = ksceKernelRegisterProcEventHandler("valcover", &handler, 0);
        ps_thread = ksceKernelCreateThread("valcover_ps", ps_watch_thread, 0x40, 0x1000, 0, 0, NULL);
        if (ps_thread >= 0)
            ksceKernelStartThread(ps_thread, 0, NULL);
    }
    return SCE_KERNEL_START_SUCCESS;
}

int module_stop(SceSize argc, const void *args) {
    covering = 0;
    stopping = 1;
    if (ps_thread >= 0) {
        ksceKernelWaitThreadEnd(ps_thread, NULL, NULL);
        ksceKernelDeleteThread(ps_thread);
    }
    if (proc_events >= 0)
        ksceKernelUnregisterProcEventHandler(proc_events);
    if (hook >= 0)
        taiHookReleaseForKernel(hook, set_ref);
    return SCE_KERNEL_STOP_SUCCESS;
}
