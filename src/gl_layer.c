// La interfaz en una textura y la mezcla con la capa de debajo (gl_layer.h).
//
// ThorVG vuelve a poner el estado de OpenGL que usa en cada sync, pero avisa
// de que lo demás lo tiene que dejar como estaba quien comparte el contexto:
// por eso reset_state antes y después de la capa.

#include "gl_layer.h"

#include <stdio.h>
#include <stdlib.h>

enum {
    GL_TRIANGLES = 0x0004, GL_BLEND = 0x0BE2, GL_SCISSOR_TEST = 0x0C11, GL_DEPTH_TEST = 0x0B71,
    GL_STENCIL_TEST = 0x0B90, GL_CULL_FACE = 0x0B44, GL_ONE = 1, GL_ONE_MINUS_SRC_ALPHA = 0x0303,
    GL_FUNC_ADD = 0x8006, GL_TEXTURE_2D = 0x0DE1, GL_TEXTURE0 = 0x84C0, GL_RGBA = 0x1908, GL_RGBA8 = 0x8058,
    GL_UNSIGNED_BYTE = 0x1401, GL_TEXTURE_MIN_FILTER = 0x2801, GL_TEXTURE_MAG_FILTER = 0x2800, GL_NEAREST = 0x2600,
    GL_FRAMEBUFFER = 0x8D40, GL_COLOR_ATTACHMENT0 = 0x8CE0, GL_FRAMEBUFFER_COMPLETE = 0x8CD5,
    GL_VERTEX_SHADER = 0x8B31, GL_FRAGMENT_SHADER = 0x8B30, GL_LINK_STATUS = 0x8B82, GL_ARRAY_BUFFER = 0x8892,
    GL_UNPACK_ALIGNMENT = 0x0CF5, GL_COLOR_BUFFER_BIT = 0x4000,
};

// Las funciones de OpenGL que se usan aquí: X(resultado, nombre, argumentos).
#define GL_FUNCTIONS(X) \
    X(void, ActiveTexture, (unsigned)) \
    X(void, AttachShader, (unsigned, unsigned)) \
    X(void, BindBuffer, (unsigned, unsigned)) \
    X(void, BindFramebuffer, (unsigned, unsigned)) \
    X(void, BindTexture, (unsigned, unsigned)) \
    X(void, BindVertexArray, (unsigned)) \
    X(void, BlendEquation, (unsigned)) \
    X(void, BlendFunc, (unsigned, unsigned)) \
    X(unsigned, CheckFramebufferStatus, (unsigned)) \
    X(void, Clear, (unsigned)) \
    X(void, ClearColor, (float, float, float, float)) \
    X(void, ColorMask, (unsigned char, unsigned char, unsigned char, unsigned char)) \
    X(void, CompileShader, (unsigned)) \
    X(unsigned, CreateProgram, (void)) \
    X(unsigned, CreateShader, (unsigned)) \
    X(void, DeleteFramebuffers, (int, const unsigned *)) \
    X(void, DeleteProgram, (unsigned)) \
    X(void, DeleteShader, (unsigned)) \
    X(void, DeleteTextures, (int, const unsigned *)) \
    X(void, DeleteVertexArrays, (int, const unsigned *)) \
    X(void, Disable, (unsigned)) \
    X(void, DrawArrays, (unsigned, int, int)) \
    X(void, Enable, (unsigned)) \
    X(void, FramebufferTexture2D, (unsigned, unsigned, unsigned, unsigned, int)) \
    X(void, GenFramebuffers, (int, unsigned *)) \
    X(void, GenTextures, (int, unsigned *)) \
    X(void, GenVertexArrays, (int, unsigned *)) \
    X(void, GetProgramiv, (unsigned, unsigned, int *)) \
    X(void, LinkProgram, (unsigned)) \
    X(void, PixelStorei, (unsigned, int)) \
    X(void, ShaderSource, (unsigned, int, const char *const *, const int *)) \
    X(void, TexImage2D, (unsigned, int, int, int, int, int, unsigned, unsigned, const void *)) \
    X(void, TexParameteri, (unsigned, unsigned, int)) \
    X(void, UseProgram, (unsigned)) \
    X(void, Viewport, (int, int, int, int))

struct TramaGlLayer {
#define X(result, name, arguments) result (*name) arguments;
    GL_FUNCTIONS(X)
#undef X
    unsigned framebuffer, texture, program, vertex_array;
};

// Un triángulo que cubre la ventana, sin vértices en memoria. La unidad 0 es
// la que usa un sampler si no se dice otra. Los píxeles van uno a uno.
static const char VERTEX_SHADER[] =
    "#version 330 core\n"
    "void main() {\n"
    "    vec2 corner = vec2(float((gl_VertexID & 1) << 2), float((gl_VertexID & 2) << 1));\n"
    "    gl_Position = vec4(corner - 1.0, 0.0, 1.0);\n"
    "}\n";
static const char FRAGMENT_SHADER[] =
    "#version 330 core\n"
    "uniform sampler2D interface_texture;\n"
    "out vec4 color;\n"
    "void main() { color = texelFetch(interface_texture, ivec2(gl_FragCoord.xy), 0); }\n";

