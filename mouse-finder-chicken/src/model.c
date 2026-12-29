/* 3D chicken: geometry + software rasterizer. No third-party libraries. */
#include "chicken.h"
#define PI 3.14159265f

static Vec3 v(float x, float y, float z) {
    Vec3 r = {x, y, z};
    return r;
}

static Vec3 add(Vec3 a, Vec3 b) {
    return v(a.x + b.x, a.y + b.y, a.z + b.z);
}

static Vec3 sub(Vec3 a, Vec3 b) {
    return v(a.x - b.x, a.y - b.y, a.z - b.z);
}

static Vec3 mul(Vec3 a, float s) {
    return v(a.x * s, a.y * s, a.z * s);
}

static Vec3 mad(Vec3 a, Vec3 b, float s) {
    return v(a.x + b.x * s, a.y + b.y * s, a.z + b.z * s);
}

static float dot(Vec3 a, Vec3 b) {
    return a.x * b.x + a.y * b.y + a.z * b.z;
}

static Vec3 cross(Vec3 a, Vec3 b) {
    return v(a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x);
}

static Vec3 norm(Vec3 a) {
    float l = sqrtf(dot(a, a));
    return l > 1e-9f ? mul(a, 1 / l) : v(0, 1, 0);
}

static Vec3 mix(Vec3 a, Vec3 b, float t) {
    return v(a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t, a.z + (b.z - a.z) * t);
}

static float lerp(float a, float b, float t) {
    return a + (b - a) * t;
}

static float clampf(float x, float a, float b) {
    return x < a ? a : x > b ? b : x;
}

static float smooth(float a, float b, float x) {
    x = clampf((x - a) / (b - a), 0, 1);
    return x * x * (3 - 2 * x);
}

static float hash01(int n) {
    uint32_t x = (uint32_t)n * 747796405u + 2891336453u;
    x = ((x >> ((x >> 28) + 4)) ^ x) * 277803737u;
    x = (x >> 22) ^ x;
    return (x & 0xffffff) / 16777216.f;
}

/* color 0..255 (sRGB) -> linear (approximated with gamma 2) */
static Vec3 srgb(float r, float g, float b) {
    r /= 255;
    g /= 255;
    b /= 255;
    return v(r * r, g * g, b * b);
}

/* ---------- frame buffer / rasterizer ---------- */
static uint32_t *frameBuf;
static float *depthBuf;
static int FW, FH, fbCap;
static int bx0, by0, bx1, by1;

typedef struct {
    float x, y, z, r, g, b, u, v;
} Vertex;

#define TEX_W 32
#define TEX_H 64
static uint8_t featherTex[TEX_H][TEX_W]; /* 0 = hole, otherwise brightness (128 = 1.0) */

static void triangle(const Vertex *a, const Vertex *b, const Vertex *c, int tex) {
    float fl = (b->x - a->x) * (c->y - a->y) - (b->y - a->y) * (c->x - a->x);
    if (fl < 0) {
        const Vertex *t = b;
        b = c;
        c = t;
        fl = -fl;
    }
    if (fl < 1e-4f) {
        return;
    }
    float minx = fminf(a->x, fminf(b->x, c->x)), maxx = fmaxf(a->x, fmaxf(b->x, c->x));
    float miny = fminf(a->y, fminf(b->y, c->y)), maxy = fmaxf(a->y, fmaxf(b->y, c->y));
    int x0 = (int)ceilf(minx - .5f), x1 = (int)floorf(maxx - .5f), y0 = (int)ceilf(miny - .5f),
        y1 = (int)floorf(maxy - .5f);
    if (x0 < 0) {
        x0 = 0;
    }
    if (y0 < 0) {
        y0 = 0;
    }
    if (x1 >= FW) {
        x1 = FW - 1;
    }
    if (y1 >= FH) {
        y1 = FH - 1;
    }
    if (x0 > x1 || y0 > y1) {
        return;
    }
    if (x0 == x1 && y0 == y1) {
        float zm = fmaxf(a->z, fmaxf(b->z, c->z));
        if (zm <= depthBuf[(size_t)y0 * FW + x0]) {
            return;
        }
    }
    if (x0 < bx0) {
        bx0 = x0;
    }
    if (x1 > bx1) {
        bx1 = x1;
    }
    if (y0 < by0) {
        by0 = y0;
    }
    if (y1 > by1) {
        by1 = y1;
    }
    float inv = 1 / fl;
    /* gradients of all attributes */
    float w1x = (c->y - a->y) * inv, w1y = -(c->x - a->x) * inv, w2x = -(b->y - a->y) * inv,
          w2y = (b->x - a->x) * inv;
    const float *A = &a->x, *B = &b->x, *C = &c->x;
    float gx[8], gy[8], g0[8];
    for (int k = 2; k < 8; k++) {
        float d1 = B[k] - A[k], d2 = C[k] - A[k];
        gx[k] = d1 * w1x + d2 * w2x;
        gy[k] = d1 * w1y + d2 * w2y;
        g0[k] = A[k] + (x0 + .5f - a->x) * gx[k];
    }
    for (int y = y0; y <= y1; y++) {
        float py = y + .5f - a->y, px = x0 + .5f - a->x;
        float w1 = px * w1x + py * w1y, w2 = px * w2x + py * w2y;
        /* compute the covered span of this row analytically */
        float lo = 0, hi = (float)(x1 - x0);
        float f0[3] = {w1, w2, 1 - w1 - w2}, fx[3] = {w1x, w2x, -w1x - w2x};
        int empty = 0;
        for (int k = 0; k < 3; k++) {
            if (fx[k] > 1e-9f) {
                float t = -f0[k] / fx[k];
                if (t > lo) {
                    lo = t;
                }
            } else if (fx[k] < -1e-9f) {
                float t = -f0[k] / fx[k];
                if (t < hi) {
                    hi = t;
                }
            } else if (f0[k] < 0) {
                empty = 1;
            }
        }
        if (empty || lo > hi) {
            continue;
        }
        int i0 = (int)ceilf(lo - 1e-4f), i1 = (int)floorf(hi + 1e-4f);
        if (i0 < 0) {
            i0 = 0;
        }
        if (i1 > x1 - x0) {
            i1 = x1 - x0;
        }
        uint32_t *fp = frameBuf + (size_t)y * FW + x0;
        float *zp = depthBuf + (size_t)y * FW + x0;
        float z = g0[2] + py * gy[2], r = g0[3] + py * gy[3], g = g0[4] + py * gy[4], bl = g0[5] + py * gy[5],
              u = g0[6] + py * gy[6], t = g0[7] + py * gy[7];
        for (int i = i0; i <= i1; i++) {
            float zz = z + i * gx[2];
            if (zz <= zp[i]) {
                continue;
            }
            float m = 1;
            if (tex) {
                int tu = (int)((u + i * gx[6] + 1) * (TEX_W / 2)), tv = (int)((t + i * gx[7]) * TEX_H);
                tu = tu < 0 ? 0 : tu >= TEX_W ? TEX_W - 1 : tu;
                tv = tv < 0 ? 0 : tv >= TEX_H ? TEX_H - 1 : tv;
                int q = featherTex[tv][tu];
                if (!q) {
                    continue;
                }
                m = q * (1 / 128.f);
            }
            float R = (r + i * gx[3]) * m, G = (g + i * gx[4]) * m, B2 = (bl + i * gx[5]) * m;
            int ir = (int)(R * 1023), ig = (int)(G * 1023), ib = (int)(B2 * 1023);
            ir = ir < 0 ? 0 : ir > 1023 ? 1023 : ir;
            ig = ig < 0 ? 0 : ig > 1023 ? 1023 : ig;
            ib = ib < 0 ? 0 : ib > 1023 ? 1023 : ib;
            zp[i] = zz;
            fp[i] = (uint32_t)ir << 20 | (uint32_t)ig << 10 | (uint32_t)ib | 0x40000000u;
        }
    }
}

