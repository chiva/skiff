#include "ui_psp.h"

#include <pspctrl.h>
#include <pspdisplay.h>
#include <pspge.h>
#include <pspgu.h>
#include <pspkernel.h>
#include <psputility.h>
#include <stdlib.h>
#include <string.h>

#define LATIN_FONT_PATH "flash0:/font/ltn0.pgf"
/* The shadow colour used for text over artwork. */
#define COLOUR_SHADOW 0xFF000000U
/* Button symbols in the colours PlayStation players know them by. */
#define COLOUR_CIRCLE 0xFF5050F0U
#define COLOUR_CROSS 0xFFFFA080U
#define COLOUR_TRIANGLE 0xFFA0D040U
#define COLOUR_SQUARE 0xFFD090F0U
/* Uncached PSP aliases for shared texture memory and VRAM readback. */
#define PSP_UNCACHED_BIT 0x40000000U

/* skiff/ui.h's bits are an anonymous enum, pspctrl.h's a named one: compare them as numbers. */
#define SAME_BUTTON(ours, sdk) ((unsigned)(ours) == (unsigned)(sdk))
_Static_assert(SAME_BUTTON(SKIFF_UI_BUTTON_SELECT, PSP_CTRL_SELECT) &&
                   SAME_BUTTON(SKIFF_UI_BUTTON_START, PSP_CTRL_START) &&
                   SAME_BUTTON(SKIFF_UI_BUTTON_UP, PSP_CTRL_UP) &&
                   SAME_BUTTON(SKIFF_UI_BUTTON_RIGHT, PSP_CTRL_RIGHT) &&
                   SAME_BUTTON(SKIFF_UI_BUTTON_DOWN, PSP_CTRL_DOWN) &&
                   SAME_BUTTON(SKIFF_UI_BUTTON_LEFT, PSP_CTRL_LEFT) &&
                   SAME_BUTTON(SKIFF_UI_BUTTON_L, PSP_CTRL_LTRIGGER) &&
                   SAME_BUTTON(SKIFF_UI_BUTTON_R, PSP_CTRL_RTRIGGER) &&
                   SAME_BUTTON(SKIFF_UI_BUTTON_TRIANGLE, PSP_CTRL_TRIANGLE) &&
                   SAME_BUTTON(SKIFF_UI_BUTTON_CIRCLE, PSP_CTRL_CIRCLE) &&
                   SAME_BUTTON(SKIFF_UI_BUTTON_CROSS, PSP_CTRL_CROSS) &&
                   SAME_BUTTON(SKIFF_UI_BUTTON_SQUARE, PSP_CTRL_SQUARE),
               "skiff/ui.h's button bits must be pspctrl.h's");

enum {
    BYTES_PER_PIXEL = 4,
    FRAME_BUFFER_BYTES = SKIFF_PSP_UI_BUFFER_WIDTH * SKIFF_PSP_UI_SCREEN_HEIGHT * BYTES_PER_PIXEL,
    /* GU's virtual coordinate space is 4096 wide; the screen sits at its centre. */
    GU_VIRTUAL_CENTRE = 2048,
    DISPLAY_LIST_WORDS = 0x40000,

    TITLE_BASELINE = 16,
    RULE_Y = 21,
    FOOTER_RULE_Y = 254,
    FOOTER_BASELINE = 267,
    /* A button symbol: its size, where it sits against the baseline, and the gap after it. */
    SYMBOL_SIZE = SKIFF_UI_SYMBOL_SIZE,
    SYMBOL_RISE = 9,
    SYMBOL_GAP = SKIFF_PSP_UI_SYMBOL_WIDTH - SYMBOL_SIZE,
    HINT_GAP = 10,
    /* Where a row's text sits in it, and the scroll bar on the right. */
    ROW_BASELINE = 10,
    SCROLL_BAR_WIDTH = 3,
    SCROLL_BAR_RIGHT = 4,
    SCROLL_THUMB_MIN = 6,
    LIST_TEXT_RIGHT = 12,

