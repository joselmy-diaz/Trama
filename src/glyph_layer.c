// Letras ya dibujadas y bloques de texto compuestos (glyph_layer.h).
#include "glyph_layer.h"

#include <stdlib.h>
#include <string.h>

// Lo que se guarda como mucho; al pasarse se empieza de cero en el siguiente
// fotograma (una terminal normal usa unos cientos de KB).
#define MASKS_MAX_BYTES (8u * 1024u * 1024u)

struct GlyphMask {
    int x, y, width, height;   // desde el origen de la letra; sin tinta: 0
    uint8_t alpha[];
};

typedef struct {
    GlyphKey key;
    GlyphMask *mask;           // NULL: libre
} Slot;

typedef struct {
    const GlyphMask *mask;     // NULL: un rectángulo
    int x0, y0, x1, y1;
    Clay_Color color;
} Op;

// Un bloque cerrado: sus piezas en `ops` y su sitio en la escena.
typedef struct {
    Tvg_Paint picture;
    size_t first, end;
    int clip[4];
} Block;

struct GlyphLayer {
    Slot *slots;
    size_t slot_count, used, bytes;
    float scale;
    // Donde se dibuja cada letra nueva.
    Tvg_Canvas canvas;
    uint32_t *scratch;
    int scratch_width, scratch_height;
    // Los bloques del fotograma (el abierto, detrás del último) y donde se componen.
    Block *blocks;
    size_t block_count, block_capacity;
    Op *ops;
    size_t op_count, op_capacity;
    bool failed;
    uint32_t *pixels;
    size_t pixel_capacity;
};

GlyphLayer *glyph_layer_new(void) {
    return calloc(1, sizeof(GlyphLayer));
}

static void forget_masks(GlyphLayer *layer) {
    for (size_t i = 0; i < layer->slot_count; i++) free(layer->slots[i].mask);
    free(layer->slots);
    layer->slots = NULL;
    layer->slot_count = layer->used = layer->bytes = 0;
}

void glyph_layer_free(GlyphLayer *layer) {
    if (!layer) return;
    forget_masks(layer);
    if (layer->canvas) tvg_canvas_destroy(layer->canvas);
    free(layer->scratch);
    free(layer->ops);
    free(layer->blocks);
    free(layer->pixels);
    free(layer);
}

void glyph_layer_begin(GlyphLayer *layer, float scale) {
    layer->op_count = layer->block_count = 0;
    layer->failed = false;
    if (scale != layer->scale || layer->bytes > MASKS_MAX_BYTES) forget_masks(layer);
    layer->scale = scale;
}

// ---------------------------------------------------------------- las letras

static uint64_t key_hash(const GlyphKey *key) {
    uint64_t words[sizeof *key / 8];
    _Static_assert(sizeof *key % 8 == 0, "GlyphKey se compara y se mezcla de 8 en 8 bytes");
    memcpy(words, key, sizeof words);
    uint64_t h = 0x9e3779b97f4a7c15ull;
    for (size_t i = 0; i < sizeof words / sizeof words[0]; i++) {
        h = (h ^ words[i]) * 0xff51afd7ed558ccdull;
        h ^= h >> 32;
    }
    return h;
}

static Slot *find_slot(Slot *slots, size_t count, const GlyphKey *key) {
    size_t at = (size_t)key_hash(key) & (count - 1);
    while (slots[at].mask && memcmp(&slots[at].key, key, sizeof *key) != 0) at = (at + 1) & (count - 1);
    return &slots[at];
}

const GlyphMask *glyph_layer_find(GlyphLayer *layer, const GlyphKey *key) {
    return layer->slot_count ? find_slot(layer->slots, layer->slot_count, key)->mask : NULL;
}