/* ---------- camera / light ---------- */
static float cY, sY, cT, sT, pxScale, originX, originY;
static const float CAMERA_TILT = 0.27f;
static Vec3 lightDir, halfDir;

static Vec3 rotate_yaw(Vec3 p) {
    return v(p.x * cY - p.z * sY, p.y, p.x * sY + p.z * cY);
}

static Vec3 tilt(Vec3 p) {
    return v(p.x, p.y * cT - p.z * sT, p.z * cT + p.y * sT);
}

static Vertex make_vertex(Vec3 p, Vec3 n, Vec3 color, float ao, float gloss, int twoSided) {
    Vec3 q = tilt(rotate_yaw(p)), m = tilt(rotate_yaw(n));
    Vertex e;
    if (twoSided && m.z < 0) {
        m = mul(m, -1);
    }
    float d = dot(m, lightDir);
    float dif = clampf((d + .25f) / 1.25f, 0, 1);
    dif *= dif;
    float hem = .5f + .5f * m.y;
    float rim = 1 - clampf(m.z, 0, 1);
    rim = rim * rim * rim;
    float sp = clampf(dot(m, halfDir), 0, 1);
    sp *= sp;
    sp *= sp;
    sp *= sp;
    sp *= sp;
    if (gloss > .5f) {
        sp *= sp;
    }
    float L = ao * (.24f + .30f * hem) + dif * 1.02f * (.45f + .55f * ao);
    float s = gloss * sp * .55f + rim * .055f * ao;
    e.x = originX + q.x * pxScale;
    e.y = originY - q.y * pxScale;
    e.z = q.z;
    e.r = color.x * L * 1.04f + s;
    e.g = color.y * L + s * .95f;
    e.b = color.z * (L * .93f + .02f) + s * .85f;
    e.u = e.v = 0;
    return e;
}

void model_project(Vec3 m, float yaw, float h, float *sx, float *sy) {
    float c = cosf(yaw), s = sinf(yaw);
    float X = m.x * c - m.z * s, Z = m.x * s + m.z * c;
    *sx = X * h;
    *sy = -(m.y * cosf(CAMERA_TILT) - Z * sinf(CAMERA_TILT)) * h;
}

/* ---------- body shape ---------- */
/* stations: x, center y, height above, height below, half width */
static const float STATIONS[][5] = {{-.40f, .655f, .012f, .012f, .012f}, {-.345f, .635f, .055f, .070f, .060f},
                                    {-.26f, .600f, .092f, .155f, .118f}, {-.15f, .562f, .120f, .212f, .160f},
                                    {-.02f, .538f, .138f, .228f, .186f}, {.10f, .545f, .146f, .215f, .188f},
                                    {.20f, .578f, .138f, .190f, .166f},  {.275f, .615f, .105f, .135f, .115f},
                                    {.322f, .640f, .055f, .070f, .060f}, {.34f, .650f, .010f, .010f, .010f}};
#define NUM_STATIONS 10

static void station(float x, float *o) {
    int i = 0;
    while (i < NUM_STATIONS - 2 && x > STATIONS[i + 1][0]) {
        i++;
    }
    float t = clampf((x - STATIONS[i][0]) / (STATIONS[i + 1][0] - STATIONS[i][0]), 0, 1);
    const float *a = STATIONS[i > 0 ? i - 1 : 0], *b = STATIONS[i], *c = STATIONS[i + 1],
                *d = STATIONS[i + 2 < NUM_STATIONS ? i + 2 : NUM_STATIONS - 1];
    for (int k = 1; k < 5; k++) {
        float t2 = t * t, t3 = t2 * t;
        o[k] = .5f * (2 * b[k] + (c[k] - a[k]) * t + (2 * a[k] - 5 * b[k] + 4 * c[k] - d[k]) * t2 +
                      (3 * b[k] - a[k] - 3 * c[k] + d[k]) * t3);
        if (k > 1 && o[k] < .008f) {
            o[k] = .008f;
        }
    }
}

static Vec3 body_point(float x, float ph) {
    float s[5];
    x = clampf(x, -.40f, .34f);
    station(x, s);
    float c = cosf(ph);
    return v(x, s[1] + (c > 0 ? s[2] : s[3]) * c, s[4] * sinf(ph));
}

static Vec3 body_normal(float x, float ph) {
    Vec3 a = body_point(x + .012f, ph), b = body_point(x - .012f, ph), c = body_point(x, ph + .05f),
         d = body_point(x, ph - .05f);
    Vec3 n = norm(cross(sub(c, d), sub(a, b)));
    Vec3 m = body_point(x, ph);
    float s[5];
    station(clampf(x, -.40f, .34f), s);
    if (dot(n, sub(m, v(x, s[1], 0))) < 0) {
        n = mul(n, -1);
    }
    return n;
}

static float side_z(float x, float y) {
    float s[5];
    station(clampf(x, -.40f, .34f), s);
    float d = y - s[1], h = d > 0 ? s[2] : s[3];
    d /= h;
    d = 1 - d * d;
    return d > 0 ? s[4] * sqrtf(d) : 0;
}

/* ---------- feathers ---------- */
typedef struct {
    Vec3 c[3], n[3];
    float b;
    Vec3 f0, f1;
    float ao;
    int underWing;
} Feather; /* center line, normals, half width, color at root/tip */

#define MAX_BODY_FEATHERS 900
#define MAX_WING_FEATHERS 72
static Feather bodyFeathers[MAX_BODY_FEATHERS];
static int numBodyFeathers; /* body feathers (rigid) */
static Feather wingFolded[MAX_WING_FEATHERS], wingOpen[MAX_WING_FEATHERS];
static int numWingFeathers; /* wing folded / open (right side, z > 0) */
#define BODY_RINGS 26
#define BODY_SEGS 22
static Vec3 bodyMeshPos[BODY_RINGS][BODY_SEGS], bodyMeshNrm[BODY_RINGS][BODY_SEGS], bodyMeshCol[BODY_RINGS];
static int ready;

