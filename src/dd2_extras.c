/*
 * dd2_extras.c - Double Dragon II's additions to the NESRecomp cycle host
 * (cyc_host_extras.h). Presentation and observation only: nothing here
 * changes what the emulated machine does.
 *
 *   Scroll log    --scroll-log FILE writes one line per machine frame: the
 *                 playfield X the PPU drew line --scroll-line (default 100)
 *                 with, its step, the HUD's X, the OAM extent of visible
 *                 sprites (as billy_x.lua), the smoother's X shift, the
 *                 playfield Y and its shift, and the first HUD line.
 *                 tools/scroll_pattern.py and tools/smooth_sim.c read it.
 *
 *   Overscan crop config.ini [Game] OverscanTop/Bottom/Left/Right (pixels,
 *                 default 8, 10, 8, 8), or --overscan T,B,L,R for one run.
 *
 *   Smooth camera config.ini [Game] SmoothCamera, or --smooth N for one run:
 *                 0 off, 1 background (default) (sprites stay where the game
 *                 drew them), 2 playfield (background and sprites together).
 *                 Shifts the playfield by up to SmoothMargin px (default
 *                 3, --smooth-margin N) in X and Y so the camera moves
 *                 evenly (dd2_smooth.c). SmoothEase = 1 (--smooth-ease 1,
 *                 default 0) also eases the camera's speed in and out,
 *                 more gently with a wider margin. The left, right and top crop grow by
 *                 the margin so no edge the game did not draw is shown; the
 *                 HUD is never shifted.
 *                 With Character glide on, the soft camera replaces this
 *                 smoother (dd2_soft_*): even motion, soft starts and stops,
 *                 no hop when a fight is won. SmoothEase does nothing then.
 *
 *   No sprite limit config.ini [Game] NoSpriteLimit (default 1), or
 *                 --no-sprite-limit 0|1: the NES draws at most 8 sprites per
 *                 line and DD2 takes turns when more share one (flicker).
 *                 DD2 also writes its sprite list backwards every other
 *                 frame, which swaps every overlap. This redraws the
 *                 playfield from the background and all sprites in the
 *                 same order on every frame (background capture).
 *
 *   Character glide config.ini [Game] CharSmooth (default 1), --char-smooth
 *                 0|1: characters glide between the game's 30 Hz positions,
 *                 drawn up to one update behind, never ahead; they move with
 *                 the smoothed camera. Draws every sprite (no 8-per-line
 *                 limit) in DD2's order. See "character glide" below.
 *
 *   Still softening config.ini [Game] StillSoften (percent, default 40), or
 *                 --still-soft N for one run: a very light blur while the
 *                 camera stands still. See "still softening" below.
 *
 *   HUD split fix config.ini [Game] HudSplitFix (default 1), --hud-split-fix
 *                 0|1: the game switches to the HUD partway along its last
 *                 playfield line, at a slightly different dot each frame, so
 *                 the right end of that line flickers black. The fix draws
 *                 that line from the playfield line above it.
 *
 *   Second core   config.ini [Game] EmuThread (default 1), --emu-thread 0|1:
 *                 with PresentRate above 60, the next NES frame runs on a
 *                 second core while the in-between pictures are shown (the
 *                 engine's present_from_snapshot). DD2 takes 6-10 ms to
 *                 emulate a frame (pacing.log, Nov 13: 9.4 ms median, an
 *                 in-between picture late on 86% of frames at 120); at 240
 *                 a picture gets 4.17 ms. Everything a picture needs is
 *                 copied once per frame in frame_end (prepare), while the
 *                 machine is idle: the native picture, background and its
 *                 opacity, sprite layers, CHR, per-line sprite size/table
 *                 and the sprite colours. present() reads nothing live.
 */
#include "cyc_host_extras.h"
#include "cyc_core.h"
#include "cyc_render.h"
#include "dd2_smooth.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>

enum {
    NES_W = 256,
    NES_H = 240,
    HUD_SAMPLE_LINE = 200,
    CROP_MAX = 64,
    SCROLL_H = 480,          /* playfield Y spans two nametables, 0-479 */
    SPLIT_HISTORY = 60,      /* frames the steady HUD line is taken over */
};

static int clampi(int v, int lo, int hi) { return v < lo ? lo : v > hi ? hi : v; }

/* ---- settings ---- */
typedef struct { int top, bottom, left, right; } Crop;
enum { SMOOTH_OFF, SMOOTH_BACKGROUND, SMOOTH_PLAYFIELD, SMOOTH_MODES };

/* Defaults (a fresh config.ini): the recommended setup in README.md. */
#define DD2_DEFAULT_CROP { 8, 10, 8, 8 }
static Crop s_crop_saved = DD2_DEFAULT_CROP, s_crop = DD2_DEFAULT_CROP;   /* config.ini / in effect */
static int  s_smooth_saved = 1, s_smooth = 1;        /* SMOOTH_BACKGROUND: scenery only */
static int  s_split_saved = 1, s_split = 1;
enum { DEFAULT_MARGIN = DD2_SMOOTH_MARGIN };
static int  s_ease_saved, s_ease;
static int  s_still_saved = 40, s_still = 40;      /* StillSoften: % when still, 0 off (Medium, as Ninja Gaiden) */
static int  s_unlimit_saved = 1, s_unlimit = 1;
static int  s_rate_saved, s_present_rate;          /* pictures per second, 0: one per frame */
/* A FRESH config (no PresentRate yet, e.g. a new AppImage folder) starts at
 * 240 pictures with VSync and the linear filter off, as Ninja Gaiden 2: still
 * softening needs more than 60, and 240 with VSync on crawls. An existing
 * config.ini keeps its own rate. The engine applies VSync every frame from its
 * settings, so setting it at power-on works. */
static bool s_rate_in_config, s_rate_option;
#if defined(__GNUC__)
/* the window's settings (cyc_sdl.c); absent in builds without a window */
extern void cyc_host_display_set(int vsync, int integer_scale, int linear_filter) __attribute__((weak));
#define DD2_HAVE_DISPLAY_SET (cyc_host_display_set != NULL)
#else
#define DD2_HAVE_DISPLAY_SET 0
static void cyc_host_display_set(int vsync, int integer_scale, int linear_filter) { (void)vsync; (void)integer_scale; (void)linear_filter; }
#endif
static int  s_scale_saved = 4, s_scale = 4;        /* picture scale: the window gets the picture
                                                    * this many times the NES size, always, so
                                                    * changing PresentRate in the menu never
                                                    * changes the picture's size (the window does
                                                    * not take a 4x jump while the menu is open) */
static int  s_margin_saved = DEFAULT_MARGIN, s_margin = DEFAULT_MARGIN;
static int  s_thread_saved = 1, s_thread = 1;      /* EmuThread: second core above 60 pictures */

/* ---- per-frame state (frame_end) ---- */
static long      s_frame;                     /* machine frames since power on */
static CycHostExtras s_extras;                /* defined at the end */
static int       s_line = 100;                /* playfield line sampled */
static Dd2Smooth s_smx, s_smy;
static Dd2Soft   s_sfx, s_sfy;                /* the soft camera */
static bool      s_soft;                      /* in use for this frame's pictures */
static int       s_step_x, s_step_y;          /* the camera's step into this frame */
static bool      s_step_ok;                   /* ... from a frame whose picture still fits */
static int       s_ox, s_oy;                  /* shifts for the last frame's picture */
static int       s_prev_x = -1, s_prev_y = -1;
static int       s_top = -1, s_hud = -1;      /* playfield rows [s_top, s_hud) */
static int       s_hud_steady = -1;           /* latest HUD line over SPLIT_HISTORY */
static int       s_hud_hist[SPLIT_HISTORY], s_hud_n, s_hud_head;

static uint32_t s_bg[NES_W * NES_H];
static uint8_t  s_sprite[NES_W * NES_H];     /* 1 where a sprite pixel shows in the native picture */
static uint8_t  s_extra_at[NES_W * NES_H];   /* dropped sprites: 1 front, 2 behind the background */
static uint32_t s_extra[NES_W * NES_H];
static uint8_t  s_layer_at[NES_W * NES_H];   /* all sprites: 1 front, 2 behind the background */
static uint32_t s_layer[NES_W * NES_H];

/* Copied once per machine frame (prepare, from frame_end): all an in-between
 * picture reads, so it may be drawn while the next frame is being emulated. */
static uint32_t s_native[NES_W * NES_H];     /* the NES picture */
static bool     s_native_ok;
static uint8_t  s_bgop[NES_W * NES_H];       /* background opacity (cyc_frame_bg_opaque) */
static uint8_t  s_snap_chr[0x2000];
static uint8_t  s_snap_tall[NES_H];
static uint16_t s_snap_table[NES_H];
static uint32_t s_snap_col[16];               /* sprite palette as ARGB */
static int      s_low = -1;                   /* end of the empty strip under the playfield (strip_end) */

/* Line y continues the playfield drawn on line y - 1: same X, next Y. */
static bool continues(int y)
{
    if (!(cyc_render_line_mask(y) & 0x08) || !(cyc_render_line_mask(y - 1) & 0x08)) return false;
    if (cyc_render_line_scroll_x(y) != cyc_render_line_scroll_x(y - 1)) return false;
    return cyc_render_line_scroll_y(y) == (cyc_render_line_scroll_y(y - 1) + 1) % SCROLL_H;
}

