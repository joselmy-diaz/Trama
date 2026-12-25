# Pruebas con scripts .pz: Kintsugi (el del SDK) con el plugin recién compilado,
# sin instalarlo (KINTSUGI_PLUGIN_PATH).
set(EXAMPLES ${TRAMA_SOURCE_DIR}/examples)
get_filename_component(_preset ${CMAKE_BINARY_DIR} NAME)
set(PLUGINS "${CMAKE_BINARY_DIR}/plugins")
# Con los de KintsugiPlugins se prueban también las terminales en una ventana.
set(TRAMA_EXTRA_PLUGINS "${TRAMA_SOURCE_DIR}/../KintsugiPlugins/out/build/${_preset}/plugins" CACHE PATH "Carpeta con el plugin terminal, para las pruebas")
set(NO_TERMINAL)
if(EXISTS "${TRAMA_EXTRA_PLUGINS}/libterminal.so")
    string(APPEND PLUGINS ":${TRAMA_EXTRA_PLUGINS}")
else()
    set(NO_TERMINAL terminal.pz terminal-tabs.pz)
    message(STATUS "Sin las pruebas con terminales: falta ${TRAMA_EXTRA_PLUGINS}/libterminal.so")
endif()
set(QUIET "KINTSUGI_PLUGIN_PATH=${PLUGINS};ASAN_OPTIONS=detect_leaks=0")

function(trama_script_test name timeout)
    cmake_parse_arguments(T "" "" "COMMAND;ENV" ${ARGN})
    add_test(NAME ${name} COMMAND ${T_COMMAND} WORKING_DIRECTORY ${CMAKE_BINARY_DIR})
    set_tests_properties(${name} PROPERTIES LABELS "scripts" TIMEOUT ${timeout} ENVIRONMENT "${QUIET};${T_ENV}")
endfunction()

# El SDK lleva una copia del contrato (include/trama_host.h, trama_layer.h): si
# aquí cambia, hay que copiarlo a kit/trama-api de Kintsugi.
get_target_property(SDK_INCLUDE Kintsugi::plugin INTERFACE_INCLUDE_DIRECTORIES)
foreach(_header trama_host trama_layer)
    trama_script_test(TramaContract_${_header} 10
        COMMAND ${CMAKE_COMMAND} -E compare_files ${SDK_INCLUDE}/${_header}.h ${TRAMA_SOURCE_DIR}/include/${_header}.h)
endforeach()

# Los ejemplos se abren unos fotogramas sin pantalla: no deben dar errores.
# (board y particles necesitan el demonio: particles se prueba en TramaParticles).
trama_script_test(TramaExamples 180
    COMMAND sh ${CMAKE_CURRENT_SOURCE_DIR}/run_examples.sh ${EXAMPLES}/interfaces ${Kintsugi_CTL} board.pz particles.pz ${NO_TERMINAL}
    ENV "SDL_VIDEODRIVER=dummy;TRAMA_FRAMES=3")
# Scripts con marcado, comparados con su .esperado.
trama_script_test(TramaLanguage 60
    COMMAND bash ${CMAKE_CURRENT_SOURCE_DIR}/run_expected.sh ${Kintsugi_CTL} ${CMAKE_CURRENT_SOURCE_DIR}/language)
# La vista de un programa en otro sitio (una página): documento y eventos por un socket.
add_executable(TramaRemoteView remote/remote_view_test.c)
trama_script_test(TramaRemoteView 60
    COMMAND TramaRemoteView ${Kintsugi_CTL} ${CMAKE_CURRENT_SOURCE_DIR}/remote/view.pz ${CMAKE_CURRENT_SOURCE_DIR}/remote/nested.pz)
set_tests_properties(TramaRemoteView PROPERTIES PASS_REGULAR_EXPRESSION "end 1 1 8.*ok")
# Ventanas que se ven a través de un módulo del demonio.
trama_script_test(TramaParticles 120
    COMMAND sh ${CMAKE_CURRENT_SOURCE_DIR}/space/run_space.sh ${Kintsugi_CTL} ${Kintsugi_DAEMON} ${Kintsugi_INSTALLER}
            ${EXAMPLES}/interfaces ${CMAKE_CURRENT_SOURCE_DIR}/space)