    PERCENT_FULL = 100,
    /* The texture a cover is drawn from: the smallest power of two over its box. */
    COVER_TEXTURE_SIZE = 256,
};
_Static_assert(COVER_TEXTURE_SIZE >= SKIFF_COVER_WIDTH && COVER_TEXTURE_SIZE >= SKIFF_COVER_HEIGHT,
               "the cover texture must hold the cover box");

static unsigned int __attribute__((aligned(16))) display_list[DISPLAY_LIST_WORDS];

typedef struct ui_vertex {
    unsigned int colour;
    short x;
    short y;
    short z;
} ui_vertex;

/* Only the UI thread owns the display list. A run of adjacent rectangles
 * stays in list memory until text, a texture or the end of the frame. */
enum { BATCH_RECTS = 32 };
static ui_vertex *rects;
static int rect_count;
static int rect_blend;
static void flush_rects(void);

intraFont *skiff_psp_ui_load_font(void) {
    intraFontInit();
    /* Not INTRAFONT_CACHE_ASCII: that keeps only ASCII glyphs, and accented letters fall back. */
    intraFont *font = intraFontLoad(LATIN_FONT_PATH, INTRAFONT_CACHE_MED | INTRAFONT_STRING_UTF8);
    if (!font) {
        return NULL;
    }
    /* intraFont 4.1 fills its T4 texture on demand during Print, then submits
     * the draw before we can publish those pixels. Give it an uncached texture
     * with whole cache lines so neighbouring heap writes cannot clobber it.
     * CACHE_MED starts empty. Only newly decoded glyphs pay for uncached CPU
     * access. The GE still uses its texture cache for all draws. */
    const unsigned bytes = font->texWidth * font->texHeight / 2;
    unsigned char *texture = aligned_alloc(64, bytes);
    if (!texture) {
        intraFontUnload(font);
        return NULL;
    }
    memset(texture, 0, bytes);
    sceKernelDcacheWritebackInvalidateRange(texture, bytes);
    free(font->texture);
    font->texture = (unsigned char *)((uintptr_t)texture | PSP_UNCACHED_BIT);
    return font;
}

void skiff_psp_ui_unload_font(intraFont *font) {
    if (font != NULL) {
        /* intraFontUnload frees the texture through the ordinary heap. */
        font->texture = (unsigned char *)((uintptr_t)font->texture & ~PSP_UNCACHED_BIT);
        intraFontUnload(font);
    }
    intraFontShutdown();
}

int skiff_psp_ui_system_language(void) {
    int language = PSP_SYSTEMPARAM_LANGUAGE_ENGLISH;
    if (sceUtilityGetSystemParamInt(PSP_SYSTEMPARAM_ID_INT_LANGUAGE, &language) < 0) {
        return PSP_SYSTEMPARAM_LANGUAGE_ENGLISH;
    }
    return language;
}

int skiff_psp_ui_confirm_is_cross(void) {
    int swap = PSP_UTILITY_ACCEPT_CROSS;
    if (sceUtilityGetSystemParamInt(PSP_SYSTEMPARAM_ID_INT_BUTTON_SWAP, &swap) < 0) {
        return 1;
    }
    return swap == PSP_UTILITY_ACCEPT_CROSS;
}

void skiff_psp_ui_start(skiff_psp_ui *ui, intraFont *font) {
    ui->font = font;
    ui->draw_buffer = 0;
    ui->confirm_is_cross = skiff_psp_ui_confirm_is_cross();
    sceGuInit();
    sceGuStart(GU_DIRECT, display_list);
    sceGuDrawBuffer(GU_PSM_8888, (void *)0, SKIFF_PSP_UI_BUFFER_WIDTH);
    sceGuDispBuffer(SKIFF_PSP_UI_SCREEN_WIDTH, SKIFF_PSP_UI_SCREEN_HEIGHT,
                    (void *)FRAME_BUFFER_BYTES, SKIFF_PSP_UI_BUFFER_WIDTH);
    sceGuOffset(GU_VIRTUAL_CENTRE - SKIFF_PSP_UI_SCREEN_WIDTH / 2,
                GU_VIRTUAL_CENTRE - SKIFF_PSP_UI_SCREEN_HEIGHT / 2);
    sceGuViewport(GU_VIRTUAL_CENTRE, GU_VIRTUAL_CENTRE, SKIFF_PSP_UI_SCREEN_WIDTH,
                  SKIFF_PSP_UI_SCREEN_HEIGHT);
    sceGuScissor(0, 0, SKIFF_PSP_UI_SCREEN_WIDTH, SKIFF_PSP_UI_SCREEN_HEIGHT);
    sceGuEnable(GU_SCISSOR_TEST);
    sceGuDisable(GU_DEPTH_TEST);
    sceGuEnable(GU_BLEND);
    sceGuBlendFunc(GU_ADD, GU_SRC_ALPHA, GU_ONE_MINUS_SRC_ALPHA, 0, 0);
    sceGuFinish();
    sceGuSync(GU_SYNC_FINISH, GU_SYNC_WHAT_DONE);
    sceDisplayWaitVblankStart();
    sceGuDisplay(GU_TRUE);
}

