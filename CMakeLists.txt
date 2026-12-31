# Trama: interfaces declarativas. Sola (cmake --preset debug-asan) compila sus
# bibliotecas, el programa `trama` y sus pruebas, sin nada de Kintsugi. Si
# encuentra el SDK de Kintsugi (Kintsugi_DIR), compila además el plugin `trama`
# de la VM (bindings/kintsugi) y prueba los scripts .pz (tests/scripts).
cmake_minimum_required(VERSION 3.14)

if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    project(Trama C CXX)
    enable_testing()
    include(cmake/Flags.cmake)
    option(TRAMA_FUZZ "Compilar los fuzzers de tests/fuzz (clang)" OFF)
    if(TRAMA_FUZZ)
        add_compile_options(-fsanitize=fuzzer-no-link,address,undefined -fno-sanitize-recover=undefined
                            -fno-omit-frame-pointer -O1)
        add_link_options(-fsanitize=address,undefined)
    endif()
endif()

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
# Las bibliotecas también se enlazan dentro del plugin `trama` (.so).
set(CMAKE_POSITION_INDEPENDENT_CODE ON)

# ThorVG dibuja formas, texto e imágenes (del sistema o descargado y
# compilado aquí: cmake/ThorVG.cmake).
include(${CMAKE_CURRENT_SOURCE_DIR}/cmake/ThorVG.cmake)
if(TARGET trama_thorvg AND KINTSUGI_SANITIZER STREQUAL "address")
    # UBSan no aplica a ThorVG (código de terceros compilado sin RTTI).
    target_compile_options(trama_thorvg PRIVATE -fno-sanitize=undefined)
endif()

find_package(Threads REQUIRED)

# FFmpeg (opcional) reproduce <video>.
option(TRAMA_WITH_VIDEO "Reproducir <video> con FFmpeg" ON)
set(TRAMA_HAVE_VIDEO OFF)
if(TRAMA_WITH_VIDEO)
    find_package(PkgConfig QUIET)
    if(PKG_CONFIG_FOUND)
        pkg_check_modules(TRAMA_FFMPEG QUIET IMPORTED_TARGET
            libavformat libavcodec libswscale libswresample libavutil)
    endif()
    if(TRAMA_FFMPEG_FOUND)
        set(TRAMA_HAVE_VIDEO ON)
        message(STATUS "Trama: <video> con FFmpeg ${TRAMA_FFMPEG_libavformat_VERSION}")
    else()
        message(WARNING "Trama: falta FFmpeg (libavformat, libavcodec, libswscale, libswresample): <video> no funcionará.")
    endif()
endif()