# Formularios con el teclado grabado y ventanas con miles de elementos.
trama_script_test(TramaForms 120
    COMMAND sh ${CMAKE_CURRENT_SOURCE_DIR}/forms/run.sh ${Kintsugi_CTL} ${CMAKE_CURRENT_SOURCE_DIR}/forms ${NO_TERMINAL})
# Lo que captura una función no se puede cambiar con bind.
trama_script_test(TramaClosureBind 60
    COMMAND ${Kintsugi_CTL} ${CMAKE_CURRENT_SOURCE_DIR}/forms/closure_bind.pz
    ENV "SDL_VIDEODRIVER=dummy;TRAMA_FRAMES=20;TRAMA_INPUT=${CMAKE_CURRENT_SOURCE_DIR}/forms/closure_bind.txt")
set_tests_properties(TramaClosureBind PROPERTIES
    PASS_REGULAR_EXPRESSION "cannot change '__env' of a function.*still: \\[kept\\] form: zz")
# !# import "tramaweb": la variante de Trama que elige un programa.
trama_script_test(TramaVariants 60
    COMMAND sh ${CMAKE_CURRENT_SOURCE_DIR}/variants/run.sh ${Kintsugi_CTL} ${CMAKE_CURRENT_SOURCE_DIR}/variants)
# Lo que crea kintsugictl init se abre sin errores.
trama_script_test(TramaProject 120
    COMMAND sh ${CMAKE_CURRENT_SOURCE_DIR}/project.sh ${Kintsugi_CTL}
    ENV "SDL_VIDEODRIVER=dummy;TRAMA_FRAMES=3")
# Un documento .trama se abre con kintsugictl sin ejecutar ningún script.
trama_script_test(TramaDocument 120
    COMMAND sh ${CMAKE_CURRENT_SOURCE_DIR}/document.sh ${Kintsugi_CTL} ${EXAMPLES}/basic.trama
    ENV "SDL_VIDEODRIVER=dummy")
trama_script_test(TramaDocumentCheck 60 COMMAND ${Kintsugi_CTL} --check ${EXAMPLES}/basic.trama)
set_tests_properties(TramaDocumentCheck PROPERTIES PASS_REGULAR_EXPRESSION "Valid document")

# La guía (KintsugiGuide): sus páginas y ejemplos. Alguno usa Karakuri, así que
# solo se registra si está su plugin, compilado con el mismo preset (y el de terminal).
set(TRAMA_GUIDE_DIR "${TRAMA_SOURCE_DIR}/../KintsugiGuide" CACHE PATH "Carpeta de KintsugiGuide")
set(TRAMA_KARAKURI_PLUGINS "${TRAMA_SOURCE_DIR}/../Karakuri/out/build/${_preset}/plugins" CACHE PATH "Carpeta con el plugin karakuri, para probar la guía")
if(NOT NO_TERMINAL AND EXISTS "${TRAMA_GUIDE_DIR}/tests/pages.sh" AND EXISTS "${TRAMA_KARAKURI_PLUGINS}/libkarakuri.so")
    foreach(_part pages ui)
        trama_script_test(TramaGuide_${_part} 400 COMMAND sh ${TRAMA_GUIDE_DIR}/tests/${_part}.sh ${Kintsugi_CTL})
        set_tests_properties(TramaGuide_${_part} PROPERTIES
            ENVIRONMENT "KINTSUGI_PLUGIN_PATH=${PLUGINS}:${TRAMA_KARAKURI_PLUGINS};ASAN_OPTIONS=detect_leaks=0")
    endforeach()
else()
    message(STATUS "Sin las pruebas de la guía: hacen falta ${TRAMA_GUIDE_DIR}, el plugin terminal y ${TRAMA_KARAKURI_PLUGINS}/libkarakuri.so")
endif()

# Un aviso de un sanitizer hace fallar también a las que solo miran un texto.
get_property(_all DIRECTORY PROPERTY TESTS)
set_property(TEST ${_all} APPEND PROPERTY FAIL_REGULAR_EXPRESSION
    "(Address|Leak|Thread|Memory|UndefinedBehavior)Sanitizer")
