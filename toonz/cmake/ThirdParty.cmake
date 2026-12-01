# Third party libraries built from the sources in thirdparty/ as static
# libraries, in Release, with the project's compiler, through ExternalProject.
# Nothing is installed: the libraries are taken from the build trees, with
# their generated headers, and exposed as imported targets (tp_<name>).

include(ExternalProject)

set(TP_DIR ${CMAKE_BINARY_DIR}/3rdparty)

set(TP_CMAKE_ARGS
    -DCMAKE_BUILD_TYPE=Release
    -DCMAKE_C_COMPILER=${CMAKE_C_COMPILER}
    -DCMAKE_C_COMPILER_LAUNCHER=${CMAKE_C_COMPILER_LAUNCHER}
    -DCMAKE_POSITION_INDEPENDENT_CODE=ON
    -DCMAKE_POLICY_DEFAULT_CMP0091=NEW
    -DCMAKE_MSVC_RUNTIME_LIBRARY=MultiThreadedDLL
    -DBUILD_SHARED_LIBS=OFF
  )

if(MSVC)
    set(TP_ZLIB_LIB ${TP_DIR}/zlib/libzs.lib)
    set(TP_JPEG_LIB ${TP_DIR}/jpeg/jpeg-static.lib)
else()
    set(TP_ZLIB_LIB ${TP_DIR}/zlib/libz.a)
    set(TP_JPEG_LIB ${TP_DIR}/jpeg/libjpeg.a)
endif()

# Imported targets need their include directories to exist at configure time
function(tp_import target ep lib)
    file(MAKE_DIRECTORY ${ARGN})
    add_library(${target} STATIC IMPORTED GLOBAL)
    set_target_properties(${target} PROPERTIES
        IMPORTED_LOCATION ${lib}
        INTERFACE_INCLUDE_DIRECTORIES "${ARGN}")
    add_dependencies(${target} ${ep})
endfunction()

ExternalProject_Add(ep_zlib
    SOURCE_DIR ${SDKROOT}/zlib
    BINARY_DIR ${TP_DIR}/zlib
    CMAKE_ARGS ${TP_CMAKE_ARGS}
        -DZLIB_BUILD_SHARED=OFF
        -DZLIB_BUILD_STATIC=ON
        -DZLIB_BUILD_TESTING=OFF
        -DZLIB_INSTALL=OFF
    BUILD_COMMAND ${CMAKE_COMMAND} --build . --target zlibstatic
    INSTALL_COMMAND ""
    BUILD_BYPRODUCTS ${TP_ZLIB_LIB}
  )
tp_import(tp_zlib ep_zlib ${TP_ZLIB_LIB} ${TP_DIR}/zlib ${SDKROOT}/zlib)

# SIMD needs NASM (or Yasm) on x86; without it libjpeg-turbo still builds,
# several times slower
ExternalProject_Add(ep_jpeg
    SOURCE_DIR ${SDKROOT}/libjpeg-turbo
    BINARY_DIR ${TP_DIR}/jpeg
    CMAKE_ARGS ${TP_CMAKE_ARGS}
        -DENABLE_SHARED=OFF
        -DENABLE_STATIC=ON
        -DWITH_TURBOJPEG=OFF
        -DWITH_TOOLS=OFF
        -DWITH_TESTS=OFF
        -DWITH_SIMD=ON
    BUILD_COMMAND ${CMAKE_COMMAND} --build . --target jpeg-static
    INSTALL_COMMAND ""
    BUILD_BYPRODUCTS ${TP_JPEG_LIB}
  )
tp_import(tp_jpeg ep_jpeg ${TP_JPEG_LIB}
    ${TP_DIR}/jpeg ${SDKROOT}/libjpeg-turbo/src)
