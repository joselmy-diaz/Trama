#include "actions.h"
#include "layout_bytecode.h"
#include "markup.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* CHECK funciona igual en Debug y Release (assert desaparece con NDEBUG). */
#define CHECK(condition)                                                        \
    do {                                                                        \
        if (!(condition)) {                                                     \
            fprintf(stderr, "%s:%d: fallo: %s\n", __FILE__, __LINE__, #condition); \
            exit(1);                                                            \
        }                                                                       \
    } while (0)

static bool parse_and_validate(MarkupDocument *document, const char *source) {
    return markup_parse(document, source, strlen(source)) && markup_validate(document);
}

static void test_parse_tree(void) {
    const char *source =
        "<ui padding=\"12\" gap=\"8\">\n"
        "  <context contador=\"0\" nombre=\"Trama\"/>\n"
        "  <text size=\"24\">Hola</text>\n"
        "  <row gap=\"4\">\n"
        "    <button onclick=\"inc contador\">Sumar</button>\n"
        "    <rect width=\"10\" height=\"10\" color=\"primary\"/>\n"
        "  </row>\n"
        "</ui>\n";
    MarkupDocument document;
    CHECK(parse_and_validate(&document, source));
    CHECK(strcmp(document.root->name, "ui") == 0);
    CHECK(strcmp(markup_get_attribute(document.root, "padding"), "12") == 0);
    CHECK(markup_get_attribute(document.root, "missing") == NULL);

    const MarkupNode *context = document.root->children;
    CHECK(strcmp(context->name, "context") == 0);
    const MarkupNode *text = context->next;
    CHECK(strcmp(text->name, "text") == 0);
    CHECK(text->children && text->children->type == MARKUP_NODE_TEXT);
    CHECK(strstr(text->children->text, "Hola") != NULL);
    const MarkupNode *row = text->next;
    CHECK(strcmp(row->name, "row") == 0 && row->line == 4);
    CHECK(strcmp(row->children->name, "button") == 0);
    CHECK(strcmp(row->children->next->name, "rect") == 0);

    /* El contexto declarado se inicializa y las acciones lo modifican. */
    TramaContext state;
    memset(&state, 0, sizeof(state));
    char error[192] = { 0 };
    CHECK(trama_context_initialize(&state, document.root, error, sizeof(error)));
    CHECK(trama_actions_validate(document.root, &state, error, sizeof(error)));
    CHECK(trama_action_execute(&state, "inc contador", error, sizeof(error)));
    CHECK(strcmp(trama_context_get(&state, "contador"), "1") == 0);
    CHECK(strcmp(trama_context_get(&state, "nombre"), "Trama") == 0);

    markup_free(&document);
}

static void test_validation_errors(void) {
    static const struct {
        const char *source;
        const char *description;
    } invalid[] = {
        { "", "documento vacio" },
        { "<column></column>", "raiz distinta de <ui>" },
        { "<ui></ui><ui></ui>", "dos raices" },
        { "<ui><text>a</ui>", "cierre que no coincide" },
        { "<ui><rect width=\"1\" height=\"1\">x</rect></ui>", "rect con contenido" },
        { "<ui><text><row></row></text></ui>", "text con elementos" },
        { "<ui><context a=\"1\"/><context b=\"2\"/></ui>", "dos <context>" },
        { "<ui><outlet id=\"x\"/></ui>", "outlet sin src" },
    };
    for (size_t i = 0; i < sizeof(invalid) / sizeof(invalid[0]); i++) {
        MarkupDocument document;
        bool ok = parse_and_validate(&document, invalid[i].source);
        if (ok) {
            fprintf(stderr, "se esperaba un error: %s\n", invalid[i].description);
        }
        CHECK(!ok);
        CHECK(document.error[0] != '\0');
        markup_free(&document);
    }
}

static void test_responsive_variants(void) {
    const char *source =
        "<ui padding=\"12\" md:padding=\"24\" xl:padding=\"40\">\n"
        "  <grid columns=\"1\" sm:columns=\"2\" lg:columns=\"3\">\n"
        "    <rect width=\"1\" height=\"1\"/>\n"
        "  </grid>\n"
        "</ui>\n";
    MarkupDocument document;
    CHECK(parse_and_validate(&document, source));
    const MarkupNode *root = document.root;
    CHECK(strcmp(markup_get_attribute_at_width(root, "padding", 320), "12") == 0);
    CHECK(strcmp(markup_get_attribute_at_width(root, "padding", 768), "24") == 0);
    CHECK(strcmp(markup_get_attribute_at_width(root, "padding", 1279), "24") == 0);
    CHECK(strcmp(markup_get_attribute_at_width(root, "padding", 1920), "40") == 0);

    const MarkupNode *grid = root->children;
    CHECK(strcmp(markup_get_attribute_at_width(grid, "columns", 639), "1") == 0);
    CHECK(strcmp(markup_get_attribute_at_width(grid, "columns", 640), "2") == 0);
    CHECK(strcmp(markup_get_attribute_at_width(grid, "columns", 1024), "3") == 0);

    char base[MARKUP_MAX_NAME_LENGTH];
    unsigned min_width = 0;
    CHECK(markup_parse_attribute_variant("2xl:gap", base, sizeof(base), &min_width));
    CHECK(strcmp(base, "gap") == 0 && min_width == 1536);
    markup_free(&document);
}

static size_t count_opcode(const TramaBytecode *program, uint8_t opcode) {
    /* Recorre instrucciones: CLOSE ocupa 1 byte; el resto, opcode + indice u16. */
    size_t count = 0;
    size_t i = 0;
    while (i < program->length) {
        uint8_t current = program->bytes[i];
        if (current == opcode) {
            count++;
        }
        i += current == TRAMA_BYTECODE_CLOSE_ELEMENT ? 1 : 3;
    }
    CHECK(i == program->length);
    return count;
}

static void test_bytecode(void) {
    const char *source =
        "<ui>\n"
        "  <grid columns=\"2\" lg:columns=\"4\">\n"
        "    <rect width=\"1\" height=\"1\"/>\n"
        "    <rect width=\"1\" height=\"1\"/>\n"
        "    <rect width=\"1\" height=\"1\"/>\n"
        "    <rect width=\"1\" height=\"1\"/>\n"
        "  </grid>\n"
        "</ui>\n";
    MarkupDocument document;
    CHECK(parse_and_validate(&document, source));

    /* El programa es grande: se reserva en el heap. */
    TramaBytecode *program = malloc(sizeof(*program));
    CHECK(program);
    char error[192] = { 0 };

    CHECK(trama_bytecode_compile_at_width(document.root, program, 320, error, sizeof(error)));
    CHECK(program->length > 0);
    CHECK(program->bytes[0] == TRAMA_BYTECODE_OPEN_ELEMENT);
    CHECK(program->nodes[0] == document.root);
    CHECK(count_opcode(program, TRAMA_BYTECODE_OPEN_GRID_ROW) == 2);

    CHECK(trama_bytecode_compile_at_width(document.root, program, 1280, error, sizeof(error)));
    CHECK(count_opcode(program, TRAMA_BYTECODE_OPEN_GRID_ROW) == 1);

    CHECK(!trama_bytecode_compile(NULL, program, error, sizeof(error)));
    CHECK(error[0] != '\0');

    free(program);
    markup_free(&document);
}

int main(void) {
    test_parse_tree();
    test_validation_errors();
    test_responsive_variants();
    test_bytecode();
    puts("markup_test: OK");
    return 0;
}
