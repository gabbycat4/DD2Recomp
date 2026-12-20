/*
 * dd2_smooth.h - presentation camera smoother for Double Dragon II.
 *
 * The game moves its camera in whole steps on an uneven rhythm (walking:
 * 2 px after 2,2,3,1 frames; running: 3 px after 3,1,2 frames). Fed the
 * camera's per-frame step, the smoother tracks its average speed and returns
 * how many pixels the playfield should be shifted so the camera appears to
 * move evenly. Pure arithmetic, no engine dependency: tools/smooth_sim.c runs
 * it over a --scroll-log file.
 */
#pragma once
#include <stdbool.h>

enum {
    DD2_SMOOTH_WINDOW = 24,     /* frames: whole cycles of both rhythms (8 and 6) */
    DD2_SMOOTH_MARGIN = 3,      /* default px either way; the crop grows by this per side */
    DD2_SMOOTH_MARGIN_MAX = 12,
};

typedef struct {
    /* settings (dd2_smooth_set_margin; kept by reset) */
    int    margin;                    /* largest shift, px */
    bool   ease;
    double accel;                     /* largest speed change, px/frame per frame */
    /* state */
    bool   have;
    int    n;                         /* frames in the windows, up to WINDOW */
    int    head;
    int    idle;                        /* frames since the camera last moved */
    double cam, s;                    /* actual (unwrapped) and smoothed camera */
    double vd;                        /* the smoothed camera's speed */
    double dx[DD2_SMOOTH_WINDOW], dx_sum;
    double lag[DD2_SMOOTH_WINDOW], lag_sum;
    int    shift;                     /* last result */
    double off;                       /* the same before rounding and the margin */
    double vel;                       /* the smoothed camera's speed, px/frame */
    bool   clamped;                   /* last result hit the margin */
} Dd2Smooth;

/* The margin (px, 1..DD2_SMOOTH_MARGIN_MAX) bounds the shift. With ease,
 * the smoothed camera's speed changes no faster than the margin can absorb
 * going from rest to running speed; without it (the default) the speed
 * follows the average at once. */
void dd2_smooth_set_margin(Dd2Smooth *sm, int margin, bool ease);
/* Forget the camera (keeps the settings). */
void dd2_smooth_reset(Dd2Smooth *sm);
/* One machine frame. visible: the playfield was drawn; dx: camera step since
 * the previous frame (px, signed). Returns the shift: draw native column x - shift
 * at screen column x. A picture a fraction p of a frame later (between
 * machine frames) uses off - vel * p. */
int  dd2_smooth_frame(Dd2Smooth *sm, bool visible, int dx);

/* ---- the soft camera (Character glide on; Dec 20) ----
 * The camera averaged over the game's own rhythm: a box of n1 frames, then one
 * of n2. Walking repeats every 8 frames and 4 divides it, so both vanish; the
 * speed ramps up and down over n1 + n2 frames and never turns back, and a jump
 * of the camera (8 px when a fight is won) is spread out like any other step.
 * The shown camera trails by about (n1 + n2) / 2 frames, so the picture needs
 * rows and columns that have just left the NES screen (dd2_extras.c keeps
 * them). In-between pictures go from the last frame's camera to this one's:
 * nothing is guessed, so nothing is taken back. */
enum { DD2_SOFT_HISTORY = 16 };
typedef struct {
    int    n1, n2;
    int    lo, hi;                    /* the real camera minus the shown one stays in -lo..hi, px */
    bool   have;
    long   cam, hist[DD2_SOFT_HISTORY];
    int    head;
    double s;                         /* the shown camera at this frame's end */
    double off, vel;                  /* shift = off - vel * p, p = 0..1 through the frame */
} Dd2Soft;
void dd2_soft_setup(Dd2Soft *c, int n1, int n2, int lo, int hi);
void dd2_soft_reset(Dd2Soft *c);
void dd2_soft_frame(Dd2Soft *c, bool visible, int dx);
