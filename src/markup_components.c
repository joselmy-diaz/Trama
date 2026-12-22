// Elementos propios en los documentos .trama.
//
//   <component name="Card" title="Untitled" tone="surface">
//     <column p-4 gap-2 rounded-xl background="{tone}" h-auto>
//       <text text-lg>{title}</text>
//       <slot/>
//     </column>
//   </component>
//
//   <Card title="Hello" p-8><text>Body</text></Card>
//
// - <component name="Nombre">: el nombre empieza con mayúscula; sus otros
//   atributos son las props con su valor por defecto. Dentro, un solo
//   elemento raíz. Se puede definir en cualquier sitio del documento.
// - {prop} se cambia por su valor en los textos y en los valores de los
//   atributos (solo las props declaradas: otras llaves se quedan como están).
// - <slot/> es donde van los hijos del uso.
// - Un atributo del uso que no es una prop va a la raíz del componente y gana
//   al suyo (también las utilidades: <Card p-8>).
// - Un componente puede usar otros (no a sí mismo: hay un límite de anidado).
// - Una etiqueta con mayúscula o con punto (<ui.Card>) que el documento no
//   define solo vale en una página que abre un programa (trama.window,
//   trama.load): es una función o un componente suyo
//   (keep_unknown_components).
//
// Todo pasa antes de comprobar el documento (markup_validate), así que el
// resto de Trama solo ve las etiquetas de siempre.

#include "markup.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MAX_COMPONENTS     128
#define MAX_NESTING        32

typedef struct {
    const MarkupNode *definition;   // el nodo <component>
} Component;

typedef struct {
    MarkupDocument *document;
    Component items[MAX_COMPONENTS];
    size_t count;
} Registry;

static bool fail(Registry *r, unsigned line, const char *format, const char *a, const char *b) {
    char message[192];
    snprintf(message, sizeof message, format, a ? a : "", b ? b : "");
    markup_set_error(r->document, line, message);
    return false;
}

static const Component *find(const Registry *r, const char *name) {
    for (size_t i = 0; i < r->count; i++) {
        if (strcmp(markup_get_attribute(r->items[i].definition, "name"), name) == 0) return &r->items[i];
    }
    return NULL;
}

static bool is_component_name(const char *name) {
    return isupper((unsigned char)name[0]);
}

// Quita de la lista (y de los hijos) las <component> y las apunta.
static bool collect(Registry *r, MarkupNode **list) {
    MarkupNode **link = list;
    while (*link) {
        MarkupNode *node = *link;
        if (node->type != MARKUP_NODE_ELEMENT) {
            link = &node->next;
            continue;
        }
        unsigned line = node->line;
        if (strcmp(node->name, "component") == 0) {
            const char *name = markup_get_attribute(node, "name");
            if (!name || !is_component_name(name)) {
                return fail(r, line, "<component> needs a name that starts with a capital letter", NULL, NULL);
            }
            if (find(r, name)) return fail(r, line, "component <%s> is defined twice", name, NULL);
            if (r->count >= MAX_COMPONENTS) return fail(r, line, "too many components", NULL, NULL);
            size_t roots = 0;
            for (const MarkupNode *child = node->children; child; child = child->next) roots++;
            if (roots != 1 || node->children->type != MARKUP_NODE_ELEMENT) {
                return fail(r, line, "<component name=\"%s\"> needs exactly one root element", name, NULL);
            }
            if (!collect(r, &node->children->children)) return false;
            r->items[r->count++] = (Component){ .definition = node };
            *link = node->next;   // la definición no se dibuja
            continue;
        }
        if (!collect(r, &node->children)) return false;
        link = &node->next;
    }
    return true;
}

// ---------------------------------------------------------------- copiar

typedef struct {
    const Component *component;
    const MarkupNode *use;        // <Card ...>: sus atributos y sus hijos
} Instance;

