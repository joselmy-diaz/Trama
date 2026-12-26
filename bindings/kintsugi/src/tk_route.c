#include "tk_route.h"

#include "kintsugi_sdk.h"
#include "tk_error.h"
#include "tk_node.h"

#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct Routes {
    struct VM*     vm;
    char*          entries[TK_ROUTE_HISTORY];
    size_t         count, current;
    bool           given;     // la dio alguien: no se usa la de la ventana
    uint64_t       version;
    struct Routes* next;
} Routes;

typedef struct {
    KValue parts;   // textos
    KValue query;   // clave -> texto
} Route;

// La lista es de todos los hilos; cada Routes, solo del hilo de su VM.
static pthread_mutex_t list_lock = PTHREAD_MUTEX_INITIALIZER;
static Routes*         list;

// ---------------------------------------------------------------- texto

static int hex(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

static bool valid_utf8(const unsigned char* s, size_t n) {
    for (size_t i = 0; i < n;) {
        unsigned char c = s[i];
        size_t more = c < 0x80 ? 0 : c >= 0xC2 && c < 0xE0 ? 1 : (c & 0xF0) == 0xE0 ? 2 : c >= 0xF0 && c < 0xF5 ? 3 : 9;
        if (more == 9 || i + more >= n) return false;
        for (size_t k = 1; k <= more; k++) {
            if ((s[i + k] & 0xC0) != 0x80) return false;
        }
        // Formas largas, sustitutos y lo que pasa de U+10FFFF.
        if ((c == 0xE0 && s[i + 1] < 0xA0) || (c == 0xED && s[i + 1] > 0x9F) ||
            (c == 0xF0 && s[i + 1] < 0x90) || (c == 0xF4 && s[i + 1] > 0x8F)) return false;
        i += more + 1;
    }
    return true;
}

// El texto de un trozo con %XX. Si algo no vale, se deja como está.
static KValue decode(const char* text, size_t n) {
    char* out = malloc(n + 1);
    if (!out) return dc_string_new("");
    size_t length = 0;
    bool ok = true;
    for (size_t i = 0; i < n && ok; i++) {
        if (text[i] != '%') {
            out[length++] = text[i];
            continue;
        }
        int high = i + 2 < n ? hex(text[i + 1]) : -1;
        int low = high >= 0 ? hex(text[i + 2]) : -1;
        ok = low >= 0 && (high || low);
        if (ok) out[length++] = (char)(high * 16 + low);
        i += 2;
    }
    if (!ok || !valid_utf8((const unsigned char*)out, length)) {
        memcpy(out, text, n);
        length = n;
    }
    out[length] = '\0';
    KValue value = dc_string_new(out);
    free(out);
    return value;
}

typedef struct {
    char   text[TK_ROUTE_MAX];
    size_t length;
    bool   full;
    bool   first;    // el siguiente parámetro es el primero
} Writer;

static void put(Writer* w, char c) {
    if (w->length + 1 >= sizeof w->text) {
        w->full = true;
        return;
    }
    w->text[w->length++] = c;
    w->text[w->length] = '\0';
}

// Como encodeURIComponent.
static void put_encoded(Writer* w, const char* text) {
    for (const unsigned char* c = (const unsigned char*)text; *c && !w->full; c++) {
        if ((*c >= 'a' && *c <= 'z') || (*c >= 'A' && *c <= 'Z') || (*c >= '0' && *c <= '9') || strchr("-_.!~*'()", *c)) {
            put(w, (char)*c);
        } else {
            put(w, '%');
            put(w, "0123456789ABCDEF"[*c >> 4]);
            put(w, "0123456789ABCDEF"[*c & 15]);
        }
    }
}

static bool put_parameter(const char* key, KValue value, void* self) {
    Writer* w = self;
    put(w, w->first ? '?' : '&');
    w->first = false;
    put_encoded(w, key);
    put(w, '=');
    put_encoded(w, dc_string_chars(value));
    return !w->full;
}

static bool write_route(Writer* w, const Route* route) {
    *w = (Writer){ .first = true };
    uint32_t n = dc_array_len(route->parts);
    if (n == 0) put(w, '/');
    for (uint32_t i = 0; i < n; i++) {
        put(w, '/');
        put_encoded(w, dc_string_chars(dc_array_get(route->parts, i)));
    }
    dc_dict_foreach(route->query, put_parameter, w);
    return !w->full;
}

static void push_part(KValue parts, const char* text, size_t n) {
    if (n == 0) return;
    KValue part = decode(text, n);
    dc_array_push(parts, part);
    dc_release(part);
}

static Route read_route(const char* text) {
    Route route = { .parts = dc_array_new(4), .query = dc_tree_new() };
    if (*text == '#') text++;
    size_t path = strcspn(text, "?");
    for (size_t at = 0; at < path;) {
        size_t n = strcspn(text + at, "/?");
        push_part(route.parts, text + at, n);
        at += n + 1;
    }
    const char* rest = text[path] ? text + path + 1 : "";
    while (*rest) {
        size_t n = strcspn(rest, "&");
        size_t key = 0;
        while (key < n && rest[key] != '=') key++;
        if (key > 0) {
            KValue name = decode(rest, key);
            KValue value = key < n ? decode(rest + key + 1, n - key - 1) : dc_string_new("");
            dc_dict_put(route.query, dc_string_chars(name), value);
            dc_release(name);
            dc_release(value);
        }
        rest += n + (rest[n] == '&');
    }
    return route;
}

static void free_route(Route* route) {
    dc_release(route->parts);
    dc_release(route->query);
}

// ---------------------------------------------------------------- historial

static void set_entry(Routes* routes, const char* text, bool replace) {
    char* copy = strdup(text);
    if (!copy) return;
    if (replace) {
        free(routes->entries[routes->current]);
    } else {
        // Lo que había adelante se pierde; con el historial lleno, lo más viejo.
        while (routes->count > routes->current + 1) free(routes->entries[--routes->count]);
        if (routes->count == TK_ROUTE_HISTORY) {
            free(routes->entries[0]);
            memmove(routes->entries, routes->entries + 1, (TK_ROUTE_HISTORY - 1) * sizeof *routes->entries);
            routes->count--;
        }
        routes->current = routes->count++;
    }
    routes->entries[routes->current] = copy;
    routes->version++;
}

// Una ruta de fuera (KINTSUGI_ROUTE, la opción route) en su forma única.
static bool clean_route(const char* text, Writer* out, char* error, size_t error_size) {
    if (text[text[0] == '#'] != '/') {
        snprintf(error, error_size, "a route starts with \"/\", not \"%.80s\"", text);
        return false;
    }
    Route route = read_route(text);
    bool ok = write_route(out, &route);
    free_route(&route);
    if (!ok) snprintf(error, error_size, "the route is too long (at most %d bytes)", TK_ROUTE_MAX - 1);
    return ok;
}

static Routes* routes_of(struct VM* vm) {
    pthread_mutex_lock(&list_lock);
    Routes* routes = list;
    while (routes && routes->vm != vm) routes = routes->next;
    if (!routes && (routes = calloc(1, sizeof *routes))) {
        routes->vm = vm;
        routes->entries[0] = strdup("/");
        routes->count = 1;
        // Se quita del entorno: no es para los programas que abra este.
        const char* asked = getenv("KINTSUGI_ROUTE");
        if (asked && *asked) {
            char error[160];
            Writer clean;
            routes->given = clean_route(asked, &clean, error, sizeof error);
            if (routes->given) set_entry(routes, clean.text, true);
            else TK_ERROR("trama: KINTSUGI_ROUTE: %s\n", error);
            unsetenv("KINTSUGI_ROUTE");
        }
        routes->next = list;
        list = routes;
    }
    pthread_mutex_unlock(&list_lock);
    return routes;
}

static const char* current_text(const Routes* routes) {
    const char* text = routes ? routes->entries[routes->current] : NULL;
    return text ? text : "/";
}

bool tk_route_open(struct VM* vm, const char* fallback, char* error, size_t error_size) {
    Routes* routes = routes_of(vm);
    if (!routes || !fallback) return true;
    Writer clean;
    if (!clean_route(fallback, &clean, error, error_size)) return false;
    if (!routes->given) set_entry(routes, clean.text, true);
    routes->given = true;
    return true;
}

uint64_t tk_route_version(struct VM* vm) {
    Routes* routes = routes_of(vm);
    return routes ? routes->version : 0;
}

bool tk_route_move(struct VM* vm, int direction) {
    Routes* routes = routes_of(vm);
    if (!routes || (direction < 0 ? routes->current == 0 : routes->current + 1 >= routes->count)) return false;
    routes->current += direction < 0 ? (size_t)-1 : 1;
    routes->version++;
    return true;
}

// ---------------------------------------------------------------- valores

static void put_text(KValue dict, const char* key, const char* text) {
    KValue value = dc_string_new(text);
    dc_dict_put(dict, key, value);
    dc_release(value);
}

// Las partes desde `from`, unidas con "/" y sin codificar.
static char* join_parts(KValue parts, uint32_t from, const char* start) {
    size_t size = strlen(start) + 1;
    uint32_t n = dc_array_len(parts);
    for (uint32_t i = from; i < n; i++) size += dc_string_len(dc_array_get(parts, i)) + 1;
    char* text = malloc(size);
    if (!text) return NULL;
    strcpy(text, start);
    char* end = text + strlen(text);
    for (uint32_t i = from; i < n; i++) end += sprintf(end, "%s%s", i > from ? "/" : "", dc_string_chars(dc_array_get(parts, i)));
    return text;
}

KValue tk_route_value(struct VM* vm) {
    Routes* routes = routes_of(vm);
    const char* text = current_text(routes);
    Route route = read_route(text);
    KValue value = dc_tree_new();
    char* path = join_parts(route.parts, 0, "/");
    put_text(value, "path", path ? path : "/");
    free(path);
    put_text(value, "text", text);
    dc_dict_put(value, "parts", route.parts);
    dc_dict_put(value, "query", route.query);
    dc_dict_put(value, "back", routes && routes->current > 0 ? KV_TRUE : KV_FALSE);
    dc_dict_put(value, "forward", routes && routes->current + 1 < routes->count ? KV_TRUE : KV_FALSE);
    free_route(&route);
    return value;
}

KValue tk_route_match(struct VM* vm, const char* pattern) {
    Route route = read_route(current_text(routes_of(vm)));
    KValue found = dc_tree_new();
    uint32_t n = dc_array_len(route.parts), i = 0;
    bool ok = true, rest = false;
    for (const char* at = pattern; *at && ok && !rest;) {
        size_t length = strcspn(at, "/");
        if (length == 1 && *at == '*' && !at[1]) {
            rest = true;
            char* text = join_parts(route.parts, i, "");
            put_text(found, "rest", text ? text : "");
            free(text);
        } else if (length > 0) {
            KValue part = i < n ? dc_array_get(route.parts, i++) : KV_NULL;
            char name[64];
            snprintf(name, sizeof name, "%.*s", (int)(length > 1 ? length - 1 : 0), at + 1);
            if (kv_is_null(part)) ok = false;
            else if (*at == ':' && length > 1) dc_dict_put(found, name, part);
            else ok = dc_string_len(part) == length && memcmp(dc_string_chars(part), at, length) == 0;
        }
        at += length + (at[length] == '/');
    }
    ok = ok && (rest || i == n);
    free_route(&route);
    if (ok) return found;
    dc_release(found);
    return KV_NULL;
}

typedef struct {
    KValue query;
    char*  error;
    size_t error_size;
    bool   ok;
} QueryCopy;

// Un número, un texto o true/false como texto. KV_NULL si es otra cosa.
static KValue as_text(KValue value) {
    if (dc_is_string(value)) {
        dc_retain(value);
        return value;
    }
    char text[64];
    return tk_value_text(value, text, sizeof text) ? dc_string_new(text) : KV_NULL;
}

static bool copy_parameter(const char* key, KValue value, void* self) {
    QueryCopy* copy = self;
    if (kv_is_null(value) || !*key) return true;
    KValue text = as_text(value);
    if (kv_is_null(text)) {
        snprintf(copy->error, copy->error_size, "query.%.60s must be a text, a number or true/false", key);
        copy->ok = false;
        return false;
    }
    dc_dict_put(copy->query, key, text);
    dc_release(text);
    return true;
}

// Las partes que da el programa en una lista: ["net", name].
static bool parts_of_list(KValue items, KValue parts, char* error, size_t error_size) {
    uint32_t n = dc_array_len(items);
    for (uint32_t i = 0; i < n; i++) {
        KValue text = as_text(dc_array_get(items, i));
        if (kv_is_null(text) || dc_string_len(text) == 0) {
            snprintf(error, error_size, "part %u of the route must be a text or a number, not empty", i + 1);
            dc_release(text);
            return false;
        }
        dc_array_push(parts, text);
        dc_release(text);
    }
    return true;
}

bool tk_route_go(struct VM* vm, KValue target, KValue options, bool* changed, char* error, size_t error_size) {
    *changed = false;
    Routes* routes = routes_of(vm);
    if (!routes) return false;
    const char* text = dc_is_string(target) ? dc_string_chars(target) : NULL;
    bool same_path = kv_is_null(target) || (text && (!*text || *text == '?'));
    if (!same_path && !dc_is_array(target) && !(text && text[text[0] == '#'] == '/')) {
        snprintf(error, error_size, "a route is a text that starts with \"/\" or a list of parts: \"/notes/3\", [\"notes\", 3]");
        return false;
    }
    Route route = read_route(text ? text : "");
    bool ok = true;
    if (same_path) {
        Route now = read_route(current_text(routes));
        dc_release(route.parts);
        route.parts = now.parts;
        dc_release(now.query);
    } else if (!text) {
        ok = parts_of_list(target, route.parts, error, error_size);
    }
    KValue query = dc_is_dict(options) ? dc_dict_get(options, "query") : KV_NULL;
    if (ok && dc_is_dict(query)) {
        QueryCopy copy = { .query = route.query, .error = error, .error_size = error_size, .ok = true };
        dc_dict_foreach(query, copy_parameter, &copy);
        ok = copy.ok;
    }
    Writer clean;
    if (ok && !write_route(&clean, &route)) {
        snprintf(error, error_size, "the route is too long (at most %d bytes)", TK_ROUTE_MAX - 1);
        ok = false;
    }
    free_route(&route);
    if (!ok) return false;
    routes->given = true;
    if (strcmp(clean.text, current_text(routes)) == 0) return true;
    set_entry(routes, clean.text, dc_is_dict(options) && kv_is_true(dc_dict_get(options, "replace")));
    *changed = true;
    return true;
}