void skiff_psp_ui_stop(skiff_psp_ui *ui) {
    (void)ui;
    sceGuDisplay(GU_FALSE);
    sceGuTerm();
}

void skiff_psp_ui_begin_frame(skiff_psp_ui *ui) {
    (void)ui;
    sceGuStart(GU_DIRECT, display_list);
    sceGuClearColor(SKIFF_PSP_UI_COLOUR_BACKGROUND);
    sceGuClear(GU_COLOR_BUFFER_BIT);
}

void skiff_psp_ui_end_frame(skiff_psp_ui *ui) {
    (void)ui;
    flush_rects();
    sceGuFinish();
    sceGuSync(GU_SYNC_FINISH, GU_SYNC_WHAT_DONE);
}

void skiff_psp_ui_wait(void) { sceDisplayWaitVblankStart(); }

void skiff_psp_ui_present(skiff_psp_ui *ui) {
    skiff_psp_ui_wait();
    sceGuSwapBuffers();
    ui->draw_buffer ^= 1;
}

const uint32_t *skiff_psp_ui_drawn_frame(const skiff_psp_ui *ui) {
    const uintptr_t vram = (uintptr_t)sceGeEdramGetAddr() | PSP_UNCACHED_BIT;
    return (const uint32_t *)(vram + (uintptr_t)ui->draw_buffer * FRAME_BUFFER_BYTES);
}

/* ---- Geometry ---- */

/*
 * Draws vertices written to GU memory. The GE reads RAM, not the CPU's data cache, so they are
 * written back first; and intraFont turns the depth test back on after every print with no depth
 * buffer, which on hardware discards geometry drawn after text (PPSSPP lets it through).
 */
static void draw_vertices(int primitive, ui_vertex *vertices, int count) {
    sceKernelDcacheWritebackRange(vertices, (unsigned int)count * sizeof(ui_vertex));
    sceGuDisable(GU_DEPTH_TEST);
    sceGuDisable(GU_TEXTURE_2D);
    sceGuDrawArray(primitive, GU_COLOR_8888 | GU_VERTEX_16BIT | GU_TRANSFORM_2D, count, NULL,
                   vertices);
    sceGuEnable(GU_TEXTURE_2D);
}

static ui_vertex vertex(unsigned int colour, int x, int y) {
    const ui_vertex v = {colour, (short)x, (short)y, 0};
    return v;
}

static void flush_rects(void) {
    if (rect_count) {
        /* Opaque bands and card backgrounds need no framebuffer reads. */
        if (!rect_blend) {
            sceGuDisable(GU_BLEND);
        }
        draw_vertices(GU_SPRITES, rects, 2 * rect_count);
        if (!rect_blend) {
            sceGuEnable(GU_BLEND);
        }
        rect_count = 0;
        rect_blend = 0;
    }
}

void skiff_psp_ui_rect(const skiff_psp_ui *ui, int x, int y, int width, int height,
                       unsigned int colour) {
    (void)ui;
    if (!rect_count) {
        rects = sceGuGetMemory((int)(2 * BATCH_RECTS * sizeof(ui_vertex)));
    }
    rect_blend |= (colour >> 24) != 255;
    rects[2 * rect_count] = vertex(colour, x, y);
    rects[2 * rect_count + 1] = vertex(colour, x + width, y + height);
    if (++rect_count == BATCH_RECTS) {
        flush_rects();
    }
}

