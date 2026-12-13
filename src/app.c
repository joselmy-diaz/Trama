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

// ============================================================================
// Ventana y bucle principal
// ============================================================================

typedef struct {
    SDL_Window *window;
    SDL_Renderer *sdl_renderer;
    TramaRenderer renderer;
    TramaAudio audio;
    TramaContextMenu context_menu;
    TramaInspectorPanel inspector_panel;
    char inspection_info[4096];
    TramaEventState events;
    Clay_Vector2 scroll_delta;
    bool suppress_left_release;   // el clic que cerró el menú no llega a la interfaz
    bool menu_blocks_ui;          // en este frame el menú o el inspector se quedan el ratón
    int window_width;
    int window_height;
} TramaApp;

static void app_close(TramaApp *app) {
    trama_ui_destroy();
    trama_renderer_destroy(&app->renderer);
    if (app->sdl_renderer) SDL_DestroyRenderer(app->sdl_renderer);
    if (app->window) SDL_DestroyWindow(app->window);
    SDL_Quit();
}

// Crea la ventana, el renderer y la interfaz. false (con el motivo) si falla.
static bool app_open(TramaApp *app, const TramaWindowOptions *options, const char *font_path) {
    if (SDL_Init(SDL_INIT_VIDEO) != 0) {
        fprintf(stderr, "Could not start SDL: %s\n", SDL_GetError());
        return false;
    }
    Uint32 flags = SDL_WINDOW_SHOWN | SDL_WINDOW_RESIZABLE | SDL_WINDOW_ALLOW_HIGHDPI;
    if (!options->size_provided) flags |= SDL_WINDOW_MAXIMIZED;
    app->window = SDL_CreateWindow(
        options->title ? options->title : "Trama",
        SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED,
        options->size_provided ? options->width : 1,
        options->size_provided ? options->height : 1,
        flags
    );
    if (!app->window) {
        fprintf(stderr, "Could not create the window. Check that there is a graphical session "
                        "(DISPLAY or WAYLAND_DISPLAY): %s\n", SDL_GetError());
        app_close(app);
        return false;
    }
    app->sdl_renderer = SDL_CreateRenderer(app->window, -1, SDL_RENDERER_ACCELERATED | SDL_RENDERER_PRESENTVSYNC);
    if (!app->sdl_renderer) app->sdl_renderer = SDL_CreateRenderer(app->window, -1, SDL_RENDERER_SOFTWARE);
    if (!app->sdl_renderer) {
        fprintf(stderr, "Could not create the SDL renderer: %s\n", SDL_GetError());
        app_close(app);
        return false;
    }
    int width = 0, height = 0;
    SDL_GetWindowSize(app->window, &width, &height);
    if (!trama_renderer_initialize(&app->renderer, app->sdl_renderer, font_path, width, height,
                                   display_scale(app->window, app->sdl_renderer))) {
        fprintf(stderr, "Could not load the graphics resources or the font: %s\n", font_path);
        app_close(app);
        return false;
    }
    if (!trama_ui_initialize(width, height, trama_renderer_measure_text, &app->renderer)) {
        fprintf(stderr, "Could not start the interface system: %s\n", SDL_GetError());
        app_close(app);
        return false;
    }
    app->context_menu.opacity = 1.0f;
    app->window_width = width;
    app->window_height = height;
    return true;
}

// ---------------------------------------------------------------- eventos

static void on_left_button_down(TramaApp *app, const SDL_MouseButtonEvent *button) {
    if (app->context_menu.visible) {
        app->context_menu.mouse_x = button->x;
        app->context_menu.mouse_y = button->y;
        activate_context_menu_item(app->window, &app->context_menu);
        app->menu_blocks_ui = true;
        app->suppress_left_release = true;
    } else if (point_in_inspector_panel(&app->inspector_panel, button->x, button->y,
                                        app->window_width, app->window_height)) {
        app->menu_blocks_ui = true;
        app->suppress_left_release = true;
    } else if (!app->menu_blocks_ui) {
        app->events.mouse_pressed = true;
        app->events.mouse_clicked = true;
    }
}

