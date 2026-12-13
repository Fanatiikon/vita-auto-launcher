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
#include <psp2kern/io/fcntl.h>
#include <psp2/touch.h>
#include <psp2kern/kernel/sysclib.h>
#include <taihen.h>
#include "logo.h"
#include "menu.h"
#include "valcover.h"
#include "valmenu.h"

#define MAX_MS         5000
#define BOOT_MAX_MS    9000      // starting up takes longer
#define AFTER_EXIT_MS  3000
#define AGAIN_MAX_MS   25000    // waiting for an app that is being started again
#define LAUNCH_MAX_MS  15000    // waiting for an app that was just started
#define START_AGAIN_US 1500000  // for LiveArea to leave after an app is asked for again
#define RESUME_HOLD_MS 500       // how long LiveArea takes to get out of the way
#define PS_TAP_US      700000    // a press of PS shorter than this is a tap
#define PS_GAP_US      300000    // and a second one this soon makes it a double press
#define PS_TWICE_US    400000    // where two are needed, how soon the second must follow
#define PS_COVER_MS    1500      // black after a press, until the launcher or menu takes over
#define PS_HOLD_US     900000
#define WAKE_QUIET_US  1500000   // presses right after waking up are only to wake up
// buttons that, pressed together with PS, make it something else (a screenshot, say)
#define OTHER_BUTTONS  (0xFFFF | SCE_CTRL_VOLUP | SCE_CTRL_VOLDOWN)

static tai_hook_ref_t set_ref;
static SceUID hook = -1;
static SceUID proc_events = -1;

static volatile SceUID shell_pid = 0;       // whose pictures get painted
static volatile int    covering = 0;
// The system dims the screen when the app being covered closes: the picture would dim and
// come back, so after that it stays plain black until the cover ends.
static volatile int black_now;

static volatile SceUID asked_by = 0;        // its own pictures don't end the cover
static volatile SceUID gone_pid = 0;        // nor do late ones from a closing app
static volatile uint32_t until;             // microseconds, may wrap around
static volatile uint32_t hold_until;        // another app drawing before this doesn't end it
static volatile SceUID watched = 0, watched_kernel = 0;
static uint32_t black_row[1024];
static uint32_t logo_row[LOGO_W];
static volatile int with_logo = 0;          // only while the Vita is starting
static volatile int logo_layer = -1;        // where the logo was last painted
static SceUID ps_thread = -1;
static volatile int stopping = 0;
static volatile int ps_asked = 0;           // PS asked for the launcher, and nobody has been told
static volatile int ps_once = 0;            // whether one press does that, rather than two
static volatile int ps_is_down = 0;
static volatile uint32_t app_took_ps;       // when an app last said the button is its own
static volatile int menu_open = 0;          // the Resume / Close menu is on screen
static volatile int menu_row = 0;
static volatile int sure_touched = 0;      // on "are you sure?": 1 finger on close it, 2 on go back
static volatile int box_touched = 0;       // a finger is on the selected choice
// A choice lights up for a moment before it happens: 1 on the menu, 2 and 3 "close it" and
// "go back" on "are you sure?"
static volatile int menu_flash = 0;
#define FLASH_US 160000
static volatile int menu_asking = 0;        // what will happen if you say yes
static volatile int menu_result = VALCOVER_MENU_GONE;
static volatile uint32_t menu_since;
static uint32_t menu_line[MENU_W];
// the launcher's picture of the menu, if it left one for this game
static ValMenuHeader shot;
static char wanted_game[12];                // the menu has been asked for, for this game
static volatile int menu_wanted = 0;
static volatile int picture_wanted = 0;     // look for a picture to show instead of black
static volatile int with_picture = 0;       // and this one has been loaded
static uint32_t two_rows[VALMENU_W * 2];    // of a picture's file, on their way in
static uint32_t wide_row[VALMENU_W];        // a row on its way to the screen

// The loading picture is held compressed, as graphics chips do it: each square of 4x4
// dots keeps two colours, and for every dot which mix of the two it is. That is the full
// size picture in a sixth of the memory, and memory that is ours from the start: taking
// some while an app is being launched left apps without enough to start (C1-2569-2).
// The two colours are kept exactly: with fewer shades, dark skies turn to blotches.
typedef struct {
    unsigned char from[3], to[3];   // red, green, blue
    unsigned char picks[4];         // a row each, two bits a dot: 0 is `from`, 3 is `to`
} Square;
static Square packed[(VALMENU_W / 4) * (VALMENU_H / 4)];
static uint32_t four_rows[VALMENU_W * 4];   // on their way in or out of it
static SceUID shot_block = -1;
static uint16_t *volatile shot16 = NULL;    // the same, two bytes a dot, if that is all there was room for
static uint32_t *volatile shot_pixels = NULL;

static volatile int resuming = 0;           // the cover is over a game on its way back
static volatile int launching = 0;          // the cover is over an app that the launcher just started
static volatile int start_pressed = 0;      // PS was pressed then, and nobody has asked yet

static volatile int over_app;              // the cover goes over the app's own frames too
static volatile int have_picture;          // the loading picture is in memory
static volatile uint32_t picture_at;        // when it was loaded
#define PICTURE_AGAIN_US 30000000   // not reused after longer than this: it may be another game's