void skiff_psp_ui_patches(int x, int y, const skiff_psp_patch *patches, size_t count) {
    flush_rects();
    ui_vertex *vertices = sceGuGetMemory((int)(2 * count * sizeof(ui_vertex)));
    for (size_t i = 0; i < count; i++) {
        const skiff_psp_patch *p = &patches[i];
        vertices[2 * i] = vertex(p->colour, x + p->x, y + p->y);
        vertices[2 * i + 1] = vertex(p->colour, x + p->x + p->w, y + p->y + p->h);
    }
    draw_vertices(GU_SPRITES, vertices, (int)(2 * count));
}

/* A textured sprite's corner: 16-bit texel and screen coordinates (GU_TRANSFORM_2D). */
typedef struct ui_texture_vertex {
    unsigned short u;
    unsigned short v;
    short x;
    short y;
    short z;
} ui_texture_vertex;

void skiff_psp_ui_publish(const skiff_cover *cover) {
    sceKernelDcacheWritebackRange(cover->pixels, sizeof cover->pixels);
}
void skiff_psp_ui_cover(const skiff_psp_ui *ui, int x, int y, const skiff_cover *cover) {
    (void)ui;
    if (cover) {
        skiff_psp_ui_scaled(ui, x, y, cover->width, cover->height, cover);
    }
}
void skiff_psp_ui_scaled(const skiff_psp_ui *ui, int x, int y, int w, int h,
                         const skiff_cover *cover) {
    (void)ui;
    if (cover == NULL || cover->width == 0 || cover->height == 0) {
        return;
    }
    flush_rects();
    /* Narrow spans improve texture locality on the GE. Split only at 1:1
     * horizontally to keep sampling identical at the edges of scaled cards. */
    const int span = w == cover->width ? 32 : cover->width;
    const int count = 2 * ((cover->width + span - 1) / span);
    ui_texture_vertex *vertices = sceGuGetMemory((int)((size_t)count * sizeof *vertices));
    for (int i = 0; i < count; i += 2) {
        int left = (i / 2) * span;
        int right = left + span;
        if (right > cover->width) {
            right = cover->width;
        }
        vertices[i] = (ui_texture_vertex){(unsigned short)left, 0, (short)(x + left), (short)y, 0};
        vertices[i + 1] =
            (ui_texture_vertex){(unsigned short)right, cover->height,
                                (short)(x + (count == 2 ? w : right)), (short)(y + h), 0};
    }
    sceKernelDcacheWritebackRange(vertices, (unsigned int)count * sizeof *vertices);
    sceGuDisable(GU_DEPTH_TEST);
    sceGuEnable(GU_TEXTURE_2D);
    /* A power-of-two texture as the GE requires, of which the cover's rows (SKIFF_COVER_WIDTH
     * apart) fill the top left: only the texels inside the sprite are read. */
    sceGuDisable(GU_BLEND);
    sceGuTexMode(GU_PSM_5650, 0, 0, 0);
    sceGuTexImage(0, COVER_TEXTURE_SIZE, COVER_TEXTURE_SIZE, SKIFF_COVER_WIDTH, cover->pixels);
    sceGuTexFunc(GU_TFX_REPLACE, GU_TCC_RGBA);
    sceGuTexFilter(GU_LINEAR, GU_LINEAR);
    sceGuDrawArray(GU_SPRITES, GU_TEXTURE_16BIT | GU_VERTEX_16BIT | GU_TRANSFORM_2D, count, NULL,
                   vertices);
    /* intraFont sets its own texture and mode for every print, but modulates its glyphs. */
    sceGuTexFunc(GU_TFX_MODULATE, GU_TCC_RGBA);
    sceGuEnable(GU_BLEND);
}

void skiff_psp_ui_backdrop(const skiff_psp_ui *ui) {
    skiff_psp_ui_rect(ui, 0, 0, SKIFF_PSP_UI_SCREEN_WIDTH, SKIFF_PSP_UI_SCREEN_HEIGHT,
                      SKIFF_PSP_UI_COLOUR_BACKDROP);
}