static void on_left_button_up(TramaApp *app) {
    if (app->suppress_left_release) {
        app->suppress_left_release = false;
        app->menu_blocks_ui = true;
    } else if (!app->menu_blocks_ui) {
        app->events.mouse_released = true;
    }
}

static void open_context_menu(TramaApp *app, const SDL_MouseButtonEvent *button) {
    app->context_menu.visible = true;
    app->context_menu.x = button->x;
    app->context_menu.y = button->y;
    app->context_menu.mouse_x = button->x;
    app->context_menu.mouse_y = button->y;
    app->menu_blocks_ui = true;
}

// Ctrl+V: el texto del portapapeles (o el motivo por el que no se pudo).
static void paste_clipboard(TramaEventState *events) {
    char *clipboard_text = SDL_GetClipboardText();
    if (!clipboard_text) {
        snprintf(events->input_error, sizeof(events->input_error), "could not read the clipboard: %s", SDL_GetError());
    } else if (strlen(clipboard_text) >= sizeof(events->paste_text)) {
        snprintf(events->input_error, sizeof(events->input_error), "the pasted text exceeds the field limit");
    } else {
        snprintf(events->paste_text, sizeof(events->paste_text), "%s", clipboard_text);
        events->paste = true;
    }
    SDL_free(clipboard_text);
}

static void on_key_down(TramaEventState *events, const SDL_KeyboardEvent *key) {
    SDL_Keycode sym = key->keysym.sym;
    bool initial_press = key->repeat == 0;
    events->key_pressed |= initial_press;
    if (initial_press) snprintf(events->key_name, sizeof(events->key_name), "%s", SDL_GetKeyName(sym));
    switch (sym) {
        case SDLK_BACKSPACE: events->backspace = true; break;
        case SDLK_DELETE:    events->delete_forward = true; break;
        case SDLK_LEFT:      events->move_left = true; break;
        case SDLK_RIGHT:     events->move_right = true; break;
        case SDLK_HOME:      events->move_home = true; break;
        case SDLK_END:       events->move_end = true; break;
        default: break;
    }
    SDL_Keymod modifiers = SDL_GetModState();
    events->shift_down = (modifiers & KMOD_SHIFT) != 0;
    if (!initial_press || !(modifiers & KMOD_CTRL)) return;
    if (sym == SDLK_a) events->select_all = true;
    else if (sym == SDLK_c) events->copy = true;
    else if (sym == SDLK_v) paste_clipboard(events);
}

static void on_text_input(TramaEventState *events, const char *text) {
    size_t current_length = strlen(events->text_input);
    size_t input_length = strlen(text);
    if (current_length + input_length >= sizeof(events->text_input)) {
        snprintf(events->input_error, sizeof(events->input_error), "too much text received in one frame");
    } else {
        memcpy(events->text_input + current_length, text, input_length + 1);
    }
}