static void cover(SceUID by, unsigned int ms, int logo) {
    if (!shell_pid)
        return;
    if (logo && ms >= MAX_MS)
        ms = BOOT_MAX_MS;               // asked for as long as possible
    else if (ms > MAX_MS)
        ms = MAX_MS;
    with_logo = logo;
    with_picture = 0;
    over_app = 0;
    black_now = 0;
    resuming = 0;
    launching = 0;
    asked_by = by;
    hold_until = (uint32_t)ksceKernelGetSystemTimeWide();
    until = hold_until + ms * 1000;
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

#define FRAME 4      // how thick the frame round the selection is

// A piece of one line of the frame.
// The launcher's picture, with a frame round what is selected.
static void paint_16(const SceDisplayFrameBuf *p, const uint16_t *pixels) {
    for (int y = 0; y < VALMENU_H; y++) {
        const uint16_t *from = pixels + y * VALMENU_W;
        for (int x = 0; x < VALMENU_W; x++) {
            uint32_t v = from[x], r = v & 31, g = (v >> 5) & 63, b = v >> 11;
            wide_row[x] = 0xFF000000 | (b << 3 | b >> 2) << 16 | (g << 2 | g >> 4) << 8 | (r << 3 | r >> 2);
        }
        if (ksceKernelCopyToUser((uint32_t *)p->base + y * p->pitch, wide_row, sizeof(wide_row)) < 0)
            break;
    }
}

static inline uint32_t colour(const unsigned char *c) {
    return 0xFF000000 | (uint32_t)c[2] << 16 | (uint32_t)c[1] << 8 | c[0];
}

// A third of the way from one colour to another.
static inline uint32_t third(uint32_t a, uint32_t b) {
    uint32_t r = (2 * (a & 0xFF) + (b & 0xFF) + 1) / 3;
    uint32_t g = (2 * ((a >> 8) & 0xFF) + ((b >> 8) & 0xFF) + 1) / 3;
    uint32_t bl = (2 * ((a >> 16) & 0xFF) + ((b >> 16) & 0xFF) + 1) / 3;
    return 0xFF000000 | bl << 16 | g << 8 | r;
}

static void paint_packed(const SceDisplayFrameBuf *p) {
    const Square *square = packed;
    for (int y = 0; y < VALMENU_H; y += 4) {
        for (int left = 0; left < VALMENU_W; left += 4, square++) {
            uint32_t mix[4];
            mix[0] = colour(square->from);
            mix[3] = colour(square->to);
            mix[1] = third(mix[0], mix[3]);
            mix[2] = third(mix[3], mix[0]);
            for (int i = 0; i < 16; i++)
                four_rows[(i / 4) * VALMENU_W + left + (i & 3)] =
                    mix[(square->picks[i / 4] >> (2 * (i & 3))) & 3];
        }
        for (int row = 0; row < 4; row++)
            if (ksceKernelCopyToUser((uint32_t *)p->base + (y + row) * p->pitch,
                                     four_rows + row * VALMENU_W, VALMENU_W * 4) < 0)
                return;
    }
}

// How much of this pixel is inside a box with rounded corners, from 0 to 16.
static int inside(int x, int y, int w, int h, int round) {
    if (x < 0 || y < 0 || x >= w || y >= h)
        return 0;
    int ex = x < w - 1 - x ? x : w - 1 - x;     // how far from the nearer side
    int ey = y < h - 1 - y ? y : h - 1 - y;
    if (ex >= round || ey >= round)
        return 16;
    int n = 0;
    for (int i = 0; i < 4; i++)
        for (int j = 0; j < 4; j++) {
            int dx = round * 8 - (ex * 8 + 2 * i + 1), dy = round * 8 - (ey * 8 + 2 * j + 1);
            n += dx * dx + dy * dy <= round * round * 64;
        }
    return n;
}

// Lights up a box with rounded corners, over what has been drawn.
static void brighten(const SceDisplayFrameBuf *p, int left, int top, int w, int h, int round) {
    static uint32_t line[VALMENU_W];
    if (left < 0 || top < 0 || w <= 0 || h <= 0 || left + w > (int)p->width || top + h > (int)p->height || w > VALMENU_W)
        return;
    for (int y = 0; y < h; y++) {
        int from_edge = y < h - 1 - y ? y : h - 1 - y;
        int inset = 0;
        if (from_edge < round) {
            int dy = round - from_edge, across = 0;
            while ((across + 1) * (across + 1) + dy * dy <= round * round)
                across++;
            inset = round - across;
        }
        int width = w - 2 * inset;
        uint32_t *at = (uint32_t *)p->base + (top + y) * p->pitch + left + inset;
        if (width <= 0)
            continue;
        if (ksceKernelCopyFromUser(line, at, width * 4) < 0)
            return;
        for (int x = 0; x < width; x++) {
            uint32_t c = line[x];
            uint32_t r = c & 0xFF, g = (c >> 8) & 0xFF, b = (c >> 16) & 0xFF;
            r += ((255 - r) * 120) >> 8;
            g += ((255 - g) * 120) >> 8;
            b += ((255 - b) * 120) >> 8;
            line[x] = 0xFF000000 | b << 16 | g << 8 | r;
        }
        if (ksceKernelCopyToUser(at, line, width * 4) < 0)
            return;
    }
}

// The white frame round the selection, with the same corners as what it goes round.
static void frame_round(const SceDisplayFrameBuf *p, int left, int top, int w, int h, int round) {
    static uint32_t line[VALMENU_W];
    if (left < 0 || top < 0 || w <= 0 || h <= 0 || left + w > (int)p->width || top + h > (int)p->height || w > VALMENU_W)
        return;
    for (int y = 0; y < h; y++) {
        uint32_t *at = (uint32_t *)p->base + (top + y) * p->pitch + left;
        if (ksceKernelCopyFromUser(line, at, w * 4) < 0)
            return;
        for (int x = 0; x < w; x++) {
            int part = inside(x, y, w, h, round) -
                       inside(x - FRAME, y - FRAME, w - 2 * FRAME, h - 2 * FRAME, round - FRAME);
            if (part <= 0)
                continue;
            uint32_t c = line[x];
            uint32_t r = c & 0xFF, g = (c >> 8) & 0xFF, b = (c >> 16) & 0xFF;
            r += (255 - r) * part / 16;
            g += (255 - g) * part / 16;
            b += (255 - b) * part / 16;
            line[x] = 0xFF000000 | b << 16 | g << 8 | r;
        }
        if (ksceKernelCopyToUser(at, line, w * 4) < 0)
            return;
    }
}

// The same picture on a frame of another size, which an app that draws smaller frames
// needs. Takes the nearest pixel.
static void paint_packed_scaled(const SceDisplayFrameBuf *p) {
    static uint32_t line[1024];
    static uint32_t rows4[VALMENU_W * 4];       // its own, as another frame may be painted at once
    int last_group = -1;
    if (p->width > 1024)
        return;
    for (unsigned int y = 0; y < p->height; y++) {
        int sy = y * VALMENU_H / p->height, group = sy / 4;
        if (group != last_group) {
            last_group = group;
            const Square *square = packed + group * (VALMENU_W / 4);
            for (int left = 0; left < VALMENU_W; left += 4, square++) {
                uint32_t mix[4];
                mix[0] = colour(square->from);
                mix[3] = colour(square->to);
                mix[1] = third(mix[0], mix[3]);
                mix[2] = third(mix[3], mix[0]);
                for (int i = 0; i < 16; i++)
                    rows4[(i / 4) * VALMENU_W + left + (i & 3)] =
                        mix[(square->picks[i / 4] >> (2 * (i & 3))) & 3];
            }
        }
        const uint32_t *from = rows4 + (sy % 4) * VALMENU_W;
        for (unsigned int x = 0; x < p->width; x++)
            line[x] = from[x * VALMENU_W / p->width];
        if (ksceKernelCopyToUser((uint32_t *)p->base + y * p->pitch, line, p->width * 4) < 0)
            return;
    }
}

static void paint_shot(const SceDisplayFrameBuf *p, const uint32_t *pixels) {
    int row_now = menu_row;
    ValMenuBox b = shot.box[row_now];           // checked when it was loaded
    int round = row_now < 2 ? b.h / 2 : b.w * 15 / 100;     // buttons are pills, games are tiles
    const uint16_t *fewer = shot16;
    if (!pixels && fewer)
        paint_16(p, fewer);
    if (pixels)
        for (int y = 0; y < VALMENU_H; y++)
            if (ksceKernelCopyToUser((uint32_t *)p->base + y * p->pitch, pixels + y * VALMENU_W, VALMENU_W * 4) < 0)
                return;
    int out = FRAME + 2;                        // a small gap between the two
    frame_round(p, b.x - out, b.y - out, b.w + 2 * out, b.h + 2 * out, round + out);
    if (menu_flash == 1 || box_touched)
        brighten(p, b.x, b.y, b.w, b.h, round);
}

// The plain menu, or the "are you sure?", in the middle of a black screen.
static void paint_menu(const SceDisplayFrameBuf *p) {
    const uint32_t *pixels = shot_pixels;
    int flash = menu_flash;
    int sure = flash == 1 ? 0 : flash ? 1 : menu_asking != 0;    // stay put while lit
    int lit = flash == 2 ? 1 : flash == 3 ? 2 : sure_touched;
    if (!sure && (pixels || shot16) && p->width == VALMENU_W && p->height == VALMENU_H) {
        paint_shot(p, pixels);
        return;
    }
    unsigned int left = (p->width - MENU_W) / 2, top = (p->height - MENU_H) / 2;
    const unsigned char *picture = menu_pixels[sure ? 2 : menu_row ? 1 : 0];
    for (unsigned int y = 0; y < p->height; y++) {
        uint32_t *row = (uint32_t *)p->base + y * p->pitch;
        if (ksceKernelCopyToUser(row, black_row, p->width * 4) < 0)
            break;
        if (y >= top && y < top + MENU_H) {
            const unsigned char *from = picture + (y - top) * MENU_W;
            int line = y - top;
            for (int x = 0; x < MENU_W; x++)
                menu_line[x] = menu_colors[from[x]];
            if (sure && lit && line >= 142 && line < 188) {     // light up the one chosen
                int start = lit == 1 ? 20 : MENU_W / 2 + 4;
                for (int x = start; x < start + MENU_W / 2 - 24; x++)
                    if (from[x] == picture[0] &&        // behind the words only
                        inside(x - start, line - 142, MENU_W / 2 - 24, 46, 23) >= 8)
                        menu_line[x] = 0xFF6E4A3A;
            }
            if (ksceKernelCopyToUser(row + left, menu_line, sizeof(menu_line)) < 0)
                break;
        }
    }
    if (!sure && (flash == 1 || box_touched))
        brighten(p, left + 60, top + 60 + (menu_row ? 62 : 0), MENU_W - 120, 50, 25);
}


static int set_framebuf_hook(int head, int index, const SceDisplayFrameBuf *p, int sync) {
    // While the launcher starts, the screen is blanked for a couple of seconds. Leaving
    // that out keeps the last picture, the logo, on screen.
    if (covering && with_logo && head == 0 && index == logo_layer && (!p || !p->base) &&
        (int32_t)(until - (uint32_t)ksceKernelGetSystemTimeWide()) > 0)
        return 0;
    if (menu_open && head == 0 && p && p->base &&
        p->width >= 480 && p->width <= 960 && p->height >= 272 && p->height <= 544 &&
        p->pitch >= p->width && p->pitch <= 1024 && ksceKernelGetProcessId() == shell_pid) {
        paint_menu(p);
        return TAI_CONTINUE(int, set_ref, head, index, p, sync);
    }
    // The size limits keep us inside a normal Vita screen buffer.
    if (covering && head == 0 && p && p->base &&
        p->width >= 480 && p->width <= 960 && p->height >= 272 && p->height <= 544 &&
        p->pitch >= p->width && p->pitch <= 1024) {
        SceUID pid = ksceKernelGetProcessId();
        if ((int32_t)(until - (uint32_t)ksceKernelGetSystemTimeWide()) <= 0) {
            covering = 0;
        } else if (pid == shell_pid) {
            int black = black_now;
            if (with_picture && !black && p->width == VALMENU_W && p->height == VALMENU_H)
                paint_packed(p);
            else
                paint(p);
            if (with_logo)
                logo_layer = index;
        } else if (over_app) {
            // An app started again draws frames of its own while it loads: they are covered
            // too, whether it draws them itself or from the kernel, as Adrenaline may.
            if (pid != KERNEL_PID)
                black_now = 1;              // the app is drawing: the dim is about to start
            int black = black_now;
            if (with_picture && !black && p->width == VALMENU_W && p->height == VALMENU_H)
                paint_packed(p);
            else if (with_picture && !black)
                paint_packed_scaled(p);
            else
                paint(p);
        } else if (with_logo) {
            // While starting up, the launcher shows blank frames before it is ready, and
            // the logo would blink. So it goes over those too, until the launcher calls
            // valCoverHide (or the time is up).
            if (pid != KERNEL_PID)
                paint(p);
        } else if (pid != asked_by && pid != gone_pid && pid != KERNEL_PID &&
                   (int32_t)((uint32_t)ksceKernelGetSystemTimeWide() - hold_until) >= 0) {
            covering = 0;                   // the next app is on screen
        }
    }
    return TAI_CONTINUE(int, set_ref, head, index, p, sync);
}

static void drop_shot(void) {
    shot_pixels = NULL;
    shot16 = NULL;
    if (shot_block >= 0)
        ksceKernelFreeMemBlock(shot_block);
    shot_block = -1;
}

// Memory for a picture.
static void *picture_memory(int bytes) {
    drop_shot();
    shot_block = ksceKernelAllocMemBlock("valmenu", SCE_KERNEL_MEMBLOCK_TYPE_KERNEL_RW,
                                         (bytes + 0xFFF) & ~0xFFF, NULL);
    void *base = NULL;
    if (shot_block < 0 || ksceKernelGetMemBlockBase(shot_block, &base) < 0)
        return NULL;
    return base;
}

// Reads a screenful into two bytes a dot. The pattern added before cutting the colours
// down keeps smooth shades from turning into stripes. 1 if it was all there.
static int read_16(SceUID fd, uint16_t *to) {
    static const unsigned char pattern[4][4] = {
        { 0, 8, 2, 10 }, { 12, 4, 14, 6 }, { 3, 11, 1, 9 }, { 15, 7, 13, 5 } };
    for (int y = 0; y < VALMENU_H; y += 2) {
        if (ksceIoRead(fd, two_rows, sizeof(two_rows)) != sizeof(two_rows))
            return 0;
        for (int i = 0; i < 2 * VALMENU_W; i++) {
            int x = i % VALMENU_W, row = y + i / VALMENU_W;
            uint32_t v = two_rows[i], add = pattern[row & 3][x & 3];
            uint32_t r = (v & 0xFF) + add / 2, g = ((v >> 8) & 0xFF) + add / 4,
                     b = ((v >> 16) & 0xFF) + add / 2;
            r = r > 255 ? 255 : r;
            g = g > 255 ? 255 : g;
            b = b > 255 ? 255 : b;
            to[row * VALMENU_W + x] = r >> 3 | (g >> 2) << 5 | (b >> 3) << 11;
        }
    }
    return 1;
}

// Which of the 16 dots is least like this one.
static int farthest(int dot[16][3], const int *from) {
    int best = 0, far = -1;
    for (int i = 0; i < 16; i++) {
        int r = dot[i][0] - from[0], g = dot[i][1] - from[1], b = dot[i][2] - from[2];
        if (r * r + g * g + b * b > far) {
            far = r * r + g * g + b * b;
            best = i;
        }
    }
    return best;
}

// For each dot, the nearest of the four mixes of `a` and `b` (0 to 3).
static void choose(int dot[16][3], const int *a, const int *b, int *pick) {
    int dr = b[0] - a[0], dg = b[1] - a[1], db = b[2] - a[2];
    int length = dr * dr + dg * dg + db * db;
    for (int i = 0; i < 16; i++) {
        int along = (dot[i][0] - a[0]) * dr + (dot[i][1] - a[1]) * dg + (dot[i][2] - a[2]) * db;
        int k = length && along > 0 ? (3 * along + length / 2) / length : 0;
        pick[i] = k > 3 ? 3 : k;
    }
}

// Compresses the four rows just read into a row of squares.
static void pack_rows(Square *square) {
    for (int left = 0; left < VALMENU_W; left += 4, square++) {
        int dot[16][3], middle[3] = { 0, 0, 0 };
        for (int i = 0; i < 16; i++) {
            uint32_t v = four_rows[(i / 4) * VALMENU_W + left + (i & 3)];
            for (int c = 0; c < 3; c++) {
                dot[i][c] = (v >> (8 * c)) & 0xFF;
                middle[c] += dot[i][c];
            }
        }
        for (int c = 0; c < 3; c++)
            middle[c] /= 16;
        // start with the two dots furthest apart ...
        int one = farthest(dot, middle), other = farthest(dot, dot[one]);
        int a[3], b[3], pick[16];
        for (int c = 0; c < 3; c++) {
            a[c] = dot[one][c];
            b[c] = dot[other][c];
        }
        choose(dot, a, b, pick);
        // ... then move them to what suits all sixteen best
        int aa = 0, ab = 0, bb = 0, to_a[3] = { 0, 0, 0 }, to_b[3] = { 0, 0, 0 };
        for (int i = 0; i < 16; i++) {
            int k = pick[i];
            aa += (3 - k) * (3 - k);
            ab += (3 - k) * k;
            bb += k * k;
            for (int c = 0; c < 3; c++) {
                to_a[c] += 3 * (3 - k) * dot[i][c];
                to_b[c] += 3 * k * dot[i][c];
            }
        }
        int det = aa * bb - ab * ab;
        for (int c = 0; det && c < 3; c++) {
            int x = (bb * to_a[c] - ab * to_b[c] + det / 2) / det;
            int y = (aa * to_b[c] - ab * to_a[c] + det / 2) / det;
            a[c] = x < 0 ? 0 : x > 255 ? 255 : x;
            b[c] = y < 0 ? 0 : y > 255 ? 255 : y;
        }
        if (!det) {         // all alike: their average
            for (int c = 0; c < 3; c++)
                a[c] = b[c] = middle[c];
        }
        choose(dot, a, b, pick);
        for (int c = 0; c < 3; c++) {
            square->from[c] = a[c];
            square->to[c] = b[c];
        }
        for (int row = 0; row < 4; row++)
            square->picks[row] = pick[4 * row] | pick[4 * row + 1] << 2 |
                                 pick[4 * row + 2] << 4 | pick[4 * row + 3] << 6;
    }
}

// The picture to show while an app loads, if the launcher left one.
static void load_picture(void) {
    SceUID fd = ksceIoOpen(VALCOVER_PICTURE, SCE_O_RDONLY, 0);
    if (fd < 0)
        return;
    int y = 0;
    while (y < VALMENU_H && ksceIoRead(fd, four_rows, sizeof(four_rows)) == sizeof(four_rows)) {
        pack_rows(packed + (y / 4) * (VALMENU_W / 4));
        y += 4;
    }
    if (y == VALMENU_H) {
        with_picture = 1;
        have_picture = 1;               // it stays in memory, for a start that has to be repeated
        picture_at = (uint32_t)ksceKernelGetSystemTimeWide();
    }
    ksceIoClose(fd);
    ksceIoRemove(VALCOVER_PICTURE);         // it was for this once
}

// Loads the launcher's picture, if there is one and it was made for this game.
static void load_shot(const char *game) {
    const int bytes = VALMENU_W * VALMENU_H * 4;
    shot_pixels = NULL;
    shot16 = NULL;
    SceUID fd = ksceIoOpen(VALMENU_PATH, SCE_O_RDONLY, 0);
    if (fd < 0)
        return;
    int good = ksceIoRead(fd, &shot, sizeof(shot)) == sizeof(shot) && shot.magic == VALMENU_MAGIC &&
               strncmp(shot.game, game, 9) == 0 && shot.count <= VALMENU_GAMES;
    // every frame has to be well inside the screen
    for (unsigned int i = 0; good && i < 2 + shot.count; i++) {
        ValMenuBox b = shot.box[i];
        good = b.x >= 8 && b.y >= 8 && b.w <= VALMENU_W && b.h <= VALMENU_H &&
               b.x + b.w <= VALMENU_W - 8 && b.y + b.h <= VALMENU_H - 8;
    }
    if (good) {
        void *base = picture_memory(bytes);
        if (base) {
            if (ksceIoRead(fd, base, bytes) == bytes)
                shot_pixels = base;
        } else if ((base = picture_memory(bytes / 2)) && read_16(fd, base)) {
            shot16 = base;          // a big game leaves too little for the whole thing
        }
    }
    ksceIoClose(fd);
}

// Pressing PS twice means you want the launcher. For a launcher that can stay open
// beside a game it is once instead, and twice means you want LiveArea, as does pressing
// it while the screen is covered. (Opening any other launcher may close the game, which
// one stray press mustn't do.)
// Whether the cover is up because a launcher is starting something. PS is kept from the
// system until it is there: pressed in between, it leaves things half started.
static int starting_app(void) {
    // (An app started again, as the first PSP app is, is covered by the shell and counts too.)
    return covering && !with_logo && (over_app || (!resuming && asked_by != shell_pid)) &&
           (int32_t)(until - (uint32_t)ksceKernelGetSystemTimeWide()) > 0;
}

// ---- touching the menu ----

// LiveArea reads the screen all the time, and we sit in the middle of that to hide the
// touches from it. So that is where we see them too.
static volatile int finger = -1;     // 1 down, 0 up, -1 waiting to see no finger at all
static volatile int tapped_screen, tap_x, tap_y;

static void note_touch(const SceTouchData *user) {
    SceTouchData touch;
    if (ksceKernelCopyFromUser(&touch, user, sizeof(touch)) < 0)
        return;
    if (touch.reportNum > 0) {
        if (finger >= 0) {
            tap_x = touch.report[0].x / 2;     // the panel is twice as fine as the screen
            tap_y = touch.report[0].y / 2;
            finger = 1;
        }
    } else {
        if (finger == 1)
            tapped_screen = 1;
        finger = 0;
    }
}

// Which choice is at this point of the screen: 0 Resume, 1 Close, 2 and up a game. -1: none.
static int choice_at(int x, int y) {
    if (shot_pixels || shot16) {            // the launcher's picture says where they are
        for (int i = 0; i < 2 + (int)shot.count; i++) {
            ValMenuBox b = shot.box[i];
            if (x >= b.x - 6 && x < b.x + b.w + 6 && y >= b.y - 6 && y < b.y + b.h + 6)
                return i;
        }
        return -1;
    }
    int left = (VALMENU_W - MENU_W) / 2, top = (VALMENU_H - MENU_H) / 2;     // the plain one
    for (int i = 0; i < 2; i++) {
        int row = top + 60 + i * 62;
        if (x >= left + 60 && x < left + MENU_W - 60 && y >= row - 5 && y < row + 55)
            return i;
    }
    return -1;
}

// 1 when a finger has just been lifted, with where it was. A finger that was already
// down when the menu came up doesn't count.
static int finger_lifted(int *x, int *y) {
    if (!tapped_screen)
        return 0;
    tapped_screen = 0;
    *x = tap_x;
    *y = tap_y;
    return 1;
}

static int ps_watch_thread(SceSize args, void *argp) {
    int was_down = 0, tapped = 0, chosen = 0, spoiled = 0, second = 0, during_start = 0;
    uint32_t down_at = 0, tapped_at = 0, old_buttons = 0, closed_at = 0;
    uint32_t last = (uint32_t)ksceKernelGetSystemTimeWide();
    // When we last woke up. It is compared as "how long ago", never as "is that later than
    // now": on this 32-bit clock a long-past time looks like a future one after 36 minutes,
    // and every press was ignored for the next 36.
    uint32_t woke_at = last - WAKE_QUIET_US;
    while (!stopping) {
        SceCtrlData pad;
        memset(&pad, 0, sizeof(pad));
        int down = ksceCtrlPeekBufferPositive(0, &pad, 1) > 0 && (pad.buttons & SCE_CTRL_PSBUTTON);
        if (picture_wanted) {
            picture_wanted = 0;
            if (!menu_open && covering)
                load_picture();
        }
        if (menu_wanted) {
            with_picture = 0;
            load_shot(wanted_game);
            covering = 0;
            menu_row = 0;
            menu_asking = 0;
            menu_since = (uint32_t)ksceKernelGetSystemTimeWide();
            menu_open = 1;
            menu_wanted = 0;
        }
        uint32_t now = (uint32_t)ksceKernelGetSystemTimeWide();
        ps_is_down = down;
        if (now - last > 500000) {          // we were asleep
            woke_at = now;
            tapped = 0;
        }
        last = now;
        if (down && !was_down) {
            down_at = now;
            during_start = (launching || over_app) && starting_app();
            second = !ps_once && tapped && now - tapped_at < PS_TWICE_US;
            // A press that closes the menu doesn't count. Where one press is enough,
            // neither does one that lifts the cover, or the second of two. Where it takes
            // two, one over the cover still counts: it can outlast what it was hiding.
            spoiled = starting_app() || menu_open || (ps_once && (covering || tapped)) ||
                      now - woke_at < WAKE_QUIET_US || now - app_took_ps < 200000;
            tapped = 0;
        }
        if (down && (pad.buttons & OTHER_BUTTONS))
            spoiled = 1;
        if (!down && was_down && !spoiled && now - down_at < PS_TAP_US) {      // not held
            if (second) {
                ps_asked = 1;
            } else {
                tapped = 1;
                tapped_at = now;
                if (ps_once) {
                    // The system is on its way to LiveArea already: hide that while we
                    // wait to see whether a second press follows, which lifts this again.
                    // The game may draw a few more times as it leaves, so that mustn't
                    // end it.
                    gone_pid = 0;
                    cover(shell_pid, PS_COVER_MS, 0);
                    hold_until += PS_HOLD_US;
                }
            }
        }
        if (ps_once && tapped && !down && now - tapped_at >= PS_GAP_US) {   // no second one came
            tapped = 0;
            ps_asked = 1;
        }
        if (!down && was_down && during_start) {
            during_start = 0;
            start_pressed = 1;
            // stay black while the app is fetched back, whatever draws meanwhile
            hold_until = now + START_AGAIN_US;
            if ((int32_t)(until - now) < LAUNCH_MAX_MS * 1000 / 2)
                until = now + LAUNCH_MAX_MS * 1000 / 2;
        }
        if (down && covering && !starting_app())
            covering = 0;
        uint32_t pressed = pad.buttons & ~old_buttons;
        old_buttons = pad.buttons;
        static uint32_t flash_since;
        if (menu_flash && (!menu_open || now - flash_since >= FLASH_US))
            menu_flash = 0;
        if (menu_flash)
            pressed = 0;
        int was_asking = menu_asking, was_chosen = chosen;
        int x, y;
        int touched = 0, on_box = 0;                // show what the finger is on
        if (finger == 1 && !chosen) {
            if (menu_asking) {
                int line = (VALMENU_H - MENU_H) / 2 + 164;
                int half = VALMENU_W / 2;
                if (tap_y >= line - 35 && tap_y < line + 35 && tap_x >= half - MENU_W / 2 && tap_x < half + MENU_W / 2)
                    touched = tap_x < half ? 1 : 2;
            } else {
                int on = choice_at(tap_x, tap_y);
                if (on >= 0) {
                    menu_row = on;
                    on_box = 1;
                }
            }
        }
        sure_touched = touched;
        box_touched = on_box;
        if (finger_lifted(&x, &y) && !chosen && !menu_flash && now - menu_since >= PS_GAP_US) {
            if (menu_asking) {                      // "X: close it     O: go back"
                int line = (VALMENU_H - MENU_H) / 2 + 164;
                int half = VALMENU_W / 2;
                if (y >= line - 35 && y < line + 35 && x >= half - MENU_W / 2 && x < half + MENU_W / 2) {
                    if (x < half)
                        chosen = menu_asking;
                    else
                        menu_asking = 0;
                }
            } else {
                int hit = choice_at(x, y);
                if (hit == 0) {
                    menu_row = 0;
                    chosen = VALCOVER_MENU_RESUME;
                } else if (hit > 0) {
                    menu_row = hit;
                    menu_asking = hit == 1 ? VALCOVER_MENU_CLOSE : VALCOVER_MENU_GAME + hit - 2;
                }
            }
        }
        if (!menu_open) {
            chosen = 0;
        } else if (!menu_flash && down && !was_down && now - menu_since >= PS_GAP_US) {
            menu_result = VALCOVER_MENU_GONE;       // PS: you want LiveArea
            menu_open = 0;
        } else if (!chosen && menu_asking) {
            // closing a game loses whatever wasn't saved, so ask first
            if (pressed & SCE_CTRL_CROSS)
                chosen = menu_asking;
            if (pressed & SCE_CTRL_CIRCLE)
                menu_asking = 0;
        } else if (!chosen) {
            if (!shot_pixels && !shot16) {          // plain: one button above the other
                if (pressed & SCE_CTRL_UP)
                    menu_row = 0;
                if (pressed & SCE_CTRL_DOWN)
                    menu_row = 1;
            } else {                                // two buttons, with the games below
                int last = 1 + shot.count;
                if ((pressed & SCE_CTRL_UP) && menu_row > 1)
                    menu_row = 0;
                if ((pressed & SCE_CTRL_DOWN) && menu_row < 2 && shot.count)
                    menu_row = 2;
                if ((pressed & SCE_CTRL_LEFT) && menu_row != 0 && menu_row != 2)
                    menu_row--;
                if ((pressed & SCE_CTRL_RIGHT) && menu_row != 1 && menu_row < last)
                    menu_row++;
            }
            if (pressed & SCE_CTRL_CROSS) {
                if (menu_row == 0)
                    chosen = VALCOVER_MENU_RESUME;
                else
                    menu_asking = menu_row == 1 ? VALCOVER_MENU_CLOSE : VALCOVER_MENU_GAME + menu_row - 2;
            }
            if (pressed & SCE_CTRL_CIRCLE) {
                menu_row = 0;                       // so that Resume is what lights up
                chosen = VALCOVER_MENU_RESUME;
            }
        } else if (!menu_flash && !(pad.buttons & (SCE_CTRL_CROSS | SCE_CTRL_CIRCLE))) {
            // only once the button is let go, so that LiveArea never sees it
            gone_pid = 0;
            cover(shell_pid, MAX_MS, 0);
            menu_open = 0;
            menu_result = chosen;
        }
        if (menu_open && (menu_asking != was_asking || chosen != was_chosen)) {
            flash_since = now;
            menu_flash = !was_asking ? 1 : chosen && chosen != VALCOVER_MENU_RESUME ? 2 : 3;
        }
        was_down = down;
        // The picture is big: give its memory back, a moment after the menu has gone so
        // that it can't still be being drawn.
        if (menu_open)
            closed_at = now;
        else if (shot_block >= 0 && now - closed_at > 500000)
            drop_shot();
        ksceKernelDelayThread(20000);
    }
    return 0;
}

// ---- while the menu is open, LiveArea must not react to buttons or touches underneath

static int menu_blocks(void) {
    return menu_open && ksceKernelGetProcessId() == shell_pid;
}

// Empties what was just handed to LiveArea, all but the PS button.
static void hide_buttons(SceCtrlData *user, int count) {
    for (int i = 0; i < count && i < 64; i++) {
        SceCtrlData d;
        if (ksceKernelCopyFromUser(&d, user + i, sizeof(d)) < 0)
            return;
        d.buttons &= SCE_CTRL_PSBUTTON;
        d.lx = d.ly = d.rx = d.ry = 127;
        ksceKernelCopyToUser(user + i, &d, sizeof(d));
    }
}

// Takes just the PS button out.
static void hide_ps(SceCtrlData *user, int count) {
    for (int i = 0; i < count && i < 64; i++) {
        SceCtrlData d;
        if (ksceKernelCopyFromUser(&d, user + i, sizeof(d)) < 0)
            return;
        if (!(d.buttons & SCE_CTRL_PSBUTTON))
            continue;
        d.buttons &= ~SCE_CTRL_PSBUTTON;
        ksceKernelCopyToUser(user + i, &d, sizeof(d));
    }
}

static void hide_touches(SceTouchData *user, int count) {
    SceUInt32 none = 0;
    for (int i = 0; i < count && i < 64; i++)
        ksceKernelCopyToUser(&user[i].reportNum, &none, sizeof(none));
}

#define CTRL_HOOKS 8
#define TOUCH_HOOKS 8
static const uint32_t ctrl_nids[CTRL_HOOKS] = {
    0xA9C3CED6, 0x15F81E8C, 0xA59454D3, 0x860BF292,     // sceCtrlPeekBufferPositive, 2, Ext, Ext2
    0x67E7AB83, 0xC4226A3E, 0xE2D99296, 0xA7178860,     // sceCtrlReadBufferPositive, 2, Ext, Ext2
};
static const uint32_t touch_nids[TOUCH_HOOKS] = {
    0xFF082DF0, 0x3AD3D0A1, 0x169A1D58, 0x39401BEA,     // sceTouchPeek, 2, sceTouchRead, 2
    0x04440622, 0x2CF6D7E2, 0x93B5635B, 0x9F0ACAF9,     // PeekRegion, Ext, ReadRegion, Ext
};
static tai_hook_ref_t ctrl_refs[CTRL_HOOKS], touch_refs[TOUCH_HOOKS];
static SceUID ctrl_ids[CTRL_HOOKS], touch_ids[TOUCH_HOOKS];

#define CTRL_HOOK(n)                                                        \
    static int ctrl_hook_##n(int port, SceCtrlData *data, int count) {      \
        int got = TAI_CONTINUE(int, ctrl_refs[n], port, data, count);       \
        if (got > 0 && menu_blocks())                                       \
            hide_buttons(data, got);                                        \
        else if (got > 0 && starting_app() &&                               \
                 ksceKernelGetProcessId() == shell_pid)                     \
            hide_ps(data, got);                                             \
        return got;                                                         \
    }
