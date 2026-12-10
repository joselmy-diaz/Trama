cmake_minimum_required(VERSION 3.10)

project(Trama C CXX)

# Trama se puede compilar solo o como parte de Kintsugi (kit/Trama).
if(PROJECT_IS_TOP_LEVEL)
    include(CTest)
else()
    option(BUILD_TESTING "Compilar las pruebas de Trama" ON)
endif()

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
# Las bibliotecas también se enlazan dentro del plugin `trama` de Kintsugi (.so).
set(CMAKE_POSITION_INDEPENDENT_CODE ON)

option(TRAMA_BUILD_APP "Compilar la aplicacion de escritorio (requiere Blend2D y SDL2)" ON)
option(TRAMA_WARNINGS "Activar advertencias del compilador en el codigo de Trama" ON)

set(TRAMA_INCLUDE_DIRS
    ${CMAKE_CURRENT_SOURCE_DIR}/include
    ${CMAKE_CURRENT_SOURCE_DIR}/libs/clay
)

# Advertencias solo para el codigo propio (no para Clay ni el parser generado).
function(trama_target_warnings target)
    if(TRAMA_WARNINGS AND CMAKE_C_COMPILER_ID MATCHES "GNU|Clang")
        target_compile_options(${target} PRIVATE -Wall -Wextra)
    endif()
endfunction()

# El parser lo genera Lemon a partir de parser/markup_parser.y.
set_source_files_properties(src/markup_parser.c PROPERTIES COMPILE_OPTIONS "-w")

# ---------------------------------------------------------------------------
# trama_core: lenguaje (lexer, parser, validacion), acciones, bytecode y tema.
# No depende de Blend2D ni de SDL2, por lo que siempre se puede compilar.
# ---------------------------------------------------------------------------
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

# ---------------------------------------------------------------------------
# trama_ui: paginas, imagenes y construccion del layout con Clay.
# Necesita Blend2D para decodificar imagenes.
# ---------------------------------------------------------------------------
find_package(blend2d QUIET)
find_package(SDL2 QUIET)

if(blend2d_FOUND)
    add_library(trama_ui STATIC
        src/page.c
        src/ui.c
        src/clay_impl.c
    )
    target_include_directories(trama_ui PUBLIC
        ${TRAMA_INCLUDE_DIRS}
        ${BLEND2D_INCLUDE_DIRS}
    )
    # Algunas instalaciones dejan blend2d.h dentro de include/blend2d/.
    if(EXISTS /usr/include/blend2d)
        target_include_directories(trama_ui PUBLIC /usr/include/blend2d)
    endif()
    target_link_libraries(trama_ui PUBLIC trama_core blend2d::blend2d)
    trama_target_warnings(trama_ui)
else()
    message(WARNING "Blend2D no encontrado: solo se compilan trama_core y sus pruebas.")
endif()

# Copia los ejemplos junto al ejecutable y las pruebas.
add_custom_target(TramaExamples ALL
    COMMAND ${CMAKE_COMMAND} -E copy_directory
        "${CMAKE_CURRENT_SOURCE_DIR}/examples"
        "${CMAKE_CURRENT_BINARY_DIR}/examples"
)

# ---------------------------------------------------------------------------
# trama_app: ventana SDL2 + renderizado con Blend2D. La usan el ejecutable
# Trama y el plugin `trama` de Kintsugi.
# ---------------------------------------------------------------------------
if(TRAMA_BUILD_APP)
    if(blend2d_FOUND AND SDL2_FOUND)
        add_library(trama_app STATIC
            src/app.c
            src/renderer_blend2d.c
        )
        target_include_directories(trama_app PUBLIC ${SDL2_INCLUDE_DIRS})
        target_link_libraries(trama_app PUBLIC
            trama_ui
            ${SDL2_LIBRARIES}
            ${CMAKE_DL_LIBS}
            pthread
        )
        trama_target_warnings(trama_app)

        add_executable(${PROJECT_NAME} src/main.c)
        target_compile_definitions(${PROJECT_NAME} PRIVATE
            TRAMA_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}"
        )
        target_link_libraries(${PROJECT_NAME} PRIVATE trama_app)
        trama_target_warnings(${PROJECT_NAME})
        add_dependencies(${PROJECT_NAME} TramaExamples)
    else()
        message(WARNING "Blend2D o SDL2 no encontrados: la aplicacion no se compilara.")
    endif()
endif()

# ---------------------------------------------------------------------------
# Pruebas
# ---------------------------------------------------------------------------
if(BUILD_TESTING)
    # Registra una prueba. -UNDEBUG mantiene los assert() activos en Release.
    function(trama_add_test name source library)
        add_executable(${name} ${source})
        target_link_libraries(${name} PRIVATE ${library})
        target_compile_definitions(${name} PRIVATE
            TRAMA_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}"
        )
        target_compile_options(${name} PRIVATE -UNDEBUG)
        trama_target_warnings(${name})
        add_dependencies(${name} TramaExamples)
        add_test(NAME ${name} COMMAND ${name})
        set_tests_properties(${name} PROPERTIES
            WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}"
        )
    endfunction()

    trama_add_test(TramaThemeTests tests/theme_test.c trama_core)
    trama_add_test(TramaActionsTests tests/actions_test.c trama_core)
    trama_add_test(TramaMarkupTests tests/markup_test.c trama_core)
    if(blend2d_FOUND)
        trama_add_test(TramaPageTests tests/page_test.c trama_ui)
    endif()
    # La ventana completa con el driver de vídeo sin pantalla de SDL.
    if(TARGET ${PROJECT_NAME})
        add_test(NAME TramaWindowSmoke
            COMMAND ${PROJECT_NAME} --size 640x480 --frames 5
                    ${CMAKE_CURRENT_SOURCE_DIR}/examples/basic.trama)
        set_tests_properties(TramaWindowSmoke PROPERTIES
            ENVIRONMENT "SDL_VIDEODRIVER=dummy;ASAN_OPTIONS=detect_leaks=0")
    endif()
endif()
