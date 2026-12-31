# Plugin `trama` para la VM de Kintsugi. Se compila con su SDK, sin su código:
# lo incluye el CMakeLists.txt de Trama cuando find_package(Kintsugi) lo
# encuentra (-DKintsugi_DIR=carpeta de compilación de Kintsugi, o el instalado).
#
# kintsugictl no enlaza Trama: abre este plugin al primer uso, también para los
# documentos .trama (`opens` en trama.plugin). Así arranca sin SDL ni FFmpeg, y
# se puede elegir otra Trama (kintsugictl plugin use trama NOMBRE, --use,
# KINTSUGI_USE).

# Nombre, versión y capacidades de esta Trama. Para compilar otra variante
# junto a la normal, por ejemplo sin video:
#   cmake -DTRAMA_PLUGIN_NAME=trama-lite -DTRAMA_WITH_VIDEO=OFF ...
# da plugins/libtrama-lite.so (kintsugictl plugin use trama trama-lite).
set(TRAMA_PLUGIN_NAME "trama" CACHE STRING "Nombre del plugin de Trama (lib<nombre>.so)")
set(TRAMA_VERSION "1.0.0" CACHE STRING "Versión de Trama que anuncia el plugin")
set(TRAMA_FEATURES "window,screen,svg")
if(TRAMA_HAVE_VIDEO)
    string(APPEND TRAMA_FEATURES ",video")
endif()

# Puente Kintsugi <-> Trama (sin las funciones kfn_): lo usan el plugin y las pruebas.
add_library(trama_kintsugi STATIC
    src/tk_node.c
    src/tk_order.c
    src/tk_components.c
    src/tk_document.c
    src/tk_values.c
    src/tk_events.c
    src/tk_watch.c
    src/tk_view.c
    src/tk_route.c
)
set_target_properties(trama_kintsugi PROPERTIES POSITION_INDEPENDENT_CODE ON)
target_include_directories(trama_kintsugi PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_link_libraries(trama_kintsugi PUBLIC trama_app Kintsugi::plugin)

add_library(trama SHARED src/trama_plugin.c src/tk_host.c src/tk_check.c)
target_link_libraries(trama PRIVATE trama_kintsugi trama_document)
target_compile_definitions(trama PRIVATE
    TRAMA_VERSION="${TRAMA_VERSION}"
    TRAMA_FEATURES="${TRAMA_FEATURES}")
# Solo se exportan las funciones kfn_ (para la VM) y trama_open_window (para
# Karakuri): el resto de Trama queda oculto, así dos Tramas distintas (o una
# copia enlazada en una prueba) no se mezclan en el mismo proceso.
target_link_options(trama PRIVATE
    "-Wl,--version-script=${CMAKE_CURRENT_SOURCE_DIR}/trama_plugin.map")
set_target_properties(trama PROPERTIES
    OUTPUT_NAME "${TRAMA_PLUGIN_NAME}"
    LINK_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/trama_plugin.map"
    LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/plugins")
# El compilador de Kintsugi aprende de este archivo que existe `trama`.
configure_file(trama.plugin ${CMAKE_BINARY_DIR}/plugins/${TRAMA_PLUGIN_NAME}.plugin COPYONLY)

# Lo que añade a kintsugictl (`order` y `template` en trama.plugin), en la carpeta trama/ de
# al lado: `kintsugictl theme` y `kintsugictl init --template window`. Los programas y las
# plantillas no dependen de qué Trama se elija.
add_executable(trama_theme ${TRAMA_SOURCE_DIR}/src/theme_main.c ${TRAMA_SOURCE_DIR}/src/theme_command.c)
target_link_libraries(trama_theme PRIVATE trama_core)
trama_target_warnings(trama_theme)
set_target_properties(trama_theme PROPERTIES OUTPUT_NAME theme RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/plugins/trama")
file(MAKE_DIRECTORY "${CMAKE_BINARY_DIR}/plugins/trama")
file(CREATE_LINK "${CMAKE_CURRENT_SOURCE_DIR}/template" "${CMAKE_BINARY_DIR}/plugins/trama/template" SYMBOLIC)

# cmake --install lo deja en la carpeta de plugins de ese Kintsugi, sea el del
# sistema o una carpeta de compilación. Allí la biblioteca de la VM ya está
# abierta (la abre kintsugictl): el plugin no necesita saber dónde está.
set(TRAMA_PLUGIN_INSTALL_DIR "${Kintsugi_PLUGINS_DIR}" CACHE PATH "Dónde instalar el plugin")
install(TARGETS trama LIBRARY DESTINATION ${TRAMA_PLUGIN_INSTALL_DIR})
install(FILES trama.plugin DESTINATION ${TRAMA_PLUGIN_INSTALL_DIR} RENAME ${TRAMA_PLUGIN_NAME}.plugin)
install(TARGETS trama_theme RUNTIME DESTINATION ${TRAMA_PLUGIN_INSTALL_DIR}/trama)
install(DIRECTORY template DESTINATION ${TRAMA_PLUGIN_INSTALL_DIR}/trama)

# kintsugictl check con las etiquetas de Trama (src/tk_check.c).
if(BUILD_TESTING OR CMAKE_TESTING_ENABLED)
    add_test(NAME TramaCheckMarkup COMMAND sh ${CMAKE_CURRENT_SOURCE_DIR}/tests/check/run.sh ${Kintsugi_CTL})
    set_tests_properties(TramaCheckMarkup PROPERTIES LABELS "scripts" TIMEOUT 60
        ENVIRONMENT "KINTSUGI_PLUGIN_PATH=${CMAKE_BINARY_DIR}/plugins")
endif()