#define TOUCH_HOOK(n)                                                       \
    static int touch_hook_##n(SceUInt32 port, SceTouchData *data, SceUInt32 count, int d, int e, int f) { \
        int got = TAI_CONTINUE(int, touch_refs[n], port, data, count, d, e, f);     /* the Region ones take more */ \
        if (got > 0 && menu_blocks()) {                                     \
            if (port == SCE_TOUCH_PORT_FRONT)                               \
                note_touch(data + (got <= 64 ? got - 1 : 0));   /* the newest */ \
            hide_touches(data, got);                                        \
        } else if (!menu_open) {                                            \
            finger = -1;                                                    \
            tapped_screen = 0;                                              \
        }                                                                   \
        return got;                                                         \
    }
CTRL_HOOK(0) CTRL_HOOK(1) CTRL_HOOK(2) CTRL_HOOK(3) CTRL_HOOK(4) CTRL_HOOK(5) CTRL_HOOK(6) CTRL_HOOK(7)
TOUCH_HOOK(0) TOUCH_HOOK(1) TOUCH_HOOK(2) TOUCH_HOOK(3)
TOUCH_HOOK(4) TOUCH_HOOK(5) TOUCH_HOOK(6) TOUCH_HOOK(7)

// ---- cover when the launcher starts something ----
// For a launcher that doesn't ask for the cover itself: we see it ask the system to start
// an app, and black out LiveArea then.

