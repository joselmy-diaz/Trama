// Prueba de integración: un script .pt con marcado de Trama, una vista
// reactiva y eventos simulados (clic, escritura, manejador por nombre,
// observador). No abre ventana: construye los frames como page_test.c.

#include "Parser.h"
#include "Scanner.h"
#include "VMInstruction.h"
#include "bytecode.h"
#include "kintsugi_plugin_api.h"
#include "logging.h"
#include "tk_document.h"
#include "tk_node.h"
#include "tk_view.h"
#include "tk_watch.h"
#include "ui.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const char* SOURCE =
    "var contador = 0;\n"
    "var nombre = \"Ana\";\n"
    "var avisos = 0;\n"
    "var ultimo = 0;\n"
    "function sumar(evento) { contador = contador + 1; }\n"
    "function reiniciar() { contador = 0; }\n"
    "var marcada = false;\n"
    "function marcar() { marcada = !marcada && true; }\n"
    "function avisar(nuevo, anterior) { avisos = avisos + 1; ultimo = nuevo; }\n"
    "function Etiqueta(props) { return <text id={props.id}>{props.texto}</text>; }\n"
    "function App() {\n"
    "    return <ui padding=\"10\" gap=\"10\">\n"
    "        <Etiqueta id=\"saludo\" texto={\"Hola \" + nombre}/>\n"
    "        <text>Clics: {contador}</text>\n"
    "        <button id=\"sumar\" onclick={sumar}>Sumar</button>\n"
    "        <button id=\"cero\" onclick=\"reiniciar\">Cero</button>\n"
    "        <input id=\"campo\" bind=\"nombre\" width=\"200\"/>\n"
    "        <row id=\"fila\" width=\"120\" height=\"auto\" padding=\"6\" radius=\"8\" border=\"border\"\n"
    "             align=\"center\" valign=\"center\" onclick={marcar}><text>fila</text></row>\n"
    "    </ui>;\n"
    "}\n"
    "trama.watch(\"contador\", avisar);\n";

// trama.element y trama.watch sin cargar el .so (evita una segunda copia de
// Trama en el mismo proceso).
static KValue fn_element(KContext* ctx, KValue args, KValue self) {
    (void)self;
    char error[256] = { 0 };
    KValue node = tk_element(kctx_vm(ctx), dc_array_get(args, 0), dc_array_get(args, 1),
                             dc_array_get(args, 2), error, sizeof error);
    if (error[0]) fprintf(stderr, "trama.element: %s\n", error);
    return node;
}

static KValue fn_watch(KContext* ctx, KValue args, KValue self) {
    (void)self;
    KValue name = dc_array_get(args, 0);
    return kv_bool(tk_watch_add(kctx_vm(ctx), dc_string_chars(name), dc_array_get(args, 1)));
}

static VM* run_script(const char* source) {
    root = dc_tree_new();
    KValue module = dc_tree_new();
    KValue element = newFunction(fn_element);
    KValue watch = newFunction(fn_watch);
    dc_dict_put(module, "element", element);
    dc_dict_put(module, "watch", watch);
    dc_release(element);
    dc_release(watch);
    vm_root_put("trama", module);
    dc_release(module);

    KValue file = dc_tree_new();
    KValue path = dc_string_new(TRAMA_KINTSUGI_TEST_DIR "/script_view_test.pt");
    dc_dict_put(file, "file", path);
    dc_release(path);
    KValue buffer = dc_buffer_new(4096);
    dc_buffer_write(buffer, source, strlen(source));
    scannerAr(file, buffer);
    DcBuffer* bytecode = parserManage(file);
    assert(bytecode && "el script debe compilar");

    BcStruct* bc = calloc(1, sizeof *bc);
    bc->buffer = bytecode;
    bc->header = dc_tree_new();
    VM* vm = vm_alloc();
    vm->type = TYPE_VM;
    vm->file = strdup(TRAMA_KINTSUGI_TEST_DIR "/script_view_test.pt");
    vm->bytecode = bc;
    vm->stack_capacity = VM_STACK_INITIAL;
    vm->stack = calloc(vm->stack_capacity, sizeof(KValue));
    vm->context = dc_table_new(16);
    dc_retain(vm->context);
    vm->globals = vm->context;
    vm_root_put("prueba", vm->context);
    vm_run(vm);
    assert(vm->sp == 0 && "el programa deja el stack vacío");
    dc_release(buffer);
    dc_release(file);
    return vm;
}

static int64_t global_int(VM* vm, const char* name) {
    KValue v = vm_global_get(vm, name);
    assert(kv_is_number(v));
    return (int64_t)kv_to_number(v);
}

static Clay_Dimensions measure_text(Clay_StringSlice text, Clay_TextElementConfig* config, void* data) {
    (void)config;
    (void)data;
    return (Clay_Dimensions){ (float)text.length * 8.0f, 16.0f };
}

