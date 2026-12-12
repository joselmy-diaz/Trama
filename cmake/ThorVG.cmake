# ThorVG: motor de dibujo vectorial de Trama (formas, texto, imágenes).
#
# Deja el objetivo `thorvg::thorvg` (API en C: thorvg_capi.h).
#   1. Si el sistema lo trae (pkg-config `thorvg-1` con la API en C), se usa ese.
#   2. Si no, se descarga la versión fijada abajo y se compila aquí mismo con
#      CMake (ThorVG solo trae Meson; no hace falta tenerlo instalado).
#      Sin red: -DFETCHCONTENT_SOURCE_DIR_THORVG=/ruta/a/thorvg usa una copia local.
#
# Se compila solo lo que usa Trama: motor de CPU, API en C y los cargadores
# de PNG, JPEG, WebP, SVG y fuentes TTF/OTF (sin Lottie ni GIF).

set(TRAMA_THORVG_VERSION "1.1.4")
set(TRAMA_THORVG_SHA256 "efd8162187992d2ab33851a6da1668f05e2b5e725b307b344d2c1bdff44d7b0d")
option(TRAMA_SYSTEM_THORVG "Usar ThorVG del sistema si existe" ON)

if(TARGET thorvg::thorvg)
    return()
endif()

if(TRAMA_SYSTEM_THORVG)
    find_package(PkgConfig QUIET)
    if(PKG_CONFIG_FOUND)
        pkg_check_modules(TRAMA_SYS_THORVG QUIET IMPORTED_TARGET thorvg-1)
    endif()
    if(TRAMA_SYS_THORVG_FOUND)
        find_file(TRAMA_SYS_THORVG_CAPI thorvg_capi.h HINTS ${TRAMA_SYS_THORVG_INCLUDE_DIRS})
        if(TRAMA_SYS_THORVG_CAPI)
            add_library(thorvg::thorvg ALIAS PkgConfig::TRAMA_SYS_THORVG)
            message(STATUS "ThorVG del sistema: ${TRAMA_SYS_THORVG_VERSION}")
            return()
        endif()
        message(STATUS "ThorVG del sistema sin la API en C: se compila la versión ${TRAMA_THORVG_VERSION}")
    endif()
endif()

include(FetchContent)
FetchContent_Declare(thorvg
    URL "https://github.com/thorvg/thorvg/archive/refs/tags/v${TRAMA_THORVG_VERSION}.tar.gz"
    URL_HASH SHA256=${TRAMA_THORVG_SHA256}
    DOWNLOAD_EXTRACT_TIMESTAMP TRUE
)
# ThorVG no tiene CMakeLists.txt: MakeAvailable solo lo descarga.
FetchContent_MakeAvailable(thorvg)
set(_tvg ${thorvg_SOURCE_DIR}/src)
if(NOT EXISTS ${_tvg}/bindings/capi/thorvg_capi.h)
    message(FATAL_ERROR "No se encontró el código de ThorVG en ${thorvg_SOURCE_DIR}")
endif()

enable_language(CXX)