static bool grow_slots(GlyphLayer *layer) {
    if (layer->used * 2 < layer->slot_count) return true;
    size_t count = layer->slot_count ? layer->slot_count * 2 : 512;
    Slot *slots = calloc(count, sizeof *slots);
    if (!slots) return false;
    for (size_t i = 0; i < layer->slot_count; i++) {
        if (layer->slots[i].mask) *find_slot(slots, count, &layer->slots[i].key) = layer->slots[i];
    }
    free(layer->slots);
    layer->slots = slots;
    layer->slot_count = count;
    return true;
}

// El lienzo de las letras, con al menos este tamaño.
static bool ready_scratch(GlyphLayer *layer, int width, int height) {
    if (!layer->canvas && !(layer->canvas = tvg_swcanvas_create(TVG_ENGINE_OPTION_DEFAULT))) return false;
    if (width <= layer->scratch_width && height <= layer->scratch_height) return true;
    if (width < layer->scratch_width) width = layer->scratch_width;
    if (height < layer->scratch_height) height = layer->scratch_height;
    uint32_t *pixels = malloc((size_t)width * (size_t)height * sizeof *pixels);
    if (!pixels) return false;
    if (tvg_swcanvas_set_target(layer->canvas, pixels, (uint32_t)width, (uint32_t)width, (uint32_t)height,
                                TVG_COLORSPACE_ARGB8888) != TVG_RESULT_SUCCESS) {
        free(pixels);
        return false;
    }
    free(layer->scratch);
    layer->scratch = pixels;
    layer->scratch_width = width;
    layer->scratch_height = height;
    return true;
}

// Lo pintado en el lienzo, recortado a su tinta.
static GlyphMask *take_mask(const GlyphLayer *layer, int left, int top, int width, int height) {
    int x0 = width, y0 = height, x1 = 0, y1 = 0;
    for (int y = 0; y < height; y++) {
        const uint32_t *row = layer->scratch + (size_t)y * (size_t)layer->scratch_width;
        for (int x = 0; x < width; x++) {
            if (!(row[x] >> 24)) continue;
            if (x < x0) x0 = x;
            if (x >= x1) x1 = x + 1;
            if (y < y0) y0 = y;
            y1 = y + 1;
        }
    }
    if (x1 <= x0) x0 = x1 = y0 = y1 = 0;
    int w = x1 - x0, h = y1 - y0;
    GlyphMask *mask = malloc(sizeof *mask + (size_t)w * (size_t)h);
    if (!mask) return NULL;
    mask->x = x0 - left;
    mask->y = y0 - top;
    mask->width = w;
    mask->height = h;
    for (int y = 0; y < h; y++) {
        const uint32_t *row = layer->scratch + (size_t)(y0 + y) * (size_t)layer->scratch_width + x0;
        for (int x = 0; x < w; x++) mask->alpha[y * w + x] = (uint8_t)(row[x] >> 24);
    }
    return mask;
}

const GlyphMask *glyph_layer_add(GlyphLayer *layer, const GlyphKey *key, Tvg_Paint paint, int left, int top,
                                 int width, int height) {
    Tvg_Paint scene = tvg_scene_new();
    if (!scene || !ready_scratch(layer, width, height) || !grow_slots(layer)) {
        tvg_paint_rel(paint);
        if (scene) tvg_paint_rel(scene);
        return NULL;
    }
    tvg_paint_scale(scene, layer->scale);
    tvg_scene_add(scene, paint);
    if (tvg_canvas_add(layer->canvas, scene) != TVG_RESULT_SUCCESS) {
        tvg_paint_rel(scene);
        return NULL;
    }
    bool drawn = tvg_canvas_draw(layer->canvas, true) == TVG_RESULT_SUCCESS;
    drawn = tvg_canvas_sync(layer->canvas) == TVG_RESULT_SUCCESS && drawn;
    GlyphMask *mask = drawn ? take_mask(layer, left, top, width, height) : NULL;
    tvg_canvas_remove(layer->canvas, scene);
    if (!mask) return NULL;
    *find_slot(layer->slots, layer->slot_count, key) = (Slot){ *key, mask };
    layer->used++;
    layer->bytes += sizeof(Slot) + sizeof *mask + (size_t)mask->width * (size_t)mask->height;
    return mask;
}