static unsigned compile(TramaGlLayer *gl, unsigned kind, const char *source) {
    unsigned shader = gl->CreateShader(kind);
    gl->ShaderSource(shader, 1, &source, NULL);
    gl->CompileShader(shader);
    return shader;
}

static bool build_program(TramaGlLayer *gl) {
    unsigned vertex = compile(gl, GL_VERTEX_SHADER, VERTEX_SHADER);
    unsigned fragment = compile(gl, GL_FRAGMENT_SHADER, FRAGMENT_SHADER);
    gl->program = gl->CreateProgram();
    gl->AttachShader(gl->program, vertex);
    gl->AttachShader(gl->program, fragment);
    gl->LinkProgram(gl->program);
    gl->DeleteShader(vertex);
    gl->DeleteShader(fragment);
    int linked = 0;
    gl->GetProgramiv(gl->program, GL_LINK_STATUS, &linked);
    return linked != 0;
}

// El estado con el que empieza un contexto, en lo que tocan ThorVG o una capa.
static void reset_state(TramaGlLayer *gl) {
    gl->Disable(GL_SCISSOR_TEST);
    gl->Disable(GL_DEPTH_TEST);
    gl->Disable(GL_STENCIL_TEST);
    gl->Disable(GL_CULL_FACE);
    gl->Disable(GL_BLEND);
    gl->BlendEquation(GL_FUNC_ADD);
    gl->ColorMask(1, 1, 1, 1);
    gl->UseProgram(0);
    gl->BindVertexArray(0);
    gl->BindBuffer(GL_ARRAY_BUFFER, 0);
    gl->ActiveTexture(GL_TEXTURE0);
    gl->BindTexture(GL_TEXTURE_2D, 0);
    gl->PixelStorei(GL_UNPACK_ALIGNMENT, 4);
}

TramaGlLayer *trama_gl_layer_open(TramaGlProc proc, void *host, char *error, size_t error_size) {
    TramaGlLayer *gl = calloc(1, sizeof *gl);
    if (!gl) {
        snprintf(error, error_size, "out of memory");
        return NULL;
    }
#define X(result, name, arguments) \
    gl->name = (result (*) arguments)proc(host, "gl" #name); \
    if (!gl->name) { \
        snprintf(error, error_size, "OpenGL has no gl" #name); \
        free(gl); \
        return NULL; \
    }
    GL_FUNCTIONS(X)
#undef X
    gl->GenVertexArrays(1, &gl->vertex_array);
    gl->GenTextures(1, &gl->texture);
    gl->GenFramebuffers(1, &gl->framebuffer);
    if (!build_program(gl) || !trama_gl_layer_resize(gl, 1, 1)) {
        snprintf(error, error_size, "OpenGL could not prepare the layer");
        trama_gl_layer_close(gl);
        return NULL;
    }
    return gl;
}

unsigned trama_gl_layer_framebuffer(const TramaGlLayer *gl) { return gl->framebuffer; }

bool trama_gl_layer_resize(TramaGlLayer *gl, int pixel_width, int pixel_height) {
    gl->ActiveTexture(GL_TEXTURE0);
    gl->BindTexture(GL_TEXTURE_2D, gl->texture);
    gl->TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    gl->TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    gl->TexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, pixel_width, pixel_height, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
    gl->BindTexture(GL_TEXTURE_2D, 0);
    gl->BindFramebuffer(GL_FRAMEBUFFER, gl->framebuffer);
    gl->FramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, gl->texture, 0);
    bool ready = gl->CheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;
    gl->BindFramebuffer(GL_FRAMEBUFFER, 0);
    return ready;
}

void trama_gl_layer_compose(TramaGlLayer *gl, const TramaLayer *content, const TramaLayerFrame *frame) {
    reset_state(gl);
    gl->BindFramebuffer(GL_FRAMEBUFFER, 0);
    gl->Viewport(0, 0, frame->pixel_width, frame->pixel_height);
    gl->ClearColor(0.0f, 0.0f, 0.0f, 1.0f);
    gl->Clear(GL_COLOR_BUFFER_BIT);
    content->draw(content->self, frame);

    reset_state(gl);
    gl->BindFramebuffer(GL_FRAMEBUFFER, 0);
    gl->Viewport(0, 0, frame->pixel_width, frame->pixel_height);
    gl->Enable(GL_BLEND);
    gl->BlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);   // ThorVG da el color ya multiplicado por el alfa
    gl->UseProgram(gl->program);
    gl->BindVertexArray(gl->vertex_array);
    gl->BindTexture(GL_TEXTURE_2D, gl->texture);
    gl->DrawArrays(GL_TRIANGLES, 0, 3);
    reset_state(gl);
}

void trama_gl_layer_close(TramaGlLayer *gl) {
    if (!gl) return;
    gl->DeleteFramebuffers(1, &gl->framebuffer);
    gl->DeleteTextures(1, &gl->texture);
    gl->DeleteVertexArrays(1, &gl->vertex_array);
    gl->DeleteProgram(gl->program);
    free(gl);
}
