// app.c con un backend falso (backend.h), sin SDL: el bucle, la interfaz, el
// menú contextual (con una fuente de menús falsa), el portapapeles y el
// cambio de tamaño funcionan solo con lo que da el backend. Un guion dice qué
// hace "la persona" en cada frame (mover el ratón, pulsar, escribir) y se
// comprueba el estado del documento y lo que el backend recibió.
#include "../src/backend.h"

#include "clay.h"
#include "page.h"
#include "renderer.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define QUEUE 8

typedef struct {
    TramaBackend base;
    int frame;                     // frame que se está leyendo
    bool frame_done;
    TramaInput queue[QUEUE];
    int queue_count, queue_next;
    TramaPointerState pointer;
    int width, height;
    float scale;
    int presents;                  // frames mostrados
    int unchanged;                 // frames sin nada nuevo que mostrar
    int last_pixel_width, last_pixel_height;
    bool drew_something;           // el último frame no estaba vacío
    char clipboard[64];            // lo que la app copió
    bool closed;
    const char *paste;             // lo que hay en el portapapeles; NULL: no se puede leer
    bool fail_present;             // mostrar el frame falla
    TramaPage *page;
    // Fuente de menús: la ventana tiene Reset, una línea y Disabled; la
    // etiqueta "card", Open y Delete.
    bool menu_empty;               // la ventana no pone opciones: no hay menú
    int opened, chosen_count, chosen;
    char opened_value[32], opened_id[32];
} Fake;

static size_t fake_menu_open(void *self, const char *value, const char *element_id, TramaMenuItem *items,
                             size_t max) {
    Fake *fake = self;
    assert(max >= 3);
    fake->opened++;
    snprintf(fake->opened_value, sizeof fake->opened_value, "%s", value ? value : "(window)");
    snprintf(fake->opened_id, sizeof fake->opened_id, "%s", element_id ? element_id : "");
    if (value && strcmp(value, "card") == 0) {
        items[0] = (TramaMenuItem){ .label = "Open" };
        items[1] = (TramaMenuItem){ .label = "Delete" };
        return 2;
    }
    if (fake->menu_empty) return 0;
    items[0] = (TramaMenuItem){ .label = "Reset" };
    items[1] = (TramaMenuItem){ .separator = true };
    items[2] = (TramaMenuItem){ .label = "Disabled", .disabled = true };
    return 3;
}

static void fake_menu_choose(void *self, size_t index) {
    Fake *fake = self;
    fake->chosen_count++;
    fake->chosen = (int)index;
}

// Centro vertical de la fila `row` de un menú abierto pulsando en press_y
// (se sube si no cabe en la ventana de 200 de alto).
static int menu_row_y(int press_y, const bool *separators, int count, int row) {
    int height = 2 * TRAMA_CONTEXT_MENU_PADDING;
    for (int i = 0; i < count; i++) {
        height += separators[i] ? TRAMA_CONTEXT_MENU_SEPARATOR_HEIGHT : TRAMA_CONTEXT_MENU_ROW_HEIGHT;
    }
    int y = press_y < 200 - height ? press_y : 200 - height;
    y += TRAMA_CONTEXT_MENU_PADDING;
    for (int i = 0; i < row; i++) {
        y += separators[i] ? TRAMA_CONTEXT_MENU_SEPARATOR_HEIGHT : TRAMA_CONTEXT_MENU_ROW_HEIGHT;
    }
    return y + (separators[row] ? TRAMA_CONTEXT_MENU_SEPARATOR_HEIGHT : TRAMA_CONTEXT_MENU_ROW_HEIGHT) / 2;
}

static const bool window_rows[] = { false, true, false };
static const bool card_rows[] = { false, false };
static int card_press_x, card_press_y;
static int area_x, area_y, opened_before;

static char huge_text[TRAMA_PASTE_MAX_LENGTH + 10];

static Fake *fake_of(TramaBackend *backend) { return (Fake *)backend; }

static const char *value(Fake *fake, const char *name) {
    const char *text = trama_scope_get(trama_page_scope(fake->page), name);
    return text ? text : "";
}

static void push(Fake *fake, TramaInput input) {
    assert(fake->queue_count < QUEUE);
    fake->queue[fake->queue_count++] = input;
}

