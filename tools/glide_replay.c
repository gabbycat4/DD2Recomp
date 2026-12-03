/*
 * glide_replay.c - replay a --scroll-log and an --oam-log through the real
 * character glide in src/dd2_extras.c (char_frame), without the engine.
 * Prints, for every sprite of every frame, where the game put it and where
 * the glide draws it in the 4 pictures of a frame at 240 (phases 0, .25, .5,
 * .75), in native pixels relative to that frame's background (the smoothed
 * camera's shift is the same for both, so it is left out).
 *
 *   gcc -std=c11 -O2 -Inesrecomp/runner/cyc -Inesrecomp/runner -Isrc \
 *       -o glide_replay tools/glide_replay.c src/dd2_smooth.c -lm
 *   ./glide_replay scroll.log oam.log > drawn.txt
 *
 * Compare with an older dd2_extras.c: -DOLD_GLIDE -DDD2_EXTRAS_FILE='"old.c"'
 * (an old file has no s_lagdx: it is taken as 0).
 * Output: frame tile attr x y | x0 y0 x1 y1 x2 y2 x3 y3 | group ok
 */
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifndef DD2_EXTRAS_FILE
#define DD2_EXTRAS_FILE "../src/dd2_extras.c"
#endif
#include DD2_EXTRAS_FILE

#ifdef OLD_GLIDE
static int s_lagdx;
#endif

/* ---- the engine, as the logs saw it ---- */
static uint8_t r_oam[256];
static bool    r_on;
static int     r_x, r_y, r_hud = 186, r_hudx;

uint8_t cyc_render_line_mask(int y) { (void)y; return r_on ? 0x1E : 0; }
int cyc_render_line_scroll_x(int y) { return y < r_hud ? r_x : r_hudx; }
int cyc_render_line_scroll_y(int y)
{
    if (y < r_hud) return (r_y + y) % SCROLL_H;           /* the playfield from line 0 */
    return (r_y + y + 50) % SCROLL_H;                     /* the HUD: a jump */
}
bool cyc_render_line_sprite16(int y) { (void)y; return false; }
uint16_t cyc_render_line_sprite_table(int y) { (void)y; return 0; }
const uint8_t *cyc_render_oam(void) { return r_oam; }
uint8_t cyc_render_chr(uint16_t a) { (void)a; return 0; }
uint32_t cyc_render_color(int e) { (void)e; return 0; }
static uint8_t r_opaque[NES_W * NES_H];
const uint8_t *cyc_frame_bg_opaque(void) { return r_opaque; }
const uint32_t *cyc_render_present(int *w, int *h) { (void)w; (void)h; return NULL; }
bool cyc_render_background(uint32_t *out) { (void)out; return false; }
void cyc_render_capture_background(bool on) { (void)on; }

int main(int argc, char **argv)
{
    if (argc != 3) { fprintf(stderr, "usage: %s scroll.log oam.log\n", argv[0]); return 2; }
    FILE *sf = fopen(argv[1], "r"), *of = fopen(argv[2], "r");
    if (!sf || !of) { perror("open"); return 1; }
    static char line[4096];
    enum { MAXF = 1 << 20 };
    static signed char on[MAXF];
    static short xs[MAXF], ys[MAXF], hud[MAXF], hx[MAXF];
    while (fgets(line, sizeof line, sf)) {
        if (line[0] == '#') continue;
        long f; int x, dx, hudx, n, l, r, sx, y, dy, sy, h;
        if (sscanf(line, "%ld %d %d %d %d %d %d %d %d %d %d %d", &f, &x, &dx, &hudx, &n, &l, &r, &sx, &y, &dy, &sy, &h) == 12
            && f >= 0 && f < MAXF) {
            on[f] = 1; xs[f] = (short)x; ys[f] = (short)y; hud[f] = (short)h; hx[f] = (short)hudx;
        }
    }
    s_present_rate = 240;
    power_on(NULL);
    while (fgets(line, sizeof line, of)) {
        char *p = line, *end;
        long f = strtol(p, &end, 10);
        if (end == p || f < 0 || f >= MAXF) continue;
        p = end;
        for (int i = 0; i < 64; ++i) {
            unsigned long v = strtoul(p, &end, 16);
            if (end == p) break;
            p = end;
            r_oam[i * 4] = (uint8_t)(v >> 24); r_oam[i * 4 + 1] = (uint8_t)(v >> 16);
            r_oam[i * 4 + 2] = (uint8_t)(v >> 8); r_oam[i * 4 + 3] = (uint8_t)v;
        }
        r_on = on[f]; r_x = xs[f]; r_y = ys[f]; r_hud = hud[f] > 0 ? hud[f] : 186; r_hudx = hx[f];
        s_frame = f;
        frame_end(NULL);
        if (!s_cs_valid) continue;
        for (int i = 0; i < s_cs_n; ++i) {
            const CsSprite *sp = &s_cs[i];
            const CsChar *ch = &s_cc[sp->ch];
            printf("%ld %02x %02x %d %d |", f, sp->tile, sp->attr, sp->x, sp->y);
            for (int q = 0; q < 4; ++q) {
                double left = cs_left(ch, ch->t + q * 0.25);
                printf(" %.3f %.3f", sp->x - s_lagdx - ch->gx * left, sp->y + 1 - ch->gy * left);
            }
            printf(" | %d %d\n", sp->ch, ch->ok ? 1 : 0);
        }
    }
    return 0;
}
