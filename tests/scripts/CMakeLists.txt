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

# Los ejemplos se abren unos fotogramas sin pantalla: no deben dar errores.
# (board y particles necesitan el demonio: particles se prueba en TramaParticles).
trama_script_test(TramaExamples 180
    COMMAND sh ${CMAKE_CURRENT_SOURCE_DIR}/run_examples.sh ${EXAMPLES}/interfaces ${Kintsugi_CTL} board.pz particles.pz ${NO_TERMINAL}
    ENV "SDL_VIDEODRIVER=dummy;TRAMA_FRAMES=3")
# Scripts con marcado, comparados con su .esperado.
trama_script_test(TramaLanguage 60
    COMMAND bash ${CMAKE_CURRENT_SOURCE_DIR}/run_expected.sh ${Kintsugi_CTL} ${CMAKE_CURRENT_SOURCE_DIR}/language)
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
# <canvas lines points>: los colores de una captura.
trama_script_test(TramaCanvas 60
    COMMAND sh -c "TRAMA_CAPTURE=$1/canvas-test.png \"$2\" \"$3/canvas.pz\" && python3 \"$3/pixels.py\" $1/canvas-test.png" _
            ${CMAKE_BINARY_DIR} ${Kintsugi_CTL} ${CMAKE_CURRENT_SOURCE_DIR}/canvas
    ENV "SDL_VIDEODRIVER=dummy;TRAMA_FRAMES=3")
set_tests_properties(TramaCanvas PROPERTIES PASS_REGULAR_EXPRESSION "canvas ok")
# Otra compilación de Trama: por nombre, por ruta y guardada.
trama_script_test(TramaBuilds 60
    COMMAND sh ${CMAKE_CURRENT_SOURCE_DIR}/builds.sh ${Kintsugi_CTL} $<TARGET_FILE:trama> ${EXAMPLES}/basic.trama)
# vm.run abre las ventanas sin pantalla, con su captura.
trama_script_test(TramaVmRun 60 COMMAND ${Kintsugi_CTL} ${CMAKE_CURRENT_SOURCE_DIR}/vm_run.pz
    ENV "TRAMA_CAPTURE=${CMAKE_BINARY_DIR}/parent.png;TRAMA_FRAMES=4000")
set_tests_properties(TramaVmRun PROPERTIES PASS_REGULAR_EXPRESSION "window true, capture true, parent false")
# Lo que Trama añade a kintsugictl: init --template window y theme.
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
