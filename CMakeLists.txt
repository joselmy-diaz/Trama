# Trama: interfaces declarativas de Kintsugi. Se compila solo como parte de
# Kintsugi (CMakeLists.txt raíz); se usa desde los scripts .pt (plugin `trama`)
# o abriendo un documento .trama con kintsugiCli (bindings/kintsugi).

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
# Las bibliotecas también se enlazan dentro del plugin `trama` (.so).
set(CMAKE_POSITION_INDEPENDENT_CODE ON)

find_package(blend2d QUIET)
find_package(SDL2 QUIET)
if(NOT blend2d_FOUND OR NOT SDL2_FOUND)
    message(WARNING "Trama necesita Blend2D y SDL2: no se compila.")
    return()
endif()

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
    src/markup_parser.c
    src/actions.c
    src/layout_bytecode.c
    src/theme.c
)
target_include_directories(trama_core PUBLIC ${TRAMA_INCLUDE_DIRS})
target_link_libraries(trama_core PUBLIC m)
trama_target_warnings(trama_core)

# trama_ui: páginas, imágenes y construcción del layout con Clay.
add_library(trama_ui STATIC
    src/page.c
    src/ui.c
    src/clay_impl.c
)
target_include_directories(trama_ui PUBLIC ${TRAMA_INCLUDE_DIRS} ${BLEND2D_INCLUDE_DIRS})
# Algunas instalaciones dejan blend2d.h dentro de include/blend2d/.
if(EXISTS /usr/include/blend2d)
    target_include_directories(trama_ui PUBLIC /usr/include/blend2d)
endif()
target_link_libraries(trama_ui PUBLIC trama_core blend2d::blend2d)
trama_target_warnings(trama_ui)

# trama_app: ventana SDL2 + renderizado con Blend2D.
add_library(trama_app STATIC
    src/app.c
    src/renderer_blend2d.c
)
target_include_directories(trama_app PUBLIC ${SDL2_INCLUDE_DIRS})
target_link_libraries(trama_app PUBLIC trama_ui ${SDL2_LIBRARIES} ${CMAKE_DL_LIBS} pthread)
trama_target_warnings(trama_app)

# Pruebas de las bibliotecas (sin la VM). Las de Trama dentro de Kintsugi
# (scripts, cliente) están en tests/ de la raíz. -UNDEBUG mantiene los
# assert() activos también en Release.
function(trama_add_test name source library)
    add_executable(${name} ${source})
    target_link_libraries(${name} PRIVATE ${library})
    target_compile_definitions(${name} PRIVATE
        TRAMA_DIR="${CMAKE_CURRENT_SOURCE_DIR}"
        TRAMA_TEST_DIR="${CMAKE_CURRENT_SOURCE_DIR}/tests"
        TRAMA_EXAMPLES_DIR="${CMAKE_SOURCE_DIR}/ejemplos/trama")
    target_compile_options(${name} PRIVATE -UNDEBUG)
    trama_target_warnings(${name})
    add_test(NAME ${name} COMMAND ${name})
endfunction()

trama_add_test(TramaThemeTests tests/theme_test.c trama_core)
trama_add_test(TramaActionsTests tests/actions_test.c trama_core)
trama_add_test(TramaMarkupTests tests/markup_test.c trama_core)
trama_add_test(TramaPageTests tests/page_test.c trama_ui)