/* The playfield around s_line: s_top..s_hud-1, or -1 when there is none. */
static void find_playfield(void)
{
    s_top = s_hud = -1;
    if (!(cyc_render_line_mask(s_line) & 0x08)) return;
    int t = s_line, h = s_line + 1;
    while (t > 0 && continues(t)) --t;
    while (h < NES_H && continues(h)) ++h;
    if (h >= NES_H) return;                     /* no HUD below: not gameplay */
    s_top = t;
    s_hud = h;
}

static void steady_hud(void)
{
    if (s_hud < 0) { s_hud_n = 0; s_hud_head = 0; s_hud_steady = -1; return; }
    s_hud_hist[s_hud_head] = s_hud;
    s_hud_head = (s_hud_head + 1) % SPLIT_HISTORY;
    if (s_hud_n < SPLIT_HISTORY) s_hud_n++;
    int m = 0;
    for (int i = 0; i < s_hud_n; ++i) if (s_hud_hist[i] > m) m = s_hud_hist[i];
    s_hud_steady = m - s_hud > 2 ? s_hud : m;   /* a real move of the HUD: follow it */
}

/* The sprite layer of playfield rows [y0, y1), from the frame's OAM as the
 * PPU drew it. s_sprite: 1 where one of the (at most 8, first in OAM order)
 * sprites the PPU drew on that line shows in the native picture: opaque
 * pattern pixels, the left-column clip, behind-background sprites only where
 * the background was transparent. Colour comparison cannot tell a sprite
 * pixel from a background pixel of the same colour; this can.
 * With dropped: s_extra / s_extra_at get the sprites past the 8th on each
 * line (what the game's flicker hides this frame), lower OAM slots on top,
 * 1 in front of the background, 2 behind it. Returns how many such pixels. */
static int sprite_layers(int y0, int y1, bool dropped)
{
    memset(s_sprite + y0 * NES_W, 0, (size_t)(y1 - y0) * NES_W);
    if (dropped) memset(s_extra_at + y0 * NES_W, 0, (size_t)(y1 - y0) * NES_W);
    const uint8_t *oam = cyc_render_oam();
    const uint8_t *bg_opaque = cyc_frame_bg_opaque();
    int extra = 0;
    for (int py = y0; py < y1; ++py) {
        uint8_t mask = cyc_render_line_mask(py);
        if (!(mask & 0x10)) continue;
        bool tall = cyc_render_line_sprite16(py);
        int rows = tall ? 16 : 8, found = 0;
        uint16_t table = cyc_render_line_sprite_table(py);
        uint8_t *cov = s_sprite + py * NES_W, *at = s_extra_at + py * NES_W;
        uint32_t *ex = s_extra + py * NES_W;
        const uint8_t *opaque = bg_opaque + py * NES_W;
        for (int slot = 0; slot < 64; ++slot) {
            const uint8_t *o = oam + slot * 4;
            int top = o[0] + 1, r = py - top;
            if (o[0] >= 0xEF || r < 0 || r >= rows) continue;
            bool drawn = found++ < 8;
            if (!drawn && !dropped) break;
            unsigned attr = o[2];
            int row = (attr & 0x80) ? rows - 1 - r : r;
            uint16_t pattern = tall ? (uint16_t)(((o[1] & 1) ? 0x1000 : 0) + (o[1] & 0xFE) * 16 + (row >= 8 ? 16 : 0))
                                    : (uint16_t)(table + o[1] * 16);
            uint8_t lo = cyc_render_chr((uint16_t)(pattern + (row & 7)));
            uint8_t hi = cyc_render_chr((uint16_t)(pattern + (row & 7) + 8));
            for (int c = 0; c < 8; ++c) {
                int px = o[3] + c;
                if (px >= NES_W) break;
                if (px < 8 && !(mask & 0x04)) continue;
                int bit = (attr & 0x40) ? c : 7 - c;
                int v = ((lo >> bit) & 1) | (((hi >> bit) & 1) << 1);
                if (!v) continue;
                if (drawn) {
                    if (!((attr & 0x20) && opaque[px])) cov[px] = 1;
                } else if (!at[px]) {
                    at[px] = (attr & 0x20) ? 2 : 1;
                    ex[px] = cyc_render_color(16 + (attr & 3) * 4 + v);
                    ++extra;
                }
            }
        }
    }
    return extra;
}

/* DD2 writes its sprite list forwards (from slot 0) and backwards (ending at
 * slot 63) on alternate frames, so the NES takes turns when more than 8
 * share a line, and every overlap swaps which sprite is on top. Which way
 * this frame's list runs: slot 0 empty with slot 63 used is backwards; a list
 * that fills both ends alternates with the previous frame. */
static bool s_oam_backwards;
static void oam_direction(void)
{
    const uint8_t *oam = cyc_render_oam();
    bool first = oam[0] < 0xEF, final = oam[63 * 4] < 0xEF;
    if (first != final) s_oam_backwards = final;
    else s_oam_backwards = !s_oam_backwards;
}

/* Every sprite of rows [y0, y1), no 8-per-line limit, read in the order of
 * the backward lists on every frame (the forward order puts Billy's dark
 * outline sprites over his skin): s_layer gets the colour of the top opaque sprite
 * pixel and s_layer_at 1 (in front of the background) or 2 (behind it). */
static void sprite_layer_all(int y0, int y1)
{
    memset(s_layer_at + y0 * NES_W, 0, (size_t)(y1 - y0) * NES_W);
    const uint8_t *oam = cyc_render_oam();
    for (int py = y0; py < y1; ++py) {
        uint8_t mask = cyc_render_line_mask(py);
        if (!(mask & 0x10)) continue;
        bool tall = cyc_render_line_sprite16(py);
        int rows = tall ? 16 : 8;
        uint16_t table = cyc_render_line_sprite_table(py);
        uint8_t *at = s_layer_at + py * NES_W;
        uint32_t *col = s_layer + py * NES_W;
        for (int k = 0; k < 64; ++k) {
            int slot = s_oam_backwards ? k : 63 - k;   /* the backward list's order */
            const uint8_t *o = oam + slot * 4;
            int top = o[0] + 1, r = py - top;
            if (o[0] >= 0xEF || r < 0 || r >= rows) continue;
            unsigned attr = o[2];
            int row = (attr & 0x80) ? rows - 1 - r : r;
            uint16_t pattern = tall ? (uint16_t)(((o[1] & 1) ? 0x1000 : 0) + (o[1] & 0xFE) * 16 + (row >= 8 ? 16 : 0))
                                    : (uint16_t)(table + o[1] * 16);
            uint8_t lo = cyc_render_chr((uint16_t)(pattern + (row & 7)));
            uint8_t hi = cyc_render_chr((uint16_t)(pattern + (row & 7) + 8));
            for (int c = 0; c < 8; ++c) {
                int px = o[3] + c;
                if (px >= NES_W) break;
                if (at[px] || (px < 8 && !(mask & 0x04))) continue;
                int bit = (attr & 0x40) ? c : 7 - c;
                int v = ((lo >> bit) & 1) | (((hi >> bit) & 1) << 1);
                if (!v) continue;
                at[px] = (attr & 0x20) ? 2 : 1;
                col[px] = cyc_render_color(16 + (attr & 3) * 4 + v);
            }
        }
    }
}

static double s_phase;            /* fraction of a frame since the machine frame */

/* ---- character glide (CharSmooth) ----
 * DD2 moves its characters every other frame (30 Hz), 1-3 px at a time. Each
 * frame this splits the sprite list into characters (DD2 writes each one top
 * row to bottom, so a new one starts where the forward list climbs back up or
 * jumps sideways), matches every sprite to the same tile in the previous
 * frame (world coordinates: screen plus camera), and when a character's
 * matched sprites agree on one movement, glides it there over the update
 * period: it is drawn from where it was, never ahead of where the game put it
 * ("glide behind"). A character the matching is unsure of is drawn where the
 * game drew it. Sprites move with the smoothed camera, so standing ones stay
 * put on the floor.
 *
 * Dec 3 (oam_dec3.log / scroll_dec3.log, replayed by tools/glide_replay.c):
 * - DD2 places its sprites with the PREVIOUS frame's horizontal camera: a
 *   weapon on the floor keeps its screen X on the frame the camera steps and
 *   follows a frame later (111 of 115 steps). Matched against this frame's
 *   camera it seemed to hop +2/-2 px and swayed up to 1.3 px over the floor
 *   (the "flickering" whip and knives). The match uses the camera the sprites
 *   were placed with, and they are drawn s_lagdx px left so they sit on this
 *   frame's background. Vertical: same frame (no delay).
 * - A runner's pose change moves one body piece 1 px against the others
 *   (2 of 3 = 67% agreed, under the old 70%): the whole character dropped
 *   its glide, jumped up to 3.4 px and stood still for 2 frames on every
 *   stride ("strange running feet"). Pieces within CS_TOL px of the movement
 *   now agree, and CS_AGREE (60%) is enough.
 * - A sprite touching no other piece of its group (a knife lying next to an
 *   enemy's feet) is an object of its own, not part of the enemy.
 * - Two characters the list order joined (one jumping above another) are
 *   split where their matched pieces come from two previous characters.
 *
 * Dec 19 (the jump bounced; same two logs):
 * - A jump's first step is 9-10 px up. Over the old limit of 8 it was shown as
 *   a hop, then 2 frames of standing still. Up and down now glide up to
 *   CS_MAX_RISE; sideways stays at CS_MAX_GLIDE (bigger sideways steps are
 *   often a pose change with one matched piece).
 * - Landing: the crouch moves the head 8 px down while the feet stay put. The
 *   glide followed the head and pulled the feet 8 px off the floor (and into
 *   it on standing up). When the lowest piece stays within CS_FEET px, the
 *   feet decide the vertical movement: the pose changes in place.
 * - New enemies looked like a frame rate drop. Two people above one another
 *   (the ladder) follow each other in the list without a break: one group of
 *   18-20 pieces with two movements, no 60%, no glide, so both moved in raw
 *   30 Hz steps. A group of CS_PAIR or more is now cut where the movement
 *   changes (cs_cut), and the tearing check leaves two whole people alone
 *   (CS_WHOLE pieces or more each).
 *
 * Dec 20 (the ladder looked double): a climber moves 3 px every 4 frames, the
 *   camera every 2. A 2-frame glide moved and stood, so he bobbed on the
 *   screen 15 times a second. The glide now lasts as long as the time since
 *   the last step (CS_PERIOD..CS_PERIOD_MAX). Changing hands
 *   mirrors him, so no piece matches: a whole person whose outline kept its
 *   size has moved as the outline did. */
