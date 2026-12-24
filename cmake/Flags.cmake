# Opciones de compilación, las mismas que en Kintsugi: sanitizers, Release con
# lo que nadie usa fuera y, para instalar, endurecido.
# El sanitizer se llama como en Kintsugi y tiene que ser el mismo que lleva el
# Kintsugi con el que se compila el plugin.
set(KINTSUGI_SANITIZER "" CACHE STRING "Sanitizer: vacío, address o thread")
if(KINTSUGI_SANITIZER STREQUAL "address")
    add_compile_options(-fsanitize=address,undefined -fno-omit-frame-pointer -fno-sanitize-recover=undefined)
    add_link_options(-fsanitize=address,undefined)
elseif(KINTSUGI_SANITIZER STREQUAL "thread")
    add_compile_options(-fsanitize=thread -fno-omit-frame-pointer)
    add_link_options(-fsanitize=thread)
elseif(KINTSUGI_SANITIZER)
    message(FATAL_ERROR "KINTSUGI_SANITIZER debe ser vacío, address o thread")
endif()

set(CMAKE_C_FLAGS_RELEASE "-O2")
set(CMAKE_CXX_FLAGS_RELEASE "-O2")
if(CMAKE_BUILD_TYPE MATCHES "^(Release|RelWithDebInfo|MinSizeRel)$" AND NOT KINTSUGI_SANITIZER)
    add_compile_options(-ffunction-sections -fdata-sections)
    add_link_options(-Wl,--gc-sections)
    # El preset release lo apaga: sirve para medir.
    option(KINTSUGI_HARDEN "FORTIFY, protector de pila, CET, PIE y RELRO completo" ON)
    if(KINTSUGI_HARDEN)
        add_compile_options(-U_FORTIFY_SOURCE -D_FORTIFY_SOURCE=3 -fstack-protector-strong
                            -fstack-clash-protection -Werror=format-security)
        if(CMAKE_SYSTEM_PROCESSOR MATCHES "x86_64|AMD64|i.86")
            add_compile_options(-fcf-protection=full)
        endif()
        set(CMAKE_POSITION_INDEPENDENT_CODE ON)
        string(APPEND CMAKE_EXE_LINKER_FLAGS " -pie")
        add_link_options(-Wl,-z,relro,-z,now -Wl,-z,noexecstack)
    endif()
endif()