// ---------------------------------------------------------------- el bloque

bool glyph_layer_open(const GlyphLayer *layer) {
    return layer->op_count > (layer->block_count ? layer->blocks[layer->block_count - 1].end : 0);
}

static void push(GlyphLayer *layer, Op op) {
    if (op.x1 <= op.x0 || op.y1 <= op.y0 || op.color.a < 0.5f) return;
    if (layer->op_count == layer->op_capacity) {
        size_t capacity = layer->op_capacity ? layer->op_capacity * 2 : 1024;
        Op *grown = realloc(layer->ops, capacity * sizeof *grown);
        if (!grown) {
            layer->failed = true;
            return;
        }
        layer->ops = grown;
        layer->op_capacity = capacity;
    }
    layer->ops[layer->op_count++] = op;
}

void glyph_layer_put(GlyphLayer *layer, const GlyphMask *mask, int x, int y, Clay_Color color) {
    x += mask->x;
    y += mask->y;
    push(layer, (Op){ mask, x, y, x + mask->width, y + mask->height, color });
}

void glyph_layer_rect(GlyphLayer *layer, int x0, int y0, int x1, int y1, Clay_Color color) {
    push(layer, (Op){ NULL, x0, y0, x1, y1, color });
}

// Dos canales a la vez (0x00XX00XX) por `amount` / 255, redondeado.
static inline uint32_t scale_pair(uint32_t pair, uint32_t amount) {
    uint32_t v = pair * amount + 0x00800080u;
    return ((v + ((v >> 8) & 0x00FF00FFu)) >> 8) & 0x00FF00FFu;
}

// `color` (opaco, 0xFFxxxxxx) con cobertura `alpha` encima de `under`
// (premultiplicado).
static inline uint32_t blend(uint32_t color, uint32_t alpha, uint32_t under) {
    uint32_t rest = 255 - alpha;
    uint32_t low = scale_pair(color & 0x00FF00FFu, alpha) + scale_pair(under & 0x00FF00FFu, rest);
    uint32_t high = scale_pair(color >> 8 & 0x00FF00FFu, alpha) + scale_pair(under >> 8 & 0x00FF00FFu, rest);
    return low | high << 8;
}

static void draw_op(const Op *op, uint32_t *pixels, const int box[4], bool gpu) {
    int x0 = op->x0 > box[0] ? op->x0 : box[0], x1 = op->x1 < box[2] ? op->x1 : box[2];
    int y0 = op->y0 > box[1] ? op->y0 : box[1], y1 = op->y1 < box[3] ? op->y1 : box[3];
    if (x1 <= x0) return;
    uint32_t r = (uint8_t)op->color.r, g = (uint8_t)op->color.g, b = (uint8_t)op->color.b;
    uint32_t color = 0xFF000000u | (gpu ? b << 16 | g << 8 | r : r << 16 | g << 8 | b);
    uint32_t opacity = op->color.a >= 255.0f ? 255 : (uint32_t)op->color.a;
    size_t stride = (size_t)(box[2] - box[0]);
    for (int y = y0; y < y1; y++) {
        uint32_t *restrict out = pixels + (size_t)(y - box[1]) * stride + (size_t)(x0 - box[0]);
        int count = x1 - x0;
        if (!op->mask) {
            if (opacity == 255) for (int i = 0; i < count; i++) out[i] = color;
            else for (int i = 0; i < count; i++) out[i] = blend(color, opacity, out[i]);
            continue;
        }
        const uint8_t *alpha = op->mask->alpha + (size_t)(y - op->y0) * (size_t)op->mask->width + (size_t)(x0 - op->x0);
        // Sin saltos, para que el compilador haga varios píxeles a la vez.
        if (opacity == 255) for (int i = 0; i < count; i++) out[i] = blend(color, alpha[i], out[i]);
        else for (int i = 0; i < count; i++) out[i] = blend(color, (alpha[i] * opacity + 127) / 255, out[i]);
    }
}