// Lee los eventos de SDL del frame. false si se cerró la ventana.
static bool poll_events(TramaApp *app) {
    bool running = true;
    SDL_Event event;
    while (SDL_PollEvent(&event)) {
        bool ui_free = !app->context_menu.visible && !app->menu_blocks_ui;
        switch (event.type) {
            case SDL_QUIT:
                running = false;
                break;
            case SDL_WINDOWEVENT:
                if (event.window.event == SDL_WINDOWEVENT_SIZE_CHANGED ||
                    event.window.event == SDL_WINDOWEVENT_RESIZED) {
                    app->events.window_resized = true;
                }
                break;
            case SDL_MOUSEWHEEL:
                if (!app->context_menu.visible) {
                    app->scroll_delta = (Clay_Vector2){ (float)event.wheel.x, (float)event.wheel.y };
                    app->events.wheel_moved = true;
                    app->events.wheel_delta = app->scroll_delta;
                }
                break;
            case SDL_MOUSEBUTTONDOWN:
                if (event.button.button == SDL_BUTTON_LEFT) on_left_button_down(app, &event.button);
                else if (event.button.button == SDL_BUTTON_RIGHT) open_context_menu(app, &event.button);
                break;
            case SDL_MOUSEBUTTONUP:
                if (event.button.button == SDL_BUTTON_LEFT) on_left_button_up(app);
                break;
            case SDL_KEYDOWN:
                if (event.key.keysym.sym == SDLK_ESCAPE && app->context_menu.visible) {
                    app->context_menu.visible = false;
                    app->menu_blocks_ui = true;
                } else if (ui_free) {
                    on_key_down(&app->events, &event.key);
                }
                break;
            case SDL_KEYUP:
                if (ui_free) {
                    app->events.key_released = true;
                    snprintf(app->events.key_name, sizeof(app->events.key_name), "%s",
                             SDL_GetKeyName(event.key.keysym.sym));
                }
                break;
            case SDL_TEXTINPUT:
                if (ui_free) on_text_input(&app->events, event.text.text);
                break;
            default:
                break;
        }
    }
    return running;
}

// ---------------------------------------------------------------- frame

// Ajusta el renderer si cambió el tamaño de la ventana o la escala (HiDPI).
static bool follow_window_size(TramaApp *app) {
    SDL_GetWindowSize(app->window, &app->window_width, &app->window_height);
    float scale = display_scale(app->window, app->sdl_renderer);
    if (app->window_width == app->renderer.width && app->window_height == app->renderer.height &&
        fabsf(scale - app->renderer.scale) <= 0.001f) {
        return true;
    }
    if (trama_renderer_resize(&app->renderer, app->window_width, app->window_height, scale)) return true;
    fprintf(stderr, "Could not adapt rendering to the window size.\n");
    return false;
}

// Ratón, menú contextual, barras de desplazamiento y rueda.
static void update_pointer(TramaApp *app, int *mouse_x, int *mouse_y) {
    TramaEventState *events = &app->events;
    TramaContextMenu *menu = &app->context_menu;
    Uint32 mouse_state = SDL_GetMouseState(mouse_x, mouse_y);
    events->mouse_down = !menu->visible && !app->menu_blocks_ui && (mouse_state & SDL_BUTTON_LMASK) != 0;
    trama_ui_filter_pointer_after_navigation(events);
    events->inspector_enabled = menu->inspector_enabled;
    events->mouse_position = (Clay_Vector2){ (float)*mouse_x, (float)*mouse_y };
    position_context_menu(menu, menu->x, menu->y, app->window_width, app->window_height);
    menu->mouse_x = *mouse_x;
    menu->mouse_y = *mouse_y;
    Clay_Vector2 pointer = menu->visible || app->menu_blocks_ui
        ? (Clay_Vector2){ -1.0f, -1.0f }
        : events->mouse_position;
    Clay_SetPointerState(pointer, events->mouse_down);
    bool scrollbar_captured = trama_ui_handle_scrollbar_input(events);
    if (scrollbar_captured) {
        events->mouse_pressed = false;
        events->mouse_released = false;
        events->mouse_clicked = false;
    }
    trama_ui_update_scroll_containers(!scrollbar_captured,
                                      menu->visible ? (Clay_Vector2){ 0.0f, 0.0f } : app->scroll_delta,
                                      1.0f / 60.0f);
    app->scroll_delta = (Clay_Vector2){ 0.0f, 0.0f };
}

static void update_inspector(TramaApp *app) {
    if (app->events.mouse_clicked && app->context_menu.inspector_enabled) {
        app->inspector_panel.visible = trama_ui_get_inspection_info(app->inspection_info,
                                                                    sizeof(app->inspection_info));
        app->inspector_panel.text = app->inspection_info;
    } else if (!app->context_menu.inspector_enabled) {
        app->inspector_panel.visible = false;
    }
}