#define LAUNCH_HOOKS 2

static const uint32_t launch_nids[LAUNCH_HOOKS] = {
    0x37CE3984, 0x4B45EAC0,         // _sceAppMgrLaunchAppByUri, 2
};
static tai_hook_ref_t launch_refs[LAUNCH_HOOKS];
static SceUID launch_ids[LAUNCH_HOOKS] = { -1, -1 };
static volatile SceUID launcher, launcher_kernel;   // its process, both ways of saying it

// Covers if it is the launcher asking, and it hasn't done so already. 1 if we did.
static int launcher_starting(void) {
    SceUID by = ksceKernelGetProcessId();
    if (!launcher || (by != launcher && by != launcher_kernel) || covering || menu_open)
        return 0;
    gone_pid = 0;
    cover(by, MAX_MS, 0);
    launching = 1;
    return 1;
}

// These run on the caller's system call, so they do no more than set the cover.
#define LAUNCH_HOOK(n)                                                              \
    static int launch_hook_##n(int a, int b, int c, int d, int e, int f) {          \
        int ours = launcher_starting();                                             \
        int result = TAI_CONTINUE(int, launch_refs[n], a, b, c, d, e, f);           \
        if (ours && result < 0)                                                     \
            covering = 0;           /* nothing is coming */                         \
        return result;                                                              \
    }