enum { CS_PERIOD = 2, CS_PERIOD_MAX = 4, CS_REACH = 12, CS_MAX_GLIDE = 8 /* sideways */,
       CS_MAX_RISE = 12 /* up and down */, CS_MAX_SPRITES = 60,
       CS_TOUCH = 2, CS_TOL = 1, CS_AGREE = 6 /* tenths of the matched pieces */,
       CS_FEET = 2 /* feet that move no more than this are standing */,
       CS_PAIR = 14 /* pieces: more than one person has */, CS_WHOLE = 8 /* pieces: a whole person */,
       CS_REDRAWN = 4 /* px a redrawn person may have moved */,
       CS_LAG_MAX = 8 /* largest camera step the sprites trail by a frame (8: a fight won) */ };
typedef struct { int y, tile, attr, x, ch; int mx, my, pc; bool mv; } CsSprite;   /* mv: matched, moved mx,my, from previous character pc */
typedef struct { double gx, gy; int t; bool ok; int from; bool split;
                 int period, rhythm; bool cont; } CsChar;   /* frames this glide takes, between steps; cont: the second half of a step */   /* from: matched previous character, -1 */
static CsSprite s_cs[64], s_cs_prev[64];
static CsChar   s_cc[64], s_cc_prev[64];
static int      s_cs_n, s_cs_prev_n, s_cc_n;
static long     s_wx, s_wy, s_prev_wx, s_prev_wy;   /* the camera the sprites were placed with, unwrapped */
static long     s_cam;                              /* the real horizontal camera, unwrapped */
static int      s_lagdx;                            /* this frame's camera step the sprites do not have yet */
static bool     s_cs_valid, s_cs_prev_valid;
static int      s_charsmooth_saved = 1, s_charsmooth = 1;

static double cs_left(const CsChar *c, double t)    /* fraction of the glide still to go */
{
    double f = 1.0 - t / (c->period ? c->period : CS_PERIOD);
    return c->ok && f > 0 ? f : 0;
}

static bool cs_touch(const CsSprite *a, const CsSprite *b)
{
    return a->x <= b->x + 8 + CS_TOUCH && b->x <= a->x + 8 + CS_TOUCH &&
           a->y <= b->y + 16 + CS_TOUCH && b->y <= a->y + 16 + CS_TOUCH;
}

static int cs_new_char(bool split)
{
    s_cc[s_cc_n] = (CsChar){ 0, 0, 0, false, -1, split, CS_PERIOD, CS_PERIOD, false };
    return s_cc_n++;
}

/* Group c may be two people in list order: the place in the list where the
 * second starts, or -1. Each side needs CS_WHOLE pieces or nearly, 4 matched,
 * and 80% of those on one movement; the two movements must differ. */
static int cs_cut(int c)
{
    int idx[64], n = 0, best = -1, bestn = 0;
    for (int i = 0; i < s_cs_n; ++i) if (s_cs[i].ch == c) idx[n++] = i;
    if (n < CS_PAIR) return -1;
    for (int cut = CS_WHOLE - 2; cut <= n - (CS_WHOLE - 2); ++cut) {
        int agree[2], top[2];
        bool good = true;
        for (int side = 0; side < 2 && good; ++side) {
            int a0 = side ? cut : 0, a1 = side ? n : cut, m = 0;
            agree[side] = 0; top[side] = -1;
            for (int a = a0; a < a1; ++a) {
                const CsSprite *p = &s_cs[idx[a]];
                if (!p->mv) continue;
                ++m;
                int k = 0;
                for (int b = a0; b < a1; ++b) {
                    const CsSprite *q = &s_cs[idx[b]];
                    k += q->mv && abs(q->mx - p->mx) <= CS_TOL && abs(q->my - p->my) <= CS_TOL;
                }
                if (k > agree[side]) { agree[side] = k; top[side] = idx[a]; }
            }
            good = agree[side] >= 4 && agree[side] * 10 >= m * 8;
        }
        if (!good) continue;
        const CsSprite *p = &s_cs[top[0]], *q = &s_cs[top[1]];
        if (abs(p->mx - q->mx) <= CS_TOL && abs(p->my - q->my) <= CS_TOL) continue;
        if (agree[0] + agree[1] > bestn) { bestn = agree[0] + agree[1]; best = idx[cut]; }
    }
    return best;
}

/* A group's outline; returns its number of pieces. */
static int cs_outline(const CsSprite *s, int n, int ch, int *x0, int *y0, int *x1, int *y1)
{
    int k = 0;
    *x0 = *y0 = 999; *x1 = *y1 = -1;
    for (int i = 0; i < n; ++i) {
        if (s[i].ch != ch) continue;
        ++k;
        if (s[i].x < *x0) *x0 = s[i].x;
        if (s[i].x > *x1) *x1 = s[i].x;
        if (s[i].y < *y0) *y0 = s[i].y;
        if (s[i].y > *y1) *y1 = s[i].y;
    }
    return k;
}

/* Group c was redrawn (mirrored): the previous character with as many pieces
 * and the same outline size, nearest to it, and how far it moved; or -1. */
static int cs_redrawn(int c, int *mx, int *my)
{
    int x0, y0, x1, y1, n = cs_outline(s_cs, s_cs_n, c, &x0, &y0, &x1, &y1), best = -1, bd = 999;
    if (n < CS_WHOLE) return -1;
    for (int p = 0; p < 64; ++p) {
        int a0, b0, a1, b1, k = cs_outline(s_cs_prev, s_cs_prev_n, p, &a0, &b0, &a1, &b1);
        if (k != n || abs((x1 - x0) - (a1 - a0)) > CS_TOL || abs((y1 - y0) - (b1 - b0)) > CS_TOL) continue;
        int ddx = (int)((x0 + s_wx) - (a0 + s_prev_wx)), ddy = (int)((y0 + s_wy) - (b0 + s_prev_wy));
        if (abs(ddx) > CS_REDRAWN || abs(ddy) > CS_REDRAWN) continue;
        if (abs(ddx) + abs(ddy) < bd) { bd = abs(ddx) + abs(ddy); best = p; *mx = ddx; *my = ddy; }
    }
    if (best < 0) return -1;
    /* Mirrored: the outline sits a pixel or two to the side. Not a step. */
    int flip = 0;
    for (int i = 0; i < s_cs_n; ++i) if (s_cs[i].ch == c) flip += s_cs[i].attr & 0x40 ? 1 : -1;
    for (int i = 0; i < s_cs_prev_n; ++i) if (s_cs_prev[i].ch == best) flip -= s_cs_prev[i].attr & 0x40 ? 1 : -1;
    if (abs(flip) >= n && abs(*mx) <= CS_FEET) *mx = 0;
    return best;
}

