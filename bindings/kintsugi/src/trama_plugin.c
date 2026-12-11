// Plugin `trama` de la VM de Kintsugi: interfaces de Trama desde los scripts.
//
//   function Contador(props) {
//       return <column gap="8">
//           <text size="24">Contador: {contador}</text>
//           <button onclick={sumar}>Sumar</button>
//       </column>;
//   }
//   trama.window(Contador, {titulo: "Demo"});
//
// Funciones:
//   trama.element(etiqueta, atributos, hijos)  en lo que se compila el marcado
//   trama.window(vista, opciones)              abre una ventana (bloquea hasta cerrarla)
//   trama.watch("variable", funcion)           avisa cuando cambia una variable
//   trama.each(lista, componente)              componente(item, indice) por cada item
//   trama.markup(vista)                        el documento como texto .trama
//   trama.check(vista)                         true si la vista es un documento válido

#include "plugin_autoload.h"
#include "kintsugi_plugin_api.h"
#include "VMInstruction.h"

#include "app.h"
#include "theme.h"
#include "tk_document.h"
#include "tk_node.h"
#include "tk_view.h"
#include "tk_watch.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

KFN_PLUGIN_NAME("trama");
KFN_PLUGIN_VERSION("0.1.0");
KFN_PLUGIN_DESC("Interfaces declarativas con Trama: marcado en los scripts, ventanas y estado");

static KValue arg(KValue args, uint32_t index) {
    return dc_is_array(args) && index < dc_array_len(args) ? dc_array_get(args, index) : KV_NULL;
}

static const char* script_path(KContext* ctx) {
    VM* vm = kctx_vm(ctx);
    return vm && vm->file ? vm->file : "";
}

// Ejecuta la vista una vez (si es una función) y construye su documento.
static TkDocument* build_once(KContext* ctx, KValue view, char* error, size_t error_size) {
    KValue node = view;
    uint8_t type = kv_type(view);
    if (type == TYPE_USER_FUNCTION || type == TYPE_FUNCTION) {
        KValue props = tk_props_empty();
        node = vm_call(kctx_vm(ctx), view, &props, 1);
        dc_release(props);
    } else {
        dc_retain(node);
    }
    TkDocument* document = tk_document_build(node, script_path(ctx), error, error_size);
    dc_release(node);
    return document;
}

KFN_DESC(trama_element) { return "Crea un objeto de Trama: element(etiqueta, atributos, hijos)"; }
KFN_FUN(trama_element) {
    (void)self;
    char error[256] = { 0 };
    KValue node = tk_element(kctx_vm(ctx), arg(args, 0), arg(args, 1), arg(args, 2), error, sizeof error);
    if (error[0]) fprintf(stderr, "❌ trama.element: %s\n", error);
    return node;
}

static int option_int(KValue options, const char* name, int fallback) {
    KValue v = dc_is_dict(options) ? dc_dict_get(options, name) : KV_NULL;
    return kv_is_number(v) ? (int)kv_to_number(v) : fallback;
}

static const char* option_text(KValue options, const char* name) {
    KValue v = dc_is_dict(options) ? dc_dict_get(options, name) : KV_NULL;
    return dc_is_string(v) ? dc_string_chars(v) : NULL;
}

