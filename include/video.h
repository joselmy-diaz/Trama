#ifndef TRAMA_VIDEO_H
#define TRAMA_VIDEO_H

// Reproductor de <video> con FFmpeg.
//
// Cada video decodifica en su propio hilo: los cuadros pasan a BGRA (el
// formato del canvas) y el audio a PCM estéreo de 16 bits a 48 kHz. El hilo
// de la interfaz llama a trama_videos_update() una vez por frame: elige el
// cuadro que toca según el reloj del video y lo deja en resource->picture.
// El dispositivo de audio (SDL, en audio_sdl.c) pide las muestras con
// trama_videos_mix_audio() desde su propio hilo.
//
// Sin FFmpeg (TRAMA_HAVE_VIDEO no definido) trama_video_open falla con un
// mensaje claro y lo demás no hace nada.

#include "image.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum {
    TRAMA_AUDIO_RATE = 48000,
    TRAMA_AUDIO_CHANNELS = 2
};

typedef struct TramaVideo TramaVideo;

typedef struct {
    bool autoplay;
    bool loop;
    bool muted;
    bool controls; // un clic pausa o reanuda; con pausa se ve el botón de play
} TramaVideoOptions;

bool trama_video_supported(void);

// Abre el archivo y lee su tamaño. `resource` es donde se publica cada cuadro
// (resource->picture) y debe vivir más que el video.
bool trama_video_open(
    TramaVideo **video,
    TramaImageResource *resource,
    const char *path,
    const TramaVideoOptions *options,
    char *error,
    size_t error_size
);
void trama_video_close(TramaVideo *video);

void trama_video_play(TramaVideo *video);
void trama_video_pause(TramaVideo *video);
// Pausa o reanuda; si ya terminó, vuelve a empezar.
void trama_video_toggle(TramaVideo *video);
bool trama_video_playing(const TramaVideo *video);
bool trama_video_has_controls(const TramaVideo *video);

// Hilo de la interfaz, una vez por frame: publica los cuadros nuevos de los
// videos que se están reproduciendo. Devuelve true si alguno cambió.
bool trama_videos_update(void);
// true si hay videos con sonido sin silenciar (hace falta el dispositivo).
bool trama_videos_need_audio(void);
// Hilo de audio: suma el sonido de los videos en `samples` (frames
// intercalados de TRAMA_AUDIO_CHANNELS canales). Rellena con silencio.
void trama_videos_mix_audio(int16_t *samples, size_t frames);

#endif