/* The '#' pixels of a SYMBOL_SIZE square at (left, top), one sprite each. */
static void draw_pixels(const skiff_ui_symbol_row *pixels, int left, int top, unsigned int colour) {
    int count = 0;
    for (int y = 0; y < SYMBOL_SIZE; y++) {
        for (int x = 0; x < SYMBOL_SIZE; x++) {
            count += pixels[y][x] == '#';
        }
    }
    flush_rects();
    ui_vertex *vertices = sceGuGetMemory((int)((size_t)count * 2 * sizeof(ui_vertex)));
    int at = 0;
    for (int y = 0; y < SYMBOL_SIZE; y++) {
        for (int x = 0; x < SYMBOL_SIZE; x++) {
            if (pixels[y][x] == '#') {
                vertices[at++] = vertex(colour, left + x, top + y);
                vertices[at++] = vertex(colour, left + x + 1, top + y + 1);
            }
        }
    }
    draw_vertices(GU_SPRITES, vertices, at);
}

/* The symbol of a face button, in its colour, or a d-pad arrow, dim, in a SYMBOL_SIZE square at
 * (left, top), pixel by pixel (skiff_ui_symbol_pixels()): every corner and end is drawn, which
 * lines would leave out. */
static void draw_symbol(unsigned button, int left, int top) {
    const skiff_ui_symbol_row *pixels = skiff_ui_symbol_pixels(button);
    if (pixels == NULL) {
        return;
    }
    const unsigned int colour = button == SKIFF_UI_BUTTON_CROSS      ? COLOUR_CROSS
                                : button == SKIFF_UI_BUTTON_CIRCLE   ? COLOUR_CIRCLE
                                : button == SKIFF_UI_BUTTON_TRIANGLE ? COLOUR_TRIANGLE
                                : button == SKIFF_UI_BUTTON_SQUARE   ? COLOUR_SQUARE
                                                                     : SKIFF_PSP_UI_COLOUR_DIM_TEXT;
    draw_pixels(pixels, left, top, colour);
}

/* ---- Text ---- */

/* Sets the style on the font and its fallbacks: a fallback draws characters with its own style. */
static void set_style(intraFont *font, float size, unsigned int colour, unsigned int options) {
    for (intraFont *styled = font; styled != NULL;
         styled = styled->altFont != font ? styled->altFont : NULL) {
        intraFontSetStyle(styled, size, colour, COLOUR_SHADOW, 0.0f, options);
    }
}

/* The firmware font uses UCS-2 internally. Widen short ASCII runs directly
 * and keep intraFont's UTF-8 conversion for all other strings. */
enum { SHORT_TEXT = 96 };
static int ascii_run(const char *text, unsigned short *out) {
    for (int i = 0; i < SHORT_TEXT; i++) {
        unsigned char ch = (unsigned char)text[i];
        if (ch >= 128) {
            return -1;
        }
        out[i] = ch;
        if (!ch) {
            return i;
        }
    }
    return -1;
}

static float print_aligned(const skiff_psp_ui *ui, int x, int y, float size, unsigned int colour,
                           unsigned int align, const char *text) {
    if (ui->font == NULL || text == NULL || !*text) {
        return (float)x;
    }
    flush_rects();
    set_style(ui->font, size, colour, align);
    unsigned short run[SHORT_TEXT];
    int length = ascii_run(text, run);
    if (length > 0) {
        return intraFontPrintUCS2Ex(ui->font, (float)x, (float)y, run, length);
    }
    return intraFontPrint(ui->font, (float)x, (float)y, text);
}

void skiff_psp_ui_text(const skiff_psp_ui *ui, int x, int y, float size, unsigned int colour,
                       const char *text) {
    (void)print_aligned(ui, x, y, size, colour, INTRAFONT_ALIGN_LEFT, text);
}

float skiff_psp_ui_measure(void *style, const char *text) {
    const skiff_psp_ui_style *text_style = style;
    if (text_style == NULL || text_style->ui == NULL || text_style->ui->font == NULL ||
        text == NULL) {
        return 0.0f;
    }
    set_style(text_style->ui->font, text_style->size, SKIFF_PSP_UI_COLOUR_TEXT,
              INTRAFONT_ALIGN_LEFT);
    unsigned short run[SHORT_TEXT];
    int length = ascii_run(text, run);
    if (length > 0) {
        return intraFontMeasureTextUCS2Ex(text_style->ui->font, run, length);
    }
    return intraFontMeasureText(text_style->ui->font, text);
}

