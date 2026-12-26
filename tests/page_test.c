#include "page.h"
#include "image.h"
#include "theme.h"
#include "ui.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

static Clay_Dimensions measure_test_text(
    Clay_StringSlice text,
    Clay_TextElementConfig *config,
    void *user_data
) {
    (void)text;
    (void)config;
    (void)user_data;
    return (Clay_Dimensions){ 0 };
}

static Clay_RenderCommandArray render_test_frame_at_size(
    TramaPage *page,
    TramaEventState *events,
    int width,
    int height,
    char *error,
    size_t error_size
) {
    Clay_SetPointerState(events->mouse_position, events->mouse_down);
    trama_ui_begin_frame(width, height);
    assert(trama_ui_build(
        &page->program,
        events,
        trama_page_scope(page),
        error,
        error_size
    ));
    return trama_ui_end_frame(1.0f / 60.0f);
}

static Clay_RenderCommandArray render_test_frame(
    TramaPage *page,
    TramaEventState *events,
    char *error,
    size_t error_size
) {
    return render_test_frame_at_size(page, events, 640, 480, error, error_size);
}

static void click_page_element(
    TramaPage *page,
    TramaEventState *events,
    Clay_ElementId id,
    char *error,
    size_t error_size
) {
    Clay_ElementData element = Clay_GetElementData(id);
    assert(element.found);
    events->mouse_position = (Clay_Vector2) {
        element.boundingBox.x + element.boundingBox.width / 2.0f,
        element.boundingBox.y + element.boundingBox.height / 2.0f
    };
    events->mouse_clicked = true;
    (void)render_test_frame(page, events, error, error_size);
    events->mouse_clicked = false;
}

static bool text_command_has_content(const Clay_RenderCommand *command, const char *content) {
    size_t length = strlen(content);
    return command->commandType == CLAY_RENDER_COMMAND_TYPE_TEXT &&
        command->renderData.text.stringContents.length == (int32_t)length &&
        memcmp(command->renderData.text.stringContents.chars, content, length) == 0;
}

// Dentro de un <outlet>, otro: al navegar en él se recorren sus páginas madre
// (para no cargar una dentro de sí misma), que tienen que seguir ahí.
static void test_nested_outlets(void) {
    TramaPage page = { 0 };
    char error[512] = { 0 };
    bool changed = false;
    assert(trama_page_load(&page, TRAMA_TEST_DIR "/embedded/outer.trama", error, sizeof(error)));
    TramaPage *middle = page.views->active_page;
    assert(middle->parent_page == &page);
    assert(trama_action_execute(&middle->context, "navigate inner appearance.trama", error, sizeof(error)));
    assert(trama_page_process_view_requests(&page, &changed, error, sizeof(error)) && changed);
    assert(strcmp(trama_context_get(&middle->views->active_page->context, "name"), "Appearance") == 0);
    // La página que contiene a todas: un ciclo, y lo dice.
    assert(trama_action_execute(&middle->context, "navigate inner outer.trama", error, sizeof(error)));
    assert(!trama_page_process_view_requests(&page, &changed, error, sizeof(error)));
    assert(strstr(error, "cycle found"));
    trama_page_destroy(&page);
}