LAUNCH_HOOK(0) LAUNCH_HOOK(1)

static void hook_launches(void) {
    const void *to[LAUNCH_HOOKS] = { launch_hook_0, launch_hook_1 };
    for (int i = 0; i < LAUNCH_HOOKS; i++)
        launch_ids[i] = taiHookFunctionExportForKernel(KERNEL_PID, &launch_refs[i], "SceAppMgr",
                                                       TAI_ANY_LIBRARY, launch_nids[i], to[i]);
}

static void unhook_launches(void) {
    for (int i = 0; i < LAUNCH_HOOKS; i++)
        if (launch_ids[i] >= 0)
            taiHookReleaseForKernel(launch_ids[i], launch_refs[i]);
}

static void hook_input(void) {
    const void *ctrl[CTRL_HOOKS] = { ctrl_hook_0, ctrl_hook_1, ctrl_hook_2, ctrl_hook_3,
                                     ctrl_hook_4, ctrl_hook_5, ctrl_hook_6, ctrl_hook_7 };
    const void *touch[TOUCH_HOOKS] = { touch_hook_0, touch_hook_1, touch_hook_2, touch_hook_3,
                                       touch_hook_4, touch_hook_5, touch_hook_6, touch_hook_7 };
    for (int i = 0; i < CTRL_HOOKS; i++)
        ctrl_ids[i] = taiHookFunctionExportForKernel(KERNEL_PID, &ctrl_refs[i], "SceCtrl",
                                                     TAI_ANY_LIBRARY, ctrl_nids[i], ctrl[i]);
    for (int i = 0; i < TOUCH_HOOKS; i++)
        touch_ids[i] = taiHookFunctionExportForKernel(KERNEL_PID, &touch_refs[i], "SceTouch",
                                                      TAI_ANY_LIBRARY, touch_nids[i], touch[i]);
}

