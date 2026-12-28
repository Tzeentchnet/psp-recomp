/* Draws a texture whose texels all differ through the software rasterizer and checks which texel
 * every pixel received. Nearest filtering must take the texel under the pixel centre, for sprites
 * and triangles alike: a 480x272 picture drawn as a triangle fan has to reach the screen unshifted,
 * without reading the row and column past its edge. */
#include "ge_shared.h"
#include "ge_tnl.h"
#include "perf_stats.h"
#include "platform.h"
#include "recomp.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum {
    TEXTURE_SIZE = 512,
    SCREEN_WIDTH = 480,
    SCREEN_HEIGHT = 272,
    FRAMEBUFFER_STRIDE = 512,
    TEST_VRAM_SPAN = SR_RAM_BASE - 0x04000000u,
    TEST_RAM_SIZE = 0x200000,
    TEST_VERTEX_ADDRESS = SR_RAM_BASE + 0x1000,
    TEST_TEXTURE_ADDRESS = SR_RAM_BASE + 0x10000,
    GE_COMMAND_PRIM = 0x04,
    THROUGH_VERTEX = 0x80011E, /* 16-bit UV, 8888 color, 16-bit XYZ, through mode */
    BACKGROUND = 0x345678,
    COLOR_MASK = 0xFFFFFF, /* the framebuffer's alpha byte holds stencil, which stays */
};

typedef struct Rect {
    int x0, y0, x1, y1;
} Rect;

uint8_t *g_mem;
uint8_t g_scratchpad[SR_SCRATCHPAD_SIZE];
volatile uint32_t sr_perf_alternate_mask;

static int s_failures;

void sr_oor(uint32_t address, uint32_t value, int store) {
    (void)value;
    (void)store;
    fprintf(stderr, "FAIL: out-of-range guest access at 0x%08x\n", address);
    s_failures++;
}

int sr_perf_enabled(void) {
    return 0;
}

SrPerfCategory sr_perf_switch(SrPerfCategory category) {
    return category;
}

void sr_perf_counter_add(SrPerfCounter counter, uint64_t value) {
    (void)counter;
    (void)value;
}

uint64_t sr_time_now(void) {
    return 0;
}

uint64_t sr_time_frequency(void) {
    return 1;
}

static uint32_t texel(int u, int v) {
    return (uint32_t)v << 10 | (uint32_t)u;
}

static uint32_t *framebuffer(void) {
    return (uint32_t *)SR_HOST(0x04000000u);
}

static void configure(void) {
    GeState *state = ge_state_ptr();
    memset(state, 0, sizeof(*state));
    state->vaddr = TEST_VERTEX_ADDRESS;
    state->vtype = THROUGH_VERTEX;
    state->fbw = FRAMEBUFFER_STRIDE;
    state->fbfmt = 3;
    state->shade_gouraud = 1;
    state->scis_x2 = SCREEN_WIDTH - 1;
    state->scis_y2 = SCREEN_HEIGHT - 1;
    state->maxz = 65535;
    state->tex_enable = 1;
    state->tex_addr = TEST_TEXTURE_ADDRESS;
    state->tex_fmt = 3;
    state->tex_bufw = TEXTURE_SIZE;
    state->tex_w = TEXTURE_SIZE;
    state->tex_h = TEXTURE_SIZE;
    state->tex_func = 3; /* replace */
    for (int i = 0; i < FRAMEBUFFER_STRIDE * SCREEN_HEIGHT; i++)
        framebuffer()[i] = BACKGROUND;
}

static void put_vertex(int index, int x, int y, int u, int v) {
    uint8_t *out = (uint8_t *)SR_HOST(TEST_VERTEX_ADDRESS) + index * 16;
    uint16_t uv[2] = {(uint16_t)u, (uint16_t)v};
    uint32_t color = 0xFFFFFFFFu;
    int16_t position[4] = {(int16_t)x, (int16_t)y, 0, 0};
    memcpy(out, uv, sizeof(uv));
    memcpy(out + 4, &color, sizeof(color));
    memcpy(out + 8, position, sizeof(position));
}

/* Corners: 0 = top left, 1 = top right, 2 = bottom left, 3 = bottom right. */
static void put_corner(int index, int corner, const Rect *screen, const Rect *uv) {
    int right = corner & 1, bottom = corner >> 1;
    put_vertex(
        index, right ? screen->x1 : screen->x0,
        bottom ? screen->y1 : screen->y0,
        right ? uv->x1 : uv->x0, bottom ? uv->y1 : uv->y0);
}

