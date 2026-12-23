#include "actions.h"
#include "layout_bytecode.h"
#include "markup.h"
#include "theme.h"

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
        "    <button onClick=\"inc contador\">Sumar</button>\n"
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

static const char *attr(const MarkupNode *node, const char *name) {
    const char *value = markup_get_attribute(node, name);
    return value ? value : "(none)";
}

// Utilidades al estilo de Tailwind: <row p-4 bg-primary ...>.
static void test_utilities(void) {
    const char *source =
        "<ui p-6 gap-0.5 bg-canvas>\n"
        "  <row p-4 gap-px bg-surface/80 rounded-xl items-center justify-end w-full h-[72] border\n"
        "       md:flex-col md:items-start padding=\"9\" bg-primary=\"false\">\n"
        "    <rect size-10 bg-[#ff8800] rounded-full/>\n"
        "    <text text-lg text-white/50 select-text underline>Hola</text>\n"
        "    <button text-sm bg-danger rounded-md border-primary center>Ok</button>\n"
        "  </row>\n"
        "  <column items-end justify-center w-auto 2xl:p-2/>\n"
        "  <separator border-2 border-muted vertical/>\n"
        "</ui>\n";
    MarkupDocument document;
    CHECK(parse_and_validate(&document, source));
    const MarkupNode *ui = document.root;
    CHECK(strcmp(attr(ui, "padding"), "24") == 0);
    CHECK(strcmp(attr(ui, "gap"), "2") == 0);
    CHECK(strcmp(attr(ui, "background"), "canvas") == 0);

    const MarkupNode *row = ui->children;
    CHECK(strcmp(attr(row, "padding"), "9") == 0);          // el atributo escrito gana
    CHECK(strcmp(attr(row, "gap"), "1") == 0);
    CHECK(strcmp(attr(row, "background"), "surface/80") == 0);   // ={false} no se aplica
    CHECK(strcmp(attr(row, "radius"), "12") == 0);
    CHECK(strcmp(attr(row, "valign"), "center") == 0);      // fila: items = eje vertical
    CHECK(strcmp(attr(row, "align"), "right") == 0);        // justify = eje horizontal
    CHECK(strcmp(attr(row, "width"), "fill") == 0);
    CHECK(strcmp(attr(row, "height"), "72") == 0);
    CHECK(strcmp(attr(row, "border"), "border") == 0);
    CHECK(strcmp(attr(row, "md:direction"), "column") == 0);
    CHECK(strcmp(attr(row, "md:align"), "left") == 0);      // columna en md: items = horizontal
    CHECK(strcmp(markup_get_attribute_at_width(row, "align", 1000), "left") == 0);

    const MarkupNode *rect = row->children;
    CHECK(strcmp(attr(rect, "width"), "40") == 0 && strcmp(attr(rect, "height"), "40") == 0);
    CHECK(strcmp(attr(rect, "color"), "#ff8800") == 0);     // en <rect>, bg es su color
    CHECK(strcmp(attr(rect, "radius"), "9999") == 0);
    const MarkupNode *text = rect->next;
    CHECK(strcmp(attr(text, "size"), "18") == 0);
    CHECK(strcmp(attr(text, "color"), "white/50") == 0);
    CHECK(strcmp(attr(text, "selectable"), "true") == 0);
    CHECK(strcmp(attr(text, "underline"), "true") == 0);
    const MarkupNode *button = text->next;
    CHECK(strcmp(attr(button, "size"), "14") == 0);
    CHECK(strcmp(attr(button, "border"), "primary") == 0);
    CHECK(strcmp(attr(button, "align"), "center") == 0 && strcmp(attr(button, "valign"), "center") == 0);

    const MarkupNode *column = row->next;
    CHECK(strcmp(attr(column, "align"), "right") == 0);     // columna: items = horizontal
    CHECK(strcmp(attr(column, "valign"), "center") == 0);
    CHECK(strcmp(attr(column, "width"), "auto") == 0);
    CHECK(strcmp(attr(column, "2xl:padding"), "8") == 0);
    const MarkupNode *separator = column->next;
    CHECK(strcmp(attr(separator, "thickness"), "2") == 0);
    CHECK(strcmp(attr(separator, "color"), "muted") == 0);
    CHECK(strcmp(attr(separator, "orientation"), "vertical") == 0);
    markup_free(&document);

    // En un botón, justify es el eje horizontal (como en una fila).
    CHECK(parse_and_validate(&document, "<ui><button justify-center items-end>x</button></ui>"));
    button = document.root->children;
    CHECK(strcmp(attr(button, "align"), "center") == 0 && strcmp(attr(button, "valign"), "bottom") == 0);
    markup_free(&document);

    // Movimiento: hover:/active:, opacidad y transiciones (animation.c).
    CHECK(parse_and_validate(&document,
        "<ui><button transition duration-300 delay-[50ms] ease-out opacity-80 hover:bg-primary "
        "active:opacity-50 hover:border-[#ff0000]>x</button>"
        "<rect hover:bg-white transition-opacity/><text hover:text-primary>t</text></ui>"));
    button = document.root->children;
    CHECK(strcmp(attr(button, "transition"), "true") == 0);   // atributo sin valor: all
    CHECK(strcmp(attr(button, "duration"), "300") == 0 && strcmp(attr(button, "delay"), "50") == 0);
    CHECK(strcmp(attr(button, "ease"), "out") == 0 && strcmp(attr(button, "opacity"), "0.8") == 0);
    CHECK(strcmp(attr(button, "hover:background"), "primary") == 0);
    CHECK(strcmp(attr(button, "active:opacity"), "0.5") == 0);
    CHECK(strcmp(attr(button, "hover:border"), "#ff0000") == 0);
    // El valor del estado: active: si lo hay, si no hover: (pulsado también es encima).
    CHECK(strcmp(markup_get_attribute_in_state(button, "opacity", MARKUP_STATE_ACTIVE, false), "0.5") == 0);
    CHECK(strcmp(markup_get_attribute_in_state(button, "background", MARKUP_STATE_ACTIVE, false), "primary") == 0);
    CHECK(markup_get_attribute_in_state(button, "background", MARKUP_STATE_NONE, false) == NULL);
    // Un atributo de estado no es responsivo: no cambia el valor de siempre.
    CHECK(markup_get_attribute_at_width(button, "background", 2000) == NULL);
    const MarkupNode *shape = button->next;
    CHECK(strcmp(attr(shape, "hover:color"), "white") == 0 && strcmp(attr(shape, "transition"), "opacity") == 0);
    CHECK(strcmp(attr(shape->next, "hover:color"), "primary") == 0);
    markup_free(&document);
    CHECK(parse_and_validate(&document, "<ui><row hover:background=\"#112233\" opacity=\"0.5\"/></ui>"));
    markup_free(&document);

    // Transformaciones y animaciones: px de la escala, negativos, % y grados.
    CHECK(parse_and_validate(&document,
        "<ui><row translate-x-4 -translate-y-[6] scale-110 -rotate-45 hover:-translate-y-1 "
        "active:scale-95 transition-transform animate-slide-up/>"
        "<rect rotate-[12.5deg] scale-[1.5] translate-y-px animate-spin/></ui>"));
    const MarkupNode *moved = document.root->children;
    CHECK(strcmp(attr(moved, "translate-x"), "16") == 0 && strcmp(attr(moved, "translate-y"), "-6") == 0);
    CHECK(strcmp(attr(moved, "scale"), "1.1") == 0 && strcmp(attr(moved, "rotate"), "-45") == 0);
    CHECK(strcmp(attr(moved, "hover:translate-y"), "-4") == 0 && strcmp(attr(moved, "active:scale"), "0.95") == 0);
    CHECK(strcmp(attr(moved, "transition"), "transform") == 0 && strcmp(attr(moved, "animate"), "slide-up") == 0);
    CHECK(strcmp(attr(moved->next, "rotate"), "12.5") == 0 && strcmp(attr(moved->next, "scale"), "1.5") == 0);
    CHECK(strcmp(attr(moved->next, "translate-y"), "1") == 0 && strcmp(attr(moved->next, "animate"), "spin") == 0);
    markup_free(&document);
    CHECK(parse_and_validate(&document, "<ui><row translate-x=\"-12.5\" rotate=\"-90\" scale=\"0\" animate=\"none\"/></ui>"));
    markup_free(&document);

    // class (una lista en un texto), topes, negrita, cursor y justify-between.
    CHECK(parse_and_validate(&document,
        "<ui><row class=\"p-4 max-w-md  flex-row\" p-2 justify-between items-center/>"
        "<text font-bold min-h-10>x</text><button disabled cursor-wait focus:bg-primary>y</button></ui>"));
    const MarkupNode *classy = document.root->children;
    CHECK(strcmp(attr(classy, "padding"), "8") == 0 && strcmp(attr(classy, "max-width"), "448") == 0);
    CHECK(strcmp(attr(classy, "justify"), "between") == 0 && strcmp(attr(classy, "valign"), "center") == 0);
    CHECK(markup_get_attribute(classy, "class") == NULL);
    CHECK(strcmp(attr(classy->next, "bold"), "true") == 0 && strcmp(attr(classy->next, "min-height"), "40") == 0);
    CHECK(strcmp(attr(classy->next->next, "cursor"), "wait") == 0);
    markup_free(&document);
    CHECK(!parse_and_validate(&document, "<ui><row class=\"p-4 nope\"/></ui>") && strstr(document.error, "nope"));
    markup_free(&document);
    CHECK(!parse_and_validate(&document, "<ui><row text-center/></ui>") && strstr(document.error, "items-center"));
    markup_free(&document);
    CHECK(!parse_and_validate(&document, "<ui><text disabled>x</text></ui>"));
    markup_free(&document);

    // focus: y su anillo en lo que se pulsa; disabled:; modal.
    CHECK(parse_and_validate(&document,
        "<ui><row onClick=\"\" focus:bg-primary focus:ring-4 focus:ring-accent/>"
        "<text onClick=\"\" focus:border-0>x</text><button disabled disabled:opacity-30>y</button>"
        "<text w-full h-full text-center justify-center>x</text><text size-full items-end>x</text>"
        "<column modal/><grid columns=\"2\" modal/></ui>"));
    markup_free(&document);

    // Errores claros: utilidad desconocida, color que no existe, etiqueta
    // que no la acepta y prefijo que no existe.
    static const char *const bad[] = {
        "<ui p-nope/>", "<ui bg-primry/>", "<ui pp-4/>", "<ui><separator p-4/></ui>",
        "<ui xx:p-4/>", "<ui items-between/>", "<ui bg-primary/500/>", "<ui w-1/2/>",
        // hover:/active: solo cambian colores y opacidad; valores fuera de rango.
        "<ui hover:p-4/>", "<ui><row hover:padding=\"4\"/></ui>", "<ui opacity-150/>",
        "<ui duration-99999/>", "<ui ease-bounce/>", "<ui transition-size/>",
        "<ui><spacer opacity-50/></ui>", "<ui md:hover:bg-primary/>",
        // focus: solo en los campos, los botones y lo que tiene onClick; sombras y grosores que no existen.
        "<ui><row focus:bg-primary/></ui>", "<ui><text focus:border-0>x</text></ui>",
        "<ui><row shadow-huge/></ui>", "<ui><row border-[x]/></ui>",
        "<ui><row px-nope/></ui>", "<ui><input bind=\"v\" focus:p-4/></ui>", "<ui><rect p-2/></ui>",
        // Transformaciones y animaciones que no existen o fuera de rango.
        "<ui><row animate-explode/></ui>", "<ui><row -scale-50/></ui>", "<ui><row scale-[99]/></ui>",
        "<ui><row rotate-x/></ui>", "<ui><row hover:animate-spin/></ui>", "<ui><row -p-4/></ui>",
        "<ui><spacer animate-spin/></ui>",
        // El anillo es del foco; disabled: donde hay disabled; modal, en un contenedor.
        "<ui><button ring-2>x</button></ui>", "<ui><button hover:ring-2>x</button></ui>",
        "<ui><button focus:ring-nope>x</button></ui>", "<ui><row disabled:bg-primary/></ui>",
        "<ui><button modal>x</button></ui>"
    };
    for (size_t i = 0; i < sizeof bad / sizeof bad[0]; i++) {
        CHECK(!parse_and_validate(&document, bad[i]));
        CHECK(document.error[0] != '\0');
        markup_free(&document);
    }
}

