#include "actions.h"
#include "animation.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

static void define_variable(TramaContext *context, const char *name, const char *value) {
    TramaVariable *variable = &context->variables[context->count++];
    snprintf(variable->name, sizeof(variable->name), "%s", name);
    snprintf(variable->value, sizeof(variable->value), "%s", value);
}

static void test_if_else_comparisons(void) {
    TramaContext context = { 0 };
    define_variable(&context, "contador", "3");
    define_variable(&context, "resultado", "");
    char error[192] = { 0 };

    assert(trama_action_execute(
        &context,
        "if (contador >= 3) { set resultado = 'mayor'; inc contador; } "
        "else { set resultado = 'menor'; dec contador; }",
        error,
        sizeof(error)
    ));
    assert(strcmp(trama_context_get(&context, "resultado"), "mayor") == 0);
    assert(strcmp(trama_context_get(&context, "contador"), "4") == 0);

    assert(trama_action_execute(
        &context,
        "if (contador != 4) { set resultado = 'distinto'; } "
        "else { set resultado = 'igual'; }",
        error,
        sizeof(error)
    ));
    assert(strcmp(trama_context_get(&context, "resultado"), "igual") == 0);
}

static void test_boolean_and_nested_conditionals(void) {
    TramaContext context = { 0 };
    define_variable(&context, "activo", "false");
    define_variable(&context, "resultado", "");
    char error[192] = { 0 };

    assert(trama_action_execute(
        &context,
        "if (activo) { set resultado = 'activo'; } "
        "else { if (true) { set resultado = 'inactivo'; } }",
        error,
        sizeof(error)
    ));
    assert(strcmp(trama_context_get(&context, "resultado"), "inactivo") == 0);
}

static void test_invalid_inactive_branch_is_reported(void) {
    TramaContext context = { 0 };
    define_variable(&context, "contador", "1");
    char error[192] = { 0 };

    assert(!trama_action_execute(
        &context,
        "if (contador > 0) { inc contador; } else { inc desconocida; }",
        error,
        sizeof(error)
    ));
    assert(strstr(error, "not declared") != NULL);
}

// La rama que no toca no falla por sus cuentas, tampoco al cargar el documento;
// la que toca, sí.
static void test_skipped_branch_does_not_fail(void) {
    const char *const guarded[] = {
        "if (n != 0) { set x = 10 / n; }",
        "if (n == 0) { set x = 7; } else { set x = 1 + 10 / n * 2; }",
        "if (n != 0) { if (10 / n > 2) { set x = 1; } else { set x = -10 / n; } }",
        "if (n != 0) { toggle word; inc word; set x = word * 2; }",
    };
    for (size_t i = 0; i < sizeof guarded / sizeof guarded[0]; i++) {
        TramaContext context = { 0 };
        define_variable(&context, "n", "0");
        define_variable(&context, "x", "5");
        define_variable(&context, "word", "hello");
        char error[192] = { 0 };
        if (!trama_action_execute(&context, guarded[i], error, sizeof(error))) {
            fprintf(stderr, "%s: %s\n", guarded[i], error);
            assert(false);
        }
        assert(strcmp(trama_context_get(&context, "x"), i == 1 ? "7" : "5") == 0);
        assert(strcmp(trama_context_get(&context, "word"), "hello") == 0);
    }
    TramaContext context = { 0 };
    define_variable(&context, "n", "4");
    define_variable(&context, "x", "0");
    char error[192] = { 0 };
    assert(trama_action_execute(&context, guarded[0], error, sizeof(error)));
    assert(strcmp(trama_context_get(&context, "x"), "2.5") == 0);
    assert(!trama_action_execute(&context, "if (n == 4) { set x = 1 / 0; }", error, sizeof(error)));
    assert(!trama_action_execute(&context, "if (n != 4) { set x = 1 / ; }", error, sizeof(error)));
    assert(!trama_action_execute(&context, "if (n != 4) { set other = 1; }", error, sizeof(error)));
}

static void test_render_action_requests_relative_page(void) {
    TramaContext context = { 0 };
    char error[192] = { 0 };

    assert(trama_action_execute(
        &context,
        "render pages/about.trama",
        error,
        sizeof(error)
    ));
    assert(context.render_requested);
    assert(strcmp(context.render_path, "pages/about.trama") == 0);

    context.render_requested = false;
    assert(trama_action_execute(
        &context,
        "if (false) { render pages/unused.trama; } "
        "else { render pages/contact.trama; }",
        error,
        sizeof(error)
    ));
    assert(context.render_requested);
    assert(strcmp(context.render_path, "pages/contact.trama") == 0);

    context.render_requested = false;
    assert(!trama_action_execute(&context, "render /tmp/page.trama", error, sizeof(error)));
    assert(!trama_action_execute(&context, "render page.html", error, sizeof(error)));
}

static void test_click_actions_are_valid_on_spacers_and_separators(void) {
    const char source[] =
        "<ui><context clicks=\"0\"/>"
        "<spacer width=\"20\" height=\"20\" onClick=\"inc clicks\"/>"
        "<separator width=\"20\" thickness=\"2\" onClick=\"inc clicks\"/>"
        "</ui>";
    MarkupDocument document = { 0 };
    TramaContext context = { 0 };
    char error[192] = { 0 };

    assert(markup_parse(&document, source, strlen(source)));
    assert(markup_validate(&document));
    assert(trama_context_initialize(&context, document.root, error, sizeof(error)));
    assert(trama_actions_validate(document.root, &context, error, sizeof(error)));

    markup_free(&document);
}

// replay id / replay "id": pide reiniciar las animaciones de ese elemento.
static void test_replay_action(void) {
    TramaContext context = { 0 };
    char error[192] = { 0 };
    assert(trama_action_execute(&context, "replay preview-box; replay \"other\"", error, sizeof(error)));
    trama_animation_begin_frame();
    assert(trama_animation_replay_wanted(trama_animation_id_key("preview-box")));
    assert(trama_animation_replay_wanted(trama_animation_id_key("other")));
    assert(!trama_action_execute(&context, "replay", error, sizeof(error)));
    assert(!trama_action_execute(&context, "replay ;", error, sizeof(error)));
    trama_animation_begin_frame();
    assert(!trama_animation_replay_wanted(trama_animation_id_key("preview-box")));
    trama_animation_free();
}

int main(void) {
    test_if_else_comparisons();
    test_boolean_and_nested_conditionals();
    test_invalid_inactive_branch_is_reported();
    test_skipped_branch_does_not_fail();
    test_render_action_requests_relative_page();
    test_click_actions_are_valid_on_spacers_and_separators();
    test_replay_action();
    return 0;
}
