// El backend por un socket (backend_remote.c): la entrada que llega se da a la
// interfaz como la de una ventana, los fotogramas salen enteros o solo lo que
// cambió, y no se manda otro hasta que el otro lado vio el anterior. Al final,
// app.c entera con él: al irse el otro lado, el programa termina.
#include "../src/backend.h"

#include "page.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

static int peer = -1;   // el otro lado

static void put(char type, const void *data, uint32_t length) {
    unsigned char start[5];
    uint32_t total = length + 1;
    memcpy(start, &total, 4);
    start[4] = (unsigned char)type;
    assert(write(peer, start, 5) == 5);
    if (length) assert(write(peer, data, length) == (ssize_t)length);
}

static void put_numbers(char type, int32_t a, int32_t b, int32_t c) {
    put(type, (int32_t[]){ a, b, c }, 12);
}

static void put_key(bool down, int32_t modifiers, const char *name) {
    unsigned char data[64];
    int32_t head[2] = { down, modifiers };
    memcpy(data, head, 8);
    memcpy(data + 8, name, strlen(name));
    put('K', data, (uint32_t)(8 + strlen(name)));
}

// El siguiente mensaje que salió, o '\0' si no hay.
static char take(unsigned char *data, size_t size, size_t *length) {
    unsigned char start[5];
    ssize_t n = recv(peer, start, 5, MSG_DONTWAIT);
    if (n <= 0) return '\0';
    assert(n == 5);
    uint32_t total;
    memcpy(&total, start, 4);
    assert(total >= 1 && total - 1 <= size);
    *length = total - 1;
    if (*length) assert(recv(peer, data, *length, MSG_WAITALL) == (ssize_t)*length);
    return (char)start[4];
}

static bool next(TramaBackend *b, TramaInput *input) { return b->ops->next_input(b, input); }

static void end_frame(TramaBackend *b) {
    TramaInput input;
    assert(!next(b, &input));
}