static size_t count_opcode(const TramaBytecode *program, TramaBytecodeOpcode opcode) {
    size_t count = 0;
    for (size_t i = 0; i < program->length; i++) count += program->code[i].opcode == opcode;
    return count;
}

// Todo se puede cambiar: borde (color y grosor), relleno por lados, sombra,
// focus: en los campos, y <text> como caja.
static void test_style_utilities(void) {
    MarkupDocument document = { 0 };
    CHECK(parse_and_validate(&document,
        "<ui><input bind=\"v\" border-0 focus:border-2 focus:border-primary px-3 py-1 shadow-md "
        "shadow-black/40 placeholder-muted text-sm hover:border-accent/>"
        "<text bg-surface p-2 rounded border-2 hover:shadow-lg pl-[5]>t</text>"
        "<row border-none border-[3px]/><row border-[#ff0000] pt-1 pr-2 pb-3/>"
        "<separator border-2/><rect border shadow/></ui>"));
    const MarkupNode *input = document.root->children;
    CHECK(strcmp(attr(input, "border-width"), "0") == 0);
    CHECK(strcmp(attr(input, "focus:border-width"), "2") == 0);
    CHECK(strcmp(attr(input, "focus:border"), "primary") == 0);
    CHECK(strcmp(attr(input, "padding-left"), "12") == 0 && strcmp(attr(input, "padding-right"), "12") == 0);
    CHECK(strcmp(attr(input, "padding-top"), "4") == 0 && strcmp(attr(input, "padding-bottom"), "4") == 0);
    CHECK(strcmp(attr(input, "shadow"), "md") == 0 && strcmp(attr(input, "shadow-color"), "black/40") == 0);
    CHECK(strcmp(attr(input, "placeholder-color"), "muted") == 0 && strcmp(attr(input, "size"), "14") == 0);
    // Con el foco gana focus:; pulsado, active: (si lo hay); si no, hover:.
    CHECK(strcmp(markup_get_attribute_in_state(input, "border", MARKUP_STATE_HOVER, true), "primary") == 0);
    CHECK(strcmp(markup_get_attribute_in_state(input, "border", MARKUP_STATE_HOVER, false), "accent") == 0);
    CHECK(markup_get_attribute_in_state(input, "border", MARKUP_STATE_NONE, false) == NULL);
    const MarkupNode *text = input->next;
    CHECK(strcmp(attr(text, "background"), "surface") == 0 && strcmp(attr(text, "padding"), "8") == 0);
    CHECK(strcmp(attr(text, "radius"), "4") == 0 && strcmp(attr(text, "border-width"), "2") == 0);
    CHECK(strcmp(attr(text, "hover:shadow"), "lg") == 0 && strcmp(attr(text, "padding-left"), "5") == 0);
    const MarkupNode *row = text->next;
    CHECK(strcmp(attr(row, "border-width"), "3") == 0);   // la última utilidad gana
    CHECK(strcmp(attr(row->next, "border"), "#ff0000") == 0);
    CHECK(strcmp(attr(row->next, "padding-top"), "4") == 0 && strcmp(attr(row->next, "padding-bottom"), "12") == 0);
    const MarkupNode *separator = row->next->next;
    CHECK(strcmp(attr(separator, "thickness"), "2") == 0);
    CHECK(strcmp(attr(separator->next, "shadow"), "base") == 0 && strcmp(attr(separator->next, "border"), "border") == 0);
    markup_free(&document);

    TramaShadow shadow;
    CHECK(trama_shadow_preset("lg", &shadow) && shadow.offset_y == 10.0f && shadow.alpha > 0.0f);
    CHECK(trama_shadow_preset("none", &shadow) && shadow.alpha == 0.0f);
    CHECK(!trama_shadow_preset("huge", &shadow));
}