// Valor de la prop `name` en este uso (o su valor por defecto); NULL si no es una prop.
static const char *prop_value(const Instance *in, const char *name, size_t length) {
    const MarkupNode *definition = in->component->definition;
    for (size_t i = 0; i < definition->attribute_count; i++) {
        const char *prop = definition->attributes[i].name;
        if (strcmp(prop, "name") == 0 || strlen(prop) != length || strncmp(prop, name, length) != 0) continue;
        const char *given = markup_get_attribute(in->use, prop);
        return given ? given : definition->attributes[i].value;
    }
    return NULL;
}

// Copia `text` en `out` cambiando cada {prop} por su valor.
static bool substitute(Registry *r, const Instance *in, const char *text, char *out, size_t size, unsigned line) {
    size_t used = 0;
    for (const char *at = text; *at;) {
        const char *close = *at == '{' ? strchr(at + 1, '}') : NULL;
        const char *value = close ? prop_value(in, at + 1, (size_t)(close - at - 1)) : NULL;
        const char *piece = value ? value : at;
        size_t length = value ? strlen(value) : 1;
        if (used + length >= size) {
            return fail(r, line, "text too long after replacing the props of <%s>",
                        markup_get_attribute(in->component->definition, "name"), NULL);
        }
        memcpy(out + used, piece, length);
        used += length;
        at = value ? close + 1 : at + 1;
    }
    out[used] = '\0';
    return true;
}

static MarkupNode *copy_node(Registry *r, const MarkupNode *node, const Instance *in);

// Copia una lista de hermanos; un <slot/> se cambia por los hijos del uso.
static MarkupNode *copy_list(Registry *r, const MarkupNode *list, const Instance *in, bool *ok) {
    MarkupNode *head = NULL;
    for (const MarkupNode *node = list; node && *ok; node = node->next) {
        if (in && node->type == MARKUP_NODE_ELEMENT && strcmp(node->name, "slot") == 0) {
            head = markup_append_node(head, copy_list(r, in->use->children, NULL, ok));
            continue;
        }
        MarkupNode *copy = copy_node(r, node, in);
        if (!copy) *ok = false;
        head = markup_append_node(head, copy);
    }
    return head;
}

// Copia un nodo con sus hijos. Con `in`, cambia las {props}; sin él (los
// hijos del uso, que vienen de fuera del componente) los copia tal cual.
// Copia de `text` en la memoria del documento, con las {props} cambiadas si hay `in`.
static const char *copy_text(Registry *r, const Instance *in, const char *text, unsigned line) {
    char replaced[MARKUP_MAX_VALUE_LENGTH];
    if (in && strchr(text, '{')) {
        if (!substitute(r, in, text, replaced, sizeof replaced, line)) return NULL;
        text = replaced;
    }
    return markup_strdup(r->document, text, strlen(text));
}

static MarkupNode *copy_node(Registry *r, const MarkupNode *node, const Instance *in) {
    MarkupNode *copy = markup_new_node(r->document, node->type, node->line);
    if (!copy) return NULL;
    snprintf(copy->name, sizeof copy->name, "%s", node->name);
    if (!(copy->text = copy_text(r, in, node->text, node->line))) return NULL;
    if (!markup_reserve_attributes(r->document, copy, node->attribute_count)) return NULL;
    copy->attribute_count = node->attribute_count;
    for (size_t i = 0; i < node->attribute_count; i++) {
        snprintf(copy->attributes[i].name, sizeof copy->attributes[i].name, "%s", node->attributes[i].name);
        if (!(copy->attributes[i].value = copy_text(r, in, node->attributes[i].value, node->line))) return NULL;
    }
    bool ok = true;
    copy->children = copy_list(r, node->children, in, &ok);
    return ok ? copy : NULL;
}

static bool set_attribute(Registry *r, MarkupNode *node, const char *name, const char *value) {
    if (!markup_get_attribute(node, name) && node->attribute_count >= MARKUP_MAX_NODE_ATTRIBUTES) {
        return fail(r, node->line, "too many attributes on <%s>", node->name, NULL);
    }
    return markup_set_attribute(r->document, node, name, value);
}

