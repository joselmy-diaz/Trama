#include "video.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifndef TRAMA_HAVE_VIDEO

// Trama compilado sin FFmpeg: <video> da un error claro al cargar.
bool trama_video_supported(void) { return false; }

bool trama_video_open(
    TramaVideo **video,
    TramaImageResource *resource,
    const char *path,
    const TramaVideoOptions *options,
    char *error,
    size_t error_size
) {
    (void)resource;
    (void)options;
    *video = NULL;
    snprintf(error, error_size, "Trama was built without video support (FFmpeg missing): %s", path);
    return false;
}

void trama_video_close(TramaVideo *video) { (void)video; }
void trama_video_play(TramaVideo *video) { (void)video; }
void trama_video_pause(TramaVideo *video) { (void)video; }
void trama_video_toggle(TramaVideo *video) { (void)video; }
bool trama_video_playing(const TramaVideo *video) { (void)video; return false; }
bool trama_video_has_controls(const TramaVideo *video) { (void)video; return false; }
bool trama_videos_update(void) { return false; }
bool trama_videos_need_audio(void) { return false; }

void trama_videos_mix_audio(int16_t *samples, size_t frames) {
    memset(samples, 0, frames * TRAMA_AUDIO_CHANNELS * sizeof(*samples));
}

#else

#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/channel_layout.h>
#include <libavutil/imgutils.h>
#include <libswresample/swresample.h>
#include <libswscale/swscale.h>
#include <thorvg_capi.h>

#include <pthread.h>
#include <time.h>

enum {
    // Cuadros decodificados por adelantado. Con más se gasta memoria (cada
    // uno es ancho*alto*4) y no mejora la fluidez.
    FRAME_QUEUE = 4,
    // Audio por adelantado: dos segundos.
    AUDIO_RING_FRAMES = TRAMA_AUDIO_RATE * 2,
    MAX_VIDEO_SIDE = 4096
};

// El audio que llega antes de su momento espera; el que se atrasa más de
// AUDIO_LATE_LIMIT se salta para alcanzar a la imagen.
#define AUDIO_EARLY_LIMIT 0.040
#define AUDIO_LATE_LIMIT 0.100

typedef struct {
    uint32_t *pixels;
    double time;
} VideoFrame;

struct TramaVideo {
    TramaImageResource *resource;
    TramaVideoOptions options;
    char path[1024];
    int width;
    int height;

    // Solo los usa el hilo decodificador.
    AVFormatContext *format;
    AVCodecContext *video_codec;
    AVCodecContext *audio_codec;
    int video_stream;
    int audio_stream;
    double start_time;
    struct SwsContext *scaler;
    SwrContext *resampler;
    AVPacket *packet;
    AVFrame *frame;
    int16_t *audio_scratch;
    int audio_scratch_frames;
    double time_offset;   // duración acumulada de las vueltas (loop)
    double stream_end;    // fin del último cuadro o muestra de esta vuelta
    bool decode_failed;

    pthread_t thread;
    bool thread_started;

    // Compartido entre hilos: protegido por `lock`.
    pthread_mutex_t lock;
    pthread_cond_t changed;
    VideoFrame frames[FRAME_QUEUE];
    int frame_head;
    int frame_count;
    int16_t *audio;       // anillo de AUDIO_RING_FRAMES frames intercalados
    size_t audio_read;
    size_t audio_fill;
    double audio_time;    // instante de la muestra en audio_read
    bool stop;
    bool restart;
    bool eof;
    bool playing;
    bool clock_started;
    double clock_start;   // instante monotónico del segundo 0 del video
    double position;      // reloj del video mientras está en pausa
    bool ended;
    double last_frame_end;

    // Hilo de la interfaz.
    bool has_picture;

    TramaVideo *next;
};

// Lista de videos abiertos. La cambia el hilo de la interfaz; el de audio la
// recorre bajo `registry_lock`.
static pthread_mutex_t registry_lock = PTHREAD_MUTEX_INITIALIZER;
static TramaVideo *registry = NULL;