// Muchos valores y textos largos: viven en la memoria del documento.
// <!-- --> entre etiquetas, {/* */} en el texto y /* */ o // entre atributos.
static void test_comments(void) {
    const char *source =
        "<!-- antes\n   de la raíz -->\n"
        "<ui p-4 /* relleno */ gap-2 // espacio\n"
        "    bg-surface>\n"
        "  <!-- <text>no sale</text> -->\n"
        "  <text>hola {/* oculto */} mundo</text>\n"
        "  <button // fin de línea\n"
        "  >+1</button>\n"
        "  <rect/> <!-- tras un elemento -->\n"
        "</ui>\n"
        "<!-- después -->\n";
    MarkupDocument document = { 0 };
    CHECK(parse_and_validate(&document, source));
    const MarkupNode *root = document.root;
    CHECK(strcmp(attr(root, "padding"), "16") == 0);
    CHECK(strcmp(attr(root, "gap"), "8") == 0);
    CHECK(strcmp(attr(root, "background"), "surface") == 0);
    const MarkupNode *text = root->children;
    CHECK(text && strcmp(text->name, "text") == 0);
    // El texto, sin el comentario: dos trozos.
    CHECK(strcmp(text->children->text, "hola ") == 0);
    CHECK(text->children->next && strcmp(text->children->next->text, " mundo") == 0);
    CHECK(!text->children->next->next);
    CHECK(strcmp(text->next->name, "button") == 0 && text->next->line == 7);
    CHECK(strcmp(text->next->next->name, "rect") == 0 && !text->next->next->next);
    markup_free(&document);

    static const struct { const char *source; unsigned line; const char *error; } bad[] = {
        { "<ui>\n<!-- sin cerrar\n<text>x</text></ui>", 2, "missing --> at the end of a comment" },
        { "<ui><text>a {/* x </text></ui>", 1, "missing */} at the end of a comment" },
        { "<ui><text>a {/* x */ b</text></ui>", 1, "missing } after a {/* comment */}" },
        { "<ui /* x><text>a</text></ui>", 1, "missing */ at the end of a comment" },
    };
    for (size_t i = 0; i < sizeof bad / sizeof bad[0]; i++) {
        MarkupDocument broken = { 0 };
        CHECK(!markup_parse(&broken, bad[i].source, strlen(bad[i].source)));
        if (strcmp(broken.error, bad[i].error) != 0 || broken.error_line != bad[i].line) {
            fprintf(stderr, "comentario %zu: %u: %s\n", i, broken.error_line, broken.error);
            exit(1);
        }
        markup_free(&broken);
    }
}

