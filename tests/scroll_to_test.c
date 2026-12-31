// trama_ui_scroll_to (trama.scroll) y stick="bottom".
#include "ui_case.h"

#include "animation.h"

static float at(const char *id) {
    Clay_ScrollContainerData scroll = Clay_GetScrollContainerData(id_of(id));
    assert(scroll.found);
    return -scroll.scrollPosition->y;
}

static float end(const char *id) {
    Clay_ScrollContainerData scroll = Clay_GetScrollContainerData(id_of(id));
    return scroll.contentDimensions.height - scroll.scrollContainerDimensions.height;
}

// Alarga lo de dentro de los dos <scroll>.
static void add_lines(void) {
    char more[256];
    snprintf(more, sizeof more, "%s\nx\nx\nx", trama_context_get(&page.context, "lines"));
    assert(trama_context_set(&page.context, "lines", more, error, sizeof error));
}

static void wheel_over(const char *id, float amount) {
    Clay_BoundingBox b = box(id);
    events.mouse_position = (Clay_Vector2){ b.x + b.width / 2, b.y + b.height / 2 };
    frame();
    wheel = amount;
    frame();
}

int main(void) {
    assert(trama_theme_load(NULL, error, sizeof error));
    window_height = 200;

    // stick solo es de <scroll>, y solo bottom o none.
    assert(!load("<ui><column stick=\"bottom\"/></ui>") && strstr(error, "stick"));
    assert(!load("<ui><scroll stick=\"top\"/></ui>"));
    if (!strstr(error, "'stick' must be bottom or none (line 1)")) {
        fprintf(stderr, "%s\n", error);
        assert(false);
    }

    trama_ui_scroll_to("plain", TRAMA_SCROLL_PIXELS, 50);   // antes de la primera vez
    open_case("<ui flex-row><context lines=\"1\n2\n3\n4\n5\n6\n7\n8\n9\n10\n11\n12\n13\n14\n15\n16\n17\n18\n19\n20\"/>"
              "<scroll id=\"plain\" w-full h-full><text bind=\"lines\"/></scroll>"
              "<scroll id=\"chat\" stick=\"bottom\" w-full h-full><text bind=\"lines\"/></scroll></ui>");
    same("before the window", at("plain"), 50);
    same("stick: it opens at the end", at("chat"), end("chat"));
    assert(end("chat") > 150);

    trama_ui_scroll_to("plain", TRAMA_SCROLL_BOTTOM, 0);
    float before = end("plain");
    add_lines();
    frame();
    assert(end("plain") > before);
    same("bottom, with what was added", at("plain"), end("plain"));
    same("stick: follows", at("chat"), end("chat"));

    // Lo que pide un evento, mientras se construye, espera a lo que cambió con él.
    trama_ui_begin_frame(window_width, window_height);
    trama_ui_scroll_to("plain", TRAMA_SCROLL_TOP, 0);
    assert(trama_ui_build(&page.program, &events, trama_page_scope(&page), error, sizeof error));
    trama_ui_end_frame(0.01f);
    same("in an event: not yet", at("plain"), end("plain"));
    assert(trama_animation_running());
    frame();
    same("in an event: the next frame", at("plain"), 0);

    trama_ui_scroll_to("plain", TRAMA_SCROLL_PIXELS, 99999);
    frame();
    same("too many pixels", at("plain"), end("plain"));

    // Quien sube se queda donde estaba.
    wheel_over("chat", 5);
    float reading = at("chat");
    assert(reading < end("chat") - 20);
    add_lines();
    frame();
    frame();
    same("stick: reading above", at("chat"), reading);
    wheel_over("chat", -100);
    add_lines();
    frame();
    same("stick: back at the end", at("chat"), end("chat"));
    window_height = 150;
    frame();
    same("stick: smaller window", at("chat"), end("chat"));

    assert(trama_ui_scroll_missing() == NULL);
    trama_ui_scroll_to("nobody", TRAMA_SCROLL_TOP, 0);
    frame();
    char *missing = trama_ui_scroll_missing();
    assert(missing && strcmp(missing, "nobody") == 0);
    free(missing);
    assert(trama_ui_scroll_missing() == NULL);
    trama_ui_scroll_to("nobody", TRAMA_SCROLL_TOP, 0);   // cerrar con algo pedido no pierde memoria
    close_case();

    // onend: a una ventana del final, una vez por cada alto, y otra al volver.
    assert(!load("<ui><column onend=\"x = 1\"/></ui>") && strstr(error, "onend"));
    assert(!load("<ui><scroll md:onend=\"x = 1\"/></ui>"));
    window_height = 200;
    open_case("<ui><context told=\"no\" lines=\"1\n2\n3\n4\n5\n6\n7\n8\n9\n10\n11\n12\n13\n14\n15\n16\n17\n18\n19\n20\n21\n22\n23\n24\n25\n26\n27\n28\n29\n30\n31\n32\n33\n34\n35\n36\n37\n38\n39\n40\"/>"
              "<scroll id=\"plain\" lazy w-full h-full onend=\"set told = true\"><text bind=\"lines\"/></scroll></ui>");
    #define TOLD(text) (strcmp(trama_context_get(&page.context, "told"), text) == 0)
    #define FORGET() assert(trama_context_set(&page.context, "told", "no", error, sizeof error))
    assert(end("plain") > 450 && TOLD("no"));
    trama_ui_scroll_to("plain", TRAMA_SCROLL_PIXELS, end("plain") - 150);
    frame();
    frame();
    frame();
    assert(TOLD("true"));
    FORGET();
    trama_ui_scroll_to("plain", TRAMA_SCROLL_BOTTOM, 0);
    frame();
    frame();
    frame();
    assert(TOLD("no"));   // no ha crecido
    add_lines();
    frame();
    frame();
    assert(TOLD("true"));
    FORGET();
    trama_ui_scroll_to("plain", TRAMA_SCROLL_TOP, 0);
    frame();
    frame();
    trama_ui_scroll_to("plain", TRAMA_SCROLL_BOTTOM, 0);
    frame();
    frame();
    frame();
    assert(TOLD("true"));
    close_case();

    if (failures) return 1;
    puts("scroll tests passed");
    return 0;
}