static double monotonic_seconds(void) {
    struct timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);
    return (double)now.tv_sec + (double)now.tv_nsec / 1e9;
}

// Reloj del video (segundos desde el principio). Con `lock` tomado.
static double video_clock_locked(const TramaVideo *video, double now) {
    if (!video->playing || !video->clock_started) {
        return video->position;
    }
    return now - video->clock_start;
}

bool trama_video_supported(void) {
    return true;
}

static void set_error(char *error, size_t error_size, const char *message, const char *path, int code) {
    char detail[128] = { 0 };
    if (code < 0) {
        av_strerror(code, detail, sizeof(detail));
    }
    if (detail[0]) {
        snprintf(error, error_size, "%s: %s (%s)", message, path, detail);
    } else {
        snprintf(error, error_size, "%s: %s", message, path);
    }
}

static AVCodecContext *open_codec(AVFormatContext *format, int stream_index) {
    AVStream *stream = format->streams[stream_index];
    const AVCodec *codec = avcodec_find_decoder(stream->codecpar->codec_id);
    if (!codec) {
        return NULL;
    }
    AVCodecContext *context = avcodec_alloc_context3(codec);
    if (!context) {
        return NULL;
    }
    if (avcodec_parameters_to_context(context, stream->codecpar) < 0) {
        avcodec_free_context(&context);
        return NULL;
    }
    context->pkt_timebase = stream->time_base;
    context->thread_count = 0; // FFmpeg elige según los núcleos
    if (avcodec_open2(context, codec, NULL) < 0) {
        avcodec_free_context(&context);
        return NULL;
    }
    return context;
}

static double frame_seconds(const TramaVideo *video, int stream_index, const AVFrame *frame) {
    int64_t timestamp = frame->best_effort_timestamp;
    if (timestamp == AV_NOPTS_VALUE) {
        timestamp = frame->pts;
    }
    if (timestamp == AV_NOPTS_VALUE) {
        return video->stream_end;
    }
    AVRational base = video->format->streams[stream_index]->time_base;
    return (double)timestamp * av_q2d(base) - video->start_time;
}

// Espera hueco en la cola. Devuelve el índice libre, o -1 si hay que dejar
// de decodificar este cuadro (parada o reinicio pendiente).
static int wait_free_frame(TramaVideo *video) {
    pthread_mutex_lock(&video->lock);
    while (!video->stop && !video->restart && video->frame_count == FRAME_QUEUE) {
        pthread_cond_wait(&video->changed, &video->lock);
    }
    int slot = video->stop || video->restart
        ? -1
        : (video->frame_head + video->frame_count) % FRAME_QUEUE;
    pthread_mutex_unlock(&video->lock);
    return slot;
}

static void push_video_frame(TramaVideo *video, const AVFrame *frame) {
    double time = frame_seconds(video, video->video_stream, frame) + video->time_offset;
    double duration = 0.0;
    if (frame->duration > 0) {
        duration = (double)frame->duration *
            av_q2d(video->format->streams[video->video_stream]->time_base);
    }
    if (duration <= 0.0) {
        AVRational rate = video->format->streams[video->video_stream]->avg_frame_rate;
        duration = rate.num > 0 && rate.den > 0 ? av_q2d(av_inv_q(rate)) : 1.0 / 30.0;
    }
    double end = time - video->time_offset + duration;
    if (end > video->stream_end) {
        video->stream_end = end;
    }

    int slot = wait_free_frame(video);
    if (slot < 0) {
        return;
    }
    // El hueco no está en la cola: se escribe sin el candado.
    video->scaler = sws_getCachedContext(
        video->scaler,
        frame->width,
        frame->height,
        (enum AVPixelFormat)frame->format,
        video->width,
        video->height,
        AV_PIX_FMT_BGRA,
        SWS_BICUBIC,
        NULL,
        NULL,
        NULL
    );
    if (!video->scaler) {
        video->decode_failed = true;
        return;
    }
    uint8_t *planes[4] = { (uint8_t *)video->frames[slot].pixels, NULL, NULL, NULL };
    int strides[4] = { video->width * 4, 0, 0, 0 };
    sws_scale(
        video->scaler,
        (const uint8_t *const *)frame->data,
        frame->linesize,
        0,
        frame->height,
        planes,
        strides
    );

    pthread_mutex_lock(&video->lock);
    if (!video->stop && !video->restart) {
        video->frames[slot].time = time;
        video->frame_count++;
        if (time + duration > video->last_frame_end) {
            video->last_frame_end = time + duration;
        }
        pthread_cond_broadcast(&video->changed);
    }
    pthread_mutex_unlock(&video->lock);
}

