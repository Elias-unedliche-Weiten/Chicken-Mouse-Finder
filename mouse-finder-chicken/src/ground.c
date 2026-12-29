/* Contrast detection: finds the top edges of words, icons, buttons and window borders
    in a small crop of the screen. The crop only ever lives in memory and is overwritten
    right after it has been analysed. */
#include "chicken.h"
#define MAX_W 640
#define MAX_H 420
static uint8_t luma[MAX_H][MAX_W], edge[MAX_H][MAX_W], hiddenPx[MAX_H][MAX_W], solid[MAX_H][MAX_W];

void ground_detect(Ground *b, const uint8_t *bgra, int w, int h, float gx, float gy, float scale,
                   const uint8_t *mask) {
    /* average down to roughly 100% scale */
    int f = (int)(scale + .5f);
    if (f < 1) {
        f = 1;
    }
    int W = w / f, H = h / f;
    if (W > MAX_W) {
        W = MAX_W;
    }
    if (H > MAX_H) {
        H = MAX_H;
    }
    double sum = 0;
    int num = 0;
    memset(b->count, 0, sizeof b->count);
    b->valid = 0;
    b->n = 0;
    if (W < 24 || H < 24) {
        return;
    }
    for (int y = 0; y < H; y++) {
        for (int x = 0; x < W; x++) {
            int s = 0, mk = 0;
            for (int j = 0; j < f; j++) {
                const uint8_t *p = bgra + ((size_t)(y * f + j) * w + x * f) * 4;
                for (int i = 0; i < f; i++) {
                    s += p[i * 4] * 29 + p[i * 4 + 1] * 150 + p[i * 4 + 2] * 77;
                    if (mask && mask[(size_t)(y * f + j) * w + x * f + i]) {
                        mk = 1;
                    }
                }
            }
            luma[y][x] = (uint8_t)(s / (256 * f * f));
            hiddenPx[y][x] = (uint8_t)mk;
            if (!mk) {
                sum += luma[y][x];
                num++;
            }
        }
    }
    b->brightness = num ? (float)(sum / num / 255.) : .5f;
    /* contrast edges */
    memset(edge, 0, sizeof edge);
    for (int y = 0; y < H - 1; y++) {
        for (int x = 0; x < W - 1; x++) {
            if (hiddenPx[y][x] || hiddenPx[y][x + 1] || hiddenPx[y + 1][x]) {
                continue;
            }
            int a = abs(luma[y][x + 1] - luma[y][x]), c = abs(luma[y + 1][x] - luma[y][x]);
            if (a > 34 || c > 34) {
                edge[y][x] = 1;
                if (c > 34) {
                    edge[y + 1][x] = 1;
                }
            }
        }
    }
    /* horizontal closing (letters -> words): fill gaps of up to 9 px; hidden pixels do not count */
    memset(solid, 0, sizeof solid);
    for (int y = 0; y < H; y++) {
        int last = -1000, hidden = 0;
        for (int x = 0; x < W; x++) {
            if (edge[y][x]) {
                if (last >= 0 && x - last - hidden <= 9 && x - last < 120) {
                    for (int i = last; i <= x; i++) {
                        solid[y][i] = 1;
                    }
                } else {
                    solid[y][x] = 1;
                }
                last = x;
                hidden = 0;
            } else if (hiddenPx[y][x] && last >= 0) {
                hidden++;
            }
        }
    }
    /* find top edges: at least 5 px of free space above, something solid below */
    const int DX = 4;
    b->dx = DX * (float)f;
    b->x0 = gx;
    b->y0 = gy;
    b->y1 = gy + H * (float)f;
    int N = W / DX;
    if (N > GROUND_COLS) {
        N = GROUND_COLS;
    }
    b->n = N;
    for (int s = 0; s < N; s++) {
        int air = 0, x0 = s * DX;
        for (int y = 0; y < H - 3; y++) {
            int filled = 0;
            for (int i = 0; i < DX; i++) {
                filled += solid[y][x0 + i];
            }
            if (filled >= 2) {
                if (air >= 5 && b->count[s] < GROUND_MAX) {
                    /* measure how wide this edge is: narrow things (specks, thin strokes) are not ground */
                    int runLeft = 0, runRight = 0;
                    for (int yy = y; yy < y + 3; yy++) {
                        int a = x0, c = x0 + DX - 1;
                        while (a > 0 && solid[yy][a - 1]) {
                            a--;
                        }
                        while (c < W - 1 && solid[yy][c + 1]) {
                            c++;
                        }
                        if (x0 - a > runLeft) {
                            runLeft = x0 - a;
                        }
                        if (c - x0 > runRight) {
                            runRight = c - x0;
                        }
                    }
                    if (runLeft + runRight >= 16) {
                        b->y[s][b->count[s]++] = gy + y * (float)f;
                    }
                }
                air = 0;
            } else {
                air++;
            }
        }
    }
    /* smooth out ascenders: within +-3 columns the highest edge no more than 5 px away wins */
    static float smoothed[GROUND_COLS][GROUND_MAX];
    for (int s = 0; s < N; s++) {
        for (int k = 0; k < b->count[s]; k++) {
            float m = b->y[s][k];
            for (int d = -3; d <= 3; d++) {
                int q = s + d;
                if (q < 0 || q >= N) {
                    continue;
                }
                for (int j = 0; j < b->count[q]; j++) {
                    if (b->y[q][j] < m && b->y[s][k] - b->y[q][j] <= 5 * f) {
                        m = b->y[q][j];
                    }
                }
            }
            smoothed[s][k] = m;
        }
    }
    for (int s = 0; s < N; s++) {
        for (int k = 0; k < b->count[s]; k++) {
            b->y[s][k] = smoothed[s][k];
        }
    }
    b->valid = 1;
}

