# Trama: interfaces declarativas de Kintsugi. Se compila solo como parte de
# Kintsugi (CMakeLists.txt raíz); se usa desde los scripts .pt (plugin `trama`),
# abriendo un documento .trama con kintsugiCli (bindings/kintsugi) o en el
# navegador con el servidor TramaWeb (web/).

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
    src/markup.c
    src/markup_builder.c
    src/markup_utilities.c
    src/markup_parser.c
    src/actions.c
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
    src/ui_style.c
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
# (scripts, cliente) están en tests/ de la raíz. -UNDEBUG mantiene los
# assert() activos también en Release.
function(trama_add_test name source library)
    add_executable(${name} ${source})
    target_link_libraries(${name} PRIVATE ${library})
    target_compile_definitions(${name} PRIVATE
        TRAMA_DIR="${TRAMA_SOURCE_DIR}"
        TRAMA_TEST_DIR="${TRAMA_SOURCE_DIR}/tests"
        TRAMA_EXAMPLES_DIR="${CMAKE_SOURCE_DIR}/ejemplos/trama")
    target_compile_options(${name} PRIVATE -UNDEBUG)
    trama_target_warnings(${name})
    add_test(NAME ${name} COMMAND ${name})
    set_tests_properties(${name} PROPERTIES ENVIRONMENT "SDL_VIDEODRIVER=dummy;SDL_AUDIODRIVER=dummy")
endfunction()

trama_add_test(TramaThemeTests tests/theme_test.c trama_core)
trama_add_test(TramaActionsTests tests/actions_test.c trama_core)
trama_add_test(TramaMarkupTests tests/markup_test.c trama_core)
trama_add_test(TramaPageTests tests/page_test.c trama_ui)
trama_add_test(TramaMediaTests tests/media_test.c trama_ui)
target_compile_definitions(TramaMediaTests PRIVATE TRAMA_HAVE_VIDEO=$<BOOL:${TRAMA_HAVE_VIDEO}>)

# TramaWeb: los mismos documentos .trama servidos al navegador (no necesita
# SDL ni la VM). Ver web/README.md.
add_subdirectory(web)

# trama_app: ventana SDL2 + renderizado con ThorVG.
find_package(SDL2 QUIET)
if(NOT SDL2_FOUND)
    message(WARNING "Trama necesita SDL2 para abrir ventanas: solo se compila TramaWeb.")
    return()
endif()

add_library(trama_app STATIC
    src/app.c
    src/renderer_thorvg.c
    src/png_writer.c
)
target_include_directories(trama_app PUBLIC ${SDL2_INCLUDE_DIRS})
target_link_libraries(trama_app PUBLIC trama_ui ${SDL2_LIBRARIES} ${CMAKE_DL_LIBS} pthread)
trama_target_warnings(trama_app)

trama_add_test(TramaRenderTests tests/render_test.c trama_app)
# El puntero propio de KMS/DRM: incluye src/app.c (sus funciones son static),
# así que se enlaza con lo demás de trama_app, no con trama_app.
trama_add_test(TramaPointerTests tests/pointer_test.c trama_ui)
target_sources(TramaPointerTests PRIVATE src/renderer_thorvg.c src/png_writer.c)
target_include_directories(TramaPointerTests PRIVATE ${SDL2_INCLUDE_DIRS})
target_link_libraries(TramaPointerTests PRIVATE ${SDL2_LIBRARIES} ${CMAKE_DL_LIBS} pthread)