static void push_audio_frame(TramaVideo *video, const AVFrame *frame) {
    int needed = swr_get_out_samples(video->resampler, frame->nb_samples);
    if (needed <= 0) {
        return;
    }
    if (needed > video->audio_scratch_frames) {
        int16_t *grown = realloc(
            video->audio_scratch,
            (size_t)needed * TRAMA_AUDIO_CHANNELS * sizeof(int16_t)
        );
        if (!grown) {
            return;
        }
        video->audio_scratch = grown;
        video->audio_scratch_frames = needed;
    }
    uint8_t *output[1] = { (uint8_t *)video->audio_scratch };
    int converted = swr_convert(
        video->resampler,
        output,
        needed,
        (const uint8_t **)frame->extended_data,
        frame->nb_samples
    );
    if (converted <= 0) {
        return;
    }
    double time = frame_seconds(video, video->audio_stream, frame);
    double end = time + (double)converted / TRAMA_AUDIO_RATE;
    if (end > video->stream_end) {
        video->stream_end = end;
    }
    time += video->time_offset;

    pthread_mutex_lock(&video->lock);
    if (!video->stop && !video->restart) {
        if (video->audio_fill == 0) {
            video->audio_time = time;
        }
        for (int i = 0; i < converted; i++) {
            if (video->audio_fill == AUDIO_RING_FRAMES) {
                // Nadie consume el audio (sin dispositivo): se pierde lo más viejo.
                video->audio_read = (video->audio_read + 1) % AUDIO_RING_FRAMES;
                video->audio_fill--;
                video->audio_time += 1.0 / TRAMA_AUDIO_RATE;
            }
            size_t write = (video->audio_read + video->audio_fill) % AUDIO_RING_FRAMES;
            memcpy(
                video->audio + write * TRAMA_AUDIO_CHANNELS,
                video->audio_scratch + (size_t)i * TRAMA_AUDIO_CHANNELS,
                TRAMA_AUDIO_CHANNELS * sizeof(int16_t)
            );
            video->audio_fill++;
        }
    }
    pthread_mutex_unlock(&video->lock);
}

static void receive_frames(TramaVideo *video, AVCodecContext *codec, bool is_video) {
    while (avcodec_receive_frame(codec, video->frame) == 0) {
        if (is_video) {
            push_video_frame(video, video->frame);
        } else {
            push_audio_frame(video, video->frame);
        }
        av_frame_unref(video->frame);
    }
}

// Lee y decodifica un paquete. false al llegar al final (ya vaciados los
// decodificadores) o si el archivo falla.
static bool decode_step(TramaVideo *video) {
    int result = av_read_frame(video->format, video->packet);
    if (result < 0) {
        avcodec_send_packet(video->video_codec, NULL);
        receive_frames(video, video->video_codec, true);
        if (video->audio_codec) {
            avcodec_send_packet(video->audio_codec, NULL);
            receive_frames(video, video->audio_codec, false);
        }
        return false;
    }
    if (video->packet->stream_index == video->video_stream) {
        if (avcodec_send_packet(video->video_codec, video->packet) == 0) {
            receive_frames(video, video->video_codec, true);
        }
    } else if (video->audio_codec && video->packet->stream_index == video->audio_stream) {
        if (avcodec_send_packet(video->audio_codec, video->packet) == 0) {
            receive_frames(video, video->audio_codec, false);
        }
    }
    av_packet_unref(video->packet);
    return true;
}