static void test_long_values(void) {
    char source[4096];
    char long_text[900];
    memset(long_text, 'a', sizeof long_text - 1);
    long_text[sizeof long_text - 1] = '\0';
    snprintf(source, sizeof source, "<ui><text>%s</text><row id=\"%s\"/></ui>", long_text, long_text + 800);
    MarkupDocument document = { 0 };
    CHECK(parse_and_validate(&document, source));
    CHECK(strcmp(document.root->children->children->text, long_text) == 0);
    CHECK(strcmp(attr(document.root->children->next, "id"), long_text + 800) == 0);
    CHECK(strcmp(document.root->text, "") == 0);
    markup_free(&document);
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

    TramaBytecode compiled = { 0 }, *program = &compiled;
    char error[192] = { 0 };

    CHECK(trama_bytecode_compile_at_width(document.root, program, 320, error, sizeof(error)));
    CHECK(program->length > 0);
    CHECK(program->code[0].opcode == TRAMA_BYTECODE_OPEN_ELEMENT);
    CHECK(program->code[0].node == document.root);
    CHECK(count_opcode(program, TRAMA_BYTECODE_OPEN_GRID_ROW) == 2);

    CHECK(trama_bytecode_compile_at_width(document.root, program, 1280, error, sizeof(error)));
    CHECK(count_opcode(program, TRAMA_BYTECODE_OPEN_GRID_ROW) == 1);

    CHECK(!trama_bytecode_compile(NULL, program, error, sizeof(error)));
    CHECK(error[0] != '\0');

    trama_bytecode_free(program);
    markup_free(&document);
}

