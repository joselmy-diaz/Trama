# Plugin `trama` para la VM de Kintsugi. Lo incluye el CMakeLists.txt raíz de
# Kintsugi cuando existen trama_app (ThorVG + SDL2) y kintsugi_vm.

# Permite enlazar trama_documento en kintsugiCli desde aquí.
cmake_policy(SET CMP0079 NEW)

# Documentos .trama sin la VM: `kintsugiCli archivo.trama` (solo Trama).
add_library(trama_documento STATIC src/tk_trama_file.c src/tk_theme_command.c)
target_include_directories(trama_documento PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_link_libraries(trama_documento PUBLIC trama_app)
target_link_libraries(kintsugiCli PRIVATE trama_documento)
target_compile_definitions(kintsugiCli PRIVATE KINTSUGI_TRAMA=1)

# Puente Kintsugi <-> Trama (sin las funciones kfn_): lo usan el plugin y las pruebas.
add_library(trama_kintsugi STATIC
    src/tk_node.c
    src/tk_document.c
    src/tk_values.c
    src/tk_events.c
    src/tk_watch.c
    src/tk_view.c
)
set_target_properties(trama_kintsugi PROPERTIES POSITION_INDEPENDENT_CODE ON)
target_include_directories(trama_kintsugi PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_link_libraries(trama_kintsugi PUBLIC trama_app kintsugi_vm)

add_library(trama SHARED src/trama_plugin.c)
target_link_libraries(trama PRIVATE trama_kintsugi)
set_target_properties(trama PROPERTIES
    LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/plugins")
# Con los demás plugins: sin esto, el kintsugiCli instalado no encuentra trama.
install(TARGETS trama LIBRARY DESTINATION lib/kintsugi/plugins)

# Las pruebas están en tests/trama-scripts (CMakeLists.txt de tests/).
add_dependencies(trama kintsugiCli)