// Centro de un elemento en el último layout.
static void center_of(const char *id, int *x, int *y) {
    Clay_String name = { .length = (int32_t)strlen(id), .chars = id };
    Clay_ElementData element = Clay_GetElementData(Clay_GetElementId(name));
    assert(element.found);
    *x = (int)(element.boundingBox.x + element.boundingBox.width / 2.0f);
    *y = (int)(element.boundingBox.y + element.boundingBox.height / 2.0f);
}

static void press(Fake *fake, int x, int y, TramaButton button) {
    fake->pointer.x = x;
    fake->pointer.y = y;
    fake->pointer.left_down = button == TRAMA_BUTTON_LEFT;
    push(fake, (TramaInput){ .type = TRAMA_INPUT_BUTTON_DOWN, .x = x, .y = y, .button = button });
}

static void release(Fake *fake, TramaButton button) {
    fake->pointer.left_down = false;
    push(fake, (TramaInput){ .type = TRAMA_INPUT_BUTTON_UP, .x = fake->pointer.x, .y = fake->pointer.y,
                             .button = button });
}

static void key(Fake *fake, TramaKey key, const char *name, bool ctrl) {
    TramaInput input = { .type = TRAMA_INPUT_KEY_DOWN, .key = key, .ctrl = ctrl };
    snprintf(input.name, sizeof input.name, "%s", name);
    push(fake, input);
}

