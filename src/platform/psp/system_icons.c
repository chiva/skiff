#include "app_psp.h"

/* Layered silhouettes in native LCD pixels, relative to the centre of the icon.
 * One GU draw per system, no textures or heap allocation. */
#define INK 0xFF271808U
#define PSP_BODY 0xFFE6CB51U
#define PS1_BODY 0xFFEC98B2U
#define NES_BODY 0xFF6670F7U
#define SNES_BODY 0xFFEE9B89U
#define GB_BODY 0xFF8BE0B8U
#define GBC_BODY 0xFF60CCFAU
#define GBA_BODY 0xFFE492EEU

// clang-format off
#define PAD(x, y) {x - 5, y - 1, 11, 3, INK}, {x - 1, y - 5, 3, 11, INK}
#define DIAMOND(x, y) {x - 1, y - 5, 3, 3, INK}, {x - 1, y + 3, 3, 3, INK}, \
                      {x - 5, y - 1, 3, 3, INK}, {x + 3, y - 1, 3, 3, INK}
#define BUTTON(x, y) {x - 2, y - 1, 5, 3, INK}, {x - 1, y - 2, 3, 5, INK}
#define BOX(x, y, w, h, c) {x + 2, y, w - 4, h, c}, {x, y + 2, w, h - 4, c}

/* Rounded ends, four separate D-pad keys and the analogue nub below them. */
static const skiff_psp_patch psp[] = {
    {-24, -14, 48, 28, PSP_BODY}, {-27, -13, 54, 26, PSP_BODY},
    {-29, -11, 58, 22, PSP_BODY}, {-30, -9, 60, 18, PSP_BODY},
    {-31, -6, 62, 12, PSP_BODY}, BOX(-17, -11, 34, 22, INK),
    DIAMOND(-24, -2),
    {-24, -4, 1, 1, INK}, {-24, 0, 1, 1, INK},
    {-26, -2, 1, 1, INK}, {-22, -2, 1, 1, INK},
    BUTTON(-23, 8), DIAMOND(23, -2)
};

/* Original digital pad with tapered grips and a triangular Start button. */
static const skiff_psp_patch playstation[] = {
    {-24, -16, 11, 4, PS1_BODY}, {13, -16, 11, 4, PS1_BODY},
    {-25, -13, 50, 19, PS1_BODY}, {-28, -11, 56, 16, PS1_BODY},
    {-30, -7, 60, 13, PS1_BODY},
    {-30, 5, 15, 5, PS1_BODY}, {15, 5, 15, 5, PS1_BODY},
    {-31, 8, 13, 5, PS1_BODY}, {18, 8, 13, 5, PS1_BODY},
    {-31, 13, 11, 3, PS1_BODY}, {20, 13, 11, 3, PS1_BODY},
    {-29, 16, 7, 2, PS1_BODY}, {22, 16, 7, 2, PS1_BODY},
    PAD(-19, -4), DIAMOND(18, -4),
    {-7, -4, 5, 3, INK}, {2, -5, 2, 5, INK}, {4, -4, 2, 3, INK}, {6, -3, 1, 1, INK}
};

/* Flat rectangular face, centre stripes and horizontal B/A buttons. */
static const skiff_psp_patch nes[] = {
    {-30, -13, 60, 26, NES_BODY}, {-31, -12, 62, 24, NES_BODY},
    PAD(-20, 1), {-9, -10, 18, 2, INK}, {-9, -6, 18, 2, INK},
    {-9, 7, 18, 2, INK}, {-7, 1, 5, 2, INK}, {2, 1, 5, 2, INK},
    BUTTON(15, 3), BUTTON(24, 3)
};

/* Round ends, shallow bridge and angled Select/Start. */
static const skiff_psp_patch snes[] = {
    {-24, -12, 48, 19, SNES_BODY}, {-28, -10, 56, 18, SNES_BODY},
    {-30, -7, 60, 14, SNES_BODY}, {-32, -4, 64, 9, SNES_BODY},
    {-29, 7, 21, 3, SNES_BODY}, {8, 7, 21, 3, SNES_BODY},
    {-27, 10, 16, 2, SNES_BODY}, {11, 10, 16, 2, SNES_BODY},
    {-24, 12, 10, 2, SNES_BODY}, {14, 12, 10, 2, SNES_BODY},
    PAD(-19, 1), DIAMOND(19, 1),
    {-7, 2, 4, 2, INK}, {-5, 0, 3, 2, INK}, {1, 2, 4, 2, INK}, {3, 0, 3, 2, INK}
};

/* The original Game Boy has a squared top, a single rounded lower
 * corner, a recessed LCD and a slotted speaker below the buttons. */
static const skiff_psp_patch gb[] = {
    {-15, -24, 30, 1, GB_BODY}, {-16, -23, 32, 40, GB_BODY},
    {-16, 17, 31, 3, GB_BODY}, {-16, 20, 29, 2, GB_BODY},
    {-16, 22, 26, 1, GB_BODY}, {-15, 23, 22, 1, GB_BODY},
    {-13, -19, 26, 19, INK}, {-13, 0, 23, 1, INK}, {-8, -16, 16, 14, 0xFF87C9AFU},
    {-12, 9, 9, 3, INK}, {-9, 6, 3, 9, INK}, {3, 10, 4, 4, INK}, {9, 7, 4, 4, INK},
    {5, 17, 1, 4, INK}, {8, 16, 1, 4, INK}, {11, 15, 1, 4, INK}
};

/* Slimmer body, taller dark bezel and a symmetrical curved base. */
static const skiff_psp_patch gbc[] = {
    {-11, -21, 22, 43, GBC_BODY}, {-14, -19, 28, 38, GBC_BODY},
    {-13, 18, 26, 2, GBC_BODY}, {-8, 21, 16, 2, GBC_BODY},
    BOX(-12, -19, 24, 22, INK), {-8, -16, 16, 14, 0xFF493316U},
    {-11, 9, 9, 3, INK}, {-8, 6, 3, 9, INK}, {3, 10, 3, 3, INK}, {8, 7, 3, 3, INK},
    {-5, 17, 4, 1, INK}, {1, 17, 4, 1, INK}
};

/* Raised centre, curved shoulders and staggered B/A buttons. */
static const skiff_psp_patch gba[] = {
    {-19, -17, 38, 34, GBA_BODY}, {-25, -16, 50, 31, GBA_BODY},
    {-28, -14, 56, 27, GBA_BODY}, {-30, -12, 60, 23, GBA_BODY},
    {-32, -8, 64, 16, GBA_BODY},
    BOX(-16, -14, 32, 27, INK), PAD(-24, -1), BUTTON(21, 2), BUTTON(27, -2)
};
// clang-format on

#define ICON(a, c) {a, sizeof(a) / sizeof((a)[0]), c}
static const struct {
    const skiff_psp_patch *parts;
    size_t count;
    unsigned colour;
} icons[] = {ICON(psp, PSP_BODY),   ICON(playstation, PS1_BODY), ICON(nes, NES_BODY),
             ICON(snes, SNES_BODY), ICON(gb, GB_BODY),           ICON(gbc, GBC_BODY),
             ICON(gba, GBA_BODY)};

static int known(int system) {
    return system >= 0 && (size_t)system < sizeof icons / sizeof icons[0];
}

unsigned skiff_psp_system_colour(int system) {
    return known(system) ? icons[system].colour : 0xFFDCE450U;
}

void skiff_psp_system_icon(int x, int y, int system) {
    if (known(system)) {
        skiff_psp_ui_patches(x, y, icons[system].parts, icons[system].count);
    }
}