int main(void) {
    test_nested_outlets();
    TramaPage page = { 0 };
    char error[512] = { 0 };

    char image_page_path[TRAMA_PAGE_PATH_LENGTH];
    snprintf(
        image_page_path,
        sizeof(image_page_path),
        "%s/image_basic_test.trama",   // PNG y SVG: están en cualquier compilación
        TRAMA_TEST_DIR
    );
    assert(trama_page_load(&page, image_page_path, error, sizeof(error)));
    assert(page.images != NULL);
    MarkupNode *first_image = page.document.root->children->next;
    assert(first_image != NULL && first_image->render_data != NULL);
    assert(first_image->next != NULL && first_image->next->render_data != NULL);
    assert(first_image->next->next != NULL && first_image->next->next->render_data != NULL);

    assert(trama_ui_initialize(640, 480, measure_test_text, NULL));
    TramaEventState events = {
        .mouse_position = { 10.0f, 10.0f }
    };
    Clay_SetPointerState(events.mouse_position, false);
    trama_ui_begin_frame(640, 480);
    assert(trama_ui_build(
        &page.program,
        &events,
        trama_page_scope(&page),
        error,
        sizeof(error)
    ));
    (void)trama_ui_end_frame(1.0f / 60.0f);

    events.mouse_clicked = true;
    events.mouse_down = true;
    Clay_SetPointerState(events.mouse_position, events.mouse_down);
    trama_ui_begin_frame(640, 480);
    assert(trama_ui_build(
        &page.program,
        &events,
        trama_page_scope(&page),
        error,
        sizeof(error)
    ));
    assert(strcmp(trama_context_get(&page.context, "count"), "1") == 0);
    Clay_RenderCommandArray commands = trama_ui_end_frame(1.0f / 60.0f);
    size_t image_command_count = 0;
    bool saw_contain = false;
    bool saw_cover = false;
    bool saw_fill = false;
    for (int32_t i = 0; i < commands.length; i++) {
        const Clay_RenderCommand *command = Clay_RenderCommandArray_Get(&commands, i);
        if (command->commandType == CLAY_RENDER_COMMAND_TYPE_IMAGE) {
            image_command_count++;
            const TramaImageResource *image = command->renderData.image.imageData;
            assert(image != NULL);
            saw_contain |= image->fit == TRAMA_IMAGE_FIT_CONTAIN;
            saw_cover |= image->fit == TRAMA_IMAGE_FIT_COVER;
            saw_fill |= image->fit == TRAMA_IMAGE_FIT_FILL;
        }
    }
    assert(image_command_count == 3);
    assert(saw_contain && saw_cover && saw_fill);
    trama_ui_destroy();

    assert(trama_page_load(
        &page,
        TRAMA_EXAMPLES_DIR "/pages/about.trama",
        error,
        sizeof(error)
    ));
    assert(trama_page_load_relative(&page, "contact.trama", error, sizeof(error)));
    bool loaded_basic = trama_page_load_relative(
        &page,
        "../basic.trama",
        error,
        sizeof(error)
    );
    if (!loaded_basic) {
        fprintf(stderr, "%s\n", error);
    }
    assert(loaded_basic);
    assert(trama_page_load_relative(&page, "pages/about.trama", error, sizeof(error)));
    assert(trama_page_load_relative(&page, "contact.trama", error, sizeof(error)));
    assert(strstr(page.path, "contact.trama") != NULL);

    char previous_path[TRAMA_PAGE_PATH_LENGTH];
    snprintf(previous_path, sizeof(previous_path), "%s", page.path);
    assert(!trama_page_load_relative(&page, "missing.trama", error, sizeof(error)));
    assert(strcmp(page.path, previous_path) == 0);

    char interaction_page_path[TRAMA_PAGE_PATH_LENGTH];
    snprintf(
        interaction_page_path,
        sizeof(interaction_page_path),
        "%s/interaction_test.trama",
        TRAMA_TEST_DIR
    );
    assert(trama_page_load(&page, interaction_page_path, error, sizeof(error)));
    char dracula_theme_path[TRAMA_PAGE_PATH_LENGTH];
    snprintf(
        dracula_theme_path,
        sizeof(dracula_theme_path),
        "%s/themes/dracula.conf",
        TRAMA_DIR
    );
    assert(trama_theme_load(dracula_theme_path, error, sizeof(error)));
    assert(trama_ui_initialize(640, 480, measure_test_text, NULL));

    Clay_ElementId button_id = Clay_GetElementId(CLAY_STRING("action"));
    TramaEventState interaction_events = {
        .mouse_position = { 20.0f, 20.0f }
    };
    Clay_RenderCommandArray interaction_commands = render_test_frame(
        &page,
        &interaction_events,
        error,
        sizeof(error)
    );
    bool saw_light_text_on_dark_button = false;
    bool saw_explicit_button_text_color = false;
    for (int32_t i = 0; i < interaction_commands.length; i++) {
        const Clay_RenderCommand *command = Clay_RenderCommandArray_Get(&interaction_commands, i);
        if (command->commandType != CLAY_RENDER_COMMAND_TYPE_TEXT) {
            continue;
        }
        Clay_TextRenderData text = command->renderData.text;
        if (text.stringContents.length == (int32_t)strlen("Dark background") &&
            memcmp(text.stringContents.chars, "Dark background", strlen("Dark background")) == 0) {
            saw_light_text_on_dark_button =
                text.textColor.r == trama_theme_get()->text.r &&
                text.textColor.g == trama_theme_get()->text.g &&
                text.textColor.b == trama_theme_get()->text.b;
        }
        if (text.stringContents.length == (int32_t)strlen("Custom text") &&
            memcmp(text.stringContents.chars, "Custom text", strlen("Custom text")) == 0) {
            saw_explicit_button_text_color =
                text.textColor.r == trama_theme_get()->muted.r &&
                text.textColor.g == trama_theme_get()->muted.g &&
                text.textColor.b == trama_theme_get()->muted.b;
        }
    }
    assert(saw_light_text_on_dark_button);
    assert(saw_explicit_button_text_color);
    TramaScrollbarInfo scrollbars[4];
    assert(trama_ui_get_scrollbar_info(scrollbars, 4) == 2);
    Clay_ElementData button = Clay_GetElementData(button_id);
    assert(button.found);
    interaction_events.mouse_position = (Clay_Vector2) {
        button.boundingBox.x + button.boundingBox.width / 2.0f,
        button.boundingBox.y + button.boundingBox.height / 2.0f
    };
    (void)render_test_frame(&page, &interaction_events, error, sizeof(error));
    interaction_commands = render_test_frame(&page, &interaction_events, error, sizeof(error));
    bool saw_hover_color = false;
    for (int32_t i = 0; i < interaction_commands.length; i++) {
        const Clay_RenderCommand *command = Clay_RenderCommandArray_Get(&interaction_commands, i);
        if (command->commandType == CLAY_RENDER_COMMAND_TYPE_RECTANGLE &&
            command->renderData.rectangle.backgroundColor.r == trama_theme_get()->button_hover.r &&
            command->renderData.rectangle.backgroundColor.g == trama_theme_get()->button_hover.g &&
            command->renderData.rectangle.backgroundColor.b == trama_theme_get()->button_hover.b) {
            saw_hover_color = true;
        }
    }
    assert(saw_hover_color);
    interaction_events.mouse_down = true;
    interaction_commands = render_test_frame(&page, &interaction_events, error, sizeof(error));
    bool saw_pressed_color = false;
    for (int32_t i = 0; i < interaction_commands.length; i++) {
        const Clay_RenderCommand *command = Clay_RenderCommandArray_Get(&interaction_commands, i);
        if (command->commandType == CLAY_RENDER_COMMAND_TYPE_RECTANGLE &&
            command->renderData.rectangle.backgroundColor.r == trama_theme_get()->button_pressed.r &&
            command->renderData.rectangle.backgroundColor.g == trama_theme_get()->button_pressed.g &&
            command->renderData.rectangle.backgroundColor.b == trama_theme_get()->button_pressed.b) {
            saw_pressed_color = true;
        }
    }
    assert(saw_pressed_color);

    Clay_ElementId input_id = Clay_GetElementId(CLAY_STRING("editor"));
    Clay_ElementData input = Clay_GetElementData(input_id);
    assert(input.found);
    interaction_events.mouse_down = false;
    interaction_events.mouse_position = (Clay_Vector2) {
        input.boundingBox.x + input.boundingBox.width / 2.0f,
        input.boundingBox.y + input.boundingBox.height / 2.0f
    };
    (void)render_test_frame(&page, &interaction_events, error, sizeof(error));
    interaction_events.mouse_clicked = true;
    (void)render_test_frame(&page, &interaction_events, error, sizeof(error));
    interaction_events.mouse_clicked = false;
    interaction_events.move_left = true;
    interaction_events.text_input[0] = 'X';
    interaction_events.text_input[1] = '\0';
    (void)render_test_frame(&page, &interaction_events, error, sizeof(error));
    assert(strcmp(trama_context_get(&page.context, "value"), "abXc") == 0);

    memset(&interaction_events, 0, sizeof(interaction_events));
    interaction_events.move_left = true;
    interaction_events.shift_down = true;
    (void)render_test_frame(&page, &interaction_events, error, sizeof(error));
    char copied_input[16];
    assert(trama_ui_copy_selection(trama_page_scope(&page), copied_input, sizeof(copied_input)));
    assert(strcmp(copied_input, "X") == 0);
    memset(&interaction_events, 0, sizeof(interaction_events));
    interaction_events.backspace = true;
    (void)render_test_frame(&page, &interaction_events, error, sizeof(error));
    assert(strcmp(trama_context_get(&page.context, "value"), "abc") == 0);

    memset(&interaction_events, 0, sizeof(interaction_events));
    memcpy(interaction_events.text_input, "XX", sizeof("XX"));
    (void)render_test_frame(&page, &interaction_events, error, sizeof(error));
    assert(strcmp(trama_context_get(&page.context, "value"), "abXXc") == 0);
    memset(&interaction_events, 0, sizeof(interaction_events));
    interaction_events.backspace = true;
    (void)render_test_frame(&page, &interaction_events, error, sizeof(error));
    (void)render_test_frame(&page, &interaction_events, error, sizeof(error));
    assert(strcmp(trama_context_get(&page.context, "value"), "abc") == 0);

    assert(trama_context_set(&page.context, "value", "a\xC3\xA9" "bc", error, sizeof(error)));
    memset(&interaction_events, 0, sizeof(interaction_events));
    interaction_events.move_home = true;
    (void)render_test_frame(&page, &interaction_events, error, sizeof(error));
    memset(&interaction_events, 0, sizeof(interaction_events));
    interaction_events.move_right = true;
    (void)render_test_frame(&page, &interaction_events, error, sizeof(error));
    (void)render_test_frame(&page, &interaction_events, error, sizeof(error));
    memset(&interaction_events, 0, sizeof(interaction_events));
    interaction_events.text_input[0] = 'X';
    interaction_events.text_input[1] = '\0';
    (void)render_test_frame(&page, &interaction_events, error, sizeof(error));
    assert(strcmp(trama_context_get(&page.context, "value"), "a\xC3\xA9" "Xbc") == 0);
    memset(&interaction_events, 0, sizeof(interaction_events));
    interaction_events.move_left = true;
    (void)render_test_frame(&page, &interaction_events, error, sizeof(error));
    memset(&interaction_events, 0, sizeof(interaction_events));
    interaction_events.delete_forward = true;
    (void)render_test_frame(&page, &interaction_events, error, sizeof(error));
    assert(strcmp(trama_context_get(&page.context, "value"), "a\xC3\xA9" "bc") == 0);

    trama_ui_destroy();

    char responsive_page_path[TRAMA_PAGE_PATH_LENGTH];
    snprintf(
        responsive_page_path,
        sizeof(responsive_page_path),
        "%s/responsive_test.trama",
        TRAMA_TEST_DIR
    );
    assert(trama_page_load(&page, responsive_page_path, error, sizeof(error)));
    assert(trama_ui_initialize(640, 480, measure_test_text, NULL));
    TramaEventState responsive_events = { 0 };
    Clay_ElementId first_id = Clay_GetElementId(CLAY_STRING("first"));
    Clay_ElementId second_id = Clay_GetElementId(CLAY_STRING("second"));

    Clay_RenderCommandArray responsive_commands = render_test_frame_at_size(
        &page,
        &responsive_events,
        600,
        480,
        error,
        sizeof(error)
    );
    Clay_ElementData first = Clay_GetElementData(first_id);
    Clay_ElementData second = Clay_GetElementData(second_id);
    assert(first.found && second.found);
    assert(first.boundingBox.x == second.boundingBox.x);
    assert(second.boundingBox.y - first.boundingBox.y - first.boundingBox.height == 8.0f);
    Clay_ElementId grid_first_id = Clay_GetElementId(CLAY_STRING("grid-first"));
    Clay_ElementId grid_second_id = Clay_GetElementId(CLAY_STRING("grid-second"));
    Clay_ElementData grid_first = Clay_GetElementData(grid_first_id);
    Clay_ElementData grid_second = Clay_GetElementData(grid_second_id);
    assert(grid_first.found && grid_second.found);
    assert(grid_first.boundingBox.x == grid_second.boundingBox.x);
    assert(grid_second.boundingBox.y > grid_first.boundingBox.y);
    bool saw_mobile_text_size = false;
    for (int32_t i = 0; i < responsive_commands.length; i++) {
        const Clay_RenderCommand *command = Clay_RenderCommandArray_Get(&responsive_commands, i);
        if (text_command_has_content(command, "Adaptive text")) {
            saw_mobile_text_size = command->renderData.text.fontSize == 12;
        }
    }
    assert(saw_mobile_text_size);

    responsive_commands = render_test_frame_at_size(
        &page,
        &responsive_events,
        640,
        480,
        error,
        sizeof(error)
    );
    first = Clay_GetElementData(first_id);
    second = Clay_GetElementData(second_id);
    assert(second.boundingBox.y - first.boundingBox.y - first.boundingBox.height == 20.0f);

    responsive_commands = render_test_frame_at_size(
        &page,
        &responsive_events,
        800,
        480,
        error,
        sizeof(error)
    );
    first = Clay_GetElementData(first_id);
    second = Clay_GetElementData(second_id);
    assert(second.boundingBox.x - first.boundingBox.x - first.boundingBox.width == 16.0f);
    assert(first.boundingBox.y == second.boundingBox.y);
    grid_first = Clay_GetElementData(grid_first_id);
    grid_second = Clay_GetElementData(grid_second_id);
    assert(grid_second.boundingBox.x > grid_first.boundingBox.x);
    assert(grid_first.boundingBox.y == grid_second.boundingBox.y);
    bool saw_desktop_text_size = false;
    for (int32_t i = 0; i < responsive_commands.length; i++) {
        const Clay_RenderCommand *command = Clay_RenderCommandArray_Get(&responsive_commands, i);
        if (text_command_has_content(command, "Adaptive text")) {
            saw_desktop_text_size = command->renderData.text.fontSize == 20;
        }
    }
    assert(saw_desktop_text_size);

    trama_ui_destroy();

    char embed_page_path[TRAMA_PAGE_PATH_LENGTH];
    snprintf(
        embed_page_path,
        sizeof(embed_page_path),
        "%s/embed_host.trama",
        TRAMA_TEST_DIR
    );
    assert(trama_page_load(&page, embed_page_path, error, sizeof(error)));
    assert(trama_context_get(&page.context, "name") == NULL);
    MarkupNode *outlet_node = page.document.root->children;
    while (outlet_node && strcmp(outlet_node->name, "outlet") != 0) {
        outlet_node = outlet_node->next;
    }
    assert(outlet_node != NULL);
    TramaPageView *settings_view = outlet_node->render_data;
    assert(settings_view != NULL && settings_view->active_page != NULL);
    assert(strcmp(
        trama_context_get(&settings_view->active_page->context, "name"),
        "General"
    ) == 0);
    assert(trama_ui_initialize(640, 480, measure_test_text, NULL));
    TramaEventState embedded_events = { 0 };
    Clay_RenderCommandArray embedded_commands = render_test_frame(
        &page,
        &embedded_events,
        error,
        sizeof(error)
    );
    bool saw_general_panel = false;
    for (int32_t i = 0; i < embedded_commands.length; i++) {
        saw_general_panel |= text_command_has_content(
            Clay_RenderCommandArray_Get(&embedded_commands, i),
            "General panel"
        );
    }
    assert(saw_general_panel);

    click_page_element(
        &page,
        &embedded_events,
        Clay_GetElementId(CLAY_STRING("appearance-menu")),
        error,
        sizeof(error)
    );
    bool embedded_view_changed = false;
    assert(trama_page_process_view_requests(
        &page,
        &embedded_view_changed,
        error,
        sizeof(error)
    ));
    assert(embedded_view_changed);
    trama_ui_reset_page_state();
    embedded_commands = render_test_frame(
        &page,
        &embedded_events,
        error,
        sizeof(error)
    );
    bool saw_appearance_panel = false;
    for (int32_t i = 0; i < embedded_commands.length; i++) {
        saw_appearance_panel |= text_command_has_content(
            Clay_RenderCommandArray_Get(&embedded_commands, i),
            "Appearance panel"
        );
    }
    assert(saw_appearance_panel);
    assert(strcmp(
        trama_context_get(&settings_view->active_page->context, "name"),
        "Appearance"
    ) == 0);
    assert(trama_context_set(
        &settings_view->active_page->context,
        "name",
        "Appearance saved",
        error,
        sizeof(error)
    ));

    click_page_element(
        &page,
        &embedded_events,
        Clay_GetElementId(CLAY_STRING("general-menu")),
        error,
        sizeof(error)
    );
    assert(trama_page_process_view_requests(
        &page,
        &embedded_view_changed,
        error,
        sizeof(error)
    ));
    assert(embedded_view_changed);
    assert(strcmp(
        trama_context_get(&settings_view->active_page->context, "name"),
        "General"
    ) == 0);
    click_page_element(
        &page,
        &embedded_events,
        Clay_GetElementId(CLAY_STRING("appearance-menu")),
        error,
        sizeof(error)
    );
    assert(trama_page_process_view_requests(
        &page,
        &embedded_view_changed,
        error,
        sizeof(error)
    ));
    assert(embedded_view_changed);
    assert(strcmp(
        trama_context_get(&settings_view->active_page->context, "name"),
        "Appearance saved"
    ) == 0);

    click_page_element(
        &page,
        &embedded_events,
        Clay_GetElementId(CLAY_STRING("back-home")),
        error,
        sizeof(error)
    );
    char requested_path[TRAMA_PAGE_PATH_LENGTH];
    bool render_requested = false;
    assert(trama_page_take_render_request(
        &page,
        requested_path,
        sizeof(requested_path),
        &render_requested,
        error,
        sizeof(error)
    ));
    assert(render_requested);
    assert(trama_page_load(&page, requested_path, error, sizeof(error)));
    trama_ui_reset_page_state();
    TramaEventState return_events = {
        .mouse_position = { 20.0f, 80.0f }
    };
    Clay_SetPointerState(return_events.mouse_position, false);
    trama_ui_update_scroll_containers(true, (Clay_Vector2){ 0.0f, 0.0f }, 1.0f / 60.0f);
    (void)render_test_frame(&page, &return_events, error, sizeof(error));
    Clay_ElementId playground_id = Clay_GetElementId(CLAY_STRING("playground"));
    Clay_ElementData playground = Clay_GetElementData(playground_id);
    assert(playground.found);
    return_events.mouse_position = (Clay_Vector2) {
        playground.boundingBox.x + 4.0f,
        playground.boundingBox.y + 4.0f
    };
    Clay_SetPointerState(return_events.mouse_position, false);
    trama_ui_update_scroll_containers(
        true,
        (Clay_Vector2){ 0.0f, -1.0f },
        1.0f / 60.0f
    );
    Clay_ScrollContainerData playground_scroll =
        Clay_GetScrollContainerData(playground_id);
    assert(playground_scroll.found && playground_scroll.scrollPosition != NULL);
    assert(playground_scroll.scrollPosition->y < 0.0f);
    TramaScrollbarInfo returned_scrollbars[4];
    size_t returned_scrollbar_count = trama_ui_get_scrollbar_info(
        returned_scrollbars,
        sizeof(returned_scrollbars) / sizeof(returned_scrollbars[0])
    );
    const TramaScrollbarInfo *playground_bar = NULL;
    for (size_t i = 0; i < returned_scrollbar_count; i++) {
        if (returned_scrollbars[i].id.id == playground_id.id) {
            playground_bar = &returned_scrollbars[i];
            break;
        }
    }
    assert(playground_bar != NULL && playground_bar->thumb.height > 0.0f);
    float scroll_before_thumb_drag = playground_scroll.scrollPosition->y;
    TramaEventState scrollbar_events = {
        .mouse_position = {
            playground_bar->thumb.x + playground_bar->thumb.width / 2.0f,
            playground_bar->thumb.y + playground_bar->thumb.height / 2.0f
        },
        .mouse_clicked = true,
        .mouse_down = true
    };
    assert(trama_ui_handle_scrollbar_input(&scrollbar_events));
    scrollbar_events.mouse_clicked = false;
    scrollbar_events.mouse_position.y =
        playground_bar->track.y + playground_bar->track.height -
        playground_bar->thumb.height / 2.0f;
    assert(trama_ui_handle_scrollbar_input(&scrollbar_events));
    assert(playground_scroll.scrollPosition->y < scroll_before_thumb_drag);
    scrollbar_events.mouse_down = false;
    scrollbar_events.mouse_released = true;
    assert(trama_ui_handle_scrollbar_input(&scrollbar_events));

    TramaEventState settings_navigation_events = { 0 };
    click_page_element(
        &page,
        &settings_navigation_events,
        Clay_GetElementId(CLAY_STRING("settings-link")),
        error,
        sizeof(error)
    );
    render_requested = false;
    assert(trama_page_take_render_request(
        &page,
        requested_path,
        sizeof(requested_path),
        &render_requested,
        error,
        sizeof(error)
    ));
    assert(render_requested);
    assert(trama_page_load(&page, requested_path, error, sizeof(error)));
    trama_ui_reset_page_state();
    assert(trama_ui_get_scrollbar_info(returned_scrollbars, 4) == 0);
    Clay_SetPointerState(settings_navigation_events.mouse_position, false);
    trama_ui_update_scroll_containers(
        true,
        (Clay_Vector2){ 0.0f, 0.0f },
        1.0f / 60.0f
    );
    (void)render_test_frame(
        &page,
        &settings_navigation_events,
        error,
        sizeof(error)
    );
    assert(trama_ui_get_scrollbar_info(returned_scrollbars, 4) == 0);
    click_page_element(
        &page,
        &settings_navigation_events,
        Clay_GetElementId(CLAY_STRING("back-home")),
        error,
        sizeof(error)
    );
    render_requested = false;
    assert(trama_page_take_render_request(
        &page,
        requested_path,
        sizeof(requested_path),
        &render_requested,
        error,
        sizeof(error)
    ));
    assert(render_requested);
    assert(trama_page_load(&page, requested_path, error, sizeof(error)));
    trama_ui_reset_page_state();
    Clay_SetPointerState(settings_navigation_events.mouse_position, false);
    trama_ui_update_scroll_containers(
        true,
        (Clay_Vector2){ 0.0f, 0.0f },
        1.0f / 60.0f
    );
    (void)render_test_frame(
        &page,
        &settings_navigation_events,
        error,
        sizeof(error)
    );
    assert(trama_ui_get_scrollbar_info(returned_scrollbars, 4) == 2);
    playground = Clay_GetElementData(playground_id);
    assert(playground.found);
    settings_navigation_events.mouse_position = (Clay_Vector2) {
        playground.boundingBox.x + 4.0f,
        playground.boundingBox.y + 4.0f
    };
    Clay_SetPointerState(settings_navigation_events.mouse_position, false);
    playground_scroll = Clay_GetScrollContainerData(playground_id);
    assert(playground_scroll.found && playground_scroll.scrollPosition != NULL);

    // El clic en "Volver al inicio" sigue pulsado al cargar la pagina:
    // moverlo no debe arrastrar ni lanzar el scroll de la pagina principal.
    float scroll_before_held_pointer = playground_scroll.scrollPosition->y;
    trama_ui_reset_page_state();
    for (int frame = 0; frame < 12; frame++) {
        TramaEventState held_events = {
            .mouse_down = frame < 10,
            .mouse_released = frame == 10,
            .mouse_position = {
                playground.boundingBox.x + 20.0f,
                playground.boundingBox.y + 200.0f - (float)frame * 15.0f
            }
        };
        trama_ui_filter_pointer_after_navigation(&held_events);
        assert(!held_events.mouse_down && !held_events.mouse_released);
        Clay_SetPointerState(held_events.mouse_position, held_events.mouse_down);
        trama_ui_update_scroll_containers(
            true,
            (Clay_Vector2){ 0.0f, 0.0f },
            1.0f / 60.0f
        );
        (void)render_test_frame(&page, &held_events, error, sizeof(error));
        playground_scroll = Clay_GetScrollContainerData(playground_id);
        assert(playground_scroll.scrollPosition->y == scroll_before_held_pointer);
    }
    TramaEventState new_press = { .mouse_clicked = true, .mouse_down = true };
    trama_ui_filter_pointer_after_navigation(&new_press);
    assert(new_press.mouse_clicked && new_press.mouse_down);

    float scroll_before_settings_return =
        playground_scroll.scrollPosition->y;
    float return_scroll_delta = scroll_before_settings_return < -1.0f
        ? 1.0f
        : -1.0f;
    Clay_SetPointerState(settings_navigation_events.mouse_position, false);
    trama_ui_update_scroll_containers(
        true,
        (Clay_Vector2){ 0.0f, return_scroll_delta },
        1.0f / 60.0f
    );
    assert(
        playground_scroll.scrollPosition->y != scroll_before_settings_return
    );

    char nested_scroll_path[TRAMA_PAGE_PATH_LENGTH];
    snprintf(
        nested_scroll_path,
        sizeof(nested_scroll_path),
        "%s/nested_scroll.trama",
        TRAMA_TEST_DIR
    );
    assert(trama_page_load(
        &page,
        nested_scroll_path,
        error,
        sizeof(error)
    ));
    trama_ui_reset_page_state();
    TramaEventState nested_scroll_events = { 0 };
    Clay_SetPointerState(nested_scroll_events.mouse_position, false);
    trama_ui_update_scroll_containers(
        true,
        (Clay_Vector2){ 0.0f, 0.0f },
        1.0f / 60.0f
    );
    (void)render_test_frame(
        &page,
        &nested_scroll_events,
        error,
        sizeof(error)
    );
    Clay_ElementId outer_scroll_id =
        Clay_GetElementId(CLAY_STRING("outer-scroll"));
    Clay_ElementId inner_scroll_id =
        Clay_GetElementId(CLAY_STRING("inner-scroll"));
    Clay_ScrollContainerData outer_scroll =
        Clay_GetScrollContainerData(outer_scroll_id);
    Clay_ScrollContainerData inner_scroll =
        Clay_GetScrollContainerData(inner_scroll_id);
    assert(outer_scroll.found && inner_scroll.found);
    assert(outer_scroll.contentDimensions.height >
        outer_scroll.scrollContainerDimensions.height);
    assert(inner_scroll.contentDimensions.height >
        inner_scroll.scrollContainerDimensions.height);
    outer_scroll.scrollPosition->y = -5.0f;
    float inner_max_scroll = inner_scroll.contentDimensions.height -
        inner_scroll.scrollContainerDimensions.height;
    inner_scroll.scrollPosition->y = -inner_max_scroll;
    (void)render_test_frame(
        &page,
        &nested_scroll_events,
        error,
        sizeof(error)
    );
    Clay_ElementData inner_scroll_bounds = Clay_GetElementData(inner_scroll_id);
    assert(inner_scroll_bounds.found);
    nested_scroll_events.mouse_position = (Clay_Vector2) {
        inner_scroll_bounds.boundingBox.x + 5.0f,
        inner_scroll_bounds.boundingBox.y + 5.0f
    };
    Clay_SetPointerState(nested_scroll_events.mouse_position, false);
    float outer_before_chain = outer_scroll.scrollPosition->y;
    float inner_before_chain = inner_scroll.scrollPosition->y;
    Clay_ElementIdArray pointer_ids = Clay_GetPointerOverIds();
    bool pointer_over_outer = false;
    bool pointer_over_inner = false;
    for (int32_t i = 0; i < pointer_ids.length; i++) {
        pointer_over_outer |= pointer_ids.internalArray[i].id == outer_scroll_id.id;
        pointer_over_inner |= pointer_ids.internalArray[i].id == inner_scroll_id.id;
    }
    assert(pointer_over_outer && pointer_over_inner);
    trama_ui_update_scroll_containers(
        true,
        (Clay_Vector2){ 0.0f, -1.0f },
        1.0f / 60.0f
    );
    Clay_ScrollContainerData outer_after_chain =
        Clay_GetScrollContainerData(outer_scroll_id);
    Clay_ScrollContainerData inner_after_chain =
        Clay_GetScrollContainerData(inner_scroll_id);
    assert(outer_after_chain.scrollPosition->y < outer_before_chain);
    assert(inner_after_chain.scrollPosition->y == inner_before_chain);
    trama_ui_destroy();
    trama_page_destroy(&page);
    return 0;
}
