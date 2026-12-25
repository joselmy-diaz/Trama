# Plugin `trama` para la VM de Kintsugi. Se compila con su SDK, sin su código:
# lo incluye el CMakeLists.txt de Trama cuando find_package(Kintsugi) lo
# encuentra (-DKintsugi_DIR=carpeta de compilación de Kintsugi, o el instalado).
#
# kintsugictl NO enlaza Trama: abre este plugin con dlopen y usa sus llamadas
# clave (include/trama_host.h) para los documentos .trama y `theme`. Así el
# cliente arranca sin SDL ni FFmpeg, y se puede elegir otra Trama
# (kintsugictl trama use NOMBRE, KINTSUGI_TRAMA, --trama).

# Nombre, versión y capacidades de esta Trama. Para compilar otra variante
# junto a la normal, por ejemplo sin video:
#   cmake -DTRAMA_PLUGIN_NAME=trama-lite -DTRAMA_WITH_VIDEO=OFF ...
# da plugins/libtrama-lite.so (kintsugictl trama use trama-lite).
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
    src/tk_remote.c
)
set_target_properties(trama_kintsugi PROPERTIES POSITION_INDEPENDENT_CODE ON)
target_include_directories(trama_kintsugi PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_link_libraries(trama_kintsugi PUBLIC trama_app Kintsugi::plugin)

add_library(trama SHARED src/trama_plugin.c src/tk_host.c)
target_link_libraries(trama PRIVATE trama_kintsugi trama_document)
target_compile_definitions(trama PRIVATE
    TRAMA_NAME="${TRAMA_PLUGIN_NAME}"
    TRAMA_VERSION="${TRAMA_VERSION}"
    TRAMA_FEATURES="${TRAMA_FEATURES}")
# Solo se exportan las funciones kfn_ (para la VM) y trama_host_api (para el
# cliente): el resto de Trama queda oculto, así dos Tramas distintas (o una
# copia enlazada en una prueba) no se mezclan en el mismo proceso.
target_link_options(trama PRIVATE
    "-Wl,--version-script=${CMAKE_CURRENT_SOURCE_DIR}/trama_plugin.map")
set_target_properties(trama PROPERTIES
    OUTPUT_NAME "${TRAMA_PLUGIN_NAME}"
    LINK_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/trama_plugin.map"
    LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/plugins")
# El compilador de Kintsugi aprende de este archivo que existe `trama`.
configure_file(trama.plugin ${CMAKE_BINARY_DIR}/plugins/${TRAMA_PLUGIN_NAME}.plugin COPYONLY)

# cmake --install lo deja en la carpeta de plugins de ese Kintsugi, sea el del
# sistema o una carpeta de compilación. Allí la biblioteca de la VM ya está
# abierta (la abre kintsugictl): el plugin no necesita saber dónde está.
set(TRAMA_PLUGIN_INSTALL_DIR "${Kintsugi_PLUGINS_DIR}" CACHE PATH "Dónde instalar el plugin")
install(TARGETS trama LIBRARY DESTINATION ${TRAMA_PLUGIN_INSTALL_DIR})
install(FILES trama.plugin DESTINATION ${TRAMA_PLUGIN_INSTALL_DIR} RENAME ${TRAMA_PLUGIN_NAME}.plugin)