/* colors */
static Vec3 colRed, colDark, colGold, colCream, colWing, colTail, colSkin, colSkinDark, colLeg, colBeak;

static Vec3 body_color(float x, float ph, float r) {
    float below = smooth(1.5f, 2.6f, fabsf(ph)), rear = smooth(-.05f, -.30f, x);
    Vec3 c = mix(colRed, mix(colRed, colGold, .55f), smooth(.02f, .26f, x) * .8f);
    c = mix(c, colCream, clampf(below * (.35f + .65f * rear), 0, 1) * .75f);
    return mul(c, .80f + .40f * r);
}

static void build_model(void) {
    colRed = srgb(184, 99, 52);
    colDark = srgb(112, 52, 26);
    colGold = srgb(222, 150, 78);
    colCream = srgb(236, 190, 138);
    colWing = srgb(168, 82, 38);
    colTail = srgb(84, 42, 28);
    colSkin = srgb(214, 34, 34);
    colSkinDark = srgb(170, 22, 26);
    colLeg = srgb(236, 176, 62);
    colBeak = srgb(222, 178, 104);
    for (int y = 0; y < TEX_H; y++) {
        for (int x = 0; x < TEX_W; x++) {
            float vv = (y + .5f) / TEX_H, u = ((x + .5f) / TEX_W) * 2 - 1, w;
            if (vv > .52f) {
                float q = (vv - .52f) / .48f;
                w = sqrtf(fmaxf(0, 1 - q * q));
            } else {
                w = lerp(.70f, 1, vv / .52f);
            }
            if (fabsf(u) > w) {
                featherTex[y][x] = 0;
                continue;
            }
            float rim = 1 - fabsf(u) / fmaxf(w, .01f);
            float m = 1;
            float k = fminf(rim, (1 - vv) * 2.2f);
            m *= lerp(.70f, 1, smooth(.0f, .30f, k));            /* dark rim */
            m *= 1 + .10f * sinf((vv * 16 - fabsf(u) * 5) * PI); /* barbs */
            if (fabsf(u) < .075f) {
                m *= 1.28f; /* shaft */
            }
            m *= lerp(.62f, 1.08f, smooth(0, .5f, vv)); /* the root lies in the shade */
            featherTex[y][x] = (uint8_t)clampf(m * 128, 1, 255);
        }
    }
    for (int i = 0; i < BODY_RINGS; i++) {
        float x = -.40f + .74f * (1 - cosf(PI * i / (BODY_RINGS - 1))) / 2;
        bodyMeshCol[i] = mul(body_color(x, 1.2f, .4f), .72f);
        for (int j = 0; j < BODY_SEGS; j++) {
            float ph = 2 * PI * j / BODY_SEGS;
            bodyMeshPos[i][j] = body_point(x, ph);
            bodyMeshNrm[i][j] = body_normal(x, ph);
        }
    }
    /* body feathers, overlapping backwards like roof tiles */
    int id = 0;
    for (int r = 0; r < 21; r++) {
        float x = .330f - r * .0345f;
        float s[5];
        station(x, s);
        int n = (int)(6 + (s[4] + (s[2] + s[3]) * .5f) * 62);
        for (int j = 0; j < n && numBodyFeathers < MAX_BODY_FEATHERS; j++) {
            id++;
            float ph = -PI + 2 * PI * (j + .5f * (r & 1) + .35f * (hash01(id) - .5f)) / n;
            float xx = x + .012f * (hash01(id + 7000) - .5f), L = .105f + .03f * hash01(id + 3000);
            if (x < -.24f) {
                L *= .9f;
            }
            Feather *f = &bodyFeathers[numBodyFeathers++];
            float fluff = smooth(1.7f, 2.7f, fabsf(ph)) * smooth(.05f, -.2f, x);
            for (int k = 0; k < 3; k++) {
                float xk = fmaxf(xx - L * k * .5f, -.398f);
                Vec3 N = body_normal(xk, ph);
                f->n[k] = N;
                f->c[k] = mad(body_point(xk, ph), N, .003f + .009f * k + fluff * .012f * k);
                if (xx - L * k * .5f < -.398f) {
                    f->c[k].x = xx - L * k * .5f;
                }
            }
            f->underWing =
                xx < .13f && xx > -.14f && f->c[1].y > .50f && f->c[1].y < .645f && fabsf(f->c[1].z) > .12f;
            f->b = .030f + .008f * hash01(id + 100);
            f->f1 = body_color(xx - L * .6f, ph, hash01(id + 500));
            f->f0 = mix(mul(f->f1, .55f), colDark, .35f);
            f->ao = lerp(lerp(1, .62f, smooth(1.4f, 3.0f, fabsf(ph))), 1.12f, smooth(.16f, .30f, xx));
        }
    }
    /* wings: every feather knows its folded and its spread position */
    for (int g = 0; g < 6; g++) {
        static const int count[6] = {9, 11, 11, 11, 10, 9};
        for (int i = 0; i < count[g]; i++) {
            float t = i / (float)(count[g] - 1);
            id++;
            Feather a, o;
            float r = hash01(id + 900);
            /* --- folded: side view (x,y) laid onto the body surface --- */
            float wx, wy, zx, zy, L, layerOff, br;
            if (g == 0) {
                wx = lerp(.02f, -.10f, t);
                wy = lerp(.455f, .52f, t);
                zx = -.45f + .03f * t;
                zy = lerp(.575f, .635f, t);
                L = .33f;
                layerOff = .020f;
                br = .024f;
            } /* primaries */
            else if (g == 1) {
                wx = lerp(.10f, -.06f, t);
                wy = lerp(.445f, .655f, t);
                zx = -.36f;
                zy = lerp(.545f, .665f, t);
                L = lerp(.30f, .24f, t);
                layerOff = .032f;
                br = .030f;
            } /* secondaries */
            else if (g == 2) {
                wx = lerp(.165f, .02f, t);
                wy = lerp(.455f, .675f, t);
                zx = -.30f;
                zy = lerp(.54f, .67f, t);
                L = .165f;
                layerOff = .041f;
                br = .029f;
            } else {
                int q = g - 3;
                wx = lerp(.215f + .012f * q, .075f + .045f * q, t);
                wy = lerp(.475f + .02f * q, .690f - .004f * q, t);
                zx = -.25f;
                zy = lerp(.53f, .675f, t);
                L = .105f - .008f * q;
                layerOff = .047f + .005f * q;
                br = .026f;
            }
            Vec3 d = norm(sub(v(zx, zy, 0), v(wx, wy, 0)));
            for (int k = 0; k < 3; k++) {
                float px = wx + d.x * L * k * .5f, py = wy + d.y * L * k * .5f;
                float z = fmaxf(side_z(px, py), lerp(.075f, .035f, clampf((-.25f - px) / .2f, 0, 1))) +
                          layerOff + .004f * k;
                float s[5];
                station(clampf(px, -.38f, .33f), s);
                a.c[k] = v(px, py, z);
                a.n[k] = norm(v(-.15f * k, (py - .56f) * 2.6f + .12f, 1));
            }
            /* --- open: wing along +z, feathers pointing back --- */
            float span, Lo;
            Vec3 w, dd;
            if (g == 0) {
                span = .40f + .24f * (1 - t);
                dd = norm(v(-1, 0, 1.55f * (1 - t) * (1 - t) + .12f));
                w = v(.13f - .07f * (1 - t), 0, span);
                Lo = .30f + .03f * sinf(PI * t);
            } else {
                span = .05f + .36f * (1 - t);
                dd = norm(v(-1, 0, .10f));
                w = v(.14f + .02f * sinf(PI * t), 0, span);
                Lo = .27f;
            }
            float hh = 0;
            if (g >= 2) {
                int q = g - 2;
                span = .03f + .58f * (1 - t);
                w = v(.135f - .075f * smooth(.40f, .64f, span) + .022f * q, 0, span);
                dd = norm(v(-1, 0, .10f + .7f * smooth(.38f, .64f, span)));
                Lo = .17f - .032f * q;
                hh = .008f * (q + 1);
            }
            for (int k = 0; k < 3; k++) {
                float q = k * .5f;
                Vec3 c = mad(w, dd, Lo * q);
                c.y = hh + .05f * sinf(PI * clampf(c.z / .7f, 0, 1)) - .10f * (.17f - c.x) * (.17f - c.x) * 3;
                o.c[k] = add(c, v(.0f, .665f, .115f));
                o.n[k] = norm(v(-.18f + .5f * q, 1, .25f * (c.z - .3f)));
            }
            Vec3 f = g == 0   ? mix(colTail, colWing, .25f)
                     : g == 1 ? mix(colWing, colTail, .25f)
                              : mix(colWing, colRed, .25f * (g - 1));
            f = mul(f, .80f + .42f * r);
            a.f1 = o.f1 = f;
            a.f0 = o.f0 = mix(mul(f, .6f), colDark, .4f);
            a.b = br;
            o.b = g == 0 ? .030f : g == 1 ? .034f : .036f;
            a.ao = o.ao = 1;
            wingFolded[numWingFeathers] = a;
            wingOpen[numWingFeathers] = o;
            numWingFeathers++;
        }
    }
    lightDir = norm(v(-.38f, .72f, .62f));
    halfDir = norm(add(lightDir, v(0, 0, 1)));
    ready = 1;
}