# Para el plugin (bindings/kintsugi): anuncia "video" en sus capacidades.
if(NOT CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    set(TRAMA_HAVE_VIDEO ${TRAMA_HAVE_VIDEO} PARENT_SCOPE)
endif()

set(TRAMA_SOURCE_DIR ${CMAKE_CURRENT_SOURCE_DIR})
set(TRAMA_INCLUDE_DIRS
    ${CMAKE_CURRENT_SOURCE_DIR}/include
    ${CMAKE_CURRENT_SOURCE_DIR}/libs/clay
)

# Advertencias solo para el código propio (no para Clay ni el parser generado).
function(trama_target_warnings target)
    if(CMAKE_C_COMPILER_ID MATCHES "GNU|Clang")
        target_compile_options(${target} PRIVATE -Wall -Wextra)
    endif()
endfunction()

# El parser lo genera Lemon a partir de parser/markup_parser.y.
set_source_files_properties(src/markup_parser.c PROPERTIES COMPILE_OPTIONS "-w")

# trama_core: lenguaje de marcado (lexer, parser, validación), acciones,
# bytecode de layout y tema.
add_library(trama_core STATIC
    src/animation.c
    src/ansi.c
    src/markup.c
    src/markup_components.c
    src/markup_builder.c
    src/markup_utilities.c
    src/markup_parser.c
    src/actions.c
    src/input_type.c
    src/layout_bytecode.c
    src/theme.c
)
target_include_directories(trama_core PUBLIC ${TRAMA_INCLUDE_DIRS})
target_link_libraries(trama_core PUBLIC m)
trama_target_warnings(trama_core)

# trama_ui: páginas, imágenes y videos, y construcción del layout con Clay.
add_library(trama_ui STATIC
    src/page.c
    src/ui.c
    src/ui_colored.c
    src/ui_drag.c
    src/ui_element.c
    src/ui_events.c
    src/ui_field.c
    src/ui_frame.c
    src/ui_input.c
    src/ui_layer.c
    src/ui_motion.c
    src/ui_scroll.c
    src/ui_select.c
    src/ui_text.c
    src/ui_text_selection.c
    src/ui_style.c
    src/ui_wrap.c
    src/clay_impl.c
    src/media.c
    src/video.c
)
target_include_directories(trama_ui PUBLIC ${TRAMA_INCLUDE_DIRS})
target_link_libraries(trama_ui PUBLIC trama_core thorvg::thorvg)
if(TRAMA_HAVE_VIDEO)
    target_compile_definitions(trama_ui PRIVATE TRAMA_HAVE_VIDEO=1)
    target_link_libraries(trama_ui PUBLIC PkgConfig::TRAMA_FFMPEG Threads::Threads)
endif()
trama_target_warnings(trama_ui)

# Pruebas de las bibliotecas (sin la VM). Las de Trama dentro de Kintsugi
# (scripts, cliente) están en tests/ de Kintsugi. -UNDEBUG mantiene los
# assert() activos también en Release.
function(trama_add_test name source library)
    add_executable(${name} ${source})
    target_link_libraries(${name} PRIVATE ${library})
    target_compile_definitions(${name} PRIVATE
        TRAMA_DIR="${TRAMA_SOURCE_DIR}"
        TRAMA_TEST_DIR="${TRAMA_SOURCE_DIR}/tests"
        TRAMA_EXAMPLES_DIR="${TRAMA_SOURCE_DIR}/examples")
    target_compile_options(${name} PRIVATE -UNDEBUG)
    trama_target_warnings(${name})
    add_test(NAME ${name} COMMAND ${name})
    set_tests_properties(${name} PROPERTIES ENVIRONMENT "SDL_VIDEODRIVER=dummy;SDL_AUDIODRIVER=dummy")
endfunction()

trama_add_test(TramaThemeTests tests/theme_test.c trama_core)
trama_add_test(TramaActionsTests tests/actions_test.c trama_core)
trama_add_test(TramaMarkupTests tests/markup_test.c trama_core)
# Los tipos de <input>: qué se escribe en cada uno y cuándo vale.
trama_add_test(TramaInputTypeTests tests/input_type_test.c trama_core)
trama_add_test(TramaPageTests tests/page_test.c trama_ui)
trama_add_test(TramaMediaTests tests/media_test.c trama_ui)
trama_add_test(TramaAnimationTests tests/animation_test.c trama_ui)
trama_add_test(TramaTextareaTests tests/textarea_test.c trama_ui)
# wrap: las líneas que parte un <textarea>.
trama_add_test(TramaWrapTests tests/wrap_test.c trama_ui)
# min-w-0, min-h-0, y lo que miden un <scroll> y un campo.
trama_add_test(TramaShrinkTests tests/shrink_test.c trama_ui)
# trama.scroll y stick="bottom".
trama_add_test(TramaScrollToTests tests/scroll_to_test.c trama_ui)
trama_add_test(TramaAnsiTests tests/ansi_test.c trama_ui)
trama_add_test(TramaStyleTests tests/style_test.c trama_ui)
# Capas, arrastrar y movimiento del layout (layers_test.trama).
trama_add_test(TramaLayersTests tests/layers_test.c trama_ui)
# <selection> y seleccionar texto con el ratón.
trama_add_test(TramaSelectionTests tests/selection_test.c trama_ui)
target_compile_definitions(TramaMediaTests PRIVATE TRAMA_HAVE_VIDEO=$<BOOL:${TRAMA_HAVE_VIDEO}>)

# trama_app: ventana SDL2 + renderizado con ThorVG.
find_package(SDL2 QUIET)
if(NOT SDL2_FOUND)
    message(WARNING "Trama necesita SDL2 para abrir ventanas: solo se compila el núcleo.")
    return()
endif()

add_library(trama_app STATIC
    src/app.c
    src/audio_sdl.c
    src/backend_sdl.c
    src/hyprland.c
    src/renderer_thorvg.c
    src/box_glyphs.c
    src/glyph_layer.c
    src/font_fallback.c
    src/gl_layer.c
    src/frame_stats.c
    src/png_writer.c
)
target_include_directories(trama_app PUBLIC ${SDL2_INCLUDE_DIRS})
target_link_libraries(trama_app PUBLIC trama_ui ${SDL2_LIBRARIES} ${CMAKE_DL_LIBS} pthread)
trama_target_warnings(trama_app)

# trama_document: abrir un documento .trama y la orden theme. Lo usan el
# programa `trama` y el plugin de Kintsugi (bindings/kintsugi).
add_library(trama_document STATIC src/document_run.c src/theme_command.c)
target_link_libraries(trama_document PUBLIC trama_app)
trama_target_warnings(trama_document)

# El programa `trama` (sin Kintsugi). El objetivo se llama trama_cli porque
# `trama` es el del plugin.
set(TRAMA_VERSION "1.0.0" CACHE STRING "Versión de Trama (la del programa y la que anuncia el plugin)")
add_executable(trama_cli src/cli.c)
set_target_properties(trama_cli PROPERTIES OUTPUT_NAME trama)
target_link_libraries(trama_cli PRIVATE trama_document m)
target_compile_definitions(trama_cli PRIVATE TRAMA_VERSION="${TRAMA_VERSION}")
trama_target_warnings(trama_cli)

add_test(NAME TramaCli COMMAND bash ${TRAMA_SOURCE_DIR}/tests/cli.sh $<TARGET_FILE:trama_cli> ${TRAMA_SOURCE_DIR})

trama_add_test(TramaRenderTests tests/render_test.c trama_app)
trama_add_test(TramaFontTests tests/font_test.c trama_app)
# Texto en celdas: anchos, cajas y bloques, y las letras ya dibujadas.
trama_add_test(TramaGridTextTests tests/grid_text_test.c trama_app)
# Foco con el tabulador (anillo, desplazamiento) y barras debajo de un modal.
trama_add_test(TramaFocusTests tests/focus_test.c trama_app)
trama_add_test(TramaFrameStatsTests tests/frame_stats_test.c trama_app)
# Widgets en Hyprland contra un Hyprland falso (socket).
trama_add_test(TramaHyprlandTests tests/hyprland_test.c trama_app)
# app.c con un backend falso: el bucle no depende de SDL (backend.h).
trama_add_test(TramaAppBackendTests tests/app_backend_test.c trama_app)
# El puntero propio de KMS/DRM: incluye src/backend_sdl.c (sus funciones son
# static), así que no se enlaza con trama_app.
trama_add_test(TramaPointerTests tests/pointer_test.c trama_ui)
target_include_directories(TramaPointerTests PRIVATE ${SDL2_INCLUDE_DIRS})
target_link_libraries(TramaPointerTests PRIVATE ${SDL2_LIBRARIES} ${CMAKE_DL_LIBS} pthread)

# --- Kintsugi (opcional): el plugin `trama` y las pruebas con scripts --------
option(TRAMA_WITH_KINTSUGI "Compilar el plugin de Kintsugi si está su SDK" ON)
if(TRAMA_WITH_KINTSUGI)
    find_package(Kintsugi CONFIG QUIET)
    if(NOT Kintsugi_FOUND)
        message(STATUS "Kintsugi no está (Kintsugi_DIR=${Kintsugi_DIR}): Trama se compila sin su plugin. ${Kintsugi_NOT_FOUND_MESSAGE}")
    elseif(NOT "${Kintsugi_SANITIZER}" STREQUAL "${KINTSUGI_SANITIZER}")
        message(WARNING "El Kintsugi de ${Kintsugi_DIR} lleva el sanitizer '${Kintsugi_SANITIZER}' y Trama '${KINTSUGI_SANITIZER}': sin el plugin")
    else()
        message(STATUS "Plugin de Kintsugi con ${Kintsugi_DIR}")
        add_subdirectory(bindings/kintsugi)
        add_subdirectory(tests/scripts)
    endif()
endif()
# Con Kintsugi, todo se pide a kintsugictl (`kintsugictl x.trama`, `kintsugictl theme`): el
# programa `trama` solo se instala sin él.
if(NOT TARGET trama)
    install(TARGETS trama_cli RUNTIME DESTINATION bin)
endif()

# --- Fuzzing (preset fuzz): tests/fuzz ---------------------------------------
if(TRAMA_FUZZ)
    add_subdirectory(tests/fuzz)
endif()