static void unhook_input(void) {
    for (int i = 0; i < CTRL_HOOKS; i++)
        if (ctrl_ids[i] >= 0)
            taiHookReleaseForKernel(ctrl_ids[i], ctrl_refs[i]);
    for (int i = 0; i < TOUCH_HOOKS; i++)
        if (touch_ids[i] >= 0)
            taiHookReleaseForKernel(touch_ids[i], touch_refs[i]);
}

int valCoverMenu(const char *game) {
    uint32_t state;
    ENTER_SYSCALL(state);
    if (hook >= 0 && shell_pid && !menu_open && !menu_wanted &&
        ksceKernelCopyFromUser(wanted_game, game, 9) >= 0) {
        // Our own thread opens it: reading a file takes more stack than a call from a
        // program has to spare.
        menu_result = VALCOVER_MENU_WAITING;
        __sync_synchronize();
        menu_wanted = 1;
    }
    EXIT_SYSCALL(state);
    return 0;
}

int valCoverMenuResult(void) {
    uint32_t state;
    ENTER_SYSCALL(state);
    int result = menu_result;
    EXIT_SYSCALL(state);
    return result;
}

int valCoverPsHeld(void) {
    uint32_t state;
    ENTER_SYSCALL(state);
    app_took_ps = (uint32_t)ksceKernelGetSystemTimeWide();
    int result = ps_is_down;
    EXIT_SYSCALL(state);
    return result;
}