static void draw_feather(const Vec3 *c, const Vec3 *n, float b, Vec3 f0, Vec3 f1, float ao, float gloss,
                         int twoSided) {
    Vertex e[3][2];
    Vec3 d0 = norm(sub(c[2], c[0]));
    for (int k = 0; k < 3; k++) {
        Vec3 s = norm(cross(n[k], d0));
        Vec3 fa = k == 0 ? f0 : k == 1 ? mix(f0, f1, .75f) : f1;
        float bb = b * (k == 0 ? .8f : 1);
        for (int j = 0; j < 2; j++) {
            float q = j ? 1.f : -1.f;
            e[k][j] =
                make_vertex(mad(c[k], s, q * bb), norm(mad(n[k], s, q * .38f)), fa, ao, gloss, twoSided);
            e[k][j].u = q;
            e[k][j].v = k * .5f;
        }
    }
    for (int k = 0; k < 2; k++) {
        triangle(&e[k][0], &e[k][1], &e[k + 1][0], 1);
        triangle(&e[k + 1][0], &e[k][1], &e[k + 1][1], 1);
    }
}

/* ---------- tubes / shapes made of rings ---------- */
typedef struct {
    Vec3 p;
    float rs, rh;
    Vec3 f;
    float ao;
} Ring; /* rs: sideways radius, rh: vertical radius */

static void draw_tube(const Ring *r, int n, Vec3 sideAxis, int seg, float gloss) {
    static Vertex e[2][33];
    int c = 0;
    for (int i = 0; i < n; i++) {
        Vec3 t = norm(sub(r[i < n - 1 ? i + 1 : i].p, r[i > 0 ? i - 1 : i].p));
        Vec3 s = norm(mad(sideAxis, t, -dot(sideAxis, t))), u = cross(s, t);
        float dr = 0;
        if (n > 1) {
            int a = i > 0 ? i - 1 : i, b = i < n - 1 ? i + 1 : i;
            Vec3 q = sub(r[b].p, r[a].p);
            float l = sqrtf(dot(q, q));
            if (l > 1e-6f) {
                dr = ((r[b].rs + r[b].rh) - (r[a].rs + r[a].rh)) * .5f / l;
            }
        }
        dr = clampf(dr, -2.5f, 2.5f);
        for (int j = 0; j <= seg; j++) {
            float a = 2 * PI * j / seg, ca = cosf(a), sa = sinf(a);
            Vec3 p = add(r[i].p, add(mul(s, ca * r[i].rs), mul(u, sa * r[i].rh)));
            Vec3 nn = norm(
                add(add(mul(s, ca * r[i].rh), mul(u, sa * r[i].rs)), mul(t, -dr * fmaxf(r[i].rs, r[i].rh))));
            e[c][j] = make_vertex(p, nn, r[i].f, r[i].ao, gloss, 0);
        }
        if (i) {
            for (int j = 0; j < seg; j++) {
                triangle(&e[0][j], &e[0][j + 1], &e[1][j], 0);
                triangle(&e[1][j], &e[0][j + 1], &e[1][j + 1], 0);
            }
        }
        c = 1;
        if (i) {
            memcpy(e[0], e[1], sizeof e[0]);
        }
        if (i == 0) {
            c = 1;
        }
    }
}

static void draw_ellipsoid(Vec3 m, Vec3 ax, Vec3 ay, Vec3 az, Vec3 f, float gloss,
                           float ao) { /* ellipsoid with half axes ax, ay, az */

    enum { A = 6, B = 10 };

    Vertex e[A + 1][B + 1];
    for (int i = 0; i <= A; i++) {
        for (int j = 0; j <= B; j++) {
            float t = PI * i / A, p = 2 * PI * j / B, x = sinf(t) * cosf(p), y = cosf(t),
                  z = sinf(t) * sinf(p);
            Vec3 q = add(mul(ax, x), add(mul(ay, y), mul(az, z)));
            Vec3 n =
                norm(add(mul(ax, x / dot(ax, ax)), add(mul(ay, y / dot(ay, ay)), mul(az, z / dot(az, az)))));
            e[i][j] = make_vertex(add(m, q), n, f, ao, gloss, 0);
        }
    }
    for (int i = 0; i < A; i++) {
        for (int j = 0; j < B; j++) {
            triangle(&e[i][j], &e[i][j + 1], &e[i + 1][j], 0);
            triangle(&e[i + 1][j], &e[i][j + 1], &e[i + 1][j + 1], 0);
        }
    }
}

