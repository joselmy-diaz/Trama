#include "tk_order.h"

#include "markup.h"
#include "VMInstruction.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// Sin un orden escrito (las claves de un objeto): primero lo que cambia más
// cosas, como en la hoja de estilos de Tailwind (p, luego px, luego pl).
static int generality(const char* name) {
    const char* colon = strrchr(name, ':');
    if (colon) name = colon + 1;
    if (*name == '-') name++;
    if (strncmp(name, "size-", 5) == 0 || strncmp(name, "inset-", 6) == 0 || strcmp(name, "center") == 0) return 0;
    if (strncmp(name, "px-", 3) == 0 || strncmp(name, "py-", 3) == 0) return 0;
    return 1;
}

static bool is_on(KValue value) {
    return kv_is_bool(value) ? kv_is_true(value)
                             : dc_is_string(value) && strcmp(dc_string_chars(value), "true") == 0;
}

// ---------------------------------------------------------------- recorrer

// La siguiente palabra de `*at` (sin '\0'), o NULL.
static const char* next_word(const char** at, size_t* length) {
    const char* word = *at + strspn(*at, " \t\r\n");
    *length = strcspn(word, " \t\r\n");
    *at = word + *length;
    return *length ? word : NULL;
}

static bool order_has(const char* order, const char* key) {
    size_t length;
    for (const char* word; (word = next_word(&order, &length));) {
        if (strlen(key) == length && memcmp(word, key, length) == 0) return true;
    }
    return false;
}

typedef struct {
    const char*    order;   // las que ya se recorrieron
    int            generality;
    DcEntryVisitor visit;
    void*          data;
    bool           stopped;
} Rest;

static bool visit_rest(const char* key, KValue value, void* ud) {
    Rest* rest = ud;
    if (generality(key) != rest->generality || order_has(rest->order, key)) return true;
    rest->stopped = !rest->visit(key, value, rest->data);
    return !rest->stopped;
}

void tk_order_foreach(KValue attrs, KValue order, DcEntryVisitor visit, void* data) {
    // Una función no es un objeto de atributos: <row {...f}/> no copia lo que captura.
    if (!dc_is_dict(attrs) || vm_is_closure(attrs)) return;
    const char* names = dc_is_string(order) ? dc_string_chars(order) : "";
    uint32_t seen = 0;
    size_t length;
    const char* at = names;
    for (const char* word; (word = next_word(&at, &length));) {
        char small[64];
        char* key = length < sizeof small ? small : malloc(length + 1);
        if (!key) return;
        memcpy(key, word, length);
        key[length] = '\0';
        // Repetida (p-4 p-1 p-4): cuenta la última vez.
        bool ok = true;
        if (!order_has(at, key) && dc_dict_has(attrs, key)) {
            seen++;
            ok = visit(key, dc_dict_get(attrs, key), data);
        }
        if (key != small) free(key);
        if (!ok) return;
    }
    if (seen == dc_dict_count(attrs)) return;
    Rest rest = { .order = names, .visit = visit, .data = data };
    for (int g = 0; g < 2 && !rest.stopped; g++) {
        rest.generality = g;
        dc_dict_foreach(attrs, visit_rest, &rest);
    }
}

// ---------------------------------------------------------------- resolver

typedef struct {
    char*       key;
    KValue      value;     // con su referencia
    unsigned    segment;   // entre tramos, una utilidad gana a un atributo de antes
    MarkupNode* covers;    // en qué atributos se convierte (NULL: sin mirar)
    bool        looked;
} Item;

typedef struct {
    const char*    tag;    // NULL: un componente
    Item*          items;
    size_t         count, capacity;
    unsigned       segment;
    MarkupDocument scratch;
} Sequence;

static void remove_item(Sequence* s, size_t at) {
    free(s->items[at].key);
    dc_release(s->items[at].value);
    free(s->items[at].covers);
    memmove(s->items + at, s->items + at + 1, (--s->count - at) * sizeof *s->items);
}

