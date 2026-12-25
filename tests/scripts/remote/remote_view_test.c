// La vista de un script por un socket (bindings/kintsugi/src/tk_remote.c): se
// arranca view.pz con TRAMA_REMOTE_HTML=1 y se hace de página: llega el
// documento, vuelven los eventos y se mira el siguiente.
//
// uso: remote_view_test <kintsugictl> <view.pz> <nested.pz>
#include <poll.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#define WAIT_MS 10000   // con los sanitizers tarda más

static int fd = -1;
static char *data;      // el último mensaje, terminado en '\0'
static uint32_t length;
static unsigned rev;
static int seq;

static void fail(const char *what) {
    fprintf(stderr, "FAIL: %s\nlast message: %.2000s\n", what, data ? data : "(none)");
    exit(1);
}

static void check(bool ok, const char *what) { if (!ok) fail(what); }

static void read_all(void *to, size_t size) {
    for (size_t at = 0; at < size;) {
        struct pollfd p = { .fd = fd, .events = POLLIN };
        if (poll(&p, 1, WAIT_MS) <= 0) fail("nothing arrives");
        ssize_t n = read(fd, (char *)to + at, size - at);
        if (n <= 0) fail("the program left");
        at += (size_t)n;
    }
}

static void put(char type, const void *bytes, size_t size) {
    uint32_t total = (uint32_t)size + 1;
    char start[5];
    memcpy(start, &total, 4);
    start[4] = type;
    check(write(fd, start, 5) == 5 && write(fd, bytes, size) == (ssize_t)size, "write");
}

static char take(void) {
    char start[5];
    read_all(start, 5);
    memcpy(&length, start, 4);
    length--;
    free(data);
    data = malloc(length + 1u);
    if (!data) abort();
    read_all(data, length);
    data[length] = '\0';
    if (getenv("TRAMA_TEST_VERBOSE")) fprintf(stderr, "%c %.300s\n", start[4], data);
    return start[4];
}

static bool has(const char *text) { return strstr(data, text) != NULL; }

// Sigue hasta un mensaje `type` que tenga `text`. A los demás J se les contesta.
static void expect(char type, const char *text) {
    for (int i = 0; i < 200; i++) {
        char got = take();
        if (got == 'J') {
            check(sscanf(data, "{\"rev\":%u", &rev) == 1, "J starts with its rev");
            put('A', "", 0);
        }
        if (got == type && has(text)) return;
    }
    fail(text);
}

static void event_at(unsigned of, const char *name, const char *nodes, const char *value) {
    char text[512];
    int n = snprintf(text, sizeof text, "{\"name\":\"%s\",\"rev\":%u,\"seq\":%d,\"nodes\":[%s],\"value\":%s}", name, of, ++seq, nodes, value);
    put('E', text, (size_t)n);
}

static void event(const char *name, const char *nodes, const char *value) { event_at(rev, name, nodes, value); }

static pid_t start(const char *ctl, const char *program) {
    int pair[2];
    if (socketpair(AF_UNIX, SOCK_STREAM, 0, pair) != 0) exit(2);
    pid_t child = fork();
    if (child == 0) {
        close(pair[0]);
        char number[16];
        snprintf(number, sizeof number, "%d", pair[1]);
        setenv("TRAMA_REMOTE_FD", number, 1);
        setenv("TRAMA_REMOTE_HTML", "1", 1);
        execl(ctl, ctl, program, (char *)NULL);
        _exit(127);
    }
    close(pair[1]);
    fd = pair[0];
    seq = 0;
    return child;
}

static void finish(pid_t child) {
    int status = 0;
    waitpid(child, &status, 0);
    check(WIFEXITED(status) && WEXITSTATUS(status) == 0, "it ends well");
    close(fd);
}

static double seconds(void) {
    struct timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);
    return (double)now.tv_sec + (double)now.tv_nsec / 1e9;
}