# config.h que generaría Meson. Va en su propia carpeta y antes que las demás:
# Kintsugi también tiene un config.h en la carpeta de compilación.
set(_tvg_config_dir ${CMAKE_CURRENT_BINARY_DIR}/thorvg_config)
file(WRITE ${_tvg_config_dir}/config.h.tmp
"#define THORVG_VERSION_STRING \"${TRAMA_THORVG_VERSION}\"
#define THORVG_THREAD_SUPPORT 1
#define THORVG_CPU_ENGINE_SUPPORT 1
#define THORVG_SVG_LOADER_SUPPORT 1
#define THORVG_PNG_LOADER_SUPPORT 1
#define THORVG_JPG_LOADER_SUPPORT 1
#define THORVG_WEBP_LOADER_SUPPORT 1
#define THORVG_SFNT_LOADER_SUPPORT 1
#define THORVG_TTF_LOADER_SUPPORT 1
#define THORVG_OTF_LOADER_SUPPORT 1
#define THORVG_CAPI_BINDING_SUPPORT 1
#define THORVG_FILE_IO_SUPPORT 1
#define WIN32_LEAN_AND_MEAN 1
")
configure_file(${_tvg_config_dir}/config.h.tmp ${_tvg_config_dir}/config.h COPYONLY)

file(GLOB _tvg_sources
    ${_tvg}/common/*.cpp
    ${_tvg}/renderer/*.cpp
    ${_tvg}/renderer/cpu_engine/*.cpp
    ${_tvg}/bindings/capi/*.cpp
    ${_tvg}/modules/raw/*.cpp
    ${_tvg}/modules/svg/*.cpp
    ${_tvg}/modules/sfnt/*.cpp
    ${_tvg}/modules/png/static/*.cpp
    ${_tvg}/modules/jpg/static/*.cpp
    ${_tvg}/modules/webp/static/*.cpp
    ${_tvg}/modules/webp/static/dec/*.cpp
    ${_tvg}/modules/webp/static/dsp/*.cpp
    ${_tvg}/modules/webp/static/utils/*.cpp
)
# Las instrucciones SIMD (AVX2) solo se activan si la CPU que compila las
# tiene; sin ellas ThorVG usa su versión en C++ normal.
list(REMOVE_ITEM _tvg_sources ${_tvg}/renderer/cpu_engine/tvgSwRasterSimd.cpp)

# tvgInitializer.cpp reemplaza el operator new/delete global de todo el
# programa (con malloc, sin el delete con tamaño). Eso cambia el reparto de
# memoria de otras bibliotecas C++ (FFmpeg carga libjxl, por ejemplo) y ASan
# lo marca como alloc-dealloc-mismatch. Se compila una copia sin ese bloque:
# el new por defecto ya usa malloc.
file(READ ${_tvg}/renderer/tvgInitializer.cpp _tvg_initializer)
string(FIND "${_tvg_initializer}" "void* operator new(std::size_t size)" _tvg_new_at)
if(_tvg_new_at GREATER -1)
    string(SUBSTRING "${_tvg_initializer}" 0 ${_tvg_new_at} _tvg_initializer)
endif()
set(_tvg_initializer_copy ${CMAKE_CURRENT_BINARY_DIR}/thorvg/tvgInitializer.cpp)
file(CONFIGURE OUTPUT ${_tvg_initializer_copy} CONTENT "${_tvg_initializer}" @ONLY)
list(REMOVE_ITEM _tvg_sources ${_tvg}/renderer/tvgInitializer.cpp)
list(APPEND _tvg_sources ${_tvg_initializer_copy})

add_library(trama_thorvg STATIC ${_tvg_sources})
set_target_properties(trama_thorvg PROPERTIES
    CXX_STANDARD 14
    CXX_STANDARD_REQUIRED ON
    CXX_EXTENSIONS OFF
    POSITION_INDEPENDENT_CODE ON
    CXX_VISIBILITY_PRESET hidden
)
target_include_directories(trama_thorvg BEFORE PRIVATE
    ${_tvg_config_dir}
    ${thorvg_SOURCE_DIR}/inc
    ${_tvg}/common
    ${_tvg}/renderer
    ${_tvg}/renderer/cpu_engine
    ${_tvg}/bindings/capi
    ${_tvg}/modules
    ${_tvg}/modules/raw
    ${_tvg}/modules/svg
    ${_tvg}/modules/sfnt
    ${_tvg}/modules/png/static
    ${_tvg}/modules/jpg/static
    ${_tvg}/modules/webp/static
)
target_include_directories(trama_thorvg SYSTEM INTERFACE ${_tvg}/bindings/capi)
target_compile_definitions(trama_thorvg PUBLIC TVG_STATIC)
target_compile_options(trama_thorvg PRIVATE -w -fno-exceptions -fno-rtti -fno-math-errno)
find_package(Threads REQUIRED)
target_link_libraries(trama_thorvg PUBLIC Threads::Threads m)
add_library(thorvg::thorvg ALIAS trama_thorvg)
message(STATUS "ThorVG ${TRAMA_THORVG_VERSION}: se compila con Trama")