// Lo que pasa al empezar cada frame. Las comprobaciones de un paso se hacen
// frames después: la interfaz reacciona al construir el frame.
static void script(Fake *fake, int frame) {
    int x = 0, y = 0;
    switch (frame) {
        case 1:   // clic en Add
            center_of("add", &x, &y);
            press(fake, x, y, TRAMA_BUTTON_LEFT);
            break;
        case 2:
            release(fake, TRAMA_BUTTON_LEFT);
            break;
        case 4:
            assert(strcmp(value(fake, "counter"), "1") == 0);
            // Clic derecho fuera de "card": el menú de la ventana.
            press(fake, 20, 12, TRAMA_BUTTON_RIGHT);
            break;
        case 5:
            release(fake, TRAMA_BUTTON_RIGHT);
            assert(fake->opened == 1 && strcmp(fake->opened_value, "(window)") == 0);
            break;
        case 6:
            // Reset, justo encima de Add: se elige y el clic no llega a la interfaz.
            press(fake, 40, menu_row_y(12, window_rows, 3, 0), TRAMA_BUTTON_LEFT);
            break;
        case 7:
            release(fake, TRAMA_BUTTON_LEFT);
            break;
        case 9:
            assert(fake->chosen_count == 1 && fake->chosen == 0);
            assert(strcmp(value(fake, "counter"), "1") == 0);
            press(fake, 20, 12, TRAMA_BUTTON_RIGHT);
            break;
        case 10:
            release(fake, TRAMA_BUTTON_RIGHT);
            break;
        case 11:   // una opción apagada no se elige (y el menú se cierra)
            press(fake, 40, menu_row_y(12, window_rows, 3, 2), TRAMA_BUTTON_LEFT);
            break;
        case 12:
            release(fake, TRAMA_BUTTON_LEFT);
            break;
        case 13:
            assert(fake->chosen_count == 1);
            // Clic derecho dentro de "card": su menú reemplaza al de la ventana.
            center_of("card", &x, &y);
            card_press_x = x;
            card_press_y = y;
            press(fake, x, y, TRAMA_BUTTON_RIGHT);
            break;
        case 14:
            release(fake, TRAMA_BUTTON_RIGHT);
            break;
        case 16:
            assert(strcmp(fake->opened_value, "card") == 0 && strcmp(fake->opened_id, "card") == 0);
            press(fake, card_press_x + 20, menu_row_y(card_press_y, card_rows, 2, 1), TRAMA_BUTTON_LEFT);   // Delete
            break;
        case 17:
            release(fake, TRAMA_BUTTON_LEFT);
            break;
        case 19:
            assert(fake->chosen_count == 2 && fake->chosen == 1);
            // Sin opciones de la app no hay menú: el clic siguiente va a la interfaz.
            fake->menu_empty = true;
            center_of("add", &x, &y);
            press(fake, x, y, TRAMA_BUTTON_RIGHT);
            break;
        case 20:
            release(fake, TRAMA_BUTTON_RIGHT);
            break;
        case 21:
            center_of("add", &x, &y);
            press(fake, x, y, TRAMA_BUTTON_LEFT);
            break;
        case 22:
            release(fake, TRAMA_BUTTON_LEFT);
            break;
        case 24:
            assert(strcmp(value(fake, "counter"), "2") == 0);
            center_of("field", &x, &y);   // foco en el campo
            press(fake, x, y, TRAMA_BUTTON_LEFT);
            break;
        case 25:
            release(fake, TRAMA_BUTTON_LEFT);
            break;
        case 26: {
            TramaInput text = { .type = TRAMA_INPUT_TEXT };
            snprintf(text.text, sizeof text.text, "hi");
            push(fake, text);
            break;
        }
        case 27:
            key(fake, TRAMA_KEY_V, "V", true);   // pega "!"
            break;
        case 29:
            assert(strcmp(value(fake, "name"), "hi!") == 0);
            key(fake, TRAMA_KEY_A, "A", true);
            break;
        case 30:
            key(fake, TRAMA_KEY_C, "C", true);
            break;
        case 32:
            assert(strcmp(fake->clipboard, "hi!") == 0);
            // Lo que no cabe en la variable (o no se puede leer) no entra ni cierra la ventana.
            fake->paste = huge_text;
            key(fake, TRAMA_KEY_V, "V", true);
            break;
        case 33:
            assert(strcmp(value(fake, "name"), "hi!") == 0);
            huge_text[300] = '\0';
            key(fake, TRAMA_KEY_V, "V", true);
            break;
        case 34:
            assert(strcmp(value(fake, "name"), "hi!") == 0);
            fake->paste = NULL;
            key(fake, TRAMA_KEY_V, "V", true);
            break;
        case 35: {   // con todo seleccionado, 200 letras caben y 200 más, no
            TramaInput text = { .type = TRAMA_INPUT_TEXT };
            memset(text.text, 'a', 25);
            for (int i = 0; i < 8; i++) push(fake, text);
            break;
        }
        case 36: {
            assert(strlen(value(fake, "name")) == 200);
            TramaInput text = { .type = TRAMA_INPUT_TEXT };
            memset(text.text, 'b', 25);
            for (int i = 0; i < 8; i++) push(fake, text);
            break;
        }
        case 37: {
            assert(strlen(value(fake, "name")) == 200);
            TramaInput text = { .type = TRAMA_INPUT_TEXT, .text = "c" };   // y se sigue escribiendo
            push(fake, text);
            break;
        }
        case 38:
            assert(strlen(value(fake, "name")) == 201);
            // La ventana cambia de tamaño y pasa a una pantalla HiDPI.
            fake->width = 400;
            fake->height = 300;
            fake->scale = 2.0f;
            push(fake, (TramaInput){ .type = TRAMA_INPUT_RESIZED });
            break;
        case 40:
            assert(fake->last_pixel_width == 800 && fake->last_pixel_height == 600);
            // <selection>: el menú se abre al soltar el botón derecho sin moverse.
            opened_before = fake->opened;
            center_of("area", &area_x, &area_y);
            press(fake, area_x + 60, area_y, TRAMA_BUTTON_RIGHT);
            break;
        case 42:
            assert(fake->opened == opened_before);
            release(fake, TRAMA_BUTTON_RIGHT);
            break;
        case 44:
            assert(fake->opened == opened_before + 1 && strcmp(fake->opened_id, "area") == 0);
            key(fake, TRAMA_KEY_ESCAPE, "Escape", false);
            break;
        case 45:   // y si se arrastra, selecciona y no hay menú
            press(fake, area_x + 60, area_y, TRAMA_BUTTON_RIGHT);
            break;
        case 46:
            center_of("item", &x, &y);
            fake->pointer.x = x;
            fake->pointer.y = y;
            break;
        case 47:
            release(fake, TRAMA_BUTTON_RIGHT);
            break;
        case 49:
            assert(fake->opened == opened_before + 1);
            assert(strcmp(value(fake, "picked"), "1") == 0);
            push(fake, (TramaInput){ .type = TRAMA_INPUT_QUIT });
            break;
        default:
            break;
    }
}