/* ---------- body coordinates ---------- */
static float cP, sP, cR, sR, bodyLift;
static const float DY = .47f;

static Vec3 body_dir(Vec3 a) {
    float y = a.y * cR - a.z * sR, z = a.y * sR + a.z * cR;
    return v(a.x * cP - y * sP, a.x * sP + y * cP, z);
}

static Vec3 body_pos(Vec3 a) {
    a.y -= DY;
    a = body_dir(a);
    a.y += DY + bodyLift;
    return a;
}

static float hP, hY, hR;
static Vec3 hM;

static Vec3 head_dir(Vec3 a) { /* head: roll, pitch, yaw */
    float c = cosf(hR), s = sinf(hR);
    a = v(a.x, a.y * c - a.z * s, a.y * s + a.z * c);
    c = cosf(hP);
    s = sinf(hP);
    a = v(a.x * c - a.y * s, a.x * s + a.y * c, a.z);
    c = cosf(hY);
    s = sinf(hY);
    return v(a.x * c - a.z * s, a.y, a.x * s + a.z * c);
}

static Vec3 head_pos(float x, float y, float z) {
    return add(hM, head_dir(v(x, y, z)));
}

static void draw_leg(const Pose *p, int i) {
    float s = i ? 1.f : -1.f;
    Vec3 h = body_pos(v(.015f, .45f, s * .088f)), f = p->foot[i];
    f.y += .018f;
    const float a = .255f, b = .225f;
    Vec3 d = sub(f, h);
    float l = sqrtf(dot(d, d));
    if (l > a + b - .004f) {
        d = mul(d, (a + b - .004f) / l);
        f = add(h, d);
        l = a + b - .004f;
    }
    if (l < .06f) {
        l = .06f;
    }
    float x = (a * a - b * b + l * l) / (2 * l), q = sqrtf(fmaxf(0, a * a - x * x));
    Vec3 dn = norm(d), backDir = norm(mad(v(-1, .0f, 0), dn, dot(v(1, 0, 0), dn)));
    Vec3 k = mad(mad(h, dn, x), backDir, q); /* the heel points backwards */
    Vec3 sz = v(0, 0, 1);
    Vec3 cs = mul(mix(colRed, colCream, .25f), .85f);
    Ring r[6];
    static const float radius[6] = {.092f, .098f, .080f, .052f, .030f, .015f};
    for (int j = 0; j < 6; j++) {
        float t = j / 5.f;
        r[j].p = mix(mad(h, dn, -.02f), k, t * .96f);
        r[j].rs = radius[j] * .72f;
        r[j].rh = radius[j];
        r[j].f = mul(cs, 1 - .15f * t);
        r[j].ao = .72f;
    }
    draw_tube(r, 6, sz, 9, 0);
    Vec3 td = norm(sub(k, h)), tq = norm(cross(sz, td));
    for (int g = 0; g < 4; g++) {
        for (int j = 0; j < 8; j++) {
            float t = .05f + .19f * g, an = 2 * PI * (j + .5f * (g & 1)) / 8;
            Vec3 c[3], n[3];
            for (int m = 0; m < 3; m++) {
                float tt = t + .17f * m;
                float R = lerp(.10f, .02f, clampf(tt / .98f, 0, 1)) * (tt < .3f ? .95f : 1);
                Vec3 rr = add(mul(sz, cosf(an) * .74f), mul(tq, sinf(an)));
                n[m] = norm(rr);
                c[m] = mad(mix(h, k, tt), rr, R + .004f + .004f * m);
            }
            float z = hash01(g * 8 + j + i * 50);
            draw_feather(c, n, .030f - .004f * g, mul(cs, .55f), mul(cs, .85f + .35f * z), .8f, 0, 0);
        }
    }
    /* shank with rings of scales */
    Ring u[7];
    for (int j = 0; j < 7; j++) {
        float t = j / 6.f;
        u[j].p = mix(k, f, t);
        u[j].rs = u[j].rh = lerp(.0185f, .0165f, sinf(PI * t));
        u[j].f = mul(colLeg, j & 1 ? .80f : 1.f);
        u[j].ao = .92f;
    }
    draw_tube(u, 7, sz, 7, .35f);
    draw_ellipsoid(k, v(.020f, 0, 0), v(0, .021f, 0), v(0, 0, .020f), colLeg, .3f, .85f);
    for (int j = 0; j < 4; j++) {
        static const float w[4] = {-.50f, 0, .50f, PI}, L[4] = {.105f, .125f, .105f, .055f};
        Vec3 dr = v(cosf(w[j]), 0, sinf(w[j]));
        float hg = p->toeCurl[i];
        Ring z[4];
        for (int m = 0; m < 4; m++) {
            float t = m / 3.f;
            float e = L[j] * t;
            Vec3 q = mad(f, dr, e * (1 - .45f * hg));
            q.y -= e * .75f * hg * (j == 3 ? -.3f : 1) - (m == 1 ? .006f : 0) + (m == 3 ? .008f : 0) + .003f;
            z[m].p = q;
            z[m].rs = z[m].rh = lerp(.0145f, .0045f, t * t);
            z[m].f = m == 3 ? mul(colLeg, .45f) : mul(colLeg, .95f);
            z[m].ao = .95f;
        }
        draw_tube(z, 4, cross(v(0, 1, 0), dr), 6, .3f);
    }
}