int ground_find(const Ground *b, float x, float y, float up, float down, float *hit) {
    if (!b || !b->valid) {
        return 0;
    }
    int s = (int)floorf((x - b->x0) / b->dx);
    float best = 1e9f;
    int found = 0;
    for (int d = -3; d <= 3; d++) {
        int q = s + d;
        if (q < 0 || q >= b->n) {
            continue;
        }
        for (int k = 0; k < b->count[q]; k++) {
            float e = b->y[q][k] - y;
            if (e < -up || e > down) {
                continue;
            }
            float g = fabsf(e) + abs(d) * b->dx * .35f;
            if (g < best) {
                best = g;
                *hit = b->y[q][k];
                found = 1;
            }
        }
    }
    return found;
}

void ground_region(float x, float y, float vx, float H, float scale, int *gx, int *gy, int *w, int *h) {
    int f = (int)(scale + .5f);
    if (f < 1) {
        f = 1;
    }
    float bw = H * 8, bh = H * 5;
    if (bw > MAX_W * f) {
        bw = (float)(MAX_W * f);
    }
    if (bh > MAX_H * f) {
        bh = (float)(MAX_H * f);
    }
    *w = (int)bw / f * f;
    *h = (int)bh / f * f;
    float ahead = vx * .22f, limit = bw * .32f;
    if (ahead > limit) {
        ahead = limit;
    }
    if (ahead < -limit) {
        ahead = -limit;
    }
    *gx = (int)(x + ahead - bw * .5f);
    *gy = (int)(y - bh * .52f);
}

/* ---- self-occlusion: which screen pixels are covered by the chicken itself ---- */
#define MASK_FRAMES 5

static struct {
    uint8_t *a;
    int cap, x, y, w, h;
} maskRing[MASK_FRAMES];

static int maskIndex;

void mask_remember(const Image *b, int ox, int oy, int f) {
    int w = b->w / f, h = b->h / f;
    maskIndex = (maskIndex + 1) % MASK_FRAMES;
    int n = w * h;
    if (n > maskRing[maskIndex].cap) {
        free(maskRing[maskIndex].a);
        maskRing[maskIndex].a = malloc((size_t)n);
        maskRing[maskIndex].cap = n;
    }
    for (int y = 0; y < h; y++) {
        for (int x = 0; x < w; x++) {
            maskRing[maskIndex].a[y * w + x] = b->px[((size_t)y * f * b->w + x * f) * 4 + 3] > 10;
        }
    }
    maskRing[maskIndex].x = ox / f;
    maskRing[maskIndex].y = oy / f;
    maskRing[maskIndex].w = w;
    maskRing[maskIndex].h = h;
}

void mask_build(uint8_t *m, int gx, int gy, int w, int h) {
    memset(m, 0, (size_t)w * h);
    for (int k = 0; k < MASK_FRAMES; k++) {
        if (!maskRing[k].a) {
            continue;
        }
        for (int y = 0; y < maskRing[k].h; y++) {
            int yy = maskRing[k].y + y - gy;
            if (yy < 1 || yy >= h - 1) {
                continue;
            }
            for (int x = 0; x < maskRing[k].w; x++) {
                if (!maskRing[k].a[(size_t)y * maskRing[k].w + x]) {
                    continue;
                }
                int xx = maskRing[k].x + x - gx;
                if (xx < 1 || xx >= w - 1) {
                    continue;
                }
                uint8_t *p = m + (size_t)yy * w + xx;
                p[0] = p[-1] = p[1] = p[-w] = p[w] = 1;
            }
        }
    }
}