/* ---- Header, footer, list, progress ---- */

void skiff_psp_ui_header(const skiff_psp_ui *ui, const char *title, const char *status) {
    int brand = title && strcmp(title, "Skiff") == 0;
    if (brand) {
        for (int i = 1; i <= 11; i++) {
            skiff_psp_ui_rect(ui, 20 - i * 2 / 3, 2 + i, 1 + i * 2 / 3, 1, 0xff3a83e8U);
            if (i > 3) {
                skiff_psp_ui_rect(ui, 22, 2 + i, 1 + (i - 3) / 2, 1, SKIFF_PSP_UI_COLOUR_TEXT);
            }
        }
        skiff_psp_ui_rect(ui, 12, 15, 16, 1, 0xffdce450U);
        skiff_psp_ui_rect(ui, 14, 16, 12, 2, 0xffdce450U);
    }
    (void)print_aligned(ui, brand ? 34 : SKIFF_PSP_UI_MARGIN, TITLE_BASELINE,
                        SKIFF_PSP_UI_TITLE_SIZE, SKIFF_PSP_UI_COLOUR_TEXT, INTRAFONT_ALIGN_LEFT,
                        title);
    if (status != NULL) {
        (void)print_aligned(ui, SKIFF_PSP_UI_SCREEN_WIDTH - SKIFF_PSP_UI_MARGIN, TITLE_BASELINE,
                            SKIFF_PSP_UI_HINT_SIZE, SKIFF_PSP_UI_COLOUR_DIM_TEXT,
                            INTRAFONT_ALIGN_RIGHT, status);
    }
    skiff_psp_ui_rect(ui, 0, RULE_Y, SKIFF_PSP_UI_SCREEN_WIDTH, 1, SKIFF_PSP_UI_COLOUR_RULE);
    skiff_psp_ui_rect(ui, 12, RULE_Y, 24, 2, 0xff3a83e8U);
}

/* The button with a symbol an action is on, or 0 for one shown by name. */
static unsigned symbol_button(const skiff_psp_ui *ui, unsigned action) {
    switch (action) {
    case SKIFF_UI_ACTION_CONFIRM:
        return ui->confirm_is_cross ? SKIFF_UI_BUTTON_CROSS : SKIFF_UI_BUTTON_CIRCLE;
    case SKIFF_UI_ACTION_BACK:
        return ui->confirm_is_cross ? SKIFF_UI_BUTTON_CIRCLE : SKIFF_UI_BUTTON_CROSS;
    case SKIFF_UI_ACTION_MENU:
        return SKIFF_UI_BUTTON_TRIANGLE;
    case SKIFF_UI_ACTION_EXTRA:
        return SKIFF_UI_BUTTON_SQUARE;
    case SKIFF_UI_ACTION_UP:
        return SKIFF_UI_BUTTON_UP;
    case SKIFF_UI_ACTION_DOWN:
        return SKIFF_UI_BUTTON_DOWN;
    default:
        return 0;
    }
}

/* The name a button without a symbol goes by in the hints. */
static const char *button_name(unsigned action) {
    switch (action) {
    case SKIFF_UI_ACTION_PAGE_UP:
        return "L";
    case SKIFF_UI_ACTION_PAGE_DOWN:
        return "R";
    case SKIFF_UI_ACTION_START:
        return "START";
    case SKIFF_UI_ACTION_SELECT:
        return "SELECT";
    default:
        return "?";
    }
}

void skiff_psp_ui_symbol(const skiff_psp_ui *ui, unsigned action, int x, int y) {
    const unsigned button = symbol_button(ui, action);
    if (button != 0) {
        draw_symbol(button, x, y - SYMBOL_RISE);
    }
}

/* A hint for scrolling, led by both arrows. */
#define SCROLL_ACTIONS (SKIFF_UI_ACTION_UP | SKIFF_UI_ACTION_DOWN)