static void char_frame(bool on, int dx, int dy)
{
    memcpy(s_cs_prev, s_cs, sizeof(s_cs));
    memcpy(s_cc_prev, s_cc, sizeof(s_cc));
    s_cs_prev_n = s_cs_n;
    s_cs_prev_valid = s_cs_valid;
    s_prev_wx = s_wx; s_prev_wy = s_wy;
    s_cs_n = s_cc_n = 0;
    s_cs_valid = false;
    if (!on || !s_charsmooth) { s_wx = s_wy = s_cam = 0; s_lagdx = 0; return; }
    if (dx >= -CS_LAG_MAX && dx <= CS_LAG_MAX) { s_wx = s_cam; s_lagdx = dx; }
    else { s_wx = s_cam + dx; s_lagdx = 0; }        /* a cut: no previous camera to trail */
    s_cam += dx;
    s_wy += dy;

    /* The forward list (DD2 writes it forwards and backwards on alternate frames). */
    const uint8_t *oam = cyc_render_oam();
    for (int k = 0; k < 64; ++k) {
        int slot = s_oam_backwards ? 63 - k : k;
        const uint8_t *o = oam + slot * 4;
        if (o[0] >= 0xEF) continue;
        s_cs[s_cs_n++] = (CsSprite){ o[0], o[1], o[2], o[3], 0, 0, 0, -1, false };
    }
    if (s_cs_n == 0 || s_cs_n >= CS_MAX_SPRITES) { s_cs_n = 0; return; }   /* menus, title */
    s_cs_valid = true;
    for (int i = 0; i < s_cs_n; ++i) {
        const CsSprite *a = &s_cs[i], *b = i ? &s_cs[i - 1] : NULL;
        if (!b || a->y < b->y - 2 || abs(a->x - b->x) > 24) cs_new_char(false);
        s_cs[i].ch = s_cc_n - 1;
    }
    int listed = s_cc_n;                               /* groups in list order: c, c + 1 are neighbours */

    /* Every sprite's nearest copy (same tile and attributes) in the previous frame. */
    if (s_cs_prev_valid)
        for (int i = 0; i < s_cs_n; ++i) {
            CsSprite *a = &s_cs[i];
            int bd = 1 << 30;
            for (int j = 0; j < s_cs_prev_n; ++j) {
                const CsSprite *b = &s_cs_prev[j];
                if (b->tile != a->tile || b->attr != a->attr) continue;
                int ddx = (int)((a->x + s_wx) - (b->x + s_prev_wx));
                int ddy = (int)((a->y + s_wy) - (b->y + s_prev_wy));
                if (abs(ddx) > CS_REACH || abs(ddy) > CS_REACH) continue;
                int d = abs(ddx) + abs(ddy);
                if (d < bd) { bd = d; a->mv = true; a->mx = ddx; a->my = ddy; a->pc = b->ch; }
            }
        }

    /* A sprite touching no other piece of its group is an object of its own. */
    for (int i = 0; i < s_cs_n; ++i) {
        bool mates = false, touching = false;
        for (int j = 0; j < s_cs_n && !touching; ++j) {
            if (j == i || s_cs[j].ch != s_cs[i].ch) continue;
            mates = true;
            touching = cs_touch(&s_cs[i], &s_cs[j]);
        }
        if (mates && !touching) s_cs[i].ch = cs_new_char(true);
    }

    /* Two characters in one group: matched pieces from two previous
     * characters (3 or more each). Split in list order where it changes. */
    if (s_cs_prev_valid)
        for (int c = 0, groups = s_cc_n; c < groups; ++c) {
            int cnt[64] = { 0 }, big = 0;
            for (int i = 0; i < s_cs_n; ++i)
                if (s_cs[i].ch == c && s_cs[i].mv && ++cnt[s_cs[i].pc] == 3) ++big;
            if (big < 2) continue;
            s_cc[c].split = true;
            int cur = -1, to = c;
            for (int i = 0; i < s_cs_n; ++i) {
                CsSprite *a = &s_cs[i];
                if (a->ch != c) continue;
                bool known = a->mv && cnt[a->pc] >= 3;
                if (known && cur >= 0 && a->pc != cur) to = cs_new_char(true);
                if (known) cur = a->pc;
                a->ch = to;
            }
        }
    if (s_cs_prev_valid)
        for (int c = 0, groups = s_cc_n; c < groups; ++c) {
            int cut = cs_cut(c);
            if (cut < 0) continue;
            s_cc[c].split = true;
            int to = cs_new_char(true);
            for (int i = cut; i < s_cs_n; ++i) if (s_cs[i].ch == c) s_cs[i].ch = to;
        }
    if (!s_cs_prev_valid) return;                      /* nothing to match: all where the game put them */

    for (int c = 0; c < s_cc_n; ++c) {
        int idx[64], m = 0;
        for (int i = 0; i < s_cs_n; ++i)
            if (s_cs[i].ch == c && s_cs[i].mv) idx[m++] = i;
        int top = -1, topn = 0, topx = 0;
        for (int a = 0; a < m; ++a) {
            const CsSprite *p = &s_cs[idx[a]];
            int n = 0, exact = 0;
            for (int b = 0; b < m; ++b) {
                const CsSprite *q = &s_cs[idx[b]];
                if (q->pc != p->pc || abs(q->mx - p->mx) > CS_TOL || abs(q->my - p->my) > CS_TOL) continue;
                ++n;
                exact += q->mx == p->mx && q->my == p->my;
            }
            if (n > topn || (n == topn && exact > topx)) { topn = n; topx = exact; top = idx[a]; }
        }
        CsSprite redrawn;
        const CsSprite *tp;
        if (!m || topn * 10 < m * CS_AGREE) {
            /* Redrawn, or the pieces disagree: two characters, or tearing. */
            int mx = 0, my = 0, p = cs_redrawn(c, &mx, &my);
            if (p < 0) continue;                       /* new: where the game put it */
            redrawn = (CsSprite){ .mx = mx, .my = my, .pc = p, .mv = true };
            tp = &redrawn;
        } else tp = &s_cs[top];
        const CsChar *prev = &s_cc_prev[tp->pc];
        s_cc[c].from = tp->pc;
        int t = prev->t + 1;
        double left = cs_left(prev, t);
        CsChar *cur = &s_cc[c];
        int my = tp->my;
        if (abs(my) > CS_FEET) {                       /* feet planted: a crouch, not a move */
            int low = -1, plow = -1;
            for (int i = 0; i < s_cs_n; ++i)
                if (s_cs[i].ch == c && s_cs[i].y > low) low = s_cs[i].y;
            for (int i = 0; i < s_cs_prev_n; ++i)
                if (s_cs_prev[i].ch == tp->pc && s_cs_prev[i].y > plow) plow = s_cs_prev[i].y;
            int feet = (int)((low + s_wy) - (plow + s_prev_wy));
            if (abs(feet) <= CS_FEET) my = feet;
        }
        if (tp->mx || my) {
            cur->gx = tp->mx + prev->gx * left;
            cur->gy = my + prev->gy * left;
            cur->t = 0;
            /* A climber's step sometimes comes as 1 + 2 px in two frames: one
             * step, and the rhythm goes on from its first half. */
            cur->cont = t == 1 && prev->rhythm > CS_PERIOD && !prev->cont;
            int since = t + (prev->cont ? 1 : 0);
            cur->rhythm = cur->cont ? prev->rhythm : since > CS_PERIOD && since <= CS_PERIOD_MAX ? since : CS_PERIOD;
            cur->period = cur->cont ? cur->rhythm - 1 : cur->rhythm;
        } else {
            cur->gx = prev->ok ? prev->gx : 0;
            cur->gy = prev->ok ? prev->gy : 0;
            cur->t = t;
            cur->period = prev->period; cur->rhythm = prev->rhythm; cur->cont = prev->cont;
        }
        cur->ok = fabs(cur->gx) <= CS_MAX_GLIDE && fabs(cur->gy) <= CS_MAX_RISE;
    }

    /* A character the split cut in two (a body lying down, a held weapon) is
     * two touching pieces next to each other in the list. If one glides and
     * the other is unsure, it would tear: neither glides this frame. Groups
     * split off above are separate objects and skip this. */
    for (int c = 0; c + 1 < listed; ++c) {
        if (s_cc[c].split || s_cc[c + 1].split || s_cc[c].ok == s_cc[c + 1].ok) continue;
        int a0 = 999, a1 = -1, ay0 = 999, ay1 = -1, b0 = 999, b1 = -1, by0 = 999, by1 = -1;
        int na = 0, nb = 0;
        for (int i = 0; i < s_cs_n; ++i) {
            const CsSprite *q = &s_cs[i];
            int *x0 = q->ch == c ? &a0 : q->ch == c + 1 ? &b0 : NULL;
            if (!x0) continue;
            ++*(q->ch == c ? &na : &nb);
            int *x1 = q->ch == c ? &a1 : &b1, *y0 = q->ch == c ? &ay0 : &by0, *y1 = q->ch == c ? &ay1 : &by1;
            if (q->x < *x0) *x0 = q->x;
            if (q->x + 8 > *x1) *x1 = q->x + 8;
            if (q->y < *y0) *y0 = q->y;
            if (q->y + 16 > *y1) *y1 = q->y + 16;
        }
        if (na >= CS_WHOLE && nb >= CS_WHOLE) continue;    /* two people side by side */
        if (a1 < 0 || b1 < 0 || a0 > b1 || b0 > a1 || ay0 > by1 || by0 > ay1) continue;
        s_cc[c].ok = s_cc[c + 1].ok = false;
        s_cc[c].gx = s_cc[c].gy = s_cc[c + 1].gx = s_cc[c + 1].gy = 0;
    }
}

/* Draw every sprite of the frame into the scaled picture, each at its
 * character's glided position moved with the camera (fx, fy: the camera's
 * shift in native px), in DD2's drawing order (the backward list's: last of
 * the forward list on top), over the background already in out. op: the
 * background's opacity per output pixel. Rows: native [ytop, ylast]. */
static uint8_t s_taken[NES_W * 6 * NES_H * 6];
static void char_draw(uint32_t *out, const uint8_t *op, int ow, int oh, int k, Crop c,
                      double fx, double fy, int ytop, int ylast)
{
    memset(s_taken, 0, (size_t)ow * (size_t)oh);
    bool tall = s_snap_tall[ytop];
    uint16_t table = s_snap_table[ytop];
    int rows = tall ? 16 : 8;
    int yclip0 = ytop * k - c.top * k, yclip1 = (ylast + 1) * k - c.top * k;   /* output rows */
    if (yclip0 < 0) yclip0 = 0;
    if (yclip1 > oh) yclip1 = oh;
    for (int i = s_cs_n - 1; i >= 0; --i) {
        const CsSprite *sp = &s_cs[i];
        const CsChar *ch = &s_cc[sp->ch];
        double left = cs_left(ch, ch->t + s_phase);
        int x0 = sp->x * k + (int)lround((fx - s_lagdx - ch->gx * left) * k) - c.left * k;
        int y0 = (sp->y + 1) * k + (int)lround((fy - ch->gy * left) * k) - c.top * k;
        unsigned attr = (unsigned)sp->attr;
        for (int r = 0; r < rows; ++r) {
            int row = (attr & 0x80) ? rows - 1 - r : r;
            uint16_t pattern = tall ? (uint16_t)(((sp->tile & 1) ? 0x1000 : 0) + (sp->tile & 0xFE) * 16 + (row >= 8 ? 16 : 0))
                                    : (uint16_t)(table + sp->tile * 16);
            uint8_t lo = s_snap_chr[(pattern + (row & 7)) & 0x1FFF];
            uint8_t hi = s_snap_chr[(pattern + (row & 7) + 8) & 0x1FFF];
            if (!(lo | hi)) continue;
            for (int cc = 0; cc < 8; ++cc) {
                int bit = (attr & 0x40) ? cc : 7 - cc;
                int v = ((lo >> bit) & 1) | (((hi >> bit) & 1) << 1);
                if (!v) continue;
                uint32_t colour = s_snap_col[(int)(attr & 3) * 4 + v];
                for (int yy = y0 + r * k; yy < y0 + (r + 1) * k; ++yy) {
                    if (yy < yclip0 || yy >= yclip1) continue;
                    for (int xx = x0 + cc * k; xx < x0 + (cc + 1) * k; ++xx) {
                        if (xx < 0 || xx >= ow) continue;
                        size_t at = (size_t)yy * (size_t)ow + (size_t)xx;
                        if (s_taken[at]) continue;
                        s_taken[at] = 1;               /* the top sprite decides, even behind */
                        if ((attr & 0x20) && op[at]) continue;
                        out[at] = colour;
                    }
                }
            }
        }
    }
}

