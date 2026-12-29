/* Behavior of the chicken: run, lead, wait, peck, glide, say goodbye */
#include "chicken.h"
#define PI 3.14159265f

static float clampf(float x, float a, float b) {
    return x < a ? a : x > b ? b : x;
}

static float lerp(float a, float b, float t) {
    return a + (b - a) * t;
}

static float smooth(float a, float b, float x) {
    x = clampf((x - a) / (b - a), 0, 1);
    return x * x * (3 - 2 * x);
}

static float rand01(Chicken *h) {
    h->rnd ^= h->rnd << 13;
    h->rnd ^= h->rnd >> 17;
    h->rnd ^= h->rnd << 5;
    return (h->rnd & 0xffffff) / 16777216.f;
}

static float wrap_angle(float a) {
    while (a > PI) {
        a -= 2 * PI;
    }
    while (a < -PI) {
        a += 2 * PI;
    }
    return a;
}

static float approach(float a, float b, float dt, float tau) {
    return a + (b - a) * (1 - expf(-dt / tau));
}

static void set_state(Chicken *h, int z) {
    if (h->state != z) {
        h->state = z;
        h->stateT = 0;
    }
}

#define SIDE_YAW .30f /* turned slightly towards the viewer */
/* top speed: about 10 body heights per second, roughly like a real running chicken */
#define TOP_SPEED 10.5f
#define GLIDE_DROP 3.6f /* glide when the drop is at least this many chicken heights */

void chicken_init(Chicken *h, const Input *e, uint32_t seed) {
    memset(h, 0, sizeof *h);
    h->rnd = seed | 1;
    h->size = h->sizeTarget = 1;
    h->init = 1;
    h->brightness = .7f;
    int left = e->mx - e->left < e->right - e->mx;
    float H = e->baseSize;
    h->x = left ? e->left - H * .7f : e->right + H * .7f;
    h->y = clampf(e->my + H * .2f, e->top + H * 1.1f, e->bottom - H * .1f);
    h->groundY = h->y;
    h->yaw = h->yawTarget = left ? SIDE_YAW : PI - SIDE_YAW;
    h->pmx = e->mx;
    h->pmy = e->my;
    h->side = 1;
    h->hopT = 1;
    h->hopD = .2f;
    h->p.head = (Vec3){.29f, .875f, 0};
    h->blinkT = 2;
    h->rx = 1;
    h->lastMoveT = -10;
    h->shakeT = -10;
    set_state(h, ST_COMING);
}

void chicken_leave(Chicken *h) {
    if (!h->leaving) {
        h->leaving = 1;
        h->state = ST_LEAVING;
        h->stateT = 0;
    }
}

static void peck_offset(const Chicken *h, float yaw, float H, float *ox, float *oy) {
    Vec3 m = {.445f, .02f, 0};
    (void)h;
    model_project(m, yaw, H, ox, oy);
}