// Los atributos del uso que no son props van a la raíz y le ganan. Las
// utilidades (<Card p-8>) se convierten con la etiqueta de la raíz.
static bool fall_through(Registry *r, const Instance *in, MarkupNode *root) {
    MarkupNode *extra = calloc(1, sizeof *extra);
    if (!extra) return fail(r, root->line, "out of memory", NULL, NULL);
    extra->type = MARKUP_NODE_ELEMENT;
    extra->text = "";
    extra->line = in->use->line;
    snprintf(extra->name, sizeof extra->name, "%s", root->name);
    if (!markup_reserve_attributes(r->document, extra, in->use->attribute_count)) {
        free(extra);
        return false;
    }
    for (size_t i = 0; i < in->use->attribute_count; i++) {
        const char *name = in->use->attributes[i].name;
        if (prop_value(in, name, strlen(name))) continue;
        extra->attributes[extra->attribute_count] = in->use->attributes[i];
        extra->attribute_count++;
    }
    bool ok = markup_expand_utilities(r->document, extra);
    for (size_t i = 0; ok && i < extra->attribute_count; i++) {
        ok = set_attribute(r, root, extra->attributes[i].name, extra->attributes[i].value);
    }
    free(extra);
    return ok;
}

// Cambia cada uso de un componente de la lista por su copia (y sigue dentro).
static bool expand_list(Registry *r, MarkupNode **list, unsigned nesting) {
    MarkupNode **link = list;
    while (*link) {
        MarkupNode *node = *link;
        if (node->type != MARKUP_NODE_ELEMENT) {
            link = &node->next;
            continue;
        }
        bool dotted = strchr(node->name, '.') != NULL;   // <ui.Card>: del programa
        if (!dotted && !is_component_name(node->name)) {
            if (!expand_list(r, &node->children, nesting)) return false;
            link = &node->next;
            continue;
        }
        const Component *component = dotted ? NULL : find(r, node->name);
        if (!component) {
            if (r->document->keep_unknown_components) {
                if (!expand_list(r, &node->children, nesting)) return false;
                link = &node->next;
                continue;
            }
            if (dotted) {
                return fail(r, node->line, "<%s> is a component of a program: open this page from it "
                            "(trama.window or trama.load)", node->name, NULL);
            }
            return fail(r, node->line, "unknown component: <%s> (define it with <component name=\"%s\">, "
                        "or open the page from a program that has it: trama.window, trama.load)",
                        node->name, node->name);
        }
        if (nesting >= MAX_NESTING) {
            return fail(r, node->line, "components nested too deep (does <%s> use itself?)", node->name, NULL);
        }
        Instance in = { .component = component, .use = node };
        MarkupNode *root = copy_node(r, component->definition->children, &in);
        if (!root) return false;
        root->line = node->line;   // los errores de la raíz, en la línea del uso
        if (!fall_through(r, &in, root)) return false;
        root->next = node->next;
        *link = root;
        // Lo copiado puede usar otros componentes (de la definición o del slot).
        MarkupNode *single = root;
        MarkupNode *after = root->next;
        single->next = NULL;
        if (!expand_list(r, link, nesting + 1)) return false;
        while (*link) link = &(*link)->next;
        *link = after;
    }
    return true;
}

bool markup_expand_components(MarkupDocument *document) {
    if (!document || document->failed) return false;
    Registry *r = calloc(1, sizeof *r);
    if (!r) {
        markup_set_error(document, 0, "out of memory");
        return false;
    }
    r->document = document;
    bool ok = collect(r, &document->root) &&
              expand_list(r, &document->root, 0);
    free(r);
    return ok;
}

bool markup_component_definitions(MarkupDocument *document,
                                  void (*each)(void *data, const MarkupNode *definition),
                                  void *data) {
    if (!document || document->failed) return false;
    Registry *r = calloc(1, sizeof *r);
    if (!r) {
        markup_set_error(document, 0, "out of memory");
        return false;
    }
    r->document = document;
    bool ok = collect(r, &document->root);
    for (size_t i = 0; ok && i < r->count; i++) each(data, r->items[i].definition);
    free(r);
    return ok;
}