/* The rows under the playfield are an empty black strip, then the HUD. The
 * NES still shows sprites there: at the bottom edge the characters' toes stand
 * about 3 rows in the strip. Returns the first row after it: the background is
 * one colour and sprites are on, at most STRIP_MAX rows. */
enum { STRIP_MAX = 8 };
static int strip_end(void)
{
    int y = s_hud;
    for (; y < NES_H && y < s_hud + STRIP_MAX; ++y) {
        if (!(cyc_render_line_mask(y) & 0x10)) break;
        const uint32_t *row = s_bg + y * NES_W;
        int x = 1;
        while (x < NES_W && row[x] == row[0]) ++x;
        if (x < NES_W) break;
    }
    return y;
}

/* ---- picture ----
 * One renderer for every setting. Once per machine frame (prepare) it takes
 * the background alone (the engine's background capture) and a sprite layer:
 * every sprite in one fixed order with NoSpriteLimit, else the sprites the
 * NES drew, read from the native picture. Each picture (present) then draws
 * the playfield rows from those at the camera position for its moment,
 * scaled by s_scale so the camera can move in fractions of a native pixel;
 * other rows (the HUD) are the native picture. */
static long   s_prepared = -1;    /* s_frame the layers were made for */
static bool   s_have_layers;

/* The soft camera trails the real one, so its picture reaches past what the
 * NES drew this frame: into the 8 columns DD2 keeps blank on the left, beyond
 * both sides (running into the 8 px jump of a fight won trails 17 px) and
 * below the last playfield row. What belongs there was on screen a moment ago:
 * it is taken from the last frame's canvas, moved by the camera's step. With
 * nothing to take (a new screen, changed colours) the edge is repeated. */
enum { EXT_ROWS = 12, EXT_COLS = 12, LEFT_BLANK = 8, CANVAS_W = NES_W + 2 * EXT_COLS };
static uint32_t s_cv[2][NES_H + EXT_ROWS][CANVAS_W];    /* this frame's and the last one's */
static uint8_t  s_cvop[2][NES_H + EXT_ROWS][CANVAS_W];
static int      s_cvi;

static void extend_background(int top, int last)
{
    static int      ptop, plast = -1;
    static uint32_t pcol[16];
    uint32_t col[16];
    for (int i = 0; i < 16; ++i) col[i] = cyc_render_color(i);
    bool ok = s_step_ok && plast >= 0 && !memcmp(col, pcol, sizeof col);
    memcpy(pcol, col, sizeof col);
    int old = s_cvi, now = s_cvi = !s_cvi;
    int first = cyc_render_line_mask(s_line) & 0x02 ? 0 : LEFT_BLANK;   /* the first column drawn */
    for (int y = top; y <= last + EXT_ROWS; ++y) {
        uint32_t *to = s_cv[now][y];
        uint8_t *top_ = s_cvop[now][y];
        int drawn = y <= last ? y : last, py = y + s_step_y;
        const uint32_t *bg = s_bg + drawn * NES_W;
        const uint8_t *op = s_bgop + drawn * NES_W;
        bool row = ok && py >= ptop && py <= plast + EXT_ROWS;
        for (int x = -EXT_COLS; x < NES_W + EXT_COLS; ++x) {
            int at = x + EXT_COLS, px = at + s_step_x;
            if (y <= last && x >= first && x < NES_W) {
                to[at] = bg[x]; top_[at] = op[x];
            } else if (row && px >= 0 && px < CANVAS_W) {
                to[at] = s_cv[old][py][px]; top_[at] = s_cvop[old][py][px];
            } else {
                int e = clampi(x, first, NES_W - 1);
                to[at] = bg[e]; top_[at] = op[e];
            }
        }
    }
    ptop = top; plast = last;
}

static void prepare(void)
{
    s_prepared = s_frame;
    s_have_layers = false;
    int w = 0, h = 0;
    const uint32_t *native = cyc_render_present(&w, &h);
    s_native_ok = native && w == NES_W && h == NES_H;
    if (!s_native_ok) return;                                    /* a wider/HD picture: leave it */
    memcpy(s_native, native, sizeof(s_native));
    native = s_native;
    memcpy(s_bgop, cyc_frame_bg_opaque(), sizeof(s_bgop));
    for (int a = 0; a < 0x2000; ++a) s_snap_chr[a] = cyc_render_chr((uint16_t)a);
    for (int y = 0; y < NES_H; ++y) {
        s_snap_tall[y] = cyc_render_line_sprite16(y);
        s_snap_table[y] = cyc_render_line_sprite_table(y);
    }
    for (int i = 0; i < 16; ++i) s_snap_col[i] = cyc_render_color(16 + i);
    s_have_layers = s_top >= 0 && s_hud - s_top >= 8 && cyc_render_background(s_bg);
    s_low = s_have_layers ? strip_end() : -1;
    if (!s_have_layers) return;
    int last = s_hud - 2;
    if (s_soft) extend_background(s_top, last);
    if (s_unlimit) { sprite_layer_all(s_top, last + 1); return; }
    sprite_layers(s_top, last + 1, false);
    for (int y = s_top; y <= last; ++y)
        for (int x = 0; x < NES_W; ++x) {
            size_t i = (size_t)y * NES_W + (size_t)x;
            s_layer_at[i] = s_sprite[i];
            s_layer[i] = native[i];
        }
}

static int floordiv(int a, int k) { return a >= 0 ? a / k : -((-a + k - 1) / k); }

enum { SCALE_MAX = 6 };
static uint8_t s_big_op[NES_W * SCALE_MAX * NES_H * SCALE_MAX];
static uint32_t s_big[NES_W * SCALE_MAX * NES_H * SCALE_MAX];
static int s_col_native[NES_W * SCALE_MAX], s_col_bg[NES_W * SCALE_MAX], s_col_moved[NES_W * SCALE_MAX];

