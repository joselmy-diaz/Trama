# Plugin `trama` para la VM de Kintsugi. Lo incluye el CMakeLists.txt raíz de
# Kintsugi cuando existen trama_app (Blend2D + SDL2) y kintsugi_vm.

# Permite enlazar trama_documento en kintsugiCli desde aquí.
cmake_policy(SET CMP0079 NEW)

# Documentos .trama sin la VM: `kintsugiCli archivo.trama` (solo Trama).
add_library(trama_documento STATIC src/tk_trama_file.c)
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

# Pruebas: la vista reactiva con eventos simulados (C) y scripts .pt con el
# plugin y una ventana sin pantalla (SDL_VIDEODRIVER=dummy).
add_executable(TramaScriptViewTest tests/script_view_test.c)
target_link_libraries(TramaScriptViewTest PRIVATE trama_kintsugi Interpreter)
target_compile_definitions(TramaScriptViewTest PRIVATE
    TRAMA_KINTSUGI_TEST_DIR="${CMAKE_CURRENT_SOURCE_DIR}/tests")
target_compile_options(TramaScriptViewTest PRIVATE -UNDEBUG)
add_test(NAME TramaScriptView COMMAND TramaScriptViewTest)
set_tests_properties(TramaScriptView PROPERTIES ENVIRONMENT "ASAN_OPTIONS=detect_leaks=0")

add_test(NAME TramaScripts
    COMMAND ${CMAKE_SOURCE_DIR}/tests/lenguaje/run_lenguaje.sh
            $<TARGET_FILE:kintsugiCli> ${CMAKE_CURRENT_SOURCE_DIR}/tests)
set_tests_properties(TramaScripts PROPERTIES
    ENVIRONMENT "SDL_VIDEODRIVER=dummy"
    LABELS "e2e" TIMEOUT 180)
add_dependencies(trama kintsugiCli)

# Los ejemplos se abren unos frames sin pantalla: no deben dar errores.
add_test(NAME TramaEjemplos
    COMMAND sh -c "for f in \"$0\"/*.pt; do out=$(\"$1\" \"$f\" 2>&1); case \"$out\" in *❌*) echo \"$f: $out\"; exit 1;; esac; done"
            ${CMAKE_CURRENT_SOURCE_DIR}/examples $<TARGET_FILE:kintsugiCli>)
set_tests_properties(TramaEjemplos PROPERTIES
    ENVIRONMENT "SDL_VIDEODRIVER=dummy;TRAMA_FRAMES=3;ASAN_OPTIONS=detect_leaks=0"
    WORKING_DIRECTORY ${CMAKE_BINARY_DIR}
    LABELS "e2e" TIMEOUT 180)

# Un documento .trama se abre con el cliente sin iniciar la VM (-d mostraría
# sus mensajes de inicio si se iniciara).
add_test(NAME TramaDocumento
    COMMAND sh -c "out=$(\"$0\" -d --size 640x480 --frames 5 \"$1\" 2>&1) || { echo \"$out\"; exit 1; }; case \"$out\" in *Scheduler*|*plugins*|*❌*) echo \"$out\"; exit 1;; esac"
            $<TARGET_FILE:kintsugiCli> ${CMAKE_SOURCE_DIR}/kit/Trama/examples/basic.trama)
set_tests_properties(TramaDocumento PROPERTIES
    ENVIRONMENT "SDL_VIDEODRIVER=dummy;ASAN_OPTIONS=detect_leaks=0"
    LABELS "e2e" TIMEOUT 120)
add_test(NAME TramaDocumentoCheck
    COMMAND $<TARGET_FILE:kintsugiCli> --check ${CMAKE_SOURCE_DIR}/kit/Trama/examples/basic.trama)
set_tests_properties(TramaDocumentoCheck PROPERTIES
    PASS_REGULAR_EXPRESSION "Documento válido")
