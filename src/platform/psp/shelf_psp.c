#include <stdio.h>

#include "app_psp.h"

#define INK 0xFF271808U
#define PAPER SKIFF_PSP_UI_COLOUR_TEXT
#define MUTED SKIFF_PSP_UI_COLOUR_DIM_TEXT
#define FOCUS 0xFFDCE450U
#define SUN 0xFF3A83E8U

static unsigned mix(unsigned a, unsigned b, unsigned t) {
    unsigned c = 0xff000000U;
    for (unsigned i = 0; i < 24; i += 8) {
        unsigned x = (a >> i) & 255U, y = (b >> i) & 255U;
        c |= ((x * (256 - t) + y * t) >> 8) << i;
    }
    return c;
}

static void box(const skiff_psp_ui *ui, int x, int y, int w, int h, unsigned color) {
    skiff_psp_ui_rect(ui, x + 2, y, w - 4, h, color);
    skiff_psp_ui_rect(ui, x, y + 2, 2, h - 4, color);
    skiff_psp_ui_rect(ui, x + w - 2, y + 2, 2, h - 4, color);
}

static void label(const skiff_psp_ui *ui, int x, int y, float scale, unsigned color,
                  const char *s) {
    skiff_psp_ui_text(ui, x, y, scale, color, s);
}

static int shift(const skiff_app_view *v, int duration, int pixels, int64_t start) {
    int64_t t = v->now_ms - start;
    if (!v->motion || start <= 0 || t >= duration || t < 0) {
        return 0;
    }
    int left = duration - (int)t;
    return pixels * left * left / (duration * duration);
}

void skiff_psp_background(const skiff_psp_ui *ui, const skiff_app_view *v) {
    if (!v->tint) {
        return;
    }
    unsigned fade = (unsigned)shift(v, 200, 256, v->tinted_ms);
    unsigned strength = v->styled_details && v->details_view == SKIFF_DETAILS_SHOWCASE ? 100U : 65U;
    unsigned top =
        mix(SKIFF_PSP_UI_COLOUR_BACKGROUND, mix(v->tint, v->previous_tint, fade), strength);
    for (int i = 0; i < 32; i++) {
        skiff_psp_ui_rect(ui, 0, i * 8, 480, 8, mix(top, INK, (unsigned)i * 8));
    }
}

static void poster(const skiff_psp_ui *ui, const skiff_app_row *r, int x, int y, int w, int h,
                   int selected) {
    unsigned c = skiff_psp_system_colour(r->system);
    box(ui, x + 2, y + 4, w, h, INK);
    if (selected) {
        box(ui, x - 3, y - 3, w + 6, h + 6, FOCUS);
    }
    box(ui, x, y, w, h, mix(INK, c, 55));
    if (r->art && r->art->width && r->art->height) {
        int a = r->art->width, b = r->art->height;
        int dw = w, dh = w * b / a;
        if (dh > h) {
            dh = h;
            dw = h * a / b;
        }
        skiff_psp_ui_scaled(ui, x + (w - dw) / 2, y + (h - dh) / 2, dw ? dw : 1, dh ? dh : 1,
                            r->art);
    } else if (r->tile == SKIFF_TILE_SYSTEM) {
        skiff_psp_system_icon(x + w / 2, y + h / 2 - 9, r->system);
        label(ui, x + 8, y + h - 10, 0.72f, PAPER, r->badge);
    } else {
        skiff_psp_ui_rect(ui, x + 7, y + 9, w - 14, 2, c);
        if (r->mosaic[0]) {
            for (int j = 0; j < 3 && r->mosaic[j]; j++) {
                const skiff_cover *part = r->mosaic[j];
                int dw = (w - 20) / 2, dh = dw * part->height / part->width;
                if (dh > h - 50) {
                    dh = h - 50;
                    dw = dh * part->width / part->height;
                }
                int left = x + 9 + j * (w - 20 - dw) / 2;
                box(ui, left - 2, y + 14 + j * 3, dw + 4, dh + 4, INK);
                skiff_psp_ui_scaled(ui, left, y + 16 + j * 3, dw, dh, part);
            }
        } else if (r->tile == SKIFF_TILE_GAME && r->system >= 0) {
            skiff_psp_system_icon(x + w / 2, y + h / 2 - 9, r->system);
        } else if (r->tile != SKIFF_TILE_GAME) {
            for (int i = 0; i < 3; i++) {
                box(ui, x + 10 + i * 6, y + 21 + i * 4, w - 38, 27,
                    i == 2 ? c : mix(INK, c, (unsigned)(80 + i * 50)));
            }
            if (r->tile == SKIFF_TILE_SMART) {
                label(ui, x + 31, y + 48, 0.75f, INK, "+");
            }
        }
        label(ui, x + 6, y + h - (r->tile == SKIFF_TILE_GAME ? 23 : 12), 0.54f, PAPER, r->caption);
    }
    if (r->tile != SKIFF_TILE_SYSTEM && r->badge[0]) {
        box(ui, x + 3, y + h - 16, 38, 13, INK);
        label(ui, x + 6, y + h - 6, 0.49f, c, r->badge);
    }
    if (r->installed) {
        box(ui, x + w - 17, y + 3, 14, 14, INK);
        for (int i = 0; i < 8; i++) {
            skiff_psp_ui_rect(ui, x + w - 14 + i, y + 9 + (i < 3 ? i : 6 - i), 2, 2, FOCUS);
        }
    }
    if (r->progress) {
        skiff_psp_ui_rect(ui, x, y + h - 3, (int)((unsigned)w * r->progress / 100), 3, SUN);
    }
}

