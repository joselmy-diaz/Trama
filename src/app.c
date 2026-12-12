#include "app.h"

#include "png_writer.h"
#include "renderer.h"
#include "theme.h"
#include "ui.h"
#include "video.h"

#include <SDL2/SDL.h>
#include <math.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

const char *trama_app_find_font(void) {
    const char *configured_path = getenv("TRAMA_FONT");
    if (configured_path) {
        return configured_path;
    }
    const char *theme_font = trama_theme_get()->font_path;
    if (theme_font[0]) {
        return theme_font;
    }
    static const char *const candidates[] = {
        "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf",
        "/usr/share/fonts/TTF/DejaVuSans.ttf",
        "/usr/share/fonts/dejavu/DejaVuSans.ttf",
        "/usr/share/fonts/liberation/LiberationSans-Regular.ttf",
        "/usr/share/fonts/Adwaita/AdwaitaSans-Regular.ttf",
        "/usr/share/fonts/noto/NotoSans-Regular.ttf",
        "/usr/share/fonts/gnu-free/FreeSans.otf"
    };
    for (size_t i = 0; i < sizeof(candidates) / sizeof(candidates[0]); i++) {
        if (access(candidates[i], R_OK) == 0) {
            return candidates[i];
        }
    }
    return NULL;
}

static void reset_frame_events(TramaEventState *events) {
    events->mouse_pressed = false;
    events->mouse_released = false;
    events->mouse_clicked = false;
    events->inspector_enabled = false;
    events->wheel_moved = false;
    events->key_pressed = false;
    events->key_released = false;
    events->window_resized = false;
    events->backspace = false;
    events->delete_forward = false;
    events->select_all = false;
    events->move_left = false;
    events->move_right = false;
    events->move_home = false;
    events->move_end = false;
    events->shift_down = false;
    events->copy = false;
    events->paste = false;
    events->mouse_down = false;
    events->wheel_delta = (Clay_Vector2){ 0.0f, 0.0f };
    events->text_input[0] = '\0';
    events->paste_text[0] = '\0';
    events->input_error[0] = '\0';
}

static void position_context_menu(
    TramaContextMenu *menu,
    int x,
    int y,
    int window_width,
    int window_height
) {
    int max_x = window_width - TRAMA_CONTEXT_MENU_WIDTH;
    int max_y = window_height - TRAMA_CONTEXT_MENU_HEIGHT;
    menu->x = x < 0 ? 0 : (x > max_x ? (max_x > 0 ? max_x : 0) : x);
    menu->y = y < 0 ? 0 : (y > max_y ? (max_y > 0 ? max_y : 0) : y);
}

static int context_menu_item_at(const TramaContextMenu *menu, int x, int y) {
    int items_y = menu->y + TRAMA_CONTEXT_MENU_PADDING +
        TRAMA_CONTEXT_MENU_HEADER_HEIGHT;
    if (x < menu->x || x >= menu->x + TRAMA_CONTEXT_MENU_WIDTH ||
        y < items_y || y >= items_y +
            TRAMA_CONTEXT_MENU_ROW_COUNT * TRAMA_CONTEXT_MENU_ROW_HEIGHT) {
        return -1;
    }
    return (y - items_y) / TRAMA_CONTEXT_MENU_ROW_HEIGHT;
}

static bool point_in_inspector_panel(
    const TramaInspectorPanel *panel,
    int x,
    int y,
    int window_width,
    int window_height
) {
    if (!panel->visible || !panel->text || !panel->text[0]) {
        return false;
    }
    size_t lines = 1;
    for (const char *cursor = panel->text; *cursor; cursor++) {
        if (*cursor == '\n') {
            lines++;
        }
    }
    int margin = TRAMA_INSPECTOR_PANEL_MARGIN;
    int panel_x = window_width - TRAMA_INSPECTOR_PANEL_WIDTH - margin;
    if (panel_x < margin) {
        panel_x = margin;
    }
    int available_height = window_height - 2 * margin;
    int desired_height = 42 + (int)lines * TRAMA_INSPECTOR_PANEL_ROW_HEIGHT;
    int panel_height = desired_height < available_height
        ? desired_height
        : available_height;
    int panel_width = window_width - panel_x - margin;
    return x >= panel_x && x < panel_x + panel_width &&
        y >= margin && y < margin + panel_height;
}

