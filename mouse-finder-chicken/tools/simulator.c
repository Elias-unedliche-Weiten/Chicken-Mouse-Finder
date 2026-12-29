/* Tests the behavior without a window: the chicken follows a scripted mouse on top of a
    still image (1280x720). State changes go to stderr, raw video (RGB, 30 fps) to stdout.
    Build: cc -O3 -I../src simulator.c ../src/model.c ../src/behavior.c ../src/ground.c -o simulator -lm
    Image: convert screen.png -depth 8 bgra:screen.raw (ImageMagick)
    Run:   ./simulator screen.raw (log only)
           ./simulator screen.raw video | ffmpeg -f rawvideo -pix_fmt rgb24 -s 1280x720 -r 30 -i - demo.mp4 */
#include "chicken.h"
#include <stdio.h>
#define SW 1280
#define SH 720
static unsigned char bg[SW * SH * 4], scr[SW * SH * 4];
/* mouse script: t, x, y (linear in between) */
static float SCRIPT[][3] = {{0, 640, 250},     {2.6, 640, 250},  {3.0, 1100, 240}, {4.6, 1100, 240},
                            {8.6, 300, 420},   {9.6, 300, 420},  {9.9, 300, 130},  {11.6, 320, 130},
                            {11.85, 360, 590}, {15.5, 360, 590}, {16.1, 60, 170},  {18.5, 60, 170},
                            {18.7, 700, 170}};
static const char *STATE_NAMES[] = {"coming",  "running", "leading", "waiting",
                                    "pecking", "gliding", "leaving", "gone"};

int main(int argc, char **argv) {
    int video = argc > 2;
    FILE *file = argc > 1 ? fopen(argv[1], "rb") : NULL;
    if (!file || fread(bg, 1, sizeof bg, file) != sizeof bg) {
        fprintf(stderr, "usage: simulator screen.raw [video]\n");
        return 1;
    }
    fclose(file);
    int numKeys = sizeof SCRIPT / sizeof *SCRIPT;
    Chicken h;
    Ground cur = {0}, next = {0};
    Image b = {0};
    Input e = {0};
    e.dt = 1 / 60.f;
    e.baseSize = 64;
    e.scale = 1;
    e.density = 1;
    e.left = 0;
    e.top = 0;
    e.right = SW;
    e.bottom = SH;
    e.mx = 640;
    e.my = 250;
    e.ground = &cur;
    chicken_init(&h, &e, 12345);
    int lastState = -1, ox, oy;
    float maxv = 0, ly = 0, lx = 0;
    int onEdgeFrames = 0, ground = 0;
    memcpy(scr, bg, sizeof bg);
    unsigned char *rgb = malloc(SW * SH * 3);
    static uint8_t cut[640 * 420 * 4], mk[640 * 420];
    int cap = 0;
    for (int f = 0; f < 60 * 34; f++) {
        float t = f / 60.f;
        if (t < 18.7) {
            int i = 0;
            while (i < numKeys - 2 && t > SCRIPT[i + 1][0]) {
                i++;
            }
            float u = (t - SCRIPT[i][0]) / (SCRIPT[i + 1][0] - SCRIPT[i][0]);
            u = u < 0 ? 0 : u > 1 ? 1 : u;
            e.mx = SCRIPT[i][1] + (SCRIPT[i + 1][1] - SCRIPT[i][1]) * u;
            e.my = SCRIPT[i][2] + (SCRIPT[i + 1][2] - SCRIPT[i][2]) * u;
        } else if (t < 21.5) {
            e.mx = 700, e.my = 170;
        } else if (t < 23.3) {
            e.mx = 700 + 220 * sinf((t - 21.5) * 2 * 3.1416f * 4);
            e.my = 300;
        } else {
            e.mx = 700;
            e.my = 300;
        }
        if (t > 28) {
            chicken_leave(&h);
        }
        if (f % 7 == 0) {
            if (cap) {
                cur = next;
            }
            int gx, gy, w, hh;
            ground_region(h.x, h.groundY, h.vx, e.baseSize * h.size, 1, &gx, &gy, &w, &hh);
            memset(cut, 0, sizeof cut);
            for (int y = 0; y < hh; y++) {
                for (int x = 0; x < w; x++) {
                    int X = gx + x, Y = gy + y;
                    if (X >= 0 && Y >= 0 && X < SW && Y < SH) {
                        memcpy(cut + (y * w + x) * 4, scr + (Y * SW + X) * 4, 4);
                    }
                }
            }
            mask_build(mk, gx, gy, w, hh);
            ground_detect(&next, cut, w, hh, gx, gy, 1, mk);
            cap = 1;
        }
        chicken_step(&h, &e);
        chicken_draw(&h, &e, &b, &ox, &oy);
        mask_remember(&b, ox, oy, 1);
        float vv = hypotf(h.x - lx, h.y - ly) * 60;
        if (f > 2 && h.state != ST_GLIDING && vv > maxv && h.size < 1.05) {
            maxv = vv;
        }
        lx = h.x;
        ly = h.y;
        if (h.state == ST_PECKING || h.state == ST_RUNNING || h.state == ST_LEADING || h.state == ST_COMING) {
            ground++;
            onEdgeFrames += h.onEdge;
        }
        if (h.state != lastState) {
            fprintf(stderr, "%5.2fs %-8s chicken(%.0f,%.0f) mouse(%.0f,%.0f) size %.2f\n", t,
                    STATE_NAMES[h.state], h.x, h.groundY, e.mx, e.my, h.size);
            lastState = h.state;
        }
        if (f % 60 == 30) {
            fprintf(stderr, "      ..%4.1fs x%.0f y%.0f ground %.0f edge %d size %.2f v %.0f\n", t, h.x, h.y,
                    h.groundY, h.onEdge, h.size, hypotf(h.vx, h.vy));
        }
        memcpy(scr, bg, sizeof bg);
        for (int y = 0; y < b.h; y++) {
            for (int x = 0; x < b.w; x++) {
                int X = ox + x, Y = oy + y;
                if (X < 0 || Y < 0 || X >= SW || Y >= SH) {
                    continue;
                }
                unsigned char *s = b.px + (y * b.w + x) * 4, *d = scr + (Y * SW + X) * 4;
                for (int k = 0; k < 3; k++) {
                    d[k] = s[k] + d[k] * (255 - s[3]) / 255;
                }
            }
        }
        if (video && f % 2 == 0) {
            for (int i = 0; i < SW * SH; i++) {
                for (int k = 0; k < 3; k++) {
                    rgb[i * 3 + k] = scr[i * 4 + 2 - k];
                }
            }
            for (int y = 0; y < 17; y++) {
                for (int x = 0; x <= y * .62f; x++) {
                    int X = e.mx + x, Y = e.my + y;
                    if (X < 0 || Y < 0 || X >= SW || Y >= SH) {
                        continue;
                    }
                    int r = x == 0 || x >= y * .62f - 1 || y == 16;
                    memset(rgb + (Y * SW + X) * 3, r ? 0 : 255, 3);
                }
            }
            fwrite(rgb, 1, SW * SH * 3, stdout);
        }
        if (h.state == ST_GONE) {
            fprintf(stderr, "done %.2f\n", t);
            break;
        }
    }
    fprintf(stderr, "max speed %.0f px/s, on an edge %.0f%%\n", maxv, 100. * onEdgeFrames / ground);
}