// Whether PS has been pressed (once) since this was last asked. The name is from when
// it took two presses; launchers built then still link to it.
int valCoverPsOnce(int once) {
    uint32_t state;
    ENTER_SYSCALL(state);
    ps_once = once != 0;
    EXIT_SYSCALL(state);
    return 0;
}

int valCoverPsTwice(void) {
    uint32_t state;
    ENTER_SYSCALL(state);
    int result = ps_asked;
    ps_asked = 0;
    EXIT_SYSCALL(state);
    return result;
}

// The watched app has ended: cover at once, before LiveArea is seen.
static int process_gone(SceUID pid, SceProcEventInvokeParam1 *a2, int a3) {
    if (watched && (pid == watched || pid == watched_kernel)) {
        watched = watched_kernel = 0;
        gone_pid = pid;
        if (covering && over_app)
            black_now = 1;
        if (!(covering && (with_logo || over_app)))     // the logo is already up: leave it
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
    return hook < 0 ? hook : VALCOVER_VERSION;
}

// Black out LiveArea for up to this many milliseconds, or until another app draws.
int valCoverShow(unsigned int ms) {
    uint32_t state;
    ENTER_SYSCALL(state);
    if (over_app && covering) {         // covered over the app's frames: only valCoverHide ends it
        if (ksceKernelGetProcessId() != shell_pid)
            picture_wanted = 1;         // but a loading picture that is waiting is still taken
        EXIT_SYSCALL(state);
        return VALCOVER_VERSION;
    }
    gone_pid = 0;
    SceUID by = ksceKernelGetProcessId();
    cover(by, ms, 0);
    if (by != shell_pid)
        picture_wanted = 1;         // a launcher starting something
    EXIT_SYSCALL(state);
    return VALCOVER_VERSION;
}

// The same, with the logo: for while the Vita is starting. Another app drawing doesn't
// end this one.
int valCoverBoot(unsigned int ms) {
    uint32_t state;
    ENTER_SYSCALL(state);
    if (over_app && covering) {
        EXIT_SYSCALL(state);
        return 0;
    }
    gone_pid = 0;
    cover(ksceKernelGetProcessId(), ms, 1);
    EXIT_SYSCALL(state);
    return 0;
}

// For going back to an app that is already open. It draws again at once, while LiveArea
// is still on its way out, so the cover stays on for a moment whatever else draws.
// Whether PS was pressed while an app the launcher started was still loading, since this
// was last asked. The app is then on its way to the background: it has to be asked for again.
int valCoverStartPress(void) {
    uint32_t state;
    ENTER_SYSCALL(state);
    int result = start_pressed;
    start_pressed = 0;
    EXIT_SYSCALL(state);
    return result;
}

int valCoverResume(void) {
    uint32_t state;
    ENTER_SYSCALL(state);
    gone_pid = 0;
    // The Vita takes about 0.6 s. The game isn't always seen drawing, so the time
    // given here is what usually ends the cover.
    cover(ksceKernelGetProcessId(), RESUME_HOLD_MS + 200, 0);
    hold_until += RESUME_HOLD_MS * 1000;
    resuming = 1;
    EXIT_SYSCALL(state);
    return 0;
}

// An app that was just started closed at once and is being started again: keep the cover
// up, with the same loading picture if it is a recent one, until the app is on screen.
int valCoverAgain(void) {
    uint32_t state;
    ENTER_SYSCALL(state);
    gone_pid = 0;
    if (covering && with_picture && !with_logo) {   // already up with the picture: just keep it
        until = (uint32_t)ksceKernelGetSystemTimeWide() + AGAIN_MAX_MS * 1000;
        hold_until = until;
        resuming = 1;
        over_app = 1;
        EXIT_SYSCALL(state);
        return 1;
    }
    cover(ksceKernelGetProcessId(), MAX_MS, 0);
    // Like going back to a game: the app draws a few frames before it is properly on
    // screen, and that mustn't end the cover. valCoverFront shortens it once it is.
    until = hold_until + AGAIN_MAX_MS * 1000;
    hold_until = until;
    resuming = 1;
    over_app = 1;
    int picture = have_picture && (uint32_t)ksceKernelGetSystemTimeWide() - picture_at < PICTURE_AGAIN_US;
    with_picture = picture;
    EXIT_SYSCALL(state);
    return picture;
}

int valCoverHide(void) {
    uint32_t state;
    ENTER_SYSCALL(state);
    if (over_app && covering && ksceKernelGetProcessId() != shell_pid) {    // only we can end it
        EXIT_SYSCALL(state);
        return 0;
    }
    covering = 0;
    EXIT_SYSCALL(state);
    return 0;
}

// Cover when this app starts another one. 0 for none.
int valCoverLauncher(SceUID pid) {
    uint32_t state;
    ENTER_SYSCALL(state);
    SceUID converted = pid > 0 ? kscePUIDtoGUID(ksceKernelGetProcessId(), pid) : 0;
    launcher_kernel = converted > 0 ? converted : 0;
    launcher = pid > 0 ? pid : 0;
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
        hook_input();
        hook_launches();
        ps_thread = ksceKernelCreateThread("valcover_ps", ps_watch_thread, 0x40, 0x4000, 0, 0, NULL);
        if (ps_thread >= 0)
            ksceKernelStartThread(ps_thread, 0, NULL);
    }
    return SCE_KERNEL_START_SUCCESS;
}

int module_stop(SceSize argc, const void *args) {
    covering = 0;
    menu_open = 0;
    stopping = 1;
    if (ps_thread >= 0) {
        ksceKernelWaitThreadEnd(ps_thread, NULL, NULL);
        ksceKernelDeleteThread(ps_thread);
    }
    if (hook >= 0) {
        unhook_input();
        unhook_launches();
    }
    drop_shot();
    if (proc_events >= 0)
        ksceKernelUnregisterProcEventHandler(proc_events);
    if (hook >= 0)
        taiHookReleaseForKernel(hook, set_ref);
    return SCE_KERNEL_STOP_SUCCESS;
}
