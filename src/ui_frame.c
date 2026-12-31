// Lo que dura un fotograma: la pila de elementos abiertos con sus claves
// (ui_tree), lo que se apunta para el renderer (ui_draws) y lo que entró
// (ui_frame).
#include "ui_internal.h"

#include "theme.h"

#include <stdlib.h>
#include <string.h>

UiFrame ui_frame;

// Lo que se apunta de un fotograma para el renderer (sombras, lienzos,
// transformaciones y salidas), en bloques que se reservan al hacer falta y
// se quedan para el siguiente. No se mueven: Clay guarda punteros a ellos.
#define FRAME_DRAW_BLOCK 128

void *ui_frame_draws_at(const FrameDraws *draws, size_t index) {
    return (char *)draws->blocks[index / FRAME_DRAW_BLOCK] + index % FRAME_DRAW_BLOCK * draws->item_size;
}

// Sitio para uno más, o NULL si no hay memoria.
void *ui_frame_draws_add(FrameDraws *draws) {
    size_t block = draws->count / FRAME_DRAW_BLOCK;
    if (block == draws->block_count) {
        void **grown = realloc(draws->blocks, (block + 1) * sizeof *grown);
        if (!grown) return NULL;
        draws->blocks = grown;
        if (!(grown[block] = malloc(FRAME_DRAW_BLOCK * draws->item_size))) return NULL;
        draws->block_count++;
    }
    return ui_frame_draws_at(draws, draws->count++);
}

static void frame_draws_free(FrameDraws *draws) {
    for (size_t i = 0; i < draws->block_count; i++) free(draws->blocks[i]);
    free(draws->blocks);
    draws->blocks = NULL;
    draws->block_count = draws->count = 0;
}

UiDraws ui_draws = {
    .canvas = { .item_size = sizeof(TramaCanvasDraw) },
    .checks = { .item_size = sizeof(CheckDraw) },
    .transforms = { .item_size = sizeof(TransformDraw) },
    .exits = { .item_size = sizeof(ExitDraw) },
    .shadows = { .item_size = sizeof(TramaShadowDraw) },
};

UiTree ui_tree;

OpenFrame *ui_top_frame(void) {
    if (!ui_tree.depth) return &ui_tree.root;
    return &ui_tree.frames[(ui_tree.depth < BACKDROP_MAX ? ui_tree.depth : BACKDROP_MAX) - 1];
}

Clay_Color ui_backdrop(void) { return ui_top_frame()->backdrop; }
float ui_inherited_opacity(void) { return ui_top_frame()->opacity; }

void ui_backdrop_push(Clay_Color background, float opacity, uint64_t key, bool replay) {
    Clay_Color effective = trama_color_over(background, ui_backdrop());
    const OpenFrame *outer = ui_top_frame();
    if (ui_tree.depth < BACKDROP_MAX) {
        ui_tree.frames[ui_tree.depth] = (OpenFrame){
            effective, opacity, key, 0, Clay_GetOpenElementId(), outer->z, outer->drag_owner, outer->lifted,
            replay, false, false, 0.0f, 0, outer->modal,
            outer->scroll, outer->area, outer->sized_width, outer->sized_height, UI_FREE_NO, UI_FREE_NO,
        };
    }
    ui_tree.depth++;
}

void ui_backdrop_pop(void) {
    if (ui_tree.depth) ui_tree.depth--;
}

// Se pregunta con el marco de quien lo contiene arriba.
UiFree ui_free_axis(const MarkupNode *node, const char *length, const Clay_ElementDeclaration *d) {
    bool wide = length[0] == 'w';
    if (!ui_style_shrinks(node, length, wide ? &d->layout.sizing.width : &d->layout.sizing.height)) return UI_FREE_NO;
    const OpenFrame *outer = ui_top_frame();
    bool counts = d->floating.attachTo != CLAY_ATTACH_TO_NONE || !(wide ? outer->sized_width : outer->sized_height);
    return counts ? UI_FREE_MINIMUM : UI_FREE_ALL;
}

static bool sized_axis(const Clay_SizingAxis *axis, bool floating, bool outer) {
    return axis->type == CLAY__SIZING_TYPE_GROW ? floating || outer : axis->type != CLAY__SIZING_TYPE_FIT;
}

// En el marco recién puesto: si su tamaño depende de lo de dentro.
void ui_frame_sizing(const MarkupNode *node, const Clay_ElementDeclaration *d) {
    OpenFrame *frame = ui_top_frame();   // sized_*: aún los de quien lo contiene
    bool floating = d->floating.attachTo != CLAY_ATTACH_TO_NONE;
    frame->sized_width = sized_axis(&d->layout.sizing.width, floating, frame->sized_width);
    frame->sized_height = strcmp(node->name, "grid") != 0 &&
                          sized_axis(&d->layout.sizing.height, floating, frame->sized_height);
}

void ui_open_frames_reset(void) {
    ui_tree.depth = 0;
    ui_tree.root = (OpenFrame){ .backdrop = trama_theme_get()->canvas, .opacity = 1.0f, .key = 0x7472616D61ull,
                                .sized_width = true, .sized_height = true };
}

static uint64_t key_mix(uint64_t x) {   // splitmix64
    x += 0x9E3779B97F4A7C15ull;
    x = (x ^ (x >> 30)) * 0xBF58476D1CE4E5B9ull;
    x = (x ^ (x >> 27)) * 0x94D049BB133111EBull;
    return x ^ (x >> 31);
}

static uint64_t key_text(const char *text) {   // FNV-1a
    uint64_t hash = 0xCBF29CE484222325ull;
    for (; *text; text++) hash = (hash ^ (unsigned char)*text) * 0x100000001B3ull;
    return hash;
}

// La clave del siguiente hijo del elemento abierto (node NULL: una fila de <grid>).
uint64_t ui_next_element_key(const MarkupNode *node) {
    OpenFrame *parent = ui_top_frame();
    uint32_t index = parent->children++;
    const char *id = node ? markup_get_attribute(node, "id") : NULL;
    if (id) return trama_animation_id_key(id);
    return key_mix(parent->key ^ key_mix(((uint64_t)index << 8) ^ key_text(node ? node->name : "grid-row")));
}

// Lo que ocupa su padre en el fotograma anterior (para left + right).
bool ui_parent_box(uint32_t parent_id, Clay_BoundingBox *box) {
    if (!parent_id) return false;
    Clay_ElementData data = Clay_GetElementData((Clay_ElementId){ .id = parent_id });
    if (!data.found) return false;
    *box = data.boundingBox;
    return true;
}

// Lo que pasa a los hijos (su capa y el drag que se coge por un drag-handle).
void ui_layer_frame(const Motion *m) {
    if (!ui_tree.depth || ui_tree.depth > BACKDROP_MAX) return;
    OpenFrame *frame = &ui_tree.frames[ui_tree.depth - 1];
    frame->z = m->z;
    frame->drag_owner = m->drag_owner;
    if (m->dragging) frame->lifted = true;
}

void ui_clear_frame_draws(void) {
    ui_draws.canvas.count = 0;
    ui_draws.checks.count = 0;
    ui_draws.transforms.count = 0;
    ui_draws.exits.count = 0;
    ui_draws.shadows.count = 0;
}

void ui_free_frame_draws(void) {
    frame_draws_free(&ui_draws.canvas);
    frame_draws_free(&ui_draws.checks);
    frame_draws_free(&ui_draws.transforms);
    frame_draws_free(&ui_draws.exits);
    frame_draws_free(&ui_draws.shadows);
}