void chicken_step(Chicken *h, const Input *e) {
    float dt = clampf(e->dt, .001f, .05f), s = e->scale;
    h->t += dt;
    h->stateT += dt;
    /* ---- mouse movement ---- */
    float dmx = e->mx - h->pmx, dmy = e->my - h->pmy;
    h->pmx = e->mx;
    h->pmy = e->my;
    h->mvx = approach(h->mvx, dmx / dt, dt, .07f);
    h->mvy = approach(h->mvy, dmy / dt, dt, .07f);
    float mouseSpeed = hypotf(h->mvx, h->mvy);
    if (hypotf(dmx, dmy) > 0 && mouseSpeed > 18 * s) {
        h->lastMoveT = h->t;
    }
    int moving = h->t - h->lastMoveT < .20f;
    if (mouseSpeed > 40 * s) {
        float a = 1 - expf(-dt / .12f);
        h->rx += (h->mvx / mouseSpeed - h->rx) * a;
        h->ry += (h->mvy / mouseSpeed - h->ry) * a;
        float l = hypotf(h->rx, h->ry);
        if (l > 1e-3f) {
            h->rx /= l;
            h->ry /= l;
        }
    }
    /* recent mouse trail: used to detect shaking and big jumps */
    if (h->sn == TRAIL) {
        memmove(h->sx, h->sx + 1, sizeof(float) * (TRAIL - 1));
        memmove(h->sy, h->sy + 1, sizeof(float) * (TRAIL - 1));
        memmove(h->st, h->st + 1, sizeof(float) * (TRAIL - 1));
        h->sn--;
    }
    h->sx[h->sn] = e->mx;
    h->sy[h->sn] = e->my;
    h->st[h->sn] = h->t;
    h->sn++;
    float path = 0, x0 = 1e9f, x1 = -1e9f, y0 = 1e9f, y1 = -1e9f, drop = 0, avgX = 0, avgY = 0;
    int mn = 0, wx = 0, wy = 0;
    float rx = 0, ry = 0, ax = e->mx, ay = e->my;
    for (int i = h->sn - 1; i >= 0; i--) {
        float al = h->t - h->st[i];
        if (al > .65f) {
            break;
        }
        if (i < h->sn - 1) {
            path += hypotf(h->sx[i + 1] - h->sx[i], h->sy[i + 1] - h->sy[i]);
        }
        x0 = fminf(x0, h->sx[i]);
        x1 = fmaxf(x1, h->sx[i]);
        y0 = fminf(y0, h->sy[i]);
        y1 = fmaxf(y1, h->sy[i]);
        if (al < .45f) {
            drop = fmaxf(drop, e->my - h->sy[i]);
        }
        avgX += h->sx[i];
        avgY += h->sy[i];
        mn++;
        float dx = h->sx[i] - ax, dy = h->sy[i] - ay;
        float q = 28 * s;
        if (fabsf(dx) > q) {
            if (rx * dx < 0) {
                wx++;
            }
            rx = dx;
            ax = h->sx[i];
        } else if (rx * dx > 0) {
            rx += dx;
            ax = h->sx[i];
        }
        if (fabsf(dy) > q) {
            if (ry * dy < 0) {
                wy++;
            }
            ry = dy;
            ay = h->sy[i];
        } else if (ry * dy > 0) {
            ry += dy;
            ay = h->sy[i];
        }
    }
    avgX /= mn;
    avgY /= mn;
    int turns = wx > wy ? wx : wy;
    if (turns >= 3 && path > 700 * s) {
        h->shakeT = h->t;
    }
    int shaking = h->t - h->shakeT < .45f;
    h->sizeTarget = shaking && !h->leaving ? 3.f : 1.f;
    { /* spring: grows quickly, shrinks gently */
        float k = shaking ? 190.f : 75.f, d = 2 * sqrtf(k) * .82f;
        h->sizeVel += ((h->sizeTarget - h->size) * k - h->sizeVel * d) * dt;
        h->size = clampf(h->size + h->sizeVel * dt, .9f, 3.3f);
    }
    float H = e->baseSize * h->size, vmax = TOP_SPEED * e->baseSize * (1 + .35f * (h->size - 1));

    /* ---- decision ---- */
    float zx = h->x, zy = h->y, speed = vmax;
    int z = h->state;
    float toMouseX = e->mx - h->x, toMouseY = e->my - h->y, dist = hypotf(toMouseX, toMouseY);
    if (!h->entered && h->x > e->left + H && h->x < e->right - H) {
        h->entered = 1;
    }
    int onScreen = h->entered;
    if (!h->leaving) {
        if (z == ST_GLIDING) {
            if (toMouseY < -H * .25f || (fabsf(toMouseX) > H * 2.5f + 2.2f * fmaxf(toMouseY, 0))) {
                set_state(h, ST_RUNNING);
            }
        } else if (!shaking && toMouseY > GLIDE_DROP * H && toMouseY > .75f * fabsf(toMouseX) &&
                   drop > 2.2f * H) {
            set_state(h, ST_GLIDING);
            h->vy = -4.0f * e->baseSize;
            h->airborne = 0;
            h->groundY = h->y;
            h->hopT = 1;
        } else if (shaking) {
            set_state(h, ST_RUNNING);
        } else if (moving) {
            if (mouseSpeed >= .85f * vmax || (z == ST_COMING && !onScreen)) {
                set_state(h, z == ST_COMING && !onScreen ? ST_COMING : ST_RUNNING);
            } else {
                float ax2 = (h->x - e->mx) * h->rx + (h->y - e->my) * h->ry,
                      across = fabsf((h->x - e->mx) * h->ry - (h->y - e->my) * h->rx);
                if (z == ST_WAITING) {
                    if (ax2 < H * .95f || ax2 > H * 6 || across > fmaxf(H * 1.3f, ax2 * .8f)) {
                        set_state(h, ST_LEADING);
                    }
                } else if (z == ST_PECKING) {
                    if (dist > H * 1.05f && h->stateT > .1f) {
                        set_state(h, ST_LEADING);
                    }
                } else {
                    set_state(h, ST_LEADING);
                }
            }
        } else if (z != ST_PECKING) {
            if (z != ST_COMING || onScreen) {
                set_state(h, z == ST_WAITING && h->stateT < .35f ? ST_WAITING : ST_COMING);
            }
        }
    }
    z = h->state;
    if (z == ST_COMING || z == ST_PECKING) {
        /* choose the spot so that the beak hits exactly the tip of the pointer */
        if (z == ST_COMING) {
            float d = h->x - e->mx;
            if (h->stateT <= dt * 1.5f || fabsf(d) > H * 1.2f) {
                h->side = d < H * .8f ? 1 : -1;
            }
            if (e->mx - e->left < H * .55f) {
                h->side = -1;
            }
            if (e->right - e->mx < H * .55f) {
                h->side = 1;
            }
        }
        float ox, oy;
        peck_offset(h, h->side > 0 ? SIDE_YAW : PI - SIDE_YAW, H, &ox, &oy);
        zx = e->mx - ox;
        zy = clampf(e->my - oy, e->top + H * .5f, e->bottom - 2);
        float d = hypotf(zx - h->x, zy - h->y);
        if (z == ST_COMING && d < fmaxf(3 * s, H * .05f)) {
            set_state(h, ST_PECKING);
            h->action = 0;
            h->pickT = 0;
            h->pickEnd = .25f;
        }
        if (z == ST_PECKING) {
            if (d > H * .45f) {
                set_state(h, ST_COMING);
            } else if (d < H * .13f) {
                zx = h->x;
                zy = h->y;
            }
        }
        speed = clampf(d * 7, e->baseSize * .9f, vmax);
        if (z == ST_PECKING) {
            speed = fminf(speed, e->baseSize * 1.2f);
        }
    } else if (z == ST_RUNNING) {
        zx = shaking ? avgX : e->mx;
        zy = (shaking ? avgY : e->my) + H * .05f;
        if (shaking) {
            zx -= H * .35f * (h->x < zx ? 1 : -1);
        }
        float d = hypotf(zx - h->x, zy - h->y);
        speed = clampf(d * 8, 0, vmax);
    } else if (z == ST_LEADING) {
        float ahead = H * 2.5f + mouseSpeed * .40f;
        zx = clampf(e->mx + h->rx * ahead, e->left + H * .5f, e->right - H * .5f);
        zy = clampf(e->my + h->ry * ahead + H * .1f, e->top + H * .9f, e->bottom - H * .05f);
        float d = hypotf(zx - h->x, zy - h->y);
        speed = clampf(mouseSpeed + d * 7 + e->baseSize, e->baseSize * 3.f, vmax);
        if (d < H * .25f) {
            set_state(h, ST_WAITING);
        }
    } else if (z == ST_LEAVING) {
        zx = h->x + sinf(h->stateT * 2.2f) * H * .10f;
        zy = e->top - H * 2;
        speed = h->stateT < .75f
                    ? 0
                    : fmaxf(5.2f * e->baseSize, (e->bottom - e->top) / 3.6f) * smooth(.75f, 1.3f, h->stateT);
        if (h->y < e->top - H * .12f) {
            set_state(h, ST_GONE);
        }
    } else if (z == ST_WAITING || z == ST_GONE) {
        speed = 0;
    }

    /* ---- movement ---- */
    float prevY = h->y;
    if (z == ST_GLIDING) {
        float ox, oy;
        h->side = toMouseX >= 0 ? 1 : -1;
        peck_offset(h, h->side > 0 ? SIDE_YAW : PI - SIDE_YAW, H, &ox, &oy);
        zx = e->mx - ox;
        float landY = clampf(e->my - oy, e->top + H * .5f, e->bottom - 2), fy;
        if (ground_find(e->ground, h->x, landY, H * .3f, H * .45f, &fy)) {
            landY = fy;
        }
        float remaining = landY - h->y;
        float vs = remaining < H * 1.3f ? lerp(1.8f, 8.0f, clampf(remaining / (H * 1.3f), 0, 1)) : 8.0f;
        vs *= e->baseSize;
        h->vy = approach(h->vy, vs, dt, h->vy < 0 ? .13f : .09f);
        float vx = clampf((zx - h->x) / fmaxf(.25f, fmaxf(remaining, 0) / vs), -vmax * .95f, vmax * .95f);
        h->vx = approach(h->vx, vx, dt, .16f);
        h->x += h->vx * dt;
        h->y += h->vy * dt;
        if (h->y >= landY && h->vy > 0) {
            h->y = landY;
            h->vy = 0;
            h->landing = 1;
            set_state(h, ST_COMING);
            h->onEdge = 0;
        }
        h->groundY = h->y;
        h->airborne = 0;
    } else {
        float dx = zx - h->x, dy = zy - h->y, d = hypotf(dx, dy), wx2 = 0, wy2 = 0;
        if (d > 1e-3f && speed > 0) {
            wx2 = dx / d * speed;
            wy2 = dy / d * speed;
        }
        float ddx = wx2 - h->vx, ddy = wy2 - h->vy, dl = hypotf(ddx, ddy), am = e->baseSize * 62 * dt;
        if (dl > am) {
            ddx *= am / dl;
            ddy *= am / dl;
        }
        h->vx += ddx;
        h->vy += ddy;
        float st = hypotf(h->vx, h->vy) * dt;
        if (d < st && speed > 0) {
            h->x = zx;
            h->y = zy;
        } else {
            h->x += h->vx * dt;
            h->y += h->vy * dt;
        }
        /* ---- ground: walk on words, files and edges ---- */
        float v2 = hypotf(h->vx, h->vy), goalY = h->y;
        int found = 0;
        int steep = v2 > e->baseSize * 1.5f && fabsf(h->vy) > 1.15f * fabsf(h->vx);
        if (z != ST_LEAVING && z != ST_GONE && !steep) {
            float f0;
            if (h->onEdge &&
                ground_find(e->ground, h->x + h->vx * .035f, h->hopTo, H * .13f, H * .13f, &f0) &&
                fabsf(f0 - h->y) < H * .48f) {
                goalY = f0;
                found = 1;
            } else if (ground_find(e->ground, h->x + h->vx * .05f, h->y, H * .32f, H * .42f, &f0)) {
                goalY = f0;
                found = 1;
            }
        }
        if (h->hopT >= 1) {
            float df = goalY - h->groundY;
            if ((found || h->onEdge) && fabsf(df) > H * .055f) {
                h->hopFrom = h->groundY;
                h->hopTo = goalY;
                h->hopT = 0;
                h->hopD = .15f + .10f * clampf(fabsf(df) / H, 0, 1.2f);
                h->hopH = H * .07f + fabsf(df) * .30f;
                h->onEdge = found;
            } else {
                h->groundY = found ? approach(h->groundY, goalY, dt, .04f) : goalY;
                h->onEdge = found;
                h->hopTo = goalY;
            }
        }
        if (h->hopT < 1) {
            h->hopT += dt / h->hopD;
            float q = clampf(h->hopT, 0, 1);
            if (!found && !h->onEdge) {
                h->hopTo = goalY;
            }
            h->groundY = lerp(h->hopFrom, h->hopTo, q * q * (3 - 2 * q));
            h->airborne = 4 * h->hopH * q * (1 - q);
            if (h->hopT >= 1) {
                h->airborne = 0;
                h->landing = fmaxf(h->landing, .35f);
            }
        }
    }
    if (e->ground && e->ground->valid) {
        h->brightness = approach(h->brightness, e->ground->brightness, dt, .25f);
    }

    /* ---- facing direction ---- */
    float v = hypotf(h->vx, h->vy);
    float relSpeed = v / e->baseSize; /* body heights per second */
    if (z == ST_GLIDING) {
        h->yawTarget = h->vx >= 0 ? .72f : PI - .72f;
    } else if (z == ST_LEAVING) {
        h->yawTarget = h->stateT < .75f ? PI * .5f : -PI * .5f + .18f * sinf(h->stateT * 3);
    } else if (z == ST_PECKING || (z == ST_COMING && relSpeed < 1.2f)) {
        h->yawTarget = h->side > 0 ? SIDE_YAW : PI - SIDE_YAW;
    } else if (z == ST_WAITING) {
        h->yawTarget = toMouseX >= 0 ? .55f : PI - .55f;
    } else if (relSpeed > .6f) {
        float a = atan2f((h->y - prevY) / dt * .9f + .0f, h->vx);
        float towardViewer = SIDE_YAW * fabsf(cosf(a));
        h->yawTarget = cosf(a) >= 0 ? a + towardViewer : a - towardViewer;
    }
    {
        float d = wrap_angle(h->yawTarget - h->yaw), m = dt * (z == ST_LEAVING ? 5.f : 13.f);
        h->yaw = wrap_angle(h->yaw + clampf(d * clampf(dt * 16, 0, 1), -m, m));
        if (relSpeed < .4f && fabsf(d) > .25f && z != ST_GLIDING) {
            h->phase += dt * 2.4f;
        }
    }

    /* ---- gait ---- */
    float run = smooth(1.8f, 6.5f, relSpeed), walk = smooth(.15f, .7f, relSpeed);
    if (relSpeed < .4f && fabsf(wrap_angle(h->yawTarget - h->yaw)) > .25f) {
        walk = fmaxf(walk, .35f);
    }
    h->gait = approach(h->gait, walk, dt, .05f);
    float stride = lerp(.55f, 1.65f, clampf((relSpeed - .8f) / 9, 0, 1)) * h->size;
    h->phase += relSpeed * dt / stride;
    h->phase -= floorf(h->phase);
    Pose q;
    memset(&q, 0, sizeof q);
    q.yaw = h->yaw;
    float stance = lerp(.60f, .42f, run), A = lerp(.12f, .215f, run), footLift = lerp(.07f, .15f, run);
    static const float restX[2] = {.045f, .0f};
    for (int i = 0; i < 2; i++) {
        float p = h->phase + i * .5f;
        p -= floorf(p);
        float x, y = 0, zh = 0;
        if (p < stance) {
            x = lerp(A, -A, p / stance);
        } else {
            float u = (p - stance) / (1 - stance);
            x = lerp(-A, A, u * u * (3 - 2 * u));
            y = sinf(PI * u) * footLift;
            zh = sinf(PI * u) * .9f;
        }
        q.foot[i] =
            (Vec3){lerp(restX[i], x + .015f, h->gait), y * h->gait, (i ? 1 : -1) * lerp(.08f, .052f, run)};
        q.toeCurl[i] = zh * h->gait;
    }
    float bob = sinf(4 * PI * h->phase);
    q.lift = h->gait * (lerp(.008f, .024f, run) * bob - .012f * run);
    q.roll = h->gait * .05f * sinf(2 * PI * h->phase);
    /* head: jerks forward while walking, then stays in place */
    float kp2 = h->phase * 2;
    kp2 -= floorf(kp2);
    float headBob = kp2 < .3f ? smooth(0, .3f, kp2) : 1 - (kp2 - .3f) / .7f;
    headBob = (headBob - .5f) * .085f * h->gait * (1 - .75f * run);
    q.head = (Vec3){lerp(.285f, .395f, run) + headBob, lerp(.875f, .80f, run), 0};
    q.pitch = lerp(0, -.13f, run);
    q.wingSpread = .15f * run * (.6f + .4f * bob);
    q.wingFlap = -.25f;
    q.tailLift = .12f - .22f * run;

    /* ---- pose for each state ---- */
    float tau = .055f;
    h->lookT -= dt;
    if (h->lookT < 0) {
        h->lookT = .5f + 1.6f * rand01(h);
        h->lookYaw = (rand01(h) - .5f) * 1.5f;
        h->lookRoll = (rand01(h) - .5f) * .5f;
    }
    if (z == ST_WAITING) { /* expectant: head up, looking at the mouse, tilting its head */
        q.head = (Vec3){.275f, .905f + .010f * sinf(h->stateT * 7), 0};
        q.pitch = .06f;
        q.tailLift = .22f;
        float r = atan2f(toMouseY + H * .9f, toMouseX);
        q.headYaw = clampf(wrap_angle(r - h->yaw) * .6f, -.8f, .8f);
        q.headRoll = (fmodf(h->stateT, 1.5f) < .75f ? .32f : -.26f) * smooth(.15f, .4f, h->stateT);
        q.headPitch = -.08f;
        float tr = fmodf(h->stateT, 1.1f);
        if (tr < .3f && h->stateT > .5f) {
            int i = ((int)(h->stateT / 1.1f)) & 1;
            q.foot[i].y += .05f * sinf(PI * tr / .3f);
            q.toeCurl[i] = .6f;
        }
    } else if (z == ST_PECKING && relSpeed < .5f) {
        h->pickT += dt;
        if (h->pickT > h->pickEnd) {
            h->pickT = 0;
            float r = rand01(h);
            if (h->action == 1 && h->picks > 0) {
                h->picks--;
                h->pickEnd = .27f + .10f * rand01(h);
            } else if (h->action != 1) {
                h->action = 1; /* peck */
                h->picks = 2 + (int)(rand01(h) * 4);
                h->pickEnd = .34f;
            } else if (r < .55f) {
                h->action = 2; /* look up, swallow */
                h->pickEnd = .5f + 1.1f * rand01(h);
            } else if (r < .82f) {
                h->action = 3; /* scratch the ground */
                h->pickEnd = 1.25f;
            } else {
                h->action = 4; /* look around calmly */
                h->pickEnd = 1.0f + .8f * rand01(h);
            }
        }
        if (h->action == 1) {
            /* tip of the pointer in body coordinates */
            float sy = e->my - (h->groundY - h->airborne), sx = (e->mx - h->x) / H / cosf(SIDE_YAW);
            if (cosf(h->yaw) < 0) {
                sx = -sx;
            }
            float ty = -sy / H / cosf(.27f) + sinf(SIDE_YAW) * .445f * tanf(.27f);
            sx = clampf(sx, .33f, .56f);
            ty = clampf(ty, -.06f, .62f);
            float u = h->pickT / h->pickEnd, depth = u < .38f ? smooth(0, .38f, u) : 1 - smooth(.52f, 1.f, u);
            float rise = lerp(.085f, 0, depth);
            float w = -1.05f + .45f * smooth(.2f, .6f, ty);
            float c = cosf(w), sn = sinf(w); /* tip of the beak (.112,-.030) */
            q.head =
                (Vec3){sx - (.112f * c + .030f * sn) - rise * .25f, ty - (.112f * sn - .030f * c) + rise, 0};
            q.headPitch = w;
            q.pitch = lerp(-.44f, -.05f, smooth(0, .6f, ty)) + .05f * rise / .085f;
            q.lift = -.025f;
            q.tailLift = .02f;
            q.beakOpen = u > .2f && u < .45f ? .8f : 0;
            tau = .032f;
        } else if (h->action == 2) {
            float u = h->pickT;
            q.head = (Vec3){.28f, .86f, 0};
            q.headPitch = u < .35f ? .28f * sinf(PI * u / .35f) : 0;
            q.beakOpen = u < .3f ? .4f * fabsf(sinf(u * 21)) : 0;
            q.headYaw = u > .4f ? h->lookYaw * .8f : 0;
            tau = .085f;
        } else if (h->action == 3) { /* scratch backwards with one foot at a time */
            int i = (int)(h->picks + (int)(h->t / 7)) & 1;
            float u = h->pickT / h->pickEnd;
            q.head = (Vec3){.335f, .66f, 0};
            q.headPitch = -.55f;
            q.pitch = -.20f;
            float k = u * 3;
            if (k < 3) {
                k -= floorf(k);
                float x =
                    k < .45f ? lerp(-.02f, .15f, smooth(0, .45f, k)) : lerp(.15f, -.17f, smooth(.45f, 1, k));
                q.foot[i].x = x;
                q.foot[i].y = k < .45f ? .075f * sinf(PI * k / .45f) : .006f;
                q.lift = .012f * sinf(2 * PI * k);
                q.roll = (i ? -1 : 1) * .06f;
            }
            tau = .05f;
        } else {
            q.head = (Vec3){.29f, .875f, 0};
            q.headYaw = h->lookYaw;
            q.headRoll = h->lookRoll;
            tau = .07f;
        }
    } else if (z == ST_GLIDING) {
        float near = 0;
        {
            float fy = e->my;
            near = 1 - smooth(H * .5f, H * 2.0f, fy - h->y);
        }
        float f = fmaxf(1 - smooth(0.0f, .42f, h->stateT), near); /* flap the wings on take-off and landing */
        q.wingSpread = 1;
        q.wingFlap = .20f + .05f * sinf(h->stateT * 5) + f * .62f * sinf(h->stateT * 2 * PI * 7.5f);
        q.pitch = lerp(.02f, .38f, near);
        q.roll =
            clampf(h->vx / vmax, -1, 1) * (cosf(h->yaw) > 0 ? .10f : -.10f) + .05f * sinf(h->stateT * 3.1f);
        q.tailFan = 1;
        q.tailLift = lerp(-.35f, -.1f, near);
        q.head = (Vec3){lerp(.40f, .33f, near), lerp(.79f, .86f, near), 0};
        q.headPitch = -.25f * (1 - near);
        for (int i = 0; i < 2; i++) {
            q.foot[i] = (Vec3){lerp(-.17f, .10f, near) + .02f * sinf(h->stateT * 9 + i * 2),
                               lerp(.13f, .05f, near), (i ? 1 : -1) * .075f};
            q.toeCurl[i] = lerp(1, .2f, near);
        }
        q.lift = .012f * sinf(h->stateT * 2 * PI * 7.5f + PI) * f;
    } else if (z == ST_LEAVING && h->stateT < .75f) {
        q.headRoll = .30f * sinf(h->stateT / .75f * 2 * PI);
        q.head.y = .89f;
        q.beakOpen = h->stateT > .2f && h->stateT < .4f ? .8f : 0;
    }
    if (h->hopT < 1) {
        float u = clampf(h->hopT, 0, 1);
        float k = h->hopH / H;
        q.wingSpread = fmaxf(q.wingSpread, clampf(k * 4, 0, .75f) * sinf(PI * u));
        q.wingFlap = .45f * sinf(u * 2 * PI * 1.5f) + .1f;
        q.pitch += .10f * (1 - 2 * u) * clampf(k * 6, 0, 1);
        for (int i = 0; i < 2; i++) {
            q.toeCurl[i] = fmaxf(q.toeCurl[i], .6f * sinf(PI * u));
            q.foot[i].y += .05f * sinf(PI * u);
        }
    }
    if (shaking && z == ST_RUNNING) {
        q.wingSpread = fmaxf(q.wingSpread, .65f);
        q.wingFlap = .5f * sinf(h->t * 2 * PI * 6) + .15f;
        q.head.y += .04f;
        q.beakOpen = .5f + .5f * sinf(h->t * 22);
    }
    h->landing = approach(h->landing, 0, dt, .09f);
    q.lift -= .055f * h->landing;
    q.pitch -= .10f * h->landing;
    if (h->landing > .5f) {
        q.wingSpread = fmaxf(q.wingSpread, h->landing * .8f);
    }
    h->blinkT -= dt;
    if (h->blinkT < 0) {
        h->blinkT = 1.6f + 3.2f * rand01(h);
    }
    q.blink = h->blinkT < .11f;

    /* ---- blend smoothly so that nothing jumps ---- */
    {
        float a = 1 - expf(-dt / tau), b = 1 - expf(-dt / .022f), c = 1 - expf(-dt / .06f);
        Pose *p = &h->p;
#define W(f, k) p->f += (q.f - p->f) * k
        W(pitch, c);
        W(roll, c);
        W(lift, b);
        W(head.x, a);
        W(head.y, a);
        W(head.z, a);
        W(headPitch, a);
        W(headYaw, c);
        W(headRoll, c);
        W(wingSpread, c);
        W(wingFlap, b);
        W(tailFan, c);
        W(tailLift, c);
        W(beakOpen, b);
        for (int i = 0; i < 2; i++) {
            W(foot[i].x, b);
            W(foot[i].y, b);
            W(foot[i].z, b);
            W(toeCurl[i], b);
        }
#undef W
        p->yaw = q.yaw;
        p->blink = q.blink;
    }
}