static void draw_head(const Pose *p) {
    Vec3 X = head_dir(v(1, 0, 0)), Y = head_dir(v(0, 1, 0)), Z = head_dir(v(0, 0, 1));
    /* skull */
    Ring r[7];
    static const float kx[7] = {-.066f, -.056f, -.030f, 0, .028f, .048f, .056f},
                       kr[7] = {.012f, .034f, .052f, .056f, .045f, .027f, .012f},
                       ky[7] = {-.012f, -.010f, -.002f, 0, -.004f, -.010f, -.012f};
    for (int i = 0; i < 7; i++) {
        r[i].p = head_pos(kx[i], ky[i], 0);
        r[i].rs = kr[i] * .80f;
        r[i].rh = kr[i];
        r[i].f = mix(mul(colGold, .95f), colSkin, smooth(-.012f, .02f, kx[i]) * .75f);
        r[i].ao = 1;
    }
    draw_tube(r, 7, Z, 12, .05f);
    for (int s = -1; s <= 1; s += 2) {
        draw_ellipsoid(head_pos(.010f, -.004f, s * .026f), mul(X, .036f), mul(Y, .033f), mul(Z, .021f),
                       colSkin, .25f, 1); /* bare skin of the face */
        draw_ellipsoid(head_pos(-.018f, -.030f, s * .036f), mul(X, .013f), mul(Y, .019f), mul(Z, .008f),
                       mix(colSkin, srgb(240, 200, 180), .45f), .2f, 1); /* earlobe */
        float open = 1 - clampf(p->blink, 0, 1);
        if (open > .35f) {
            draw_ellipsoid(head_pos(.013f, .006f, s * .0385f), mul(X, .0175f), mul(Y, .0175f * open),
                           mul(Z, .0115f), srgb(232, 140, 30), .3f, 1);
            draw_ellipsoid(head_pos(.0145f, .006f, s * .0455f), mul(X, .0110f), mul(Y, .0110f * open),
                           mul(Z, .0068f), srgb(14, 10, 10), .9f, 1);
            draw_ellipsoid(head_pos(.0185f, .0115f, s * .0510f), mul(X, .0036f), mul(Y, .0036f),
                           mul(Z, .0022f), v(1.6f, 1.6f, 1.6f), 0, 1);
        } else {
            draw_ellipsoid(head_pos(.013f, .005f, s * .041f), mul(X, .0185f), mul(Y, .0165f), mul(Z, .0105f),
                           srgb(226, 150, 120), .1f, 1);
        }
        /* wattles */
        Ring w[6];
        static const float wattleR[6] = {.006f, .014f, .020f, .023f, .018f, .005f};
        for (int i = 0; i < 6; i++) {
            float t = i / 5.f;
            Vec3 q = head_pos(.036f - .006f * t, -.034f, s * (.013f + .007f * t));
            q = add(q, mul(add(mul(Y, -.45f), v(0, -.55f, 0)), .080f * t));
            w[i].p = q;
            w[i].rs = .0085f + .002f * sinf(PI * t);
            w[i].rh = wattleR[i];
            w[i].f = mix(colSkin, colSkinDark, .35f * t);
            w[i].ao = 1;
        }
        draw_tube(w, 6, Z, 9, .35f);
    }
    /* beak */
    Ring o[5], bottom[4];
    static const float bx[5] = {.044f, .062f, .082f, .099f, .112f},
                       by[5] = {-.004f, -.004f, -.009f, -.018f, -.030f},
                       br[5] = {.023f, .0195f, .0145f, .0085f, .002f};
    for (int i = 0; i < 5; i++) {
        o[i].p = head_pos(bx[i], by[i], 0);
        o[i].rs = br[i] * .86f;
        o[i].rh = br[i];
        o[i].f = mul(colBeak, 1.05f - .06f * i);
        o[i].ao = 1;
    }
    draw_tube(o, 5, Z, 9, .55f);
    float au = p->beakOpen;
    for (int i = 0; i < 4; i++) {
        float t = i / 3.f;
        bottom[i].p = head_pos(lerp(.042f, .092f, t), -.022f - .004f * t - au * .034f * t, 0);
        bottom[i].rs = lerp(.015f, .003f, t);
        bottom[i].rh = lerp(.010f, .003f, t);
        bottom[i].f = mul(colBeak, .72f);
        bottom[i].ao = .8f;
    }
    draw_tube(bottom, 4, Z, 7, .3f);

    /* comb: serrated plate with some thickness */
    enum { K = 21 };

    Vertex l[2][K][3];
    for (int i = 0; i < K; i++) {
        float t = i / (float)(K - 1);
        float x = lerp(.052f, -.066f, t);
        float height = .030f + .042f * sinf(PI * powf(t, .80f));
        float z = fabsf(sinf(PI * t * 5));
        height *= .50f + .50f * powf(z, .65f);
        if (i == 0 || i == K - 1) {
            height = .004f;
        }
        float foot = .050f * sqrtf(fmaxf(0, 1 - (x + .002f) * (x + .002f) / (.070f * .070f))) - .012f;
        float lean = .10f * (t);
        for (int s = 0; s < 2; s++) {
            float q = s ? 1.f : -1.f;
            Vec3 a = head_pos(x, foot, q * .0125f),
                 b = head_pos(x - .004f, foot + height * .55f, q * .0090f + height * lean * .5f),
                 c = head_pos(x - .010f * t - .004f, foot + height, height * lean);
            l[s][i][0] = make_vertex(a, norm(add(mul(Z, q), mul(Y, -.2f))), colSkinDark, .85f, .2f, 0);
            l[s][i][1] = make_vertex(b, norm(add(mul(Z, q), mul(Y, .25f))), colSkin, 1, .35f, 0);
            l[s][i][2] = make_vertex(c, norm(add(mul(Z, q * .6f), Y)), mix(colSkin, srgb(255, 90, 80), .35f),
                                     1, .35f, 0);
        }
    }
    for (int s = 0; s < 2; s++) {
        for (int i = 0; i < K - 1; i++) {
            for (int j = 0; j < 2; j++) {
                triangle(&l[s][i][j], &l[s][i + 1][j], &l[s][i][j + 1], 0);
                triangle(&l[s][i][j + 1], &l[s][i + 1][j], &l[s][i + 1][j + 1], 0);
            }
        }
    }
}

static void draw_neck(const Pose *p) {
    Vec3 A = body_pos(v(.185f, .630f, 0)), D = head_pos(-.022f, -.022f, 0);
    Vec3 dA = body_dir(v(.12f, .115f, 0)), dD = head_dir(v(-.045f, -.115f, 0));
    (void)p;
    float dist = sqrtf(dot(sub(D, A), sub(D, A)));
    float k = clampf(dist / .27f, .7f, 1.5f);
    Vec3 B = mad(A, dA, k * .85f), C = mad(D, dD, k * .85f);

    enum { N = 13 };

    Vec3 P[N + 6], T[N + 6];
    float R[N + 6];
    Ring r[N];
    float thin = 1 / powf(fmaxf(k, 1), .45f);
    for (int i = 0; i < N + 6; i++) {
        float t = i / (float)(N - 1);
        float q = 1 - t; /* t = 0 at the body, 1 at the head */
        if (t <= 1) {
            P[i] = add(add(mul(A, q * q * q), mul(B, 3 * q * q * t)),
                       add(mul(C, 3 * q * t * t), mul(D, t * t * t)));
        }
    }
    for (int i = 0; i < N; i++) {
        float t = i / (float)(N - 1);
        T[i] = norm(sub(P[i < N - 1 ? i + 1 : i], P[i > 0 ? i - 1 : i]));
        R[i] = lerp(.150f, .047f, powf(t, .62f)) * (t > .85f ? 1 : thin);
        r[i].p = P[i];
        r[i].rs = R[i] * .90f;
        r[i].rh = R[i];
        r[i].f = mul(mix(colRed, colGold, .4f + .6f * t), .62f);
        r[i].ao = .9f;
    }
    Vec3 sideRef = norm(add(body_dir(v(0, 0, 1)), head_dir(v(0, 0, 1))));
    draw_tube(r, N, sideRef, 12, 0);
    /* hackle: long, narrow golden feathers from the head towards the shoulders */
    int id = 0;
    for (int g = 0; g < 13; g++) {
        float t = .985f - .075f * g;
        int n = 11 + g / 2;
        if (t < .03f) {
            t = .03f;
        }
        for (int j = 0; j < n; j++) {
            id++;
            float an = 2 * PI * (j + .5f * (g & 1) + .3f * (hash01(id + 40) - .5f)) / n;
            Vec3 c[3], nn[3];
            float L = .27f + .13f * hash01(id + 80);
            for (int m = 0; m < 3; m++) {
                float tt = t - L * m * .5f;
                Vec3 pp, tn;
                float rr;
                if (tt >= 0) {
                    float q = tt * (N - 1);
                    int a = (int)q;
                    if (a > N - 2) {
                        a = N - 2;
                    }
                    q -= a;
                    pp = mix(P[a], P[a + 1], q);
                    tn = norm(mix(T[a], T[a + 1], q));
                    rr = lerp(R[a], R[a + 1], q);
                } else {
                    tn = T[0];
                    pp = mad(P[0], tn, tt * .24f);
                    rr = R[0] * (1 + tt * -.35f);
                }
                Vec3 s = norm(mad(sideRef, tn, -dot(sideRef, tn))), u = cross(s, tn);
                Vec3 rd = add(mul(s, cosf(an) * .92f), mul(u, sinf(an)));
                nn[m] = norm(rd);
                c[m] = mad(pp, rd, rr + .004f + .0065f * m);
            }
            float z = hash01(id + 300);
            Vec3 f = mul(mix(mix(colRed, colGold, .35f), colGold, clampf(t * 1.3f, 0, 1)), .78f + .42f * z);
            draw_feather(c, nn, .0165f + .007f * (1 - t), mix(mul(f, .6f), colDark, .25f), f, 1, .10f, 0);
        }
    }
}