// Un frame completo como en app.c: construir, terminar y actualizar.
static TramaDocumentChange frame(const TramaDocumentSource* source, TramaEventState* events) {
    char error[256] = { 0 };
    Clay_SetPointerState(events->mouse_position, events->mouse_down);
    trama_ui_begin_frame(640, 480);
    bool built = trama_ui_build(source->program(source->self), events, source->scope(source->self),
                                error, sizeof error);
    if (!built) fprintf(stderr, "build: %s\n", error);
    assert(built);
    (void)trama_ui_end_frame(1.0f / 60.0f);
    TramaDocumentChange change = TRAMA_DOCUMENT_UNCHANGED;
    assert(source->update(source->self, &change, error, sizeof error));
    if (change == TRAMA_DOCUMENT_REBUILT) trama_ui_forget_nodes();
    memset(events, 0, sizeof *events);
    return change;
}

static void click(const TramaDocumentSource* source, const char* id) {
    TramaEventState events = { 0 };
    Clay_ElementData element = Clay_GetElementData(Clay_GetElementId(
        (Clay_String){ .length = (int32_t)strlen(id), .chars = id }));
    assert(element.found);
    events.mouse_position = (Clay_Vector2){
        element.boundingBox.x + element.boundingBox.width / 2.0f,
        element.boundingBox.y + element.boundingBox.height / 2.0f,
    };
    events.mouse_clicked = true;
    events.mouse_pressed = true;
    (void)frame(source, &events);
}

static bool markup_contains(TkView* view, const char* text) {
    char* markup = tk_document_markup(tk_view_document(view));
    bool found = markup && strstr(markup, text) != NULL;
    if (!found) fprintf(stderr, "no se encontró \"%s\" en:\n%s\n", text, markup ? markup : "(nada)");
    free(markup);
    return found;
}

int main(void) {
    log_init();
    log_set_level(LOG_LEVEL_WARN);
    VM* vm = run_script(SOURCE);

    KValue app = dc_dict_get(root, "App");
    assert(kv_type(app) == TYPE_USER_FUNCTION);
    char error[512] = { 0 };
    TkView* view = tk_view_new(vm, app, vm->file, error, sizeof error);
    if (!view) fprintf(stderr, "%s\n", error);
    assert(view);
    TramaDocumentSource source;
    tk_view_source(view, &source);
    assert(markup_contains(view, "Hola Ana"));
    assert(markup_contains(view, "Clics: \n    0\n"));

    assert(trama_ui_initialize(640, 480, measure_text, NULL));
    TramaEventState events = { 0 };
    assert(frame(&source, &events) == TRAMA_DOCUMENT_UNCHANGED);

    // Clic en un botón con una función como manejador: cambia el estado, la
    // vista se reconstruye y el observador se entera.
    click(&source, "sumar");
    assert(global_int(vm, "contador") == 1);
    assert(markup_contains(view, "Clics: \n    1\n"));
    assert(global_int(vm, "avisos") == 1);
    assert(global_int(vm, "ultimo") == 1);
    click(&source, "sumar");
    assert(global_int(vm, "contador") == 2);
    assert(global_int(vm, "avisos") == 2);

    // Manejador por nombre (onclick="reiniciar").
    click(&source, "cero");
    assert(global_int(vm, "contador") == 0);
    assert(global_int(vm, "ultimo") == 0);

    // onclick en un contenedor (no solo en botones), con ! y &&.
    click(&source, "fila");
    assert(kv_is_true(vm_global_get(vm, "marcada")));
    click(&source, "fila");
    assert(kv_is_false(vm_global_get(vm, "marcada")));

    // Escribir en un <input bind="nombre">: cambia la variable global y el
    // componente Etiqueta, que depende de ella, se vuelve a construir.
    click(&source, "campo");
    memset(&events, 0, sizeof events);
    snprintf(events.text_input, sizeof events.text_input, "Lu");
    assert(frame(&source, &events) == TRAMA_DOCUMENT_REBUILT);
    KValue nombre = vm_global_get(vm, "nombre");
    assert(dc_is_string(nombre) && strcmp(dc_string_chars(nombre), "AnaLu") == 0);
    assert(markup_contains(view, "Hola AnaLu"));
    // El foco sigue en el campo después de reconstruir: se puede seguir escribiendo.
    snprintf(events.text_input, sizeof events.text_input, "!");
    (void)frame(&source, &events);
    assert(strcmp(dc_string_chars(vm_global_get(vm, "nombre")), "AnaLu!") == 0);

    // Sin cambios de estado no se reconstruye nada.
    assert(frame(&source, &events) == TRAMA_DOCUMENT_UNCHANGED);

    // Un objeto que no es un documento válido se rechaza con un mensaje.
    KValue bad = tk_node_new("botonazo", KV_NULL, KV_NULL);
    TkDocument* invalid = tk_document_build(bad, "", error, sizeof error);
    assert(!invalid && strstr(error, "etiqueta desconocida"));
    dc_release(bad);

    trama_ui_destroy();
    tk_view_destroy(view);
    tk_watch_clear(NULL);
    puts("script_view_test OK");
    return 0;
}