void skiff_psp_ui_footer(const skiff_psp_ui *ui, const skiff_psp_ui_hint *hints, size_t count,
                         int details, int highlight_confirm) {
    skiff_psp_ui_rect(ui, 0, FOOTER_RULE_Y, SKIFF_PSP_UI_SCREEN_WIDTH, 1, SKIFF_PSP_UI_COLOUR_RULE);
    float x = (float)SKIFF_PSP_UI_MARGIN;
    for (size_t i = 0; hints != NULL && i < count; i++) {
        /* Reserve room for the longest Spanish primary label. The remaining
         * controls stay in place as online details and actions arrive. */
        if (details && count > 1) {
            switch (hints[i].action) {
            case SKIFF_UI_ACTION_MENU:
                x = 152.0f;
                break;
            case SKIFF_UI_ACTION_EXTRA:
                x = 256.0f;
                break;
            case SKIFF_UI_ACTION_BACK:
                x = 384.0f;
                break;
            default:
                break;
            }
        }
        if (highlight_confirm && hints[i].action == SKIFF_UI_ACTION_CONFIRM) {
            skiff_psp_ui_rect(ui, 8, FOOTER_RULE_Y + 1, 136, 17, SKIFF_PSP_UI_COLOUR_SELECTION);
            skiff_psp_ui_rect(ui, 8, FOOTER_RULE_Y + 1, 2, 17, 0xffdce450U);
        }
        if (hints[i].action == SCROLL_ACTIONS) {
            skiff_psp_ui_symbol(ui, SKIFF_UI_ACTION_UP, (int)x, FOOTER_BASELINE);
            x += (float)SYMBOL_SIZE;
            skiff_psp_ui_symbol(ui, SKIFF_UI_ACTION_DOWN, (int)x, FOOTER_BASELINE);
            x += (float)SKIFF_PSP_UI_SYMBOL_WIDTH;
        } else if (symbol_button(ui, hints[i].action) != 0) {
            skiff_psp_ui_symbol(ui, hints[i].action, (int)x, FOOTER_BASELINE);
            x += (float)SKIFF_PSP_UI_SYMBOL_WIDTH;
        } else {
            x = print_aligned(ui, (int)x, FOOTER_BASELINE, SKIFF_PSP_UI_HINT_SIZE,
                              SKIFF_PSP_UI_COLOUR_DIM_TEXT, INTRAFONT_ALIGN_LEFT,
                              button_name(hints[i].action)) +
                (float)SYMBOL_GAP;
        }
        x = print_aligned(ui, (int)x, FOOTER_BASELINE, SKIFF_PSP_UI_HINT_SIZE,
                          SKIFF_PSP_UI_COLOUR_TEXT, INTRAFONT_ALIGN_LEFT, hints[i].label) +
            (float)HINT_GAP;
    }
}

