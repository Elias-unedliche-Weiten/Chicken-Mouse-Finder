/* Renders the application icon from the 3D model (output: PAM image with transparency).
    Build: cc -O3 -I../src render_icon.c ../src/model.c -o render_icon -lm
    Run:   ./render_icon 900 > icon.pam (then convert it to .ico / .icns) */
#include "chicken.h"
#include <stdio.h>

int main(int argc, char **argv) {
    Image b = {0};
    Pose p;
    memset(&p, 0, sizeof p);
    p.yaw = .42;
    p.head = (Vec3){.29f, .875f, 0};
    p.headYaw = .25;
    p.foot[0] = (Vec3){.05f, 0, -.08f};
    p.foot[1] = (Vec3){0, 0, .08f};
    p.tailLift = .15f;
    model_draw(&b, &p, argc > 1 ? atof(argv[1]) : 900, .8, .7);
    printf("P7\nWIDTH %d\nHEIGHT %d\nDEPTH 4\nMAXVAL 255\nTUPLTYPE RGB_ALPHA\nENDHDR\n", b.w, b.h);
    for (int i = 0; i < b.w * b.h; i++) {
        unsigned char *q = b.px + i * 4;
        int a = q[3];
        for (int k = 2; k >= 0; k--) {
            int z = a ? q[k] * 255 / a : 0;
            putchar(z > 255 ? 255 : z);
        }
        putchar(a);
    }
}