static void rewind_stream(TramaVideo *video) {
    av_seek_frame(video->format, -1, video->format->start_time != AV_NOPTS_VALUE
        ? video->format->start_time
        : 0, AVSEEK_FLAG_BACKWARD);
    avcodec_flush_buffers(video->video_codec);
    if (video->audio_codec) {
        avcodec_flush_buffers(video->audio_codec);
        swr_init(video->resampler);
    }
    video->stream_end = 0.0;
}

static void *decoder_thread(void *argument) {
    TramaVideo *video = argument;
    for (;;) {
        pthread_mutex_lock(&video->lock);
        while (!video->stop && !video->restart && video->eof) {
            pthread_cond_wait(&video->changed, &video->lock);
        }
        bool stop = video->stop;
        bool restart = video->restart;
        if (restart) {
            video->restart = false;
            video->eof = false;
        }
        pthread_mutex_unlock(&video->lock);
        if (stop) {
            break;
        }
        if (restart) {
            rewind_stream(video);
            video->time_offset = 0.0;
            continue;
        }
        if (video->decode_failed) {
            pthread_mutex_lock(&video->lock);
            video->eof = true;
            pthread_cond_broadcast(&video->changed);
            pthread_mutex_unlock(&video->lock);
            continue;
        }
        if (!decode_step(video)) {
            if (video->options.loop && video->stream_end > 0.0) {
                video->time_offset += video->stream_end;
                rewind_stream(video);
            } else {
                pthread_mutex_lock(&video->lock);
                video->eof = true;
                pthread_cond_broadcast(&video->changed);
                pthread_mutex_unlock(&video->lock);
            }
        }
    }
    return NULL;
}

static void free_decoder(TramaVideo *video) {
    for (int i = 0; i < FRAME_QUEUE; i++) {
        free(video->frames[i].pixels);
    }
    free(video->audio);
    free(video->audio_scratch);
    av_frame_free(&video->frame);
    av_packet_free(&video->packet);
    sws_freeContext(video->scaler);
    swr_free(&video->resampler);
    avcodec_free_context(&video->video_codec);
    avcodec_free_context(&video->audio_codec);
    avformat_close_input(&video->format);
    pthread_cond_destroy(&video->changed);
    pthread_mutex_destroy(&video->lock);
    free(video);
}

static bool open_audio(TramaVideo *video) {
    video->audio_codec = open_codec(video->format, video->audio_stream);
    if (!video->audio_codec) {
        return false;
    }
    AVChannelLayout stereo = AV_CHANNEL_LAYOUT_STEREO;
    if (swr_alloc_set_opts2(
            &video->resampler,
            &stereo,
            AV_SAMPLE_FMT_S16,
            TRAMA_AUDIO_RATE,
            &video->audio_codec->ch_layout,
            video->audio_codec->sample_fmt,
            video->audio_codec->sample_rate,
            0,
            NULL
        ) < 0 ||
        swr_init(video->resampler) < 0) {
        return false;
    }
    video->audio = calloc(AUDIO_RING_FRAMES * TRAMA_AUDIO_CHANNELS, sizeof(int16_t));
    return video->audio != NULL;
}