/* Un .trama escribe '<' en un texto como &lt; (y &gt; &amp; &quot;). */
static void test_entities(void) {
    const char *source = "<ui><text>&lt;row p-4&gt; &amp; &quot;x&quot; &unknown; a&amp;b "
                         "&lbrace;/* no es comentario */&rbrace;</text></ui>";
    MarkupDocument document;
    CHECK(parse_and_validate(&document, source));
    const MarkupNode *text = document.root->children->children;
    CHECK(text && text->type == MARKUP_NODE_TEXT);
    CHECK(strcmp(text->text, "<row p-4> & \"x\" &unknown; a&b {/* no es comentario */}") == 0);
    markup_free(&document);
}

/* Componentes: <component>, props, <slot/>, atributos que pasan a la raíz y errores. */
static void test_components(void) {
    const char *source =
        "<ui>\n"
        "  <component name=\"Card\" title=\"Untitled\" tone=\"surface\">\n"
        "    <column background=\"{tone}\" padding=\"4\"><text>{title} ({tone})</text><slot/></column>\n"
        "  </component>\n"
        "  <Card title=\"Hi\" padding=\"20\"><text>inside</text></Card>\n"
        "  <Card p-8/>\n"
        "</ui>\n";
    MarkupDocument document;
    CHECK(parse_and_validate(&document, source));
    const MarkupNode *first = document.root->children;
    CHECK(first && strcmp(first->name, "column") == 0);
    CHECK(strcmp(markup_get_attribute(first, "background"), "surface") == 0);
    CHECK(strcmp(markup_get_attribute(first, "padding"), "20") == 0);         /* el uso gana */
    CHECK(strcmp(first->children->children->text, "Hi (surface)") == 0);
    CHECK(strcmp(first->children->next->name, "text") == 0);                  /* el slot */
    CHECK(strcmp(first->children->next->children->text, "inside") == 0);
    CHECK(first->line == 5);
    const MarkupNode *second = first->next;
    CHECK(strcmp(second->children->children->text, "Untitled (surface)") == 0);
    CHECK(strcmp(markup_get_attribute(second, "padding"), "32") == 0);       /* utilidad expandida */
    CHECK(second->children->next == NULL);                                    /* slot vacío */
    CHECK(second->next == NULL);                                              /* la definición no queda */
    markup_free(&document);

    struct { const char *source; const char *error; } errors[] = {
        { "<ui><Nope/></ui>", "unknown component: <Nope>" },
        { "<ui><component name=\"A\"><A/></component><A/></ui>", "nested too deep" },
        { "<ui><component name=\"a\"><row/></component></ui>", "capital letter" },
        { "<ui><component name=\"A\"><row/><row/></component></ui>", "one" },
        { "<ui><component name=\"A\"><row/></component><component name=\"A\"><row/></component></ui>", "defined twice" },
        { "<ui><ui.Card/></ui>", "component of a program" },
        { "<ui><import src=\"x.trama\"/></ui>", "unknown tag" },
    };
    for (size_t i = 0; i < sizeof errors / sizeof errors[0]; i++) {
        CHECK(markup_parse(&document, errors[i].source, strlen(errors[i].source)));
        bool ok = markup_validate(&document);
        if (ok || !strstr(document.error, errors[i].error)) {
            fprintf(stderr, "error %zu: %s\n", i, ok ? "(valid)" : document.error);
        }
        CHECK(!ok && strstr(document.error, errors[i].error));
        markup_free(&document);
    }
}

int main(void) {
    test_components();
    test_parse_tree();
    test_entities();
    test_validation_errors();
    test_responsive_variants();
    test_utilities();
    test_style_utilities();
    test_long_values();
    test_comments();
    test_bytecode();
    puts("markup_test: OK");
    return 0;
}