void skiff_psp_ui_rows(const skiff_psp_ui *ui, const skiff_ui_list *list, int y,
                       skiff_psp_ui_row_fn row, void *row_ctx) {
    if (list == NULL || row == NULL) {
        return;
    }
    const int track_height = (int)list->rows * SKIFF_PSP_UI_ROW_HEIGHT;
    int gaps = 0;
    for (size_t shown = 0; shown < list->rows && list->first + shown < list->count; shown++) {
        const size_t index = list->first + shown;
        skiff_psp_ui_row item = {NULL, NULL, 0, 0, 0};
        row(row_ctx, index, &item);
        if (shown > 0) {
            gaps += item.gap_above;
        }
        const int top = y + (int)shown * SKIFF_PSP_UI_ROW_HEIGHT + gaps;
        if (index == list->selected) {
            skiff_psp_ui_rect(ui, 0, top, SKIFF_PSP_UI_SCREEN_WIDTH - LIST_TEXT_RIGHT,
                              SKIFF_PSP_UI_ROW_HEIGHT, SKIFF_PSP_UI_COLOUR_SELECTION);
            skiff_psp_ui_rect(ui, 3, top, 3, SKIFF_PSP_UI_ROW_HEIGHT, 0xffdce450U);
        }
        const unsigned int colour =
            item.dim ? SKIFF_PSP_UI_COLOUR_DIM_TEXT : SKIFF_PSP_UI_COLOUR_TEXT;
        skiff_psp_ui_text(ui, SKIFF_PSP_UI_MARGIN, top + ROW_BASELINE, SKIFF_PSP_UI_TEXT_SIZE,
                          colour, item.label);
        if (item.detail != NULL && item.detail[0] != '\0') {
            (void)print_aligned(ui, SKIFF_PSP_UI_SCREEN_WIDTH - LIST_TEXT_RIGHT - SCROLL_BAR_RIGHT,
                                top + ROW_BASELINE, SKIFF_PSP_UI_TEXT_SIZE,
                                item.attention ? SKIFF_PSP_UI_COLOUR_ATTENTION
                                               : SKIFF_PSP_UI_COLOUR_DIM_TEXT,
                                INTRAFONT_ALIGN_RIGHT, item.detail);
        }
    }
    if (list->count <= list->rows) {
        return;
    }
    const int track_x = SKIFF_PSP_UI_SCREEN_WIDTH - SCROLL_BAR_RIGHT - SCROLL_BAR_WIDTH;
    int thumb = (int)((size_t)track_height * list->rows / list->count);
    if (thumb < SCROLL_THUMB_MIN) {
        thumb = SCROLL_THUMB_MIN;
    }
    const int thumb_top =
        y + (int)((size_t)(track_height - thumb) * list->first / (list->count - list->rows));
    skiff_psp_ui_rect(ui, track_x, y, SCROLL_BAR_WIDTH, track_height, SKIFF_PSP_UI_COLOUR_BAR);
    skiff_psp_ui_rect(ui, track_x, thumb_top, SCROLL_BAR_WIDTH, thumb,
                      SKIFF_PSP_UI_COLOUR_DIM_TEXT);
}

/* A plain list is rows with only a label. */
typedef struct label_rows {
    skiff_psp_ui_label_fn label;
    void *ctx;
} label_rows;

static void label_row(void *ctx, size_t index, skiff_psp_ui_row *row) {
    const label_rows *rows = ctx;
    row->label = rows->label(rows->ctx, index);
}

void skiff_psp_ui_list(const skiff_psp_ui *ui, const skiff_ui_list *list, int y,
                       skiff_psp_ui_label_fn label, void *label_ctx) {
    if (label == NULL) {
        return;
    }
    label_rows rows = {label, label_ctx};
    skiff_psp_ui_rows(ui, list, y, label_row, &rows);
}

void skiff_psp_ui_qr(const skiff_psp_ui *ui, int x, int y, int scale, const skiff_ui_qr *qr) {
    if (qr == NULL || qr->size <= 0 || scale <= 0) {
        return;
    }
    const int side = (qr->size + 2 * SKIFF_UI_QR_QUIET_ZONE) * scale;
    skiff_psp_ui_rect(ui, x, y, side, side, SKIFF_PSP_UI_COLOUR_QR_LIGHT);
    const int left = x + SKIFF_UI_QR_QUIET_ZONE * scale;
    const int top = y + SKIFF_UI_QR_QUIET_ZONE * scale;
    /* One sprite per run of dark modules in a row: a few hundred for a pairing address. */
    for (int row = 0; row < qr->size; row++) {
        int column = 0;
        while (column < qr->size) {
            if (!skiff_ui_qr_dark(qr, column, row)) {
                column++;
                continue;
            }
            const int start = column;
            while (column < qr->size && skiff_ui_qr_dark(qr, column, row)) {
                column++;
            }
            skiff_psp_ui_rect(ui, left + start * scale, top + row * scale, (column - start) * scale,
                              scale, SKIFF_PSP_UI_COLOUR_QR_DARK);
        }
    }
}

void skiff_psp_ui_progress_bar(const skiff_psp_ui *ui, int x, int y, int width, int height,
                               unsigned percent) {
    if (percent > PERCENT_FULL) {
        percent = PERCENT_FULL;
    }
    skiff_psp_ui_rect(ui, x, y, width, height, SKIFF_PSP_UI_COLOUR_BAR);
    const int filled = (int)((unsigned)width * percent / PERCENT_FULL);
    if (filled > 0) {
        skiff_psp_ui_rect(ui, x, y, filled, height, SKIFF_PSP_UI_COLOUR_BAR_FILL);
    }
}
