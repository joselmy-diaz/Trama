#include "tk_watch.h"

#include "kintsugi_sdk.h"

#include <stdlib.h>
#include <string.h>

typedef struct {
    struct VM* vm;
    char*      name;
    KValue     function;
    KValue     last;        // último valor visto (retenido)
} Watcher;

// Solo el hilo de la VM que abrió la ventana toca esta lista.
static Watcher* watchers;
static size_t   watcher_count;
static size_t   watcher_capacity;
static uint64_t checked_version;
static struct VM* checked_vm;

bool tk_watch_add(struct VM* vm, const char* name, KValue function) {
    if (!vm || !name) return false;
    if (watcher_count == watcher_capacity) {
        size_t cap = watcher_capacity ? watcher_capacity * 2 : 8;
        Watcher* grown = realloc(watchers, cap * sizeof *grown);
        if (!grown) return false;
        watchers = grown;
        watcher_capacity = cap;
    }
    Watcher* w = &watchers[watcher_count];
    w->name = strdup(name);
    if (!w->name) return false;
    w->vm = vm;
    w->function = function;
    dc_retain(function);
    w->last = vm_global_get(vm, name);
    dc_retain(w->last);
    watcher_count++;
    return true;
}

static bool same_value(KValue a, KValue b) {
    if (kv_is_null(a) || kv_is_null(b)) return kv_is_null(a) && kv_is_null(b);
    return vm_values_equal(a, b);
}

void tk_watch_check(struct VM* vm) {
    if (!vm || (vm == checked_vm && kvm_state_version(vm) == checked_version)) return;
    // Un observador puede cambiar otra variable: se repite hasta que nada
    // cambie, con un límite para no colgar la ventana con un ciclo.
    for (int round = 0; round < 8; round++) {
        uint64_t version = kvm_state_version(vm);
        for (size_t i = 0; i < watcher_count; i++) {
            Watcher* w = &watchers[i];
            if (w->vm != vm) continue;
            KValue current = vm_global_get(vm, w->name);
            if (same_value(current, w->last)) continue;
            KValue previous = w->last;
            dc_retain(current);
            w->last = current;
            KValue args[2] = { current, previous };
            dc_release(vm_call(vm, w->function, args, 2));
            dc_release(previous);
        }
        if (kvm_state_version(vm) == version) break;
    }
    checked_vm = vm;
    checked_version = kvm_state_version(vm);
}

void tk_watch_clear(struct VM* vm) {
    size_t kept = 0;
    for (size_t i = 0; i < watcher_count; i++) {
        Watcher* w = &watchers[i];
        if (!vm || w->vm == vm) {
            free(w->name);
            dc_release(w->function);
            dc_release(w->last);
        } else {
            watchers[kept++] = *w;
        }
    }
    watcher_count = kept;
    if (watcher_count == 0) {
        free(watchers);
        watchers = NULL;
        watcher_capacity = 0;
    }
    checked_vm = NULL;
}