KFN_DESC(trama_window) {
    return "Abre una ventana con la vista (función componente u objeto de Trama). "
           "Opciones: titulo, ancho, alto, tema, frames, captura (PNG del último frame)";
}
KFN_FUN(trama_window) {
    (void)self;
    KValue view = arg(args, 0);
    KValue options = arg(args, 1);

    char error[512] = { 0 };
    if (!trama_theme_load(option_text(options, "tema"), error, sizeof error)) {
        fprintf(stderr, "❌ trama.window: %s\n", error);
        return KV_FALSE;
    }
    const char* font = trama_app_find_font();
    if (!font) {
        fprintf(stderr, "❌ trama.window: no se encontró una fuente; define TRAMA_FONT con la ruta a un TTF/OTF\n");
        return KV_FALSE;
    }
    TkView* tk_view = tk_view_new(kctx_vm(ctx), view, script_path(ctx), error, sizeof error);
    if (!tk_view) {
        fprintf(stderr, "❌ trama.window: %s\n", error);
        return KV_FALSE;
    }

    TramaWindowOptions window = {
        .title = option_text(options, "titulo"),
        .max_frames = (unsigned long)option_int(options, "frames", 0),
        .capture_path = option_text(options, "captura"),
    };
    // Sin opciones en el script, el entorno puede pedir N frames y una
    // captura (pruebas y documentación: TRAMA_FRAMES=3 TRAMA_CAPTURE=a.png).
    const char* env_frames = getenv("TRAMA_FRAMES");
    if (!window.max_frames && env_frames) window.max_frames = strtoul(env_frames, NULL, 10);
    if (!window.capture_path) window.capture_path = getenv("TRAMA_CAPTURE");
    int width = option_int(options, "ancho", 0), height = option_int(options, "alto", 0);
    if (width > 0 && height > 0) {
        window.size_provided = true;
        window.width = width;
        window.height = height;
    }
    TramaDocumentSource source;
    tk_view_source(tk_view, &source);
    int result = trama_app_run(&source, &window, font);
    tk_view_destroy(tk_view);
    return result == 0 ? KV_TRUE : KV_FALSE;
}

KFN_DESC(trama_watch) { return "Llama a funcion(nuevo, anterior) cuando cambia la variable global"; }
KFN_FUN(trama_watch) {
    (void)self;
    KValue name = arg(args, 0), fn = arg(args, 1);
    uint8_t type = kv_type(fn);
    if (!dc_is_string(name) || (type != TYPE_USER_FUNCTION && type != TYPE_FUNCTION)) {
        fprintf(stderr, "❌ trama.watch: uso: trama.watch(\"variable\", funcion)\n");
        return KV_FALSE;
    }
    return tk_watch_add(kctx_vm(ctx), dc_string_chars(name), fn) ? KV_TRUE : KV_FALSE;
}

KFN_DESC(trama_each) { return "Llama a componente(item, indice) por cada item y devuelve el array de resultados"; }
KFN_FUN(trama_each) {
    (void)self;
    KValue list = arg(args, 0), component = arg(args, 1);
    uint8_t type = kv_type(component);
    if (!dc_is_array(list) || (type != TYPE_USER_FUNCTION && type != TYPE_FUNCTION)) {
        fprintf(stderr, "❌ trama.each: uso: trama.each(lista, componente)\n");
        return KV_NULL;
    }
    uint32_t n = dc_array_len(list);
    KValue result = dc_array_new(n);
    for (uint32_t i = 0; i < n; i++) {
        KValue call_args[2] = { dc_array_get(list, i), kv_int(i) };
        KValue item = vm_call(kctx_vm(ctx), component, call_args, 2);
        if (!kv_is_null(item)) dc_array_push(result, item);
        dc_release(item);
    }
    return result;
}

KFN_DESC(trama_markup) { return "Devuelve el documento de la vista como texto .trama"; }
KFN_FUN(trama_markup) {
    (void)self;
    char error[512] = { 0 };
    TkDocument* document = build_once(ctx, arg(args, 0), error, sizeof error);
    if (!document) {
        fprintf(stderr, "❌ trama.markup: %s\n", error);
        return KV_NULL;
    }
    char* text = tk_document_markup(document);
    KValue result = dc_string_new(text ? text : "");
    free(text);
    tk_document_destroy(document);
    return result;
}

KFN_DESC(trama_check) { return "true si la vista es un documento de Trama válido (si no, explica el error)"; }
KFN_FUN(trama_check) {
    (void)self;
    char error[512] = { 0 };
    TkDocument* document = build_once(ctx, arg(args, 0), error, sizeof error);
    if (!document) {
        fprintf(stderr, "❌ trama.check: %s\n", error);
        return KV_FALSE;
    }
    tk_document_destroy(document);
    return KV_TRUE;
}