static const uint32_t *present(void *ctx, int *width, int *height)
{
    (void)ctx;
    static int last_w, last_h;
    static bool have_last;
    if (s_prepared != s_frame) {
        /* frame_end prepares every frame; this is only a picture before the
         * first frame. An in-between picture (phase > 0) must not read the
         * machine (the next frame may be running): repeat the last one. */
        if (s_phase > 0) {
            if (!have_last) return NULL;
            *width = last_w; *height = last_h;
            return s_big;
        }
        prepare();
    }
    if (!s_native_ok) return NULL;
    const uint32_t *native = s_native;

    int k = s_scale;
    bool smooth = s_smooth != SMOOTH_OFF;
    Crop c = s_crop;
    if (smooth) { c.left += s_margin; c.right += s_margin; c.top += s_margin; }
    double fx = 0, fy = 0;
    if (smooth && s_soft) {
        fx = s_sfx.off - s_sfx.vel * s_phase;
        fy = s_sfy.off - s_sfy.vel * s_phase;
        int lo = c.right + EXT_COLS, hi = c.left + EXT_COLS;
        fx = fx < -lo ? -lo : fx > hi ? hi : fx;
        fy = fy < -EXT_ROWS ? -EXT_ROWS : fy > c.top ? c.top : fy;
    } else if (smooth) {
        fx = s_smx.off - s_smx.vel * s_phase;
        fy = s_smy.off - s_smy.vel * s_phase;
        fx = fx < -s_margin ? -s_margin : fx > s_margin ? s_margin : fx;
        fy = fy < -s_margin ? -s_margin : fy > s_margin ? s_margin : fy;
    }
    int kx = (int)lround(fx * k), ky = (int)lround(fy * k);
    bool fix = s_split && s_hud_steady >= s_hud;
    bool glide = s_charsmooth && s_cs_valid && s_have_layers;
    bool layers = s_have_layers && (kx || ky || fix || s_unlimit || glide);
    if (!layers && k == 1 && !c.top && !c.bottom && !c.left && !c.right && !s_extras.present_from_snapshot)
        return NULL;   /* host default (never while the next frame may be running) */

    int ow = (NES_W - c.left - c.right) * k, oh = (NES_H - c.top - c.bottom) * k;
    if (ow <= 0 || oh <= 0) return NULL;
    bool move = s_smooth == SMOOTH_PLAYFIELD;
    int last = s_hud - 2, y1 = fix ? s_hud_steady : s_hud;
    int low = glide && s_low > y1 ? s_low : y1;    /* the glide draws the strip too */
    const uint8_t *opaque = s_bgop;
    for (int x = 0; x < ow; ++x) {
        int gx = c.left * k + x;
        s_col_native[x] = gx / k;
        s_col_moved[x] = floordiv(gx - kx, k);
        s_col_bg[x] = s_soft && s_have_layers && smooth ? clampi(s_col_moved[x], -EXT_COLS, NES_W + EXT_COLS - 1)
                                                        : clampi(s_col_moved[x], 0, NES_W - 1);
    }
    for (int y = 0; y < oh; ++y) {
        int gy = c.top * k + y, yn = gy / k;
        uint32_t *out = s_big + (size_t)y * (size_t)ow;
        if (!layers || yn < s_top || yn >= low) {
            const uint32_t *row = native + yn * NES_W;
            for (int x = 0; x < ow; ++x) out[x] = row[s_col_native[x]];
            continue;
        }
        if (yn >= y1) {                            /* the strip: empty, the sprites come below */
            const uint32_t *bg = s_bg + yn * NES_W;
            const uint8_t *op = opaque + yn * NES_W;
            uint8_t *o = s_big_op + (size_t)y * (size_t)ow;
            for (int x = 0; x < ow; ++x) { out[x] = bg[s_col_native[x]]; o[x] = op[s_col_native[x]]; }
            continue;
        }
        int moved = floordiv(gy - ky, k);
        int by = clampi(moved, s_top, last);
        const uint32_t *bg = s_bg + by * NES_W;
        const uint8_t *op = opaque + by * NES_W;
        if (s_soft && smooth) {                    /* the canvas: past the edges too */
            int cy = ky < 0 ? clampi(moved, s_top, last + EXT_ROWS) : by;
            bg = s_cv[s_cvi][cy] + EXT_COLS; op = s_cvop[s_cvi][cy] + EXT_COLS;
        }
        int sy = move ? moved : yn;
        bool sprites = !glide && yn <= last && sy >= s_top && sy <= last;
        if (glide) {
            uint8_t *o = s_big_op + (size_t)y * (size_t)ow;
            for (int x = 0; x < ow; ++x) o[x] = op[s_col_bg[x]];
        }
        const uint8_t *at = s_layer_at + (sprites ? sy : 0) * NES_W;
        const uint32_t *sc = s_layer + (sprites ? sy : 0) * NES_W;
        for (int x = 0; x < ow; ++x) {
            int bx = s_col_bg[x];
            uint32_t px = bg[bx];
            if (sprites) {
                int sx = move ? s_col_moved[x] : s_col_native[x];
                if (sx >= 0 && sx < NES_W && (at[sx] == 1 || (at[sx] == 2 && !op[bx]))) px = sc[sx];
            }
            out[x] = px;
        }
    }
    /* Sprites down to the last playfield line, as the NES draws them (y1 - 1:
     * the line the HUD split fix fills from the line above). Dec 3: they
     * stopped one line early (last), cutting feet at the bottom edge.
     * Dec 19: and on through the empty strip below. Those rows came from the
     * NES picture, so toes standing in it moved in the game's 30 Hz steps under
     * a gliding foot: the feet split at the edge. */
    if (glide) char_draw(s_big, s_big_op, ow, oh, k, c, fx, fy, s_top, low - 1);
    *width = last_w = ow;
    *height = last_h = oh;
    have_last = true;
    return s_big;
}

static void present_phase(void *ctx, double phase)
{
    (void)ctx;
    s_phase = phase;
}

/* ---- still softening (config StillSoften, menu Picture -> Still softening) ----
 * From Final Fantasy Mystic Quest and Ninja Gaiden 1 and 2. On an LED the
 * picture looks a little soft while it scrolls (the eye follows the motion
 * while each picture is held) and razor sharp the moment it stops: a small
 * flash at every start and stop. So the standing playfield gets a very light
 * blur (the engine's layer_soften), which fades out as the soft camera picks
 * up speed and comes back as it slows. At most a sixth of the strength a
 * frame; in-between pictures go from the last frame's value to this one's.
 * Only the playfield (the HUD and text screens stay sharp), only with 120-240
 * pictures. The engine softens pictures the graphics card puts together: DD2
 * hands over its finished picture as one layer. Off: the plain way. */
static const double STILL_SPEED = 0.5;        /* px a frame at which the blur is gone: a walk is 1, a climb 0.62-0.88
                                               * (at 0.75 the blur came and went on every ladder) */
static double s_still_prev, s_still_cur;      /* 0..1 */
static int    s_still_end;                    /* first native row that stays sharp */

static void still_frame(void)
{
    s_still_prev = s_still_cur;
    double strength = s_still / 100.0, target = 0;
    bool play = s_have_layers && s_native_ok;
    if (play) s_still_end = s_low > s_hud ? s_low : s_hud;
    if (play && s_present_rate > 60 && s_smooth != SMOOTH_OFF) {
        double vx = fabs(s_soft ? s_sfx.vel : s_smx.vel), vy = fabs(s_soft ? s_sfy.vel : s_smy.vel);
        target = strength * (1.0 - fmin(1.0, fmax(vx, vy) / STILL_SPEED));
    }
    double lim = strength > 0 ? strength / 6.0 : 1.0, d = target - s_still_cur;
    s_still_cur += d > lim ? lim : d < -lim ? -lim : d;
    if (s_still_cur < 0.001) s_still_cur = 0;
}

static int present_layers(void *ctx, CycLayer *layers, int max, int *width, int *height)
{
    if (max < 1 || s_present_rate <= 60 || (!s_still && s_still_cur <= 0 && s_still_prev <= 0)) return 0;
    const uint32_t *pic = present(ctx, width, height);
    if (!pic) return 0;
    layers[0] = (CycLayer){ .pixels = pic, .width = *width, .height = *height, .stride = *width,
                            .slot = 0, .version = 0 /* new every time */, .scale = 1.0f };
    int top = s_crop.top + (s_smooth != SMOOTH_OFF ? s_margin : 0), end = (s_still_end - top) * s_scale;
    s_extras.layer_soften = end > 0 ? (float)(s_still_prev + (s_still_cur - s_still_prev) * s_phase) : 0.0f;
    s_extras.layer_soften_top = 0;
    s_extras.layer_soften_bottom = end > 0 ? end : 0;
    return 1;
}

/* ---- settings ---- */
static bool parse_crop(const char *s, Crop *out)
{
    int t, b, l, r;
    char tail;
    if (!s || sscanf(s, "%d,%d,%d,%d%c", &t, &b, &l, &r, &tail) != 4) return false;
    if (t < 0 || b < 0 || l < 0 || r < 0 || t > CROP_MAX || b > CROP_MAX || l > CROP_MAX || r > CROP_MAX)
        return false;
    out->top = t; out->bottom = b; out->left = l; out->right = r;
    return true;
}

static void load_setting(void *ctx, const char *key, const char *value)
{
    (void)ctx;
    int v = atoi(value);
    if      (!strcmp(key, "OverscanTop"))    s_crop_saved.top = clampi(v, 0, CROP_MAX);
    else if (!strcmp(key, "OverscanBottom")) s_crop_saved.bottom = clampi(v, 0, CROP_MAX);
    else if (!strcmp(key, "OverscanLeft"))   s_crop_saved.left = clampi(v, 0, CROP_MAX);
    else if (!strcmp(key, "OverscanRight"))  s_crop_saved.right = clampi(v, 0, CROP_MAX);
    else if (!strcmp(key, "SmoothCamera"))   s_smooth = s_smooth_saved = clampi(v, 0, SMOOTH_MODES - 1);
    else if (!strcmp(key, "HudSplitFix"))    s_split = s_split_saved = v != 0;
    else if (!strcmp(key, "PresentRate"))    { s_present_rate = s_rate_saved = clampi(v, 0, 1000); s_rate_in_config = true; }
    else if (!strcmp(key, "PresentScale"))   s_scale = s_scale_saved = clampi(v, 1, 6);
    else if (!strcmp(key, "CharSmooth"))     s_charsmooth = s_charsmooth_saved = v != 0;
    else if (!strcmp(key, "NoSpriteLimit"))  s_unlimit = s_unlimit_saved = v != 0;
    else if (!strcmp(key, "SmoothEase"))     s_ease = s_ease_saved = v != 0;
    else if (!strcmp(key, "SmoothMargin"))   s_margin = s_margin_saved = clampi(v, 1, DD2_SMOOTH_MARGIN_MAX);
    else if (!strcmp(key, "StillSoften"))    s_still = s_still_saved = clampi(v, 0, 100);
    else if (!strcmp(key, "EmuThread"))      s_thread = s_thread_saved = v != 0;
    s_crop = s_crop_saved;
}

static void save_settings(void *ctx, FILE *f)
{
    (void)ctx;
    fprintf(f, "OverscanTop = %d\n", s_crop_saved.top);
    fprintf(f, "OverscanBottom = %d\n", s_crop_saved.bottom);
    fprintf(f, "OverscanLeft = %d\n", s_crop_saved.left);
    fprintf(f, "OverscanRight = %d\n", s_crop_saved.right);
    fprintf(f, "SmoothCamera = %d\n", s_smooth_saved);
    fprintf(f, "HudSplitFix = %d\n", s_split_saved);
    fprintf(f, "SmoothMargin = %d\n", s_margin_saved);
    fprintf(f, "SmoothEase = %d\n", s_ease_saved);
    fprintf(f, "NoSpriteLimit = %d\n", s_unlimit_saved);
    fprintf(f, "CharSmooth = %d\n", s_charsmooth_saved);
    fprintf(f, "PresentRate = %d\n", s_rate_saved);
    fprintf(f, "PresentScale = %d\n", s_scale_saved);
    fprintf(f, "StillSoften = %d\n", s_still_saved);
    fprintf(f, "EmuThread = %d\n", s_thread_saved);
}

