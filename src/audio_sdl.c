// Sonido de los <video> con el audio de SDL (ver audio.h).
#include "audio.h"

#include "video.h"

#include <SDL2/SDL.h>
#include <stdio.h>

static void audio_callback(void *user_data, Uint8 *stream, int length) {
    (void)user_data;
    trama_videos_mix_audio(
        (int16_t *)stream,
        (size_t)length / (TRAMA_AUDIO_CHANNELS * sizeof(int16_t))
    );
}

void trama_audio_update(TramaAudio *audio) {
    if (audio->device || audio->failed || !trama_videos_need_audio()) {
        return;
    }
    if (SDL_InitSubSystem(SDL_INIT_AUDIO) != 0) {
        fprintf(stderr, "Video sound disabled: %s\n", SDL_GetError());
        audio->failed = true;
        return;
    }
    SDL_AudioSpec wanted = {
        .freq = TRAMA_AUDIO_RATE,
        .format = AUDIO_S16SYS,
        .channels = TRAMA_AUDIO_CHANNELS,
        .samples = 1024,
        .callback = audio_callback
    };
    audio->device = SDL_OpenAudioDevice(NULL, 0, &wanted, NULL, 0);
    if (!audio->device) {
        fprintf(stderr, "Video sound disabled: %s\n", SDL_GetError());
        SDL_QuitSubSystem(SDL_INIT_AUDIO);
        audio->failed = true;
        return;
    }
    SDL_PauseAudioDevice(audio->device, 0);
}

void trama_audio_close(TramaAudio *audio) {
    if (audio->device) {
        SDL_CloseAudioDevice(audio->device);
        SDL_QuitSubSystem(SDL_INIT_AUDIO);
        audio->device = 0;
    }
}