bool trama_video_open(
    TramaVideo **out,
    TramaImageResource *resource,
    const char *path,
    const TramaVideoOptions *options,
    char *error,
    size_t error_size
) {
    *out = NULL;
    TramaVideo *video = calloc(1, sizeof(*video));
    if (!video) {
        snprintf(error, error_size, "out of memory opening the video: %s", path);
        return false;
    }
    pthread_mutex_init(&video->lock, NULL);
    pthread_cond_init(&video->changed, NULL);
    video->resource = resource;
    video->options = *options;
    video->video_stream = -1;
    video->audio_stream = -1;
    snprintf(video->path, sizeof(video->path), "%s", path);

    // Solo archivos locales: sin la lista, una ruta del marcado podría abrir
    // http, tcp, concat... (red o archivos que no son el que se nombra).
    AVDictionary *open_options = NULL;
    av_dict_set(&open_options, "protocol_whitelist", "file", 0);
    int result = avformat_open_input(&video->format, path, NULL, &open_options);
    av_dict_free(&open_options);
    if (result < 0) {
        set_error(error, error_size, "could not open the video", path, result);
        free_decoder(video);
        return false;
    }
    result = avformat_find_stream_info(video->format, NULL);
    if (result < 0) {
        set_error(error, error_size, "could not read the video", path, result);
        free_decoder(video);
        return false;
    }
    video->video_stream = av_find_best_stream(video->format, AVMEDIA_TYPE_VIDEO, -1, -1, NULL, 0);
    if (video->video_stream < 0) {
        set_error(error, error_size, "the file has no video", path, 0);
        free_decoder(video);
        return false;
    }
    video->video_codec = open_codec(video->format, video->video_stream);
    if (!video->video_codec || video->video_codec->width <= 0 || video->video_codec->height <= 0) {
        set_error(error, error_size, "no decoder for this video", path, 0);
        free_decoder(video);
        return false;
    }
    int64_t start = video->format->streams[video->video_stream]->start_time;
    video->start_time = start != AV_NOPTS_VALUE
        ? (double)start * av_q2d(video->format->streams[video->video_stream]->time_base)
        : 0.0;

    // Tamaño de salida: el del video con la proporción de píxel aplicada.
    double width = video->video_codec->width;
    double height = video->video_codec->height;
    AVRational aspect = av_guess_sample_aspect_ratio(
        video->format,
        video->format->streams[video->video_stream],
        NULL
    );
    if (aspect.num > 0 && aspect.den > 0) {
        width *= av_q2d(aspect);
    }
    double scale = 1.0;
    if (width > MAX_VIDEO_SIDE) scale = MAX_VIDEO_SIDE / width;
    if (height * scale > MAX_VIDEO_SIDE) scale = MAX_VIDEO_SIDE / height;
    video->width = (int)(width * scale + 0.5);
    video->height = (int)(height * scale + 0.5);
    if (video->width < 1) video->width = 1;
    if (video->height < 1) video->height = 1;

    if (!options->muted) {
        video->audio_stream = av_find_best_stream(
            video->format,
            AVMEDIA_TYPE_AUDIO,
            -1,
            video->video_stream,
            NULL,
            0
        );
        if (video->audio_stream >= 0 && !open_audio(video)) {
            // Sin sonido, pero el video se ve igual.
            avcodec_free_context(&video->audio_codec);
            swr_free(&video->resampler);
            free(video->audio);
            video->audio = NULL;
            video->audio_stream = -1;
        }
    }

    video->packet = av_packet_alloc();
    video->frame = av_frame_alloc();
    for (int i = 0; i < FRAME_QUEUE; i++) {
        video->frames[i].pixels = malloc((size_t)video->width * (size_t)video->height * 4);
        if (!video->frames[i].pixels) {
            snprintf(error, error_size, "out of memory for the video frames: %s", path);
            free_decoder(video);
            return false;
        }
    }
    if (!video->packet || !video->frame) {
        snprintf(error, error_size, "out of memory opening the video: %s", path);
        free_decoder(video);
        return false;
    }

    video->playing = options->autoplay;
    if (pthread_create(&video->thread, NULL, decoder_thread, video) != 0) {
        snprintf(error, error_size, "could not start the video decoder: %s", path);
        free_decoder(video);
        return false;
    }
    video->thread_started = true;

    resource->width = video->width;
    resource->height = video->height;
    resource->video = video;

    pthread_mutex_lock(&registry_lock);
    video->next = registry;
    registry = video;
    pthread_mutex_unlock(&registry_lock);
    *out = video;
    return true;
}