static void draw(GeTnlPrimitive primitive, const Rect *screen, const Rect *uv) {
    static const int sprite[] = {0, 3};
    static const int fan[] = {0, 1, 3, 2};
    static const int strip[] = {0, 1, 2, 3};
    static const int triangles[] = {0, 1, 2, 2, 1, 3};
    const int *corners;
    int count;
    switch (primitive) {
        case GE_TNL_SPRITES: corners = sprite; count = 2; break;
        case GE_TNL_TRIANGLE_FAN: corners = fan; count = 4; break;
        case GE_TNL_TRIANGLE_STRIP: corners = strip; count = 4; break;
        default: corners = triangles; count = 6; break;
    }
    configure();
    for (int i = 0; i < count; i++)
        put_corner(i, corners[i], screen, uv);
    ge_execute_op(
        (uint32_t)GE_COMMAND_PRIM << 24 | (uint32_t)primitive << 16 |
            (uint32_t)count,
        SR_RAM_BASE);
}

/* The texel under the centre of pixel index `pixel` of an edge, in exact arithmetic. */
static int expected_coordinate(int pixel, int pixels, int first, int last) {
    int numerator = first * 2 * pixels + (2 * pixel + 1) * (last - first);
    return numerator / (2 * pixels);
}

static void check_draw(const char *name, Rect screen, Rect uv) {
    static const struct {
        const char *name;
        GeTnlPrimitive primitive;
    } primitives[] = {
        {"sprite", GE_TNL_SPRITES},
        {"fan", GE_TNL_TRIANGLE_FAN},
        {"strip", GE_TNL_TRIANGLE_STRIP},
        {"triangles", GE_TNL_TRIANGLES},
    };
    for (size_t p = 0; p < sizeof(primitives) / sizeof(primitives[0]); p++) {
        int wrong = 0;
        draw(primitives[p].primitive, &screen, &uv);
        for (int y = 0; y < SCREEN_HEIGHT; y++) {
            for (int x = 0; x < SCREEN_WIDTH; x++) {
                uint32_t expected = BACKGROUND;
                if (x >= screen.x0 && x < screen.x1 &&
                    y >= screen.y0 && y < screen.y1) {
                    expected = texel(
                        expected_coordinate(
                            x - screen.x0, screen.x1 - screen.x0, uv.x0, uv.x1),
                        expected_coordinate(
                            y - screen.y0, screen.y1 - screen.y0, uv.y0, uv.y1));
                }
                uint32_t actual =
                    framebuffer()[y * FRAMEBUFFER_STRIDE + x] & COLOR_MASK;
                if (actual == expected) continue;
                if (!wrong++)
                    fprintf(
                        stderr,
                        "FAIL: %s, %s: pixel (%d,%d) is 0x%06x, expected 0x%06x\n",
                        name, primitives[p].name, x, y, actual, expected);
            }
        }
        if (wrong) {
            fprintf(stderr, "      %d wrong pixels\n", wrong);
            s_failures++;
        }
    }
}

int main(void) {
    uint8_t *memory = calloc(1, (size_t)TEST_VRAM_SPAN + TEST_RAM_SIZE);
    if (!memory) {
        fprintf(stderr, "FAIL: could not allocate guest memory\n");
        return 1;
    }
    g_mem = memory + TEST_VRAM_SPAN;
    uint32_t *texture = (uint32_t *)SR_HOST(TEST_TEXTURE_ADDRESS);
    for (int v = 0; v < TEXTURE_SIZE; v++)
        for (int u = 0; u < TEXTURE_SIZE; u++)
            texture[v * TEXTURE_SIZE + u] = texel(u, v);

    check_draw(
        "full-screen picture",
        (Rect){0, 0, SCREEN_WIDTH, SCREEN_HEIGHT},
        (Rect){0, 0, SCREEN_WIDTH, SCREEN_HEIGHT});
    check_draw("offset picture", (Rect){37, 21, 137, 98}, (Rect){200, 301, 300, 378});
    check_draw("doubled", (Rect){10, 20, 74, 84}, (Rect){5, 7, 37, 39});
    check_draw("one texel stretched", (Rect){0, 0, SCREEN_WIDTH, 40}, (Rect){9, 9, 10, 10});
    check_draw("reduced to a third", (Rect){40, 50, 60, 70}, (Rect){6, 12, 66, 72});
    check_draw("mirrored", (Rect){100, 100, 180, 160}, (Rect){80, 60, 0, 0});

    free(memory);
    if (s_failures) {
        fprintf(stderr, "GE sampling tests: %d failure(s)\n", s_failures);
        return 1;
    }
    printf("GE sampling tests passed\n");
    return 0;
}