static void add_item(Sequence* s, const char* key, size_t length, KValue value) {
    for (size_t i = 0; i < s->count; i++) {
        if (strlen(s->items[i].key) == length && memcmp(s->items[i].key, key, length) == 0) {
            remove_item(s, i);
            break;
        }
    }
    if (s->count == s->capacity) {
        size_t capacity = s->capacity ? s->capacity * 2 : 16;
        Item* grown = realloc(s->items, capacity * sizeof *grown);
        if (!grown) return;
        s->items = grown;
        s->capacity = capacity;
    }
    char* copy = strndup(key, length);
    if (!copy) return;
    dc_retain(value);
    s->items[s->count++] = (Item){ .key = copy, .value = value, .segment = s->segment };
}

// class: en una etiqueta, cada palabra es una utilidad más; en un componente
// se queda en props.class, detrás de lo que hubiera.
static void add_class(Sequence* s, KValue value) {
    if (!dc_is_string(value)) return;
    const char* text = dc_string_chars(value);
    if (s->tag) {
        size_t length;
        for (const char* word; (word = next_word(&text, &length));) add_item(s, word, length, KV_TRUE);
        return;
    }
    for (size_t i = 0; i < s->count; i++) {
        if (strcmp(s->items[i].key, "class") != 0 || !dc_is_string(s->items[i].value)) continue;
        const char* before = dc_string_chars(s->items[i].value);
        size_t size = strlen(before) + strlen(text) + 2;
        char* joined = malloc(size);
        if (!joined) return;
        snprintf(joined, size, "%s %s", before, text);
        KValue all = dc_string_new(joined);
        free(joined);
        add_item(s, "class", 5, all);
        dc_release(all);
        return;
    }
    add_item(s, "class", 5, value);
}

static bool add_entry(const char* key, KValue value, void* ud) {
    if (strcmp(key, "children") == 0 || kv_is_null(value)) return true;
    if (strcmp(key, "class") == 0) add_class(ud, value);
    else add_item(ud, key, strlen(key), value);
    return true;
}

// Lo escrito en un elemento, con su orden (los tramos, si hay {...objeto}).
static void add_attributes(Sequence* s, KValue attrs, KValue order) {
    if (!dc_is_array(order)) {
        tk_order_foreach(attrs, order, add_entry, s);
        s->segment++;
        return;
    }
    for (uint32_t i = 0; i < dc_array_len(order); i++) {
        KValue part = dc_array_get(order, i);
        if (dc_is_string(part)) {
            const char* at = dc_string_chars(part);
            size_t length;
            for (const char* word; (word = next_word(&at, &length));) {
                char* key = strndup(word, length);
                if (!key) return;
                // El valor es el del final: si un objeto de después lo
                // cambia, también cambia aquí el sitio.
                if (strcmp(key, "class") != 0) add_entry(key, dc_dict_get(attrs, key), s);
                free(key);
            }
        } else if (dc_is_array(part)) {
            add_class(s, dc_array_get(part, 0));
            continue;   // sigue el mismo tramo
        } else if (dc_is_dict(part)) {
            s->segment++;
            tk_order_foreach(part, KV_NULL, add_entry, s);
            s->segment++;
        }
    }
    s->segment++;
}

// Los atributos en los que se convierte una utilidad, o NULL si no lo es.
// De un componente no se sabe la etiqueta: vale la primera que la acepte.
static const MarkupNode* covers(Sequence* s, Item* item) {
    if (item->looked) return item->covers;
    item->looked = true;
    if (!is_on(item->value) || strlen(item->key) >= MARKUP_MAX_NAME_LENGTH) return NULL;
    static const char* const tags[] = { "button", "row", "text", "image", "grid", "input", "separator" };
    size_t n = s->tag ? 1 : sizeof tags / sizeof tags[0];
    for (size_t i = 0; i < n; i++) {
        const char* tag = s->tag ? s->tag : tags[i];
        // Un atributo con ese nombre (disabled) no es una utilidad.
        if (markup_attribute_allowed(tag, item->key) && strcmp(item->key, "border") != 0 &&
            strcmp(item->key, "shadow") != 0) continue;
        MarkupNode* node = calloc(1, sizeof *node);
        if (!node) return NULL;
        node->type = MARKUP_NODE_ELEMENT;
        node->text = "";
        snprintf(node->name, sizeof node->name, "%s", tag);
        if (markup_set_attribute(&s->scratch, node, item->key, "true") &&
            markup_expand_utilities(&s->scratch, node)) {
            return item->covers = node;
        }
        free(node);
        s->scratch.failed = false;   // esta etiqueta no la acepta
        s->scratch.error[0] = '\0';
    }
    return NULL;
}