void trama_video_close(TramaVideo *video) {
    if (!video) {
        return;
    }
    pthread_mutex_lock(&registry_lock);
    for (TramaVideo **link = &registry; *link; link = &(*link)->next) {
        if (*link == video) {
            *link = video->next;
            break;
        }
    }
    pthread_mutex_unlock(&registry_lock);

    pthread_mutex_lock(&video->lock);
    video->stop = true;
    pthread_cond_broadcast(&video->changed);
    pthread_mutex_unlock(&video->lock);
    if (video->thread_started) {
        pthread_join(video->thread, NULL);
    }
    if (video->resource && video->resource->video == video) {
        video->resource->video = NULL;
    }
    free_decoder(video);
}

void trama_video_play(TramaVideo *video) {
    if (!video) {
        return;
    }
    pthread_mutex_lock(&video->lock);
    if (video->ended) {
        // Volver a empezar: el decodificador rebobina y la cola se vacía.
        video->ended = false;
        video->restart = true;
        video->frame_count = 0;
        video->audio_fill = 0;
        video->position = 0.0;
        video->last_frame_end = 0.0;
        video->clock_started = false;
        pthread_cond_broadcast(&video->changed);
    }
    if (!video->playing) {
        video->playing = true;
        if (video->clock_started) {
            video->clock_start = monotonic_seconds() - video->position;
        }
    }
    pthread_mutex_unlock(&video->lock);
}

void trama_video_pause(TramaVideo *video) {
    if (!video) {
        return;
    }
    pthread_mutex_lock(&video->lock);
    if (video->playing) {
        video->position = video_clock_locked(video, monotonic_seconds());
        video->playing = false;
    }
    pthread_mutex_unlock(&video->lock);
}

void trama_video_toggle(TramaVideo *video) {
    if (trama_video_playing(video)) {
        trama_video_pause(video);
    } else {
        trama_video_play(video);
    }
}

bool trama_video_playing(const TramaVideo *video) {
    if (!video) {
        return false;
    }
    pthread_mutex_lock((pthread_mutex_t *)&video->lock);
    bool playing = video->playing;
    pthread_mutex_unlock((pthread_mutex_t *)&video->lock);
    return playing;
}

bool trama_video_has_controls(const TramaVideo *video) {
    return video && video->options.controls;
}

// Publica en resource->picture el cuadro que toca. Con `lock` tomado.
static bool publish_frame_locked(TramaVideo *video, double now) {
    if (video->playing && !video->clock_started) {
        // El reloj arranca con el primer frame dibujado, no al cargar.
        video->clock_started = true;
        video->clock_start = now - video->position;
    }
    double clock = video_clock_locked(video, now);
    int chosen = -1;
    for (int i = 0; i < video->frame_count; i++) {
        if (video->frames[(video->frame_head + i) % FRAME_QUEUE].time <= clock + 0.002) {
            chosen = i;
        } else {
            break;
        }
    }
    if (chosen < 0 && !video->has_picture && video->frame_count > 0) {
        chosen = 0; // primer cuadro como portada mientras no empieza
    }
    bool changed = false;
    if (chosen >= 0) {
        const VideoFrame *frame = &video->frames[(video->frame_head + chosen) % FRAME_QUEUE];
        TramaImageResource *resource = video->resource;
        // Un Picture nuevo por cuadro: ThorVG 1.1 no admite volver a cargar
        // datos en uno que ya tiene imagen (se queda con un puntero a la
        // superficie anterior, ya liberada). Las copias que haya en la escena
        // comparten el cargador de su cuadro y lo mantienen vivo.
        Tvg_Paint picture = tvg_picture_new();
        if (picture &&
            tvg_picture_load_raw(
                picture,
                frame->pixels,
                (uint32_t)video->width,
                (uint32_t)video->height,
                TVG_COLORSPACE_ARGB8888,
                true
            ) == TVG_RESULT_SUCCESS) {
            if (resource->picture) {
                tvg_paint_rel(resource->picture);
            }
            resource->picture = picture;
            video->has_picture = true;
            changed = true;
        } else if (picture) {
            tvg_paint_rel(picture);
        }
        // Una portada (antes de empezar) se queda en la cola.
        if (clock + 0.002 >= frame->time) {
            video->frame_head = (video->frame_head + chosen + 1) % FRAME_QUEUE;
            video->frame_count -= chosen + 1;
            pthread_cond_broadcast(&video->changed);
        }
    }
    if (video->playing && video->eof && video->frame_count == 0 &&
        clock >= video->last_frame_end) {
        video->position = video->last_frame_end;
        video->playing = false;
        video->ended = true;
        changed = true;
    }
    return changed;
}