static void test_messages(TramaBackend *b) {
    static unsigned char data[1 << 16];
    size_t length = 0;
    TramaInput in;
    TramaPointerState pointer;
    int width, height;
    float scale;
    assert(take(data, sizeof data, &length) == 'H' && length == 4 && data[0] == 1);
    assert(take(data, sizeof data, &length) == 'T' && length == 5 && memcmp(data, "Hello", 5) == 0);
    b->ops->size(b, &width, &height, &scale);
    assert(width == 300 && height == 200 && scale == 2.0f);
    assert(next(b, &in) && in.type == TRAMA_INPUT_RESIZED);
    end_frame(b);

    // Un clic que llega de una vez: pulsado un fotograma, soltado en el siguiente.
    put_numbers('M', 10, 20, 0);
    put_numbers('D', 11, 21, 1);
    put_numbers('U', 11, 21, 1);
    assert(next(b, &in) && in.type == TRAMA_INPUT_BUTTON_DOWN && in.x == 11 && in.y == 21);
    end_frame(b);
    b->ops->pointer(b, &pointer);
    assert(pointer.x == 11 && pointer.y == 21 && pointer.left_down);
    assert(next(b, &in) && in.type == TRAMA_INPUT_BUTTON_UP);
    end_frame(b);
    b->ops->pointer(b, &pointer);
    assert(!pointer.left_down);

    // Una tecla por fotograma, con su texto; y lo que no es válido no llega.
    put_key(true, 2 | 8, "A");
    put_key(false, 0, "A");
    put_key(true, 0, "Return");
    put('X', "ñ", 2);
    put_numbers('D', 1, 1, 9);
    put('S', "", 0);
    put('?', "new", 3);
    assert(next(b, &in) && in.type == TRAMA_INPUT_KEY_DOWN && in.key == TRAMA_KEY_A && in.ctrl && in.repeat && !in.shift);
    end_frame(b);
    assert(next(b, &in) && in.type == TRAMA_INPUT_KEY_UP && strcmp(in.name, "A") == 0);
    end_frame(b);
    assert(next(b, &in) && in.type == TRAMA_INPUT_KEY_DOWN && in.key == TRAMA_KEY_ENTER);
    assert(next(b, &in) && in.type == TRAMA_INPUT_TEXT && strcmp(in.text, "ñ") == 0);
    end_frame(b);
    // Un nombre más largo que el campo no lo desborda.
    put_key(true, 0, "a name that is longer than the thirty-two bytes");
    assert(next(b, &in) && strlen(in.name) == sizeof in.name - 1);
    end_frame(b);

    put('V', "pasted", 6);
    end_frame(b);
    char *text = b->ops->clipboard_get(b);
    assert(text && strcmp(text, "pasted") == 0);
    free(text);
    assert(b->ops->clipboard_set(b, "copied"));
    assert(take(data, sizeof data, &length) == 'P' && length == 6 && memcmp(data, "copied", 6) == 0);

    // Fotogramas: el primero entero; sin su A no sale otro; lo que cambió
    // mientras tanto va junto en el siguiente.
    uint32_t pixels[8 * 4];
    for (int i = 0; i < 32; i++) pixels[i] = 0xFF000000u | (uint32_t)i << 16 | 0x0203u;
    int32_t head[6];
    TramaRegion none = { 0 }, a = { 1, 1, 1, 1 }, c = { 3, 2, 2, 1 };
    assert(b->ops->present(b, pixels, 8, 4, &none));
    assert(take(data, sizeof data, &length) == 'F' && length == 24 + 8 * 4 * 4);
    memcpy(head, data, 24);
    assert(head[0] == 8 && head[1] == 4 && head[2] == 0 && head[3] == 0 && head[4] == 8 && head[5] == 4);
    assert(data[24 + 4] == 1 && data[24 + 5] == 2 && data[24 + 6] == 3 && data[24 + 7] == 255);
    assert(b->ops->present(b, pixels, 8, 4, &a) && b->ops->present(b, pixels, 8, 4, &c));
    assert(take(data, sizeof data, &length) == '\0');
    put('A', NULL, 0);
    assert(b->ops->present(b, pixels, 8, 4, &none));
    assert(take(data, sizeof data, &length) == 'F' && length == 24 + 4 * 2 * 4);
    memcpy(head, data, 24);
    assert(head[2] == 1 && head[3] == 1 && head[4] == 4 && head[5] == 2);
    assert(data[24] == 9);
    put('A', NULL, 0);
    assert(b->ops->present(b, pixels, 8, 4, &none));
    assert(take(data, sizeof data, &length) == '\0');
}

int main(void) {
    int pair[2];
    assert(socketpair(AF_UNIX, SOCK_STREAM, 0, pair) == 0);
    peer = pair[1];
    char number[16];
    assert(!trama_backend_remote_wanted());
    setenv("TRAMA_REMOTE_FD", "nope", 1);
    TramaWindowOptions options = { .title = "Hello" };
    assert(trama_backend_remote_wanted() && !trama_backend_remote_open(&options));
    snprintf(number, sizeof number, "%d", pair[0]);
    setenv("TRAMA_REMOTE_FD", number, 1);
    put_numbers('S', 300, 200, 2000);
    TramaBackend *backend = trama_backend_remote_open(&options);
    assert(backend && !getenv("TRAMA_REMOTE_FD"));   // no pasa a los que lance el programa
    test_messages(backend);
    backend->ops->close(backend);

    // app.c por el mismo socket; el otro lado se va y termina.
    const char *font = trama_app_find_font();
    if (font) {
        static TramaPage page;
        char error[256] = { 0 };
        assert(trama_page_load(&page, TRAMA_TEST_DIR "/app_backend_test.trama", error, sizeof error));
        TramaDocumentSource source;
        trama_page_document_source(&page, &source);
        put_numbers('S', 40, 30, 1000);
        shutdown(peer, SHUT_WR);
        assert(trama_app_run(&source, &options, font) == 0);
        static unsigned char data[1 << 16];
        size_t length = 0;
        assert(take(data, sizeof data, &length) == 'H' && take(data, sizeof data, &length) == 'T');
        trama_page_destroy(&page);
    }
    close(peer);
    close(pair[0]);
    printf("backend_remote_test: OK\n");
    return 0;
}