// nested.pz: lo que pasa cuando un programa abre una ventana encima de otra.
static void nested_windows(const char *ctl, const char *program) {
    pid_t child = start(ctl, program);
    // ui 0, column 1, button 2, text 3, button 4, text 5...
    expect('J', "under 0/0");
    check(has("\"nested\":false"), "the first window is not over another");
    unsigned under = rev;

    // El menú de una lista que ya cambió: el de lo que se veía.
    event("onClick", "4", "null");
    expect('J', "\"doc\"");
    event_at(under, "menu", "6", "null");
    expect('O', "Delete b");
    under = rev;

    // Doble clic: el segundo no pulsa el botón que aparece en el mismo sitio, ni abre otra al volver.
    event("onClick", "2", "null");
    event_at(under, "onClick", "2", "null");
    expect('T', "Over");
    expect('J', "Delete all");
    check(has("\"nested\":true") && rev != under, "the new window has its own numbers");
    event_at(under, "onClick", "2", "null");
    event("onkeydown", "", "{\"key\":\"a\"}");
    expect('J', "\"seen\":6");
    event("onClick", "2", "null");
    expect('J', "over 1");   // solo el que se pulsó aquí
    // Un mensaje a medias mientras se cierra: no se pierde el hilo.
    char text[] = "{\"name\":\"onkeydown\",\"rev\":1,\"seq\":90,\"nodes\":[],\"value\":null}";
    uint32_t total = sizeof text;   // el tipo, y sin el '\0'
    put('Q', "", 0);
    check(write(fd, &total, 4) == 4 && write(fd, "E", 1) == 1 && write(fd, text, 20) == 20, "write");
    expect('T', "Under");
    check(write(fd, text + 20, sizeof text - 21) == (ssize_t)(sizeof text - 21), "write");
    expect('J', "\"doc\"");
    check(has("under 1/1") && has("\"theme\"") && has("\"nested\":false"), "the window under it comes back whole");
    put('Q', "", 0);

    // Se redibuja siempre y la página tarda 100 ms en pintar: ningún clic se pierde.
    expect('T', "Moving");
    double begin = seconds();
    unsigned shown = 0, painted = 0;
    for (int i = 0; i < 8; i++) {
        while (take() != 'J') { }
        sscanf(data, "{\"rev\":%u", &shown);
        painted++;
        usleep(100000);
        event_at(shown, "onClick", "2", "null");
        put('A', "", 0);
    }
    // Y con la página rápida, no más de unos 60 fotogramas por segundo.
    double from = seconds();
    int count = 0;
    while (seconds() - from < 0.5) {
        if (take() != 'J') continue;
        count++;
        put('A', "", 0);
    }
    check(count <= 45, "it does not draw more than the screen shows");
    check(seconds() - begin < 60 && painted == 8, "it keeps going");
    put('Q', "", 0);
    finish(child);
}

int main(int argc, char **argv) {
    if (argc != 4) return 2;
    pid_t child = start(argv[1], argv[2]);

    // ui 0, column 1, text 2, button 3, input 4, input 5, text 6, button 7, button 8, image 9
    check(take() == 'T' && strcmp(data, "Remote \"view\"") == 0, "the title is first");
    expect('J', "\"doc\":{\"t\":\"ui\"");
    unsigned first = rev;
    check(has("\"menu\":true") && has("\"theme\":{\"colors\":{\"canvas\":[") && has("clicks 0"), "the document, its theme and its menu");
    check(has("\"values\":{") && has("\"Ana\"") && has("\"30\"") && has("\"files\":{\"dot.svg\":\""), "its values and its files");

    event("onClick", "3", "null");
    expect('J', "clicks 1");
    check(has("\"seen\":1") && !has("\"theme\""), "it says what it has seen, and the theme only once");
    event_at(first, "onClick", "3", "null");
    expect('J', "clicks 2");   // el botón de un documento anterior
    event_at(9999, "onClick", "3", "null");
    event("onClick", "300", "null");
    event("onClick", "-1", "null");
    put('E', "not json", 8);
    put('E', "[1]", 3);
    put('?', "new", 3);
    event("input", "4", "\"Zoe \\u00f1\"");
    expect('J', "changed:Zoe ñ");
    check(has("clicks 2"), "what is not in the document does nothing");
    event("submit", "4", "null");
    expect('J', "sent:Zoe ñ");
    event("input", "5", "\"41\"");
    expect('J', "\"41\"");
    event("input", "3", "\"x\"");   // no es un campo
    event("onkeydown", "", "{\"key\":\"F5\"}");
    expect('J', "key:F5");
    event("resize", "", "{\"width\":321,\"height\":9}");
    expect('J', "size:321");

    event("menu", "", "null");
    expect('O', "\"items\":[{\"label\":\"Add \\u0022one\\u0022\",\"disabled\":false},{\"separator\":true},{\"label\":\"Off\",\"disabled\":true}]");
    check(has("{\"seq\":12,"), "the menu says which event asked for it");
    event_at(9999, "menu", "", "null");
    expect('O', "{\"seq\":13,\"items\":[]}");
    event("menu", "300", "null");
    expect('O', "{\"seq\":14,\"items\":[]}");
    event("choose", "", "0");
    expect('J', "clicks 3");
    event("choose", "", "77");
    event("onClick", "7", "null");
    expect('R', "box");

    event("onClick", "8", "null");
    expect('m', "");
    int32_t question[3];
    memcpy(question, data, sizeof question);
    check(question[1] == 20 && question[2] == 0 && strcmp(data + 12, "hello") == 0, "the question of trama.measure");
    put('m', (int32_t[]){ question[0], 42000, 20000 }, 12);
    expect('J', "measure:42");

    // Solo los archivos que nombra el documento.
    put('I', "dot.svg", 7);
    expect('I', "");
    check(length > 11 && memcmp(data + 4, "dot.svg<svg", 11) == 0, "an image of the document");
    put('I', "view.pz", 7);
    expect('I', "");
    check(length == 11, "a file that is not in the document is not given");
    put('I', "/etc/passwd", 11);
    expect('I', "");
    check(length == 15, "nor any other of the computer");

    put('Q', "", 0);
    finish(child);
    nested_windows(argv[1], argv[3]);
    free(data);
    puts("ok");
    return 0;
}