/* ---- per frame ---- */
static FILE *s_log;
static FILE *s_oam_log;   /* --oam-log: the frame's 64 OAM entries */

static void restart(void)
{
    s_prev_x = s_prev_y = -1;
    dd2_smooth_set_margin(&s_smx, s_margin, s_ease);
    dd2_smooth_set_margin(&s_smy, s_margin, s_ease);
    dd2_smooth_reset(&s_smx);
    dd2_smooth_reset(&s_smy);
    dd2_soft_reset(&s_sfx);
    dd2_soft_reset(&s_sfy);
    s_ox = s_oy = 0;
    s_hud_n = s_hud_head = 0;
    s_hud_steady = -1;
}

static void power_on(void *ctx)
{
    (void)ctx;
    static bool started;
    if (!started && !s_rate_in_config) {               /* a fresh config (see s_rate_in_config) */
        s_rate_saved = 240;
        if (!s_rate_option) s_present_rate = 240;
        s_extras.present_rate = (unsigned)s_present_rate;
        if (DD2_HAVE_DISPLAY_SET) cyc_host_display_set(0, -1, 0);
        fprintf(stderr, "[dd2] fresh settings: 240 pictures a second, VSync off\n");
    }
    started = true;
    s_frame = 0;
    restart();
    if (s_log) { fprintf(s_log, "# power on\n"); fflush(s_log); }
}

static void state_loaded(void *ctx)
{
    (void)ctx;
    restart();
    if (s_log) { fprintf(s_log, "# state loaded at frame %ld\n", s_frame); fflush(s_log); }
}

static int wrap_step(int d, int span) { d %= span; if (d < 0) d += span; return d >= span / 2 ? d - span : d; }

static void frame_end(void *ctx)
{
    (void)ctx;
    long f = s_frame++;

    static bool capture_on;
    s_phase = 0;
    s_extras.present_rate = (unsigned)s_present_rate;
    oam_direction();
    if (!capture_on) {
        cyc_render_capture_background(true);   /* whole from the next frame */
        capture_on = true;
    }

    find_playfield();
    steady_hud();
    bool on = s_top >= 0;
    int x = cyc_render_line_scroll_x(s_line);
    int y = cyc_render_line_scroll_y(s_line) - (s_line - s_top);   /* the playfield's top row */
    if (on) y = ((y % SCROLL_H) + SCROLL_H) % SCROLL_H;

    /* DD2 never sets the nametable X bit: X wraps 255 -> 0 in one nametable. */
    int dx = on && s_prev_x >= 0 ? wrap_step(x - s_prev_x, 256) : 0;
    int dy = on && s_prev_y >= 0 ? wrap_step(y - s_prev_y, SCROLL_H) : 0;
    s_prev_x = on ? x : -1;
    s_prev_y = on ? y : -1;
    s_ox = dd2_smooth_frame(&s_smx, on, dx);
    s_oy = dd2_smooth_frame(&s_smy, on, dy);
    s_step_ok = s_soft && on && s_sfx.have && abs(dx) <= 16 && abs(dy) <= 16;
    s_step_x = dx; s_step_y = dy;
    s_soft = s_charsmooth && s_smooth != SMOOTH_OFF;
    int left = s_crop.left + s_margin, right = s_crop.right + s_margin;
    /* Little crop (Edge crop off): less room to trail, so a shorter average. */
    bool room = left >= 9 && right >= 9;
    dd2_soft_setup(&s_sfx, room ? 8 : 4, room ? 4 : 2, right + EXT_COLS, left + EXT_COLS);
    dd2_soft_setup(&s_sfy, 4, s_crop.top + s_margin >= 9 ? 4 : 2, EXT_ROWS, s_crop.top + s_margin);
    dd2_soft_frame(&s_sfx, on, dx);
    dd2_soft_frame(&s_sfy, on, dy);
    if (s_soft) { s_ox = (int)lround(s_sfx.off); s_oy = (int)lround(s_sfy.off); }
    char_frame(on, dx, dy);

    /* Now, while the machine is idle: everything this frame's pictures need.
     * The window reads present_from_snapshot before it starts the next
     * frame, so the promise always matches what prepare() copied. */
    prepare();
    still_frame();
    s_extras.present_from_snapshot = s_thread && s_present_rate > 60 && s_native_ok;

    if (s_oam_log) {
        const uint8_t *oam = cyc_render_oam();
        fprintf(s_oam_log, "%ld", f);
        for (int i = 0; i < 64; ++i)
            fprintf(s_oam_log, " %02x%02x%02x%02x", oam[i * 4], oam[i * 4 + 1], oam[i * 4 + 2], oam[i * 4 + 3]);
        fputc('\n', s_oam_log);
    }
    if (!s_log) return;
    if (!on) { fprintf(s_log, "%6ld  off\n", f); fflush(s_log); return; }

    /* OAM extent, as billy_x.lua: Y < $EF counts as on screen. */
    const uint8_t *oam = cyc_render_oam();
    int n = 0, minx = 255, maxx = 0;
    for (int i = 0; i < 64; ++i) {
        if (oam[i * 4] >= 0xEF) continue;
        int sx = oam[i * 4 + 3];
        ++n;
        if (sx < minx) minx = sx;
        if (sx > maxx) maxx = sx;
    }
    if (!n) { minx = -1; maxx = -1; }
    /* Pixels of sprites the 8-per-line limit dropped this frame (what
     * NoSpriteLimit draws back). */
    int dropped = s_hud - s_top >= 8 ? sprite_layers(s_top, s_hud - 1, true) : 0;
    fprintf(s_log, "%6ld  %4d  %+3d  %4d  %3d  %4d  %4d  %+2d  %3d  %+3d  %+2d  %3d  %4d  %d\n",
            f, x, dx, cyc_render_line_scroll_x(HUD_SAMPLE_LINE), n, minx, maxx, s_ox, y, dy, s_oy, s_hud,
            dropped, s_unlimit);
    fflush(s_log);
}

/* ---- options ---- */
static const CycHostOption s_options[] = {
    { "--scroll-log",    true, "FILE: log the playfield scroll and sprite extent every frame" },
    { "--oam-log",       true, "FILE: the frame's 64 sprite entries (Y tile attr X, hex) every frame" },
    { "--scroll-line",   true, "N: playfield line the scroll log samples (default 100)" },
    { "--overscan",      true, "T,B,L,R: crop this many pixels for this run (overrides config.ini)" },
    { "--smooth",        true, "0|1|2: camera smoothing off / background / playfield for this run" },
    { "--hud-split-fix", true, "0|1: steady the HUD split line for this run" },
    { "--smooth-margin", true, "N: smoothing margin in px, 1-12 (default 3; crops this much more)" },
    { "--smooth-ease",   true, "0|1: ease the camera's speed in and out (default 0)" },
    { "--present-rate",  true, "N: pictures per second, e.g. 120 or 240 (0: one per machine frame)" },
    { "--present-scale", true, "K: picture scale 1-6 (default 4; 1 = the NES size, whole-pixel motion only)" },
    { "--char-smooth",   true, "0|1: glide characters between the game's 30 Hz positions" },
    { "--no-sprite-limit", true, "0|1: also draw the sprites the 8-per-line limit drops (no flicker)" },
    { "--still-soft",    true, "N: still softening in percent for this run (default 40, 0 off)" },
    { "--emu-thread",    true, "0|1: emulate the next frame on a second core above 60 pictures (default 1)" },
};

static bool option(void *ctx, const char *name, const char *value)
{
    (void)ctx;
    if (!strcmp(name, "--scroll-log")) {
        if (s_log) fclose(s_log);
        s_log = fopen(value, "w");
        if (!s_log) { perror(value); return false; }
        fprintf(s_log, "# frame  scrollX  dx  hudX  sprites  left  right  shiftX  scrollY  dy  shiftY  hudLine  droppedPx  noLimit\n");
        fflush(s_log);
        return true;
    }
    if (!strcmp(name, "--oam-log")) {
        if (s_oam_log) fclose(s_oam_log);
        s_oam_log = fopen(value, "w");
        if (!s_oam_log) { perror(value); return false; }
        return true;
    }
    if (!strcmp(name, "--scroll-line")) {
        char *end;
        long v = strtol(value, &end, 10);
        if (*end || v < 1 || v >= NES_H - 1) return false;
        s_line = (int)v;
        return true;
    }
    if (!strcmp(name, "--overscan")) return parse_crop(value, &s_crop);
    if (!strcmp(name, "--present-rate") || !strcmp(name, "--present-scale")) {
        char *end;
        long v = strtol(value, &end, 10);
        bool rate = name[10] == 'r';
        if (*end || v < (rate ? 0 : 1) || v > (rate ? 1000 : 6)) return false;
        if (rate) { s_present_rate = (int)v; s_rate_option = true; }
        else s_scale = (int)v;
        s_extras.present_rate = (unsigned)s_present_rate;
        return true;
    }
    if (!strcmp(name, "--smooth-margin")) {
        char *end;
        long v = strtol(value, &end, 10);
        if (*end || v < 1 || v > DD2_SMOOTH_MARGIN_MAX) return false;
        s_margin = (int)v;
        return true;
    }
    if (!strcmp(name, "--still-soft")) {
        char *end;
        long v = strtol(value, &end, 10);
        if (end == value || *end || v < 0 || v > 100) return false;
        s_still = (int)v;
        return true;
    }
    if (!strcmp(name, "--emu-thread")) {
        if (strcmp(value, "0") && strcmp(value, "1")) return false;
        s_thread = value[0] == '1';
        return true;
    }
    if (!strcmp(name, "--char-smooth")) {
        if (strcmp(value, "0") && strcmp(value, "1")) return false;
        s_charsmooth = value[0] == '1';
        return true;
    }
    if (!strcmp(name, "--smooth-ease") || !strcmp(name, "--no-sprite-limit")) {
        if (strcmp(value, "0") && strcmp(value, "1")) return false;
        if (name[2] == 's') s_ease = value[0] == '1';
        else s_unlimit = value[0] == '1';
        return true;
    }
    if (!strcmp(name, "--smooth") || !strcmp(name, "--hud-split-fix")) {
        bool smooth = name[2] == 's';
        int max = smooth ? SMOOTH_MODES - 1 : 1;
        if (strlen(value) != 1 || value[0] < '0' || value[0] > '0' + max) return false;
        if (smooth) s_smooth = value[0] - '0';
        else s_split = value[0] - '0';
        return true;
    }
    return false;
}