bool trama_videos_update(void) {
    // Solo el hilo de la interfaz cambia la lista: se recorre sin su candado.
    double now = monotonic_seconds();
    bool changed = false;
    for (TramaVideo *video = registry; video; video = video->next) {
        pthread_mutex_lock(&video->lock);
        changed |= publish_frame_locked(video, now);
        pthread_mutex_unlock(&video->lock);
    }
    return changed;
}

bool trama_videos_need_audio(void) {
    for (TramaVideo *video = registry; video; video = video->next) {
        if (video->audio) {
            return true;
        }
    }
    return false;
}

static int16_t saturate(int32_t value) {
    return value > INT16_MAX ? INT16_MAX : (value < INT16_MIN ? INT16_MIN : (int16_t)value);
}

static void mix_video_locked(TramaVideo *video, int16_t *samples, size_t frames, double now) {
    if (!video->audio || !video->playing || !video->clock_started) {
        return;
    }
    double clock = video_clock_locked(video, now);
    size_t written = 0;
    while (written < frames && video->audio_fill > 0) {
        double ahead = video->audio_time - clock;
        if (ahead > AUDIO_EARLY_LIMIT) {
            break; // todavía no le toca: silencio
        }
        if (ahead < -AUDIO_LATE_LIMIT) {
            size_t skip = (size_t)(-ahead * TRAMA_AUDIO_RATE);
            if (skip > video->audio_fill) skip = video->audio_fill;
            if (skip == 0) skip = 1;
            video->audio_read = (video->audio_read + skip) % AUDIO_RING_FRAMES;
            video->audio_fill -= skip;
            video->audio_time += (double)skip / TRAMA_AUDIO_RATE;
            continue;
        }
        const int16_t *source = video->audio + video->audio_read * TRAMA_AUDIO_CHANNELS;
        int16_t *target = samples + written * TRAMA_AUDIO_CHANNELS;
        for (int channel = 0; channel < TRAMA_AUDIO_CHANNELS; channel++) {
            target[channel] = saturate((int32_t)target[channel] + source[channel]);
        }
        video->audio_read = (video->audio_read + 1) % AUDIO_RING_FRAMES;
        video->audio_fill--;
        video->audio_time += 1.0 / TRAMA_AUDIO_RATE;
        clock += 1.0 / TRAMA_AUDIO_RATE;
        written++;
    }
}

void trama_videos_mix_audio(int16_t *samples, size_t frames) {
    memset(samples, 0, frames * TRAMA_AUDIO_CHANNELS * sizeof(*samples));
    double now = monotonic_seconds();
    pthread_mutex_lock(&registry_lock);
    for (TramaVideo *video = registry; video; video = video->next) {
        pthread_mutex_lock(&video->lock);
        mix_video_locked(video, samples, frames, now);
        pthread_mutex_unlock(&video->lock);
    }
    pthread_mutex_unlock(&registry_lock);
}

#endif