static void copy_selection(const TramaDocumentSource *source) {
    char selected_text[MARKUP_MAX_VALUE_LENGTH];
    if (trama_ui_copy_selection(source->scope(source->self), selected_text, sizeof(selected_text)) &&
        SDL_SetClipboardText(selected_text) != 0) {
        fprintf(stderr, "Could not copy to the clipboard: %s\n", SDL_GetError());
    }
}

typedef enum { FRAME_DRAWN, FRAME_SKIPPED, FRAME_FAILED } FrameResult;

// Construye la interfaz, deja que el documento se actualice y dibuja.
static FrameResult run_frame(TramaApp *app, const TramaDocumentSource *source) {
    if (!follow_window_size(app)) return FRAME_FAILED;
    int mouse_x = 0, mouse_y = 0;
    update_pointer(app, &mouse_x, &mouse_y);

    trama_ui_begin_frame(app->window_width, app->window_height);
    char error[192] = { 0 };
    if (!trama_ui_build(source->program(source->self), &app->events, source->scope(source->self),
                        error, sizeof(error))) {
        fprintf(stderr, "%s\n", error);
        return FRAME_FAILED;
    }
    update_inspector(app);
    if (app->events.copy) copy_selection(source);
    Clay_RenderCommandArray commands = trama_ui_end_frame(1.0f / 60.0f);
    if (app->renderer.text_measure_failed) {
        fprintf(stderr, "ThorVG could not measure text.\n");
        return FRAME_FAILED;
    }
    TramaDocumentChange change = TRAMA_DOCUMENT_UNCHANGED;
    if (!source->update(source->self, &change, error, sizeof(error))) {
        fprintf(stderr, "%s\n", error);
        return FRAME_FAILED;
    }
    if (change == TRAMA_DOCUMENT_REPLACED) {   // otra página: se dibuja en el frame siguiente
        trama_ui_reset_page_state();
        app->inspector_panel.visible = false;
        return FRAME_SKIPPED;
    }
    if (change == TRAMA_DOCUMENT_REBUILT) {
        trama_ui_forget_nodes();
        app->inspector_panel.visible = false;
    }
    app->context_menu.mouse_x = mouse_x;
    app->context_menu.mouse_y = mouse_y;
    trama_videos_update();
    ensure_audio(&app->audio);
    if (!trama_renderer_draw(&app->renderer, commands, &app->context_menu, &app->inspector_panel)) {
        fprintf(stderr, "Could not render the frame: %s\n", SDL_GetError());
        return FRAME_FAILED;
    }
    return FRAME_DRAWN;
}

// PNG, BMP o QOI según la extensión, con los píxeles reales (HiDPI).
static bool save_capture(const TramaApp *app, const char *path) {
    if (trama_write_image(path, app->renderer.pixels, app->renderer.pixel_width,
                          app->renderer.pixel_height, (size_t)app->renderer.pixel_width)) {
        return true;
    }
    fprintf(stderr, "Could not save the capture to %s\n", path);
    return false;
}

int trama_app_run(
    const TramaDocumentSource *source,
    const TramaWindowOptions *window_options,
    const char *font_path
) {
    TramaApp app = { 0 };
    if (!app_open(&app, window_options, font_path)) return 1;

    SDL_StartTextInput();
    unsigned long frame_count = 0;
    while (!window_options->max_frames || frame_count++ < window_options->max_frames) {
        reset_frame_events(&app.events);
        SDL_GetWindowSize(app.window, &app.window_width, &app.window_height);
        app.menu_blocks_ui = false;
        if (!poll_events(&app)) break;
        if (run_frame(&app, source) == FRAME_FAILED) break;
    }
    SDL_StopTextInput();
    close_audio(&app.audio);

    int status = 0;
    if (window_options->capture_path && !save_capture(&app, window_options->capture_path)) status = 1;
    app_close(&app);
    return status;
}