/* ---- the in-game menu (recomp-ui runtime menu, when the build has it) ----
 * Rows in two sections of their own. A change applies at once and is saved
 * to config.ini [Game] like the keys above (it also replaces a value given
 * on the command line for this run). */
#ifdef CYC_WITH_RECOMP_UI
#include "recomp_runtime_ui.h"

static const char *const SMOOTH_CHOICES[] = { "Off", "Scenery only", "Scenery and characters" };
static const char *const RATE_CHOICES[] = { "60 (off)", "120", "180", "240" };
static const int RATE_VALUES[] = { 0, 120, 180, 240 };
static const char *const CROP_CHOICES[] = { "Off", "Standard", "More", "Custom (config.ini)" };
static const char *const STILL_CHOICES[] = { "Off", "Light (30%)", "Medium (40%)", "Strong (50%)" };
static const int STILL_VALUES[] = { 0, 30, 40, 50 };
static const Crop CROP_PRESETS[] = { { 0, 0, 0, 0 }, { 8, 10, 8, 8 }, { 12, 12, 12, 12 } };

static const RecompRuntimeUiItem s_menu[] = {
    { "dd2.smooth", "Smooth scrolling", "Camera smoothing",
      "Glides the scenery between the game's 2-pixel camera steps. 'Scenery and characters' moves the sprites "
      "with the camera too (best with Character glide on).",
      RECOMP_RUNTIME_UI_CHOICE, 0, 2, 1, SMOOTH_CHOICES, 3, NULL },
    { "dd2.glide", "Smooth scrolling", "Character glide",
      "Characters glide between the game's 30 Hz positions instead of hopping. Never ahead of the game, at most "
      "1/30 s behind. Also removes sprite flicker.",
      RECOMP_RUNTIME_UI_BOOL, 0, 1, 1, NULL, 0, NULL },
    { "dd2.rate", "Smooth scrolling", "Pictures per second",
      "Extra pictures between the NES's 60 frames: the camera and characters move a fraction of a pixel in each. "
      "Pick your monitor's refresh rate or lower. 240 on a 240 Hz FreeSync monitor (with Second core on); "
      "at 240 the game runs at 59.94 frames a second so the pictures fit under the monitor's limit.",
      RECOMP_RUNTIME_UI_CHOICE, 0, 3, 1, RATE_CHOICES, 4, RATE_VALUES },
    { "dd2.thread", "Smooth scrolling", "Second core",
      "Runs the next NES frame on a second CPU core while the in-between pictures are shown, so they "
      "are evenly spaced and none come late. Off: one core (pictures can only come after each frame).",
      RECOMP_RUNTIME_UI_BOOL, 0, 1, 1, NULL, 0, NULL },
    { "dd2.unlimit", "Picture", "No sprite flicker",
      "Draws every sprite every frame instead of the NES's 8 per line, in one fixed order.",
      RECOMP_RUNTIME_UI_BOOL, 0, 1, 1, NULL, 0, NULL },
    { "dd2.hudfix", "Picture", "Steady HUD line",
      "Stops the black notch above the HUD from shaking.",
      RECOMP_RUNTIME_UI_BOOL, 0, 1, 1, NULL, 0, NULL },
    { "dd2.still", "Picture", "Still softening",
      "For LED/LCD monitors: while the screen stands still, the playfield is softened very slightly; it fades "
      "out as the camera speeds up and back in as it slows, so starting and stopping no longer flashes from "
      "soft to razor sharp. The score bar stays sharp. Needs 120-240 pictures a second and Camera smoothing.",
      RECOMP_RUNTIME_UI_CHOICE, 0, 3, 1, STILL_CHOICES, 4, STILL_VALUES },
    { "dd2.crop", "Picture", "Edge crop",
      "Hides the screen edges where the NES draws scrolling garbage. Standard: 8 pixels (10 at the bottom).",
      RECOMP_RUNTIME_UI_CHOICE, 0, 3, 1, CROP_CHOICES, 4, NULL },
};

static bool key_is(const RecompRuntimeUiItem *it, const char *k) { return it->key && !strcmp(it->key, k); }

static int crop_preset(void)
{
    for (int i = 0; i < 3; ++i) {
        const Crop *c = &CROP_PRESETS[i];
        if (s_crop.top == c->top && s_crop.bottom == c->bottom && s_crop.left == c->left && s_crop.right == c->right)
            return i;
    }
    return 3;
}

static int menu_get(void *ctx, const RecompRuntimeUiItem *it, int *out)
{
    (void)ctx;
    if (key_is(it, "dd2.smooth")) *out = s_smooth;
    else if (key_is(it, "dd2.glide")) *out = s_charsmooth;
    else if (key_is(it, "dd2.rate")) {
        *out = 0;
        for (int i = 0; i < 4; ++i) if (RATE_VALUES[i] == s_present_rate) *out = RATE_VALUES[i];
    }
    else if (key_is(it, "dd2.still")) {
        *out = 40;
        for (int i = 0; i < 4; ++i) if (STILL_VALUES[i] == s_still) *out = STILL_VALUES[i];
    }
    else if (key_is(it, "dd2.thread")) *out = s_thread;
    else if (key_is(it, "dd2.unlimit")) *out = s_unlimit || s_charsmooth;
    else if (key_is(it, "dd2.hudfix")) *out = s_split;
    else if (key_is(it, "dd2.crop")) *out = crop_preset();
    else return 0;
    return 1;
}

static int menu_set(void *ctx, const RecompRuntimeUiItem *it, int v)
{
    (void)ctx;
    if (key_is(it, "dd2.smooth")) s_smooth = s_smooth_saved = clampi(v, 0, SMOOTH_MODES - 1);
    else if (key_is(it, "dd2.glide")) s_charsmooth = s_charsmooth_saved = v != 0;
    else if (key_is(it, "dd2.rate")) {
        s_present_rate = s_rate_saved = clampi(v, 0, 1000);
        s_extras.present_rate = (unsigned)s_present_rate;
    }
    else if (key_is(it, "dd2.still")) s_still = s_still_saved = clampi(v, 0, 100);
    else if (key_is(it, "dd2.thread")) s_thread = s_thread_saved = v != 0;
    else if (key_is(it, "dd2.unlimit")) s_unlimit = s_unlimit_saved = v != 0;
    else if (key_is(it, "dd2.hudfix")) s_split = s_split_saved = v != 0;
    else if (key_is(it, "dd2.crop")) {
        if (v < 0 || v > 2) return 0;              /* Custom: edit config.ini */
        s_crop = s_crop_saved = CROP_PRESETS[v];
    }
    else return 0;
    return 1;
}

static int menu_enabled(void *ctx, const RecompRuntimeUiItem *it)
{
    (void)ctx;
    if (key_is(it, "dd2.unlimit")) return !s_charsmooth;  /* glide always draws every sprite */
    if (key_is(it, "dd2.thread")) return s_present_rate > 60;
    if (key_is(it, "dd2.still")) return s_present_rate > 60 && s_smooth != SMOOTH_OFF;
    return 1;
}

static const RecompRuntimeUiCallbacks s_menu_callbacks = {
    .get_value = menu_get, .set_value = menu_set, .is_enabled = menu_enabled,
};
#define DD2_MENU_ITEMS     s_menu
#define DD2_MENU_COUNT     (sizeof(s_menu) / sizeof(s_menu[0]))
#define DD2_MENU_CALLBACKS (&s_menu_callbacks)
#else
#define DD2_MENU_ITEMS     NULL
#define DD2_MENU_COUNT     0
#define DD2_MENU_CALLBACKS NULL
#endif

static CycHostExtras s_extras = {
    .present       = present,
    .present_layers = present_layers,
    .load_setting  = load_setting,
    .save_settings = save_settings,
    .power_on      = power_on,
    .frame_end     = frame_end,
    .options       = s_options,
    .option_count  = sizeof(s_options) / sizeof(s_options[0]),
    .option        = option,
    .state_loaded  = state_loaded,
    .present_phase = present_phase,
    .menu_items      = DD2_MENU_ITEMS,
    .menu_item_count = DD2_MENU_COUNT,
    .menu_callbacks  = DD2_MENU_CALLBACKS,
};

const CycHostExtras *cyc_host_extras(void) { return &s_extras; }