void skiff_psp_shelf(const skiff_psp_ui *ui, const skiff_app_view *v) {
    size_t at = v->list.selected - v->list.first;
    if (!v->row_count) {
        label(ui, 13, 45, 0.75f, PAPER, v->shelf);
        for (size_t i = 0; i < v->line_count && i < 9; i++) {
            label(ui, 14, 100 + (int)i * 15, 0.6f, MUTED, v->lines[i]);
        }
        if (v->next_shelf[0]) {
            label(ui, 14, 242, 0.63f, FOCUS, v->next_shelf);
        }
        return;
    }
    if (at >= v->row_count) {
        return;
    }
    int home = v->layout == SKIFF_LAYOUT_HOME;
    int split = v->layout == SKIFF_LAYOUT_DETAILED;
    if (split || v->layout == SKIFF_LAYOUT_LIST) {
        int x = split ? 165 : 12;
        int h = split ? 19 : 14;
        if (split) {
            poster(ui, &v->rows[at], 15, 34, 132, 161, 1);
        }
        for (size_t i = 0; i < v->row_count; i++) {
            const skiff_app_row *r = &v->rows[i];
            int y = 29 + (int)i * h;
            if (i == at) {
                box(ui, x - 4, y, 472 - x, h, SKIFF_PSP_UI_COLOUR_SELECTION);
                skiff_psp_ui_rect(ui, x - 5, y, 3, h, FOCUS);
            }
            label(ui, x + 2, y + h - 4, 0.6f, r->dim ? MUTED : PAPER, r->label);
            label(ui, split ? 429 : 319, y + h - 4, 0.55f, skiff_psp_system_colour(r->system),
                  r->badge);
            if (!split) {
                label(ui, 361, y + h - 4, 0.55f, MUTED, r->detail);
            }
        }
        if (!split && v->list.count) {
            int thumb = (int)(215 * v->row_count / v->list.count);
            if (thumb < 5) {
                thumb = 5;
            }
            skiff_psp_ui_rect(
                ui, 475, 29 + (int)((215U - (unsigned)thumb) * v->list.selected / v->list.count), 2,
                thumb, FOCUS);
            return;
        }
    } else {
        enum { HOME_PITCH = 92 };
        int slide = shift(v, 140, (home ? HOME_PITCH : 56) * v->direction, v->moved_ms);
        int lift = home ? shift(v, 160, 14, v->shelf_ms) : 0;
        if (home) {
            label(ui, 13, 45, 0.75f, PAPER, v->shelf);
        }
        for (size_t i = 0; i < v->row_count; i++) {
            int d = (int)i - (int)at;
            int selected = d == 0;
            int w = home ? (selected ? 94 : 76) : (selected ? 119 : 75);
            int h = home ? (selected ? 117 : 97) : (selected ? 154 : 110);
            /* Each Home card grows about a fixed centre. */
            int x = home ? 240 + ((int)i - 2) * HOME_PITCH - w / 2
                         : 240 - w / 2 + d * 84 +
                               (d > 0   ? 23
                                : d < 0 ? -23
                                        : 0);
            if (selected) {
                int inset = shift(v, 100, 6, v->moved_ms);
                w -= 2 * inset;
                h -= 2 * inset;
                x += inset;
            }
            int y = (home ? 115 : 114) - h / 2 + lift;
            poster(ui, &v->rows[i], x + slide, y, w, h, selected);
        }
    }
    label(ui, 14, home ? 198 : 219, 0.8f, PAPER, v->selection);
    label(ui, 14, home ? 214 : 238, 0.59f, MUTED, v->facts);
    if (home && v->next_shelf[0]) {
        skiff_psp_ui_rect(ui, 12, 224, 456, 1, SKIFF_PSP_UI_COLOUR_RULE);
        label(ui, 14, 242, 0.63f, FOCUS, v->next_shelf);
        for (int i = 0; i < 4; i++) {
            if (!v->preview[i][0]) {
                continue;
            }
            box(ui, 158 + i * 74, 229, 68, 20, mix(INK, skiff_psp_system_colour(i), 52));
            label(ui, 163 + i * 74, 243, 0.50f, PAPER, v->preview[i]);
        }
        label(ui, 456, 242, 0.6f, FOCUS, "v");
    }
}

void skiff_psp_menu(const skiff_psp_ui *ui, const skiff_app_view *v) {
    int x = -shift(v, 160, 205, v->menu_ms);
    skiff_psp_ui_backdrop(ui);
    skiff_psp_ui_rect(ui, x, 0, 205, 272, INK);
    skiff_psp_ui_rect(ui, x + 204, 0, 1, 272, FOCUS);
    label(ui, x + 16, 28, 0.9f, PAPER, "Skiff");
    skiff_psp_ui_rect(ui, x + 16, 36, 26, 2, SUN);
    for (size_t i = 0; i < v->menu_count; i++) {
        int y = 47 + (int)i * 25;
        if (i == v->menu_selected) {
            box(ui, x + 9, y, 186, 23, SKIFF_PSP_UI_COLOUR_SELECTION);
        }
        label(ui, x + 16, y + 16, 0.65f, i == v->menu_selected ? PAPER : MUTED, v->menu[i]);
    }
}
