# Fuzzers de Trama (libFuzzer). Cada prueba corre TRAMA_FUZZ_SECONDS desde el
# corpus guardado, que no se toca: lo nuevo va a la carpeta de compilación. Lo
# que hace caer a uno queda en crash_<nombre>/ y se repite pasándole ese archivo.
set(TRAMA_FUZZ_SECONDS 30 CACHE STRING "Segundos que corre cada fuzzer")
math(EXPR timeout "${TRAMA_FUZZ_SECONDS} * 3 + 120")
function(trama_fuzzer name library)
    add_executable(${name} ${name}.c)
    target_link_options(${name} PRIVATE -fsanitize=fuzzer)
    target_link_libraries(${name} PRIVATE ${library})
    string(REPLACE "fuzz_" "" corpus ${name})
    set(work ${CMAKE_CURRENT_BINARY_DIR}/corpus_${name})
    set(crashes ${CMAKE_CURRENT_BINARY_DIR}/crash_${name}/)
    file(MAKE_DIRECTORY ${work} ${crashes})
    add_test(NAME ${name}
        COMMAND ${name} -max_total_time=${TRAMA_FUZZ_SECONDS} -timeout=10 -rss_limit_mb=4096
                -artifact_prefix=${crashes} -print_final_stats=1 ${work} ${CMAKE_CURRENT_SOURCE_DIR}/corpus/${corpus})
    set_tests_properties(${name} PROPERTIES LABELS "fuzz" TIMEOUT ${timeout} ENVIRONMENT "ASAN_OPTIONS=detect_leaks=0")
endfunction()
trama_fuzzer(fuzz_markup trama_core)
trama_fuzzer(fuzz_hyprland trama_app)