static void draw_tail(const Pose *p) {
    float up = .80f + p->tailLift, fa = p->tailFan;
    Vec3 w = v(-.305f, .625f, 0);
    int id = 0;
    for (int layerOff = 0; layerOff < 3; layerOff++) {
        int n = layerOff == 0 ? 7 : layerOff == 1 ? 6 : 6;
        for (int k = 0; k < n; k++) {
            for (int s = -1; s <= 1; s += 2) {
                id++;
                float t = k / (float)(n - 1);
                float el = up - .10f * layerOff - (.55f - .25f * fa) * t;
                float sideways = (.0f + (.36f + .90f * fa) * t) * s;
                float L = (layerOff == 0   ? .345f - .05f * t
                           : layerOff == 1 ? .235f - .03f * t
                                           : .165f) *
                          (1 - .10f * fa * 0);
                Vec3 d = norm(v(-cosf(el), sinf(el), sideways));
                Vec3 n0 =
                    norm(v(.25f + .5f * fa, .45f + .8f * fa, s * (1.25f - fa * .9f) * (.45f + .55f * t)));
                n0 = norm(mad(n0, d, -dot(n0, d)));
                Vec3 st = add(w, v(.02f * layerOff + .03f, -.045f * t + .012f * layerOff,
                                   s * (.003f + .058f * t + .012f * layerOff * (.3f + t))));
                Vec3 c[3], nn[3];
                for (int m = 0; m < 3; m++) {
                    float q = m * .5f;
                    Vec3 a = mad(st, d, L * q);
                    a.x -= .045f * q * q * (1 - fa);
                    a.y -= .02f * q * q * t;
                    a = mad(a, n0, .003f * layerOff);
                    c[m] = body_pos(a);
                    nn[m] = body_dir(n0);
                }
                Vec3 f = layerOff == 0   ? colTail
                         : layerOff == 1 ? mix(colTail, colRed, .45f)
                                         : mix(colRed, colDark, .15f);
                f = mul(f, .8f + .45f * hash01(id + 600));
                draw_feather(c, nn, layerOff == 0 ? .040f : .036f, mul(f, .6f), f, 1, .16f, 1);
            }
        }
    }
}

static void draw_wings(const Pose *p) {
    float o = clampf(p->wingSpread, 0, 1);
    o = o * o * (3 - 2 * o);
    for (int s = -1; s <= 1; s += 2) {
        for (int i = 0; i < numWingFeathers; i++) {
            Vec3 c[3], n[3];
            const Feather *a = &wingFolded[i], *b = &wingOpen[i];
            for (int k = 0; k < 3; k++) {
                Vec3 C = mix(a->c[k], b->c[k], o), N = norm(mix(a->n[k], b->n[k], o));
                if (o > .001f) {
                    Vec3 S = v(.12f, .665f, .115f);
                    Vec3 d = sub(C, S);
                    float w = p->wingFlap * o * (.75f + .55f * clampf(d.z / .6f, 0, 1)), cw = cosf(w),
                          sw = sinf(w);
                    float dy = d.y * cw + d.z * sw, dz = -d.y * sw + d.z * cw;
                    C = add(S, v(d.x, dy, dz));
                    N = v(N.x, N.y * cw + N.z * sw, -N.y * sw + N.z * cw);
                }
                C.z *= s;
                N.z *= s;
                c[k] = body_pos(C);
                n[k] = body_dir(N);
            }
            draw_feather(c, n, lerp(a->b, b->b, o), a->f0, a->f1, 1, .10f, 1);
        }
    }
}