static void activate_context_menu_item(
    SDL_Window *window,
    TramaContextMenu *menu
) {
    int item = context_menu_item_at(menu, menu->mouse_x, menu->mouse_y);
    if (item == 0) {
        menu->inspector_enabled = !menu->inspector_enabled;
    } else if (item >= 1 && item <= 3) {
        float requested_opacity = menu->opacity;
        if (item == 1) {
            requested_opacity = requested_opacity > 0.2f
                ? requested_opacity - 0.1f
                : 0.2f;
        } else if (item == 2) {
            requested_opacity = requested_opacity < 0.9f
                ? requested_opacity + 0.1f
                : 1.0f;
        } else {
            requested_opacity = 1.0f;
        }
        if (SDL_SetWindowOpacity(window, requested_opacity) != 0) {
            fprintf(stderr, "Could not change the window opacity: %s\n", SDL_GetError());
        } else {
            menu->opacity = requested_opacity;
        }
    }
    menu->visible = false;
}

// Densidad de la pantalla: píxeles reales por unidad del layout. TRAMA_SCALE
// la fija a mano (p. ej. en X11, donde SDL no la informa).
static float display_scale(SDL_Window *window, SDL_Renderer *renderer) {
    const char *configured = getenv("TRAMA_SCALE");
    if (configured && configured[0]) {
        char *end = NULL;
        float value = strtof(configured, &end);
        if (end && *end == '\0' && value >= 0.5f && value <= 4.0f) {
            return value;
        }
    }
    int window_width = 0;
    int window_height = 0;
    int pixel_width = 0;
    int pixel_height = 0;
    SDL_GetWindowSize(window, &window_width, &window_height);
    if (window_width <= 0 ||
        SDL_GetRendererOutputSize(renderer, &pixel_width, &pixel_height) != 0 ||
        pixel_width <= 0) {
        return 1.0f;
    }
    float scale = (float)pixel_width / (float)window_width;
    return scale >= 0.5f && scale <= 4.0f ? scale : 1.0f;
}

// Sonido de los <video>: un dispositivo de SDL que mezcla todos los videos.
// Se abre al aparecer el primer video con audio; si falla, siguen sin sonido.
typedef struct {
    SDL_AudioDeviceID device;
    bool failed;
} TramaAudio;

static void audio_callback(void *user_data, Uint8 *stream, int length) {
    (void)user_data;
    trama_videos_mix_audio(
        (int16_t *)stream,
        (size_t)length / (TRAMA_AUDIO_CHANNELS * sizeof(int16_t))
    );
}