static bool covers_all(const MarkupNode* later, const MarkupNode* earlier) {
    if (!later || !earlier || earlier->attribute_count == 0) return false;
    for (size_t i = 0; i < earlier->attribute_count; i++) {
        if (!markup_get_attribute(later, earlier->attributes[i].name)) return false;
    }
    return true;
}

// ¿Iría `a` después de `b` sin un orden escrito?
static bool sorts_after(const char* a, const char* b) {
    int first = generality(a), second = generality(b);
    return first != second ? first > second : strcmp(a, b) > 0;
}

static void drop_losers(Sequence* s) {
    for (size_t i = 0; i < s->count;) {
        Item* earlier = &s->items[i];
        bool on = is_on(earlier->value), lost = false;
        for (size_t j = i + 1; j < s->count && !lost; j++) {
            Item* later = &s->items[j];
            if (!is_on(later->value)) continue;
            if (later->segment > earlier->segment && !on) {
                const MarkupNode* node = strncmp(earlier->key, "on", 2) == 0 ? NULL : covers(s, later);
                lost = node && markup_get_attribute(node, earlier->key);
            } else if (!s->tag && on && sorts_after(earlier->key, later->key)) {
                lost = covers_all(covers(s, later), covers(s, earlier));
            }
        }
        if (lost) remove_item(s, i);
        else i++;
    }
}

// ¿Hay dos utilidades escritas al revés de como se recorrerían?
typedef struct {
    char previous[MARKUP_MAX_NAME_LENGTH];
    bool found;
} Reversed;

static bool look_reversed(const char* key, KValue value, void* ud) {
    Reversed* r = ud;
    if (!is_on(value) || strlen(key) >= sizeof r->previous) return true;
    r->found = r->previous[0] && sorts_after(r->previous, key);
    snprintf(r->previous, sizeof r->previous, "%s", key);
    return !r->found;
}

void tk_order_resolve(const char* tag, KValue base, KValue base_order, KValue attrs, KValue order,
                      KValue* out, KValue* out_order) {
    *out_order = KV_NULL;
    if (!dc_is_dict(base) && !dc_is_array(order)) {
        // Lo normal: no hay nada que mezclar.
        Reversed reversed = { 0 };
        if (!tag && dc_is_string(order)) tk_order_foreach(attrs, order, look_reversed, &reversed);
        if (!reversed.found) {
            *out = dc_is_dict(attrs) ? (dc_retain(attrs), attrs) : dc_tree_new();
            if (tag && dc_is_string(order)) *out_order = (dc_retain(order), order);
            return;
        }
    }
    Sequence s = { .tag = tag };
    if (dc_is_dict(base)) add_attributes(&s, base, base_order);
    add_attributes(&s, attrs, order);
    drop_losers(&s);

    *out = dc_tree_new();
    size_t size = 1;
    for (size_t i = 0; i < s.count; i++) size += strlen(s.items[i].key) + 1;
    char* names = tag && s.count > 1 ? calloc(1, size) : NULL;
    size_t used = 0;
    for (size_t i = 0; i < s.count; i++) {
        dc_dict_put(*out, s.items[i].key, s.items[i].value);
        if (names) used += (size_t)snprintf(names + used, size - used, "%s%s", used ? " " : "", s.items[i].key);
    }
    if (names) *out_order = dc_string_new(names);
    free(names);
    while (s.count) remove_item(&s, s.count - 1);
    free(s.items);
    markup_free(&s.scratch);
}