/* ---------- complete image ---------- */
void model_draw(Image *b, const Pose *p, float h, float shadow, float brightness) {
    if (!ready) {
        build_model();
    }
    int W = (int)(h * 2.0f) + 8, H = (int)(h * 2.0f) + 8;
    if (W * H * 4 > b->cap) {
        free(b->px);
        b->cap = W * H * 4 + 4096;
        b->px = malloc((size_t)b->cap);
    }
    b->w = W;
    b->h = H;
    b->fx = W / 2;
    b->fy = (int)(h * 1.62f) + 4;
    int SS = h < 190 ? 3 : h < 420 ? 2 : 1;
    FW = W * SS;
    FH = H * SS;
    if (FW * FH > fbCap) {
        free(frameBuf);
        free(depthBuf);
        fbCap = FW * FH;
        frameBuf = malloc((size_t)fbCap * 4);
        depthBuf = malloc((size_t)fbCap * 4);
    }
    static int aw, ah; /* only clear the area used by the previous frame */
    if (aw != FW || ah != FH) {
        aw = FW;
        ah = FH;
        bx0 = by0 = 0;
        bx1 = FW - 1;
        by1 = FH - 1;
    }
    if (bx1 >= bx0) {
        for (int y = by0; y <= by1; y++) {
            size_t o = (size_t)y * FW;
            memset(frameBuf + o + bx0, 0, (size_t)(bx1 - bx0 + 1) * 4);
            for (int x = bx0; x <= bx1; x++) {
                depthBuf[o + x] = -1e9f;
            }
        }
    }
    bx0 = FW;
    by0 = FH;
    bx1 = by1 = -1;
    cY = cosf(p->yaw);
    sY = sinf(p->yaw);
    cT = cosf(CAMERA_TILT);
    sT = sinf(CAMERA_TILT);
    pxScale = h * SS;
    originX = (b->fx + .0f) * SS;
    originY = b->fy * SS;
    cP = cosf(p->pitch);
    sP = sinf(p->pitch);
    cR = cosf(p->roll);
    sR = sinf(p->roll);
    bodyLift = p->lift;
    hM = p->head;
    hP = p->headPitch;
    hY = p->headYaw;
    hR = p->headRoll;

    static Vertex ke[BODY_RINGS][BODY_SEGS + 1];
    for (int i = 0; i < BODY_RINGS; i++) {
        for (int j = 0; j < BODY_SEGS; j++) {
            ke[i][j] = make_vertex(body_pos(bodyMeshPos[i][j]), body_dir(bodyMeshNrm[i][j]), bodyMeshCol[i],
                                   .75f, 0, 0);
        }
        ke[i][BODY_SEGS] = ke[i][0];
    }
    draw_wings(p);
    draw_head(p);
    draw_neck(p);
    for (int i = 0; i < BODY_RINGS - 1; i++) {
        for (int j = 0; j < BODY_SEGS; j++) {
            triangle(&ke[i][j], &ke[i][j + 1], &ke[i + 1][j], 0);
            triangle(&ke[i + 1][j], &ke[i][j + 1], &ke[i + 1][j + 1], 0);
        }
    }
    for (int i = 0; i < numBodyFeathers; i++) {
        Vec3 c[3], n[3];
        n[1] = body_dir(bodyFeathers[i].n[1]);
        Vec3 m = tilt(rotate_yaw(n[1]));
        if (m.z < -.22f) {
            continue;
        }
        if (p->wingSpread < .05f && bodyFeathers[i].underWing) {
            continue;
        }
        for (int k = 0; k < 3; k++) {
            c[k] = body_pos(bodyFeathers[i].c[k]);
            n[k] = k == 1 ? n[1] : body_dir(bodyFeathers[i].n[k]);
        }
        draw_feather(c, n, bodyFeathers[i].b, bodyFeathers[i].f0, bodyFeathers[i].f1, bodyFeathers[i].ao,
                     .05f, 0);
    }
    draw_tail(p);
    draw_leg(p, 0);
    draw_leg(p, 1);

    /* downsample + soft outline + ground shadow */
    static float sqrtLut[1025];
    if (!sqrtLut[1024]) {
        for (int i = 0; i <= 1024; i++) {
            sqrtLut[i] = sqrtf(i / 1023.f) * 255.f;
        }
    }
    static uint8_t *alphaBuf;
    static int alphaCap;
    if (W * H > alphaCap) {
        free(alphaBuf);
        alphaCap = W * H;
        alphaBuf = malloc((size_t)alphaCap);
    }
    memset(alphaBuf, 0, (size_t)W * H);
    memset(b->px, 0, (size_t)W * H * 4);
    int X0 = bx0 / SS, X1 = bx1 / SS, Y0 = by0 / SS, Y1 = by1 / SS;
    float ns = 1.f / (SS * SS);
    if (bx1 >= 0) {
        for (int y = Y0; y <= Y1; y++) {
            for (int x = X0; x <= X1; x++) {
                unsigned R = 0, G = 0, B = 0, n = 0;
                for (int j = 0; j < SS; j++) {
                    const uint32_t *f = frameBuf + (size_t)(y * SS + j) * FW + x * SS;
                    for (int i = 0; i < SS; i++) {
                        uint32_t c = f[i];
                        if (c) {
                            R += c >> 20 & 1023;
                            G += c >> 10 & 1023;
                            B += c & 1023;
                            n++;
                        }
                    }
                }
                if (!n) {
                    continue;
                }
                float a = n * ns;
                uint8_t *q = b->px + ((size_t)y * W + x) * 4;
                q[0] = (uint8_t)(sqrtLut[B / n] * a + .5f);
                q[1] = (uint8_t)(sqrtLut[G / n] * a + .5f);
                q[2] = (uint8_t)(sqrtLut[R / n] * a + .5f);
                q[3] = (uint8_t)(a * 255 + .5f);
                alphaBuf[(size_t)y * W + x] = q[3];
            }
        }
    }
    /* outline: lighter on dark, darker on light backgrounds - easy to see, yet subtle */
    int radius = h < 100 ? 1 : h < 240 ? 2 : 3;
    float sr = lerp(255, 60, smooth(.35f, .65f, brightness)),
          sg = lerp(236, 34, smooth(.35f, .65f, brightness)),
          sb = lerp(205, 20, smooth(.35f, .65f, brightness));
    float sa = lerp(.50f, .34f, smooth(.35f, .65f, brightness));
    int xa = X0 - radius, xe = X1 + radius, ya = Y0 - radius, ye = Y1 + radius;
    if (xa < 0) {
        xa = 0;
    }
    if (ya < 0) {
        ya = 0;
    }
    if (xe >= W) {
        xe = W - 1;
    }
    if (ye >= H) {
        ye = H - 1;
    }
    if (bx1 >= 0) {
        for (int y = ya; y <= ye; y++) {
            for (int x = xa; x <= xe; x++) {
                uint8_t *q = b->px + ((size_t)y * W + x) * 4;
                if (q[3] == 255) {
                    continue;
                }
                float m = 0;
                for (int j = -radius; j <= radius; j++) {
                    for (int i = -radius; i <= radius; i++) {
                        int xx = x + i, yy = y + j;
                        if (xx < 0 || yy < 0 || xx >= W || yy >= H) {
                            continue;
                        }
                        int A = alphaBuf[(size_t)yy * W + xx];
                        if (!A) {
                            continue;
                        }
                        float d = sqrtf((float)(i * i + j * j));
                        float w = A * (1 - d / (radius + 1.f));
                        if (w > m) {
                            m = w;
                        }
                    }
                }
                if (m <= 0) {
                    continue;
                }
                float a = m / 255 * sa * (1 - q[3] / 255.f);
                q[0] = (uint8_t)fminf(255, q[0] + sb * a);
                q[1] = (uint8_t)fminf(255, q[1] + sg * a);
                q[2] = (uint8_t)fminf(255, q[2] + sr * a);
                q[3] = (uint8_t)fminf(255, q[3] + 255 * a);
            }
        }
    }
    if (shadow > .01f) {
        float rx = h * .30f * (.75f + .25f * fabsf(cY)), ry = h * .060f;
        float cx = b->fx - .02f * h * cY, cy = b->fy + .002f * h;
        for (int y = (int)(cy - ry); y <= (int)(cy + ry) + 1 && y < H; y++) {
            for (int x = (int)(cx - rx); x <= (int)(cx + rx) + 1; x++) {
                if (x < 0 || x >= W || y < 0) {
                    continue;
                }
                float dx = (x + .5f - cx) / rx, dy = (y + .5f - cy) / ry, d = 1 - dx * dx - dy * dy;
                if (d <= 0) {
                    continue;
                }
                uint8_t *q = b->px + ((size_t)y * W + x) * 4;
                float a = d * .34f * shadow * (1 - q[3] / 255.f);
                q[3] = (uint8_t)fminf(255, q[3] + 255 * a);
            }
        }
    }
}
