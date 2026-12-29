/* Mouse Finder Chicken - shared interface of the platform-independent core */
#ifndef CHICKEN_H
#define CHICKEN_H
#include <stdint.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    float x, y, z;
} Vec3;

/* ---------- pose (unit: 1.0 = height of the standing chicken) ---------- */
typedef struct {
    float yaw;         /* 0 = facing right, +90 degrees = facing the viewer */
    float pitch, roll; /* body tilt, + = chest up */
    float lift;        /* body higher/lower */
    Vec3 head;         /* center of the head */
    float headPitch, headYaw, headRoll;
    float wingSpread, wingFlap; /* 0 folded .. 1 spread, flap angle */
    float tailFan, tailLift;
    Vec3 foot[2];
    float toeCurl[2]; /* 0 flat .. 1 dangling */
    float blink, beakOpen;
} Pose;

typedef struct {
    uint8_t *px; /* BGRA, premultiplied, top row first */
    int w, h, cap;
    int fx, fy; /* position of the feet inside the image */
} Image;

/* h: chicken height in pixels; shadow: 0..1; brightness: background brightness 0..1 */
void model_draw(Image *b, const Pose *p, float h, float shadow, float brightness);
/* projects a model point to a screen offset relative to the feet (y points down) */
void model_project(Vec3 m, float yaw, float h, float *sx, float *sy);

/* ---------- contrast detection ---------- */
#define GROUND_COLS 200 /* max. columns */
#define GROUND_MAX 14   /* max. top edges per column */

typedef struct {
    int valid, n;
    float x0, y0, y1, dx;
    float brightness; /* average brightness 0..1 */
    float y[GROUND_COLS][GROUND_MAX];
    uint8_t count[GROUND_COLS];
} Ground;

/* bgra: screen crop; (gx,gy): its global position; scale: pixels per 100%-scale pixel;
    mask (optional, w*h): != 0 means covered by the chicken, content unknown */
void ground_detect(Ground *b, const uint8_t *bgra, int w, int h, float gx, float gy, float scale,
                   const uint8_t *mask);
/* which part of the screen around the chicken is looked at? */
void ground_region(float x, float y, float vx, float H, float scale, int *gx, int *gy, int *w, int *h);
/* remembers which screen pixels the chicken itself has covered recently */
void mask_remember(const Image *b, int ox, int oy, int f); /* f: image pixels per coordinate unit */
void mask_build(uint8_t *m, int gx, int gy, int w, int h);
int ground_find(const Ground *b, float x, float y, float lift, float down, float *hit);

/* ---------- behavior ---------- */
enum { ST_COMING, ST_RUNNING, ST_LEADING, ST_WAITING, ST_PECKING, ST_GLIDING, ST_LEAVING, ST_GONE };

typedef struct {
    float mx, my, dt;
    float baseSize;                 /* chicken height in pixels at normal size */
    float scale;                    /* pixels per 100%-scale pixel */
    float left, top, right, bottom; /* monitor the mouse is on (while leaving: the chicken's monitor) */
    float density;                  /* image pixels per coordinate unit (Mac Retina: 2, otherwise 1) */
    const Ground *ground;
} Input;

#define TRAIL 64

typedef struct {
    int state;
    float t, stateT; /* total time, time in the current state */
    float x, y;      /* unconstrained path */
    float groundY, hopFrom, hopTo, hopT, hopD, hopH;
    int onEdge;
    float vx, vy, airborne; /* airborne: height above ground in px */
    float size, sizeTarget, sizeVel, shakeT;
    float mvx, mvy, rx, ry, lastMoveT, pmx, pmy;
    float sx[TRAIL], sy[TRAIL], st[TRAIL];
    int sn;
    int side, leaving, entered;
    float phase, gait;
    float yaw, yawTarget;
    float pickT, pickEnd;
    int action, picks;
    float blinkT, lookT, lookYaw, lookRoll;
    float landing;
    Pose p;
    uint32_t rnd;
    int init;
    float brightness;
} Chicken;

void chicken_init(Chicken *h, const Input *e, uint32_t seed);
void chicken_step(Chicken *h, const Input *e);
void chicken_leave(Chicken *h);
/* calm enough for half the frame rate? (saves power) */
int chicken_is_calm(const Chicken *h);
/* draws the chicken; (ox,oy) = position of the top left image corner in image pixels */
void chicken_draw(Chicken *h, const Input *e, Image *b, int *ox, int *oy);
#endif