int chicken_is_calm(const Chicken *h) {
    return h->state == ST_PECKING && h->stateT > 1 &&
           (h->action == 3 || ((h->action == 2 || h->action == 4) && h->pickT > .35f));
}

void chicken_draw(Chicken *h, const Input *e, Image *b, int *ox, int *oy) {
    float H = e->baseSize * h->size, f = e->density;
    float shadowAmount = h->state == ST_GLIDING ? 0 : 1 - clampf(h->airborne / (H * .3f), 0, 1);
    model_draw(b, &h->p, H * f, shadowAmount, h->brightness);
    *ox = (int)floorf(h->x * f + .5f) - b->fx;
    *oy = (int)floorf((h->groundY - h->airborne) * f + .5f) - b->fy;
    if (h->state == ST_GONE) {
        memset(b->px, 0, (size_t)b->w * b->h * 4);
        return;
    }
    /* clip at the monitor edge while entering and leaving (or it would show up on the next monitor) */
    int exiting = h->state == ST_LEAVING;
    if (!exiting && h->entered) {
        return;
    }
    int left = (int)(e->left * f), right = (int)(e->right * f), top = (int)(e->top * f);
    for (int y = 0; y < b->h; y++) {
        for (int x = 0; x < b->w; x++) {
            int gx = *ox + x;
            if (exiting ? *oy + y < top : (gx < left || gx >= right)) {
                memset(b->px + ((size_t)y * b->w + x) * 4, 0, 4);
            }
        }
    }
}
