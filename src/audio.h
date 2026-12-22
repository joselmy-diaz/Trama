#ifndef TRAMA_AUDIO_H
#define TRAMA_AUDIO_H

// Sonido de los <video>: un dispositivo de SDL que mezcla todos los videos.
// Solo usa el audio de SDL, así que vale con cualquier backend de ventanas.
// Se abre al aparecer el primer video con audio; si falla, siguen sin sonido.

#include <stdbool.h>
#include <stdint.h>

typedef struct {
    uint32_t device;   // SDL_AudioDeviceID (0: cerrado)
    bool failed;
} TramaAudio;

// Abre el dispositivo si algún video lo necesita y no está abierto.
void trama_audio_update(TramaAudio *audio);
void trama_audio_close(TramaAudio *audio);

#endif
