# TramaWeb: servidor web para documentos .trama (sin SDL ni la VM).

add_library(trama_web STATIC
    src/web_buffer.c
    src/web_app.c
    src/web_client.c
    src/web_server.c
)
target_include_directories(trama_web PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/include
    ${CMAKE_CURRENT_SOURCE_DIR}/src
)
target_link_libraries(trama_web PUBLIC trama_ui Threads::Threads)
trama_target_warnings(trama_web)

add_executable(trama-web src/main.c)
target_link_libraries(trama-web PRIVATE trama_web)
trama_target_warnings(trama-web)
install(TARGETS trama-web RUNTIME DESTINATION bin)

trama_add_test(TramaWebTests tests/web_test.c trama_web)