bool glyph_layer_close(GlyphLayer *layer, Tvg_Paint parent, const int clip[4]) {
    size_t first = layer->block_count ? layer->blocks[layer->block_count - 1].end : 0;
    if (layer->failed) return false;
    if (layer->op_count == first) return true;
    if (layer->block_count == layer->block_capacity) {
        size_t capacity = layer->block_capacity ? layer->block_capacity * 2 : 16;
        Block *grown = realloc(layer->blocks, capacity * sizeof *grown);
        if (!grown) return false;
        layer->blocks = grown;
        layer->block_capacity = capacity;
    }
    Tvg_Paint picture = tvg_picture_new();
    if (!picture) return false;
    tvg_scene_add(parent, picture);
    Block *block = &layer->blocks[layer->block_count++];
    *block = (Block){ .picture = picture, .first = first, .end = layer->op_count };
    memcpy(block->clip, clip, sizeof block->clip);
    return true;
}

static int max_int(int a, int b) { return a > b ? a : b; }
static int min_int(int a, int b) { return a < b ? a : b; }

static bool compose(GlyphLayer *layer, const Block *block, const int area[4], bool gpu) {
    int seen[4] = { max_int(block->clip[0], area[0]), max_int(block->clip[1], area[1]),
                    min_int(block->clip[2], area[2]), min_int(block->clip[3], area[3]) };
    int box[4] = { seen[2], seen[3], seen[0], seen[1] };
    for (size_t i = block->first; i < block->end; i++) {
        const Op *op = &layer->ops[i];
        if (op->x0 >= seen[2] || op->x1 <= seen[0] || op->y0 >= seen[3] || op->y1 <= seen[1]) continue;
        box[0] = min_int(box[0], op->x0);
        box[1] = min_int(box[1], op->y0);
        box[2] = max_int(box[2], op->x1);
        box[3] = max_int(box[3], op->y1);
    }
    box[0] = max_int(box[0], seen[0]);
    box[1] = max_int(box[1], seen[1]);
    box[2] = min_int(box[2], seen[2]);
    box[3] = min_int(box[3], seen[3]);
    if (box[2] <= box[0] || box[3] <= box[1]) return true;
    size_t width = (size_t)(box[2] - box[0]), height = (size_t)(box[3] - box[1]), size = width * height;
    if (size > layer->pixel_capacity) {
        uint32_t *pixels = malloc(size * sizeof *pixels);
        if (!pixels) return false;
        free(layer->pixels);
        layer->pixels = pixels;
        layer->pixel_capacity = size;
    }
    memset(layer->pixels, 0, size * sizeof *layer->pixels);
    for (size_t i = block->first; i < block->end; i++) draw_op(&layer->ops[i], layer->pixels, box, gpu);
    // Se copia: la escena vive hasta que se dibuja otra, y `pixels` se reutiliza.
    if (tvg_picture_load_raw(block->picture, layer->pixels, (uint32_t)width, (uint32_t)height,
                             gpu ? TVG_COLORSPACE_ABGR8888 : TVG_COLORSPACE_ARGB8888, true) != TVG_RESULT_SUCCESS) {
        return false;
    }
    float unit = 1.0f / layer->scale;
    Tvg_Matrix matrix = { unit, 0.0f, (float)box[0] * unit, 0.0f, unit, (float)box[1] * unit, 0.0f, 0.0f, 1.0f };
    tvg_paint_set_transform(block->picture, &matrix);
    return true;
}

bool glyph_layer_compose(GlyphLayer *layer, const int area[4], bool gpu) {
    bool done = true;
    for (size_t i = 0; i < layer->block_count; i++) done = compose(layer, &layer->blocks[i], area, gpu) && done;
    layer->block_count = layer->op_count = 0;
    return done;
}