static void ensure_audio(TramaAudio *audio) {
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

static void close_audio(TramaAudio *audio) {
    if (audio->device) {
        SDL_CloseAudioDevice(audio->device);
        SDL_QuitSubSystem(SDL_INIT_AUDIO);
        audio->device = 0;
    }
}

int trama_app_run(
    const TramaDocumentSource *source,
    const TramaWindowOptions *window_options,
    const char *font_path
) {
    if (SDL_Init(SDL_INIT_VIDEO) != 0) {
        fprintf(stderr, "Could not start SDL: %s\n", SDL_GetError());
        return 1;
    }

    int requested_width = window_options->size_provided ? window_options->width : 1;
    int requested_height = window_options->size_provided ? window_options->height : 1;
    Uint32 window_flags = SDL_WINDOW_SHOWN | SDL_WINDOW_RESIZABLE | SDL_WINDOW_ALLOW_HIGHDPI;
    if (!window_options->size_provided) {
        window_flags |= SDL_WINDOW_MAXIMIZED;
    }

    SDL_Window *window = SDL_CreateWindow(
        window_options->title ? window_options->title : "Trama",
        SDL_WINDOWPOS_CENTERED,
        SDL_WINDOWPOS_CENTERED,
        requested_width,
        requested_height,
        window_flags
    );
    SDL_Renderer *sdl_renderer = window
        ? SDL_CreateRenderer(window, -1, SDL_RENDERER_ACCELERATED | SDL_RENDERER_PRESENTVSYNC)
        : NULL;
    if (window && !sdl_renderer) {
        sdl_renderer = SDL_CreateRenderer(window, -1, SDL_RENDERER_SOFTWARE);
    }

    TramaRenderer renderer = { 0 };
    int width = 0;
    int height = 0;
    if (window) {
        SDL_GetWindowSize(window, &width, &height);
    }
    bool renderer_initialized = window && sdl_renderer &&
        trama_renderer_initialize(
            &renderer,
            sdl_renderer,
            font_path,
            width,
            height,
            display_scale(window, sdl_renderer)
        );
    bool ui_initialized = renderer_initialized &&
        trama_ui_initialize(width, height, trama_renderer_measure_text, &renderer);
    bool initialized = window && sdl_renderer && renderer_initialized && ui_initialized;
    if (!initialized) {
        if (!window) {
            fprintf(
                stderr,
                "Could not create the window. Check that there is a graphical session (DISPLAY or WAYLAND_DISPLAY): %s\n",
                SDL_GetError()
            );
        } else if (!sdl_renderer) {
            fprintf(stderr, "Could not create the SDL renderer: %s\n", SDL_GetError());
        } else if (!renderer_initialized) {
            fprintf(stderr, "Could not load the graphics resources or the font: %s\n", font_path);
        } else {
            fprintf(stderr, "Could not start the interface system: %s\n", SDL_GetError());
        }
        trama_ui_destroy();
        trama_renderer_destroy(&renderer);
        if (sdl_renderer) SDL_DestroyRenderer(sdl_renderer);
        if (window) SDL_DestroyWindow(window);
        SDL_Quit();
        return 1;
    }

    SDL_StartTextInput();
    TramaAudio audio = { 0 };
    bool running = true;
    TramaContextMenu context_menu = { .opacity = 1.0f };
    char inspection_info[4096] = { 0 };
    TramaInspectorPanel inspector_panel = { 0 };
    bool suppress_left_release = false;
    SDL_Event event;
    TramaEventState events = { 0 };
    Clay_Vector2 scroll_delta = { 0.0f, 0.0f };
    int window_width = width;
    int window_height = height;
    unsigned long frame_count = 0;
    while (running) {
        if (window_options->max_frames && frame_count++ >= window_options->max_frames) {
            break;
        }
        reset_frame_events(&events);
        SDL_GetWindowSize(window, &window_width, &window_height);
        bool menu_blocks_ui = false;
        while (SDL_PollEvent(&event)) {
            if (event.type == SDL_QUIT) {
                running = false;
            } else if (event.type == SDL_WINDOWEVENT &&
                       (event.window.event == SDL_WINDOWEVENT_SIZE_CHANGED ||
                        event.window.event == SDL_WINDOWEVENT_RESIZED)) {
                events.window_resized = true;
            } else if (event.type == SDL_MOUSEWHEEL) {
                if (!context_menu.visible) {
                    scroll_delta.x = (float)event.wheel.x;
                    scroll_delta.y = (float)event.wheel.y;
                    events.wheel_moved = true;
                    events.wheel_delta = scroll_delta;
                }
            } else if (event.type == SDL_MOUSEBUTTONDOWN &&
                       event.button.button == SDL_BUTTON_LEFT) {
                if (context_menu.visible) {
                    context_menu.mouse_x = event.button.x;
                    context_menu.mouse_y = event.button.y;
                    activate_context_menu_item(window, &context_menu);
                    menu_blocks_ui = true;
                    suppress_left_release = true;
                } else if (point_in_inspector_panel(
                               &inspector_panel,
                               event.button.x,
                               event.button.y,
                               window_width,
                               window_height
                           )) {
                    menu_blocks_ui = true;
                    suppress_left_release = true;
                } else if (!menu_blocks_ui) {
                    events.mouse_pressed = true;
                    events.mouse_clicked = true;
                }
            } else if (event.type == SDL_MOUSEBUTTONUP &&
                       event.button.button == SDL_BUTTON_LEFT) {
                if (suppress_left_release) {
                    suppress_left_release = false;
                    menu_blocks_ui = true;
                } else if (!menu_blocks_ui) {
                    events.mouse_released = true;
                }
            } else if (event.type == SDL_MOUSEBUTTONDOWN &&
                       event.button.button == SDL_BUTTON_RIGHT) {
                context_menu.visible = true;
                context_menu.x = event.button.x;
                context_menu.y = event.button.y;
                context_menu.mouse_x = event.button.x;
                context_menu.mouse_y = event.button.y;
                menu_blocks_ui = true;
            } else if (event.type == SDL_KEYDOWN && event.key.keysym.sym == SDLK_ESCAPE &&
                       context_menu.visible) {
                context_menu.visible = false;
                menu_blocks_ui = true;
            } else if (event.type == SDL_KEYDOWN) {
                if (context_menu.visible || menu_blocks_ui) {
                    continue;
                }
                bool initial_press = event.key.repeat == 0;
                events.key_pressed |= initial_press;
                if (initial_press) {
                    snprintf(
                        events.key_name,
                        sizeof(events.key_name),
                        "%s",
                        SDL_GetKeyName(event.key.keysym.sym)
                    );
                }
                SDL_Keymod modifiers = SDL_GetModState();
                if (event.key.keysym.sym == SDLK_BACKSPACE) {
                    events.backspace = true;
                } else if (event.key.keysym.sym == SDLK_DELETE) {
                    events.delete_forward = true;
                } else if (event.key.keysym.sym == SDLK_LEFT) {
                    events.move_left = true;
                } else if (event.key.keysym.sym == SDLK_RIGHT) {
                    events.move_right = true;
                } else if (event.key.keysym.sym == SDLK_HOME) {
                    events.move_home = true;
                } else if (event.key.keysym.sym == SDLK_END) {
                    events.move_end = true;
                }
                events.shift_down = (modifiers & KMOD_SHIFT) != 0;
                if (initial_press && (modifiers & KMOD_CTRL) &&
                    event.key.keysym.sym == SDLK_a) {
                    events.select_all = true;
                } else if (initial_press && (modifiers & KMOD_CTRL) &&
                           event.key.keysym.sym == SDLK_c) {
                    events.copy = true;
                } else if (initial_press && (modifiers & KMOD_CTRL) &&
                           event.key.keysym.sym == SDLK_v) {
                    char *clipboard_text = SDL_GetClipboardText();
                    if (!clipboard_text) {
                        snprintf(events.input_error, sizeof(events.input_error), "could not read the clipboard: %s", SDL_GetError());
                    } else if (strlen(clipboard_text) >= sizeof(events.paste_text)) {
                        snprintf(events.input_error, sizeof(events.input_error), "the pasted text exceeds the field limit");
                    } else {
                        snprintf(events.paste_text, sizeof(events.paste_text), "%s", clipboard_text);
                        events.paste = true;
                    }
                    SDL_free(clipboard_text);
                }
            } else if (event.type == SDL_KEYUP &&
                       !context_menu.visible && !menu_blocks_ui) {
                events.key_released = true;
                snprintf(
                    events.key_name,
                    sizeof(events.key_name),
                    "%s",
                    SDL_GetKeyName(event.key.keysym.sym)
                );
            } else if (event.type == SDL_TEXTINPUT &&
                       !context_menu.visible && !menu_blocks_ui) {
                size_t current_length = strlen(events.text_input);
                size_t input_length = strlen(event.text.text);
                if (current_length + input_length >= sizeof(events.text_input)) {
                    snprintf(events.input_error, sizeof(events.input_error), "too much text received in one frame");
                } else {
                    memcpy(events.text_input + current_length, event.text.text, input_length + 1);
                }
            }
        }

        SDL_GetWindowSize(window, &window_width, &window_height);
        float scale = display_scale(window, sdl_renderer);
        if ((window_width != renderer.width || window_height != renderer.height ||
             fabsf(scale - renderer.scale) > 0.001f) &&
            !trama_renderer_resize(&renderer, window_width, window_height, scale)) {
            fprintf(stderr, "Could not adapt rendering to the window size.\n");
            running = false;
            break;
        }

        int mouse_x = 0;
        int mouse_y = 0;
        Uint32 mouse_state = SDL_GetMouseState(&mouse_x, &mouse_y);
        events.mouse_down = !context_menu.visible && !menu_blocks_ui &&
            (mouse_state & SDL_BUTTON_LMASK) != 0;
        trama_ui_filter_pointer_after_navigation(&events);
        events.inspector_enabled = context_menu.inspector_enabled;
        events.mouse_position = (Clay_Vector2){ (float)mouse_x, (float)mouse_y };
        position_context_menu(
            &context_menu,
            context_menu.x,
            context_menu.y,
            window_width,
            window_height
        );
        context_menu.mouse_x = mouse_x;
        context_menu.mouse_y = mouse_y;
        Clay_Vector2 pointer_position = context_menu.visible || menu_blocks_ui
            ? (Clay_Vector2){ -1.0f, -1.0f }
            : events.mouse_position;
        Clay_SetPointerState(
            pointer_position,
            events.mouse_down
        );
        bool scrollbar_captured = trama_ui_handle_scrollbar_input(&events);
        if (scrollbar_captured) {
            events.mouse_pressed = false;
            events.mouse_released = false;
            events.mouse_clicked = false;
        }
        trama_ui_update_scroll_containers(
            !scrollbar_captured,
            context_menu.visible ? (Clay_Vector2){ 0.0f, 0.0f } : scroll_delta,
            1.0f / 60.0f
        );
        scroll_delta = (Clay_Vector2){ 0.0f, 0.0f };

        trama_ui_begin_frame(window_width, window_height);
        char layout_error[192] = { 0 };
        if (!trama_ui_build(
                source->program(source->self),
                &events,
                source->scope(source->self),
                layout_error,
                sizeof(layout_error)
            )) {
            fprintf(stderr, "%s\n", layout_error);
            running = false;
            break;
        }
        if (events.mouse_clicked && context_menu.inspector_enabled) {
            inspector_panel.visible = trama_ui_get_inspection_info(
                inspection_info,
                sizeof(inspection_info)
            );
            inspector_panel.text = inspection_info;
        } else if (!context_menu.inspector_enabled) {
            inspector_panel.visible = false;
        }
        if (events.copy) {
            char selected_text[MARKUP_MAX_VALUE_LENGTH];
            if (trama_ui_copy_selection(
                    source->scope(source->self),
                    selected_text,
                    sizeof(selected_text)
                ) &&
                SDL_SetClipboardText(selected_text) != 0) {
                fprintf(stderr, "Could not copy to the clipboard: %s\n", SDL_GetError());
            }
        }
        Clay_RenderCommandArray commands = trama_ui_end_frame(1.0f / 60.0f);
        if (renderer.text_measure_failed) {
            fprintf(stderr, "ThorVG could not measure text.\n");
            running = false;
            break;
        }
        TramaDocumentChange change = TRAMA_DOCUMENT_UNCHANGED;
        if (!source->update(source->self, &change, layout_error, sizeof(layout_error))) {
            fprintf(stderr, "%s\n", layout_error);
            running = false;
            break;
        }
        if (change == TRAMA_DOCUMENT_REPLACED) {
            trama_ui_reset_page_state();
            inspector_panel.visible = false;
            continue;
        }
        if (change == TRAMA_DOCUMENT_REBUILT) {
            trama_ui_forget_nodes();
            inspector_panel.visible = false;
        }
        context_menu.mouse_x = mouse_x;
        context_menu.mouse_y = mouse_y;
        trama_videos_update();
        ensure_audio(&audio);
        if (!trama_renderer_draw(
                &renderer,
                commands,
                &context_menu,
                &inspector_panel
            )) {
            fprintf(stderr, "Could not render the frame: %s\n", SDL_GetError());
            running = false;
            break;
        }
    }

    SDL_StopTextInput();
    close_audio(&audio);
    int status = 0;
    if (window_options->capture_path) {
        // PNG, o BMP si la extensión es .bmp. Con los píxeles reales (HiDPI).
        if (!trama_write_image(
                window_options->capture_path,
                renderer.pixels,
                renderer.pixel_width,
                renderer.pixel_height,
                (size_t)renderer.pixel_width
            )) {
            fprintf(stderr, "Could not save the capture to %s\n", window_options->capture_path);
            status = 1;
        }
    }
    trama_ui_destroy();
    trama_renderer_destroy(&renderer);
    SDL_DestroyRenderer(sdl_renderer);
    SDL_DestroyWindow(window);
    SDL_Quit();
    return status;
}