static bool fake_next_input(TramaBackend *backend, TramaInput *input) {
    Fake *fake = fake_of(backend);
    if (fake->frame_done || (fake->frame == 0 && fake->queue_next == 0 && fake->queue_count == 0)) {
        fake->frame_done = false;
        fake->queue_count = fake->queue_next = 0;
        script(fake, fake->frame++);
    }
    if (fake->queue_next < fake->queue_count) {
        *input = fake->queue[fake->queue_next++];
        return true;
    }
    fake->frame_done = true;
    return false;
}

static void fake_pointer(TramaBackend *backend, TramaPointerState *state) {
    *state = fake_of(backend)->pointer;
}

static void fake_size(TramaBackend *backend, int *width, int *height, float *scale) {
    Fake *fake = fake_of(backend);
    *width = fake->width;
    *height = fake->height;
    *scale = fake->scale;
}

static void fake_geometry(TramaBackend *backend, TramaFrameInfo *info) {
    (void)backend;
    (void)info;
}

static bool fake_present(TramaBackend *backend, const uint32_t *pixels, int pixel_width, int pixel_height,
                         const TramaRegion *changed) {
    Fake *fake = fake_of(backend);
    if (fake->fail_present) return false;
    if (changed && (changed->width <= 0 || changed->height <= 0)) {
        fake->unchanged++;
        return true;
    }
    fake->presents++;
    fake->last_pixel_width = pixel_width;
    fake->last_pixel_height = pixel_height;
    fake->drew_something = false;
    for (int i = 0; i < pixel_width * pixel_height; i++) {
        if (pixels[i] != pixels[0]) {
            fake->drew_something = true;
            break;
        }
    }
    return true;
}

static char *fake_clipboard_get(TramaBackend *backend) {
    const char *text = fake_of(backend)->paste;
    return text ? strdup(text) : NULL;
}

static bool fake_clipboard_set(TramaBackend *backend, const char *text) {
    snprintf(fake_of(backend)->clipboard, sizeof fake_of(backend)->clipboard, "%s", text);
    return true;
}

static const char *fake_error(TramaBackend *backend) {
    (void)backend;
    return "fake";
}

static void fake_close(TramaBackend *backend) {
    fake_of(backend)->closed = true;
}

static const TramaBackendOps fake_ops = {
    .next_input = fake_next_input,
    .pointer = fake_pointer,
    .size = fake_size,
    .geometry = fake_geometry,
    .present = fake_present,
    .clipboard_get = fake_clipboard_get,
    .clipboard_set = fake_clipboard_set,
    .error = fake_error,
    .close = fake_close,
};

int main(void) {
    const char *font = trama_app_find_font();
    if (!font) {
        printf("app_backend_test: no font, skipped\n");
        return 0;
    }
    static TramaPage page;
    char error[256] = { 0 };
    if (!trama_page_load(&page, TRAMA_TEST_DIR "/app_backend_test.trama", error, sizeof error)) {
        fprintf(stderr, "%s\n", error);
        return 1;
    }
    TramaDocumentSource source;
    trama_page_document_source(&page, &source);

    Fake fake = { .base.ops = &fake_ops, .width = 320, .height = 200, .scale = 1.0f,
                  .pointer = { .x = -1, .y = -1 }, .page = &page, .paste = "!" };
    memset(huge_text, 'x', sizeof huge_text - 1);
    trama_page_scope(&page)->menu = (TramaMenuSource){ .self = &fake, .open = fake_menu_open,
                                                       .choose = fake_menu_choose };
    TramaWindowOptions options = { .size_provided = true, .width = 320, .height = 200 };
    int status = trama_app_run_with_backend(&source, &options, font, &fake.base);
    assert(status == 0);
    assert(fake.frame == 50);              // llegó al final del guion
    // El frame del cierre no se dibuja; los que no cambian nada no se muestran.
    assert(fake.presents + fake.unchanged == 49);
    assert(fake.presents > 0 && fake.unchanged > 0);
    assert(fake.drew_something);
    assert(fake.closed);

    // Si no se puede dibujar, se sabe: no acaba con 0.
    Fake broken = { .base.ops = &fake_ops, .width = 320, .height = 200, .scale = 1.0f, .fail_present = true,
                    .page = &page };
    assert(trama_app_run_with_backend(&source, &options, font, &broken.base) == 1);
    assert(broken.closed && broken.frame == 1);
    trama_page_destroy(&page);
    printf("app_backend_test: ok\n");
    return 0;
}
