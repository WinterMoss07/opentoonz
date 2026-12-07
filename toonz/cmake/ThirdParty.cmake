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

# Same instruction set as the rest of the build (see OT_SIMD). Passed as the
# initial flags so that each project keeps its platform defaults.
if(OT_SIMD_FLAGS)
    list(APPEND TP_CMAKE_ARGS -DCMAKE_C_FLAGS_INIT=${OT_SIMD_FLAGS})
endif()

if(MSVC)
    set(TP_ZLIB_LIB ${TP_DIR}/zlib/libzs.lib)
    set(TP_JPEG_LIB ${TP_DIR}/jpeg/jpeg-static.lib)
    set(TP_PNG_LIB ${TP_DIR}/png/libpng16_static.lib)
    set(TP_TIFF_LIB ${TP_DIR}/tiff/libtiff/tiff.lib)
else()
    set(TP_ZLIB_LIB ${TP_DIR}/zlib/libz.a)
    set(TP_JPEG_LIB ${TP_DIR}/jpeg/libjpeg.a)
    set(TP_PNG_LIB ${TP_DIR}/png/libpng16.a)
    set(TP_TIFF_LIB ${TP_DIR}/tiff/libtiff/libtiff.a)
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

set(TP_ZLIB_ARGS
    -DZLIB_INCLUDE_DIR=${SDKROOT}/zlib
    -DZLIB_LIBRARY=${TP_ZLIB_LIB}
  )

ExternalProject_Add(ep_png
    SOURCE_DIR ${SDKROOT}/libpng
    BINARY_DIR ${TP_DIR}/png
    DEPENDS ep_zlib
    CMAKE_ARGS ${TP_CMAKE_ARGS} ${TP_ZLIB_ARGS}
        -DPNG_SHARED=OFF
        -DPNG_STATIC=ON
        -DPNG_TESTS=OFF
        -DPNG_TOOLS=OFF
        -DPNG_FRAMEWORK=OFF
    BUILD_COMMAND ${CMAKE_COMMAND} --build . --target png_static
    INSTALL_COMMAND ""
    BUILD_BYPRODUCTS ${TP_PNG_LIB}
  )
tp_import(tp_png ep_png ${TP_PNG_LIB} ${TP_DIR}/png ${SDKROOT}/libpng)
set_property(TARGET tp_png PROPERTY INTERFACE_LINK_LIBRARIES tp_zlib)

ExternalProject_Add(ep_tiff
    SOURCE_DIR ${SDKROOT}/libtiff
    BINARY_DIR ${TP_DIR}/tiff
    DEPENDS ep_zlib ep_jpeg
    CMAKE_ARGS ${TP_CMAKE_ARGS} ${TP_ZLIB_ARGS}
        -DJPEG_INCLUDE_DIR=${SDKROOT}/libjpeg-turbo/src
        -DJPEG_LIBRARY=${TP_JPEG_LIB}
        -DCMAKE_C_STANDARD_INCLUDE_DIRECTORIES=${TP_DIR}/jpeg
        -Dtiff-tools=OFF
        -Dtiff-tests=OFF
        -Dtiff-contrib=OFF
        -Dtiff-docs=OFF
        -Dtiff-install=OFF
        -Dcxx=OFF
        -Dzlib=ON
        -Djpeg=ON
        -Dold-jpeg=OFF
        -Djpeg12=OFF
        -Dpixarlog=ON
        -Dlzma=OFF
        -Dzstd=OFF
        -Dwebp=OFF
        -Djbig=OFF
        -Dlerc=OFF
        -Dlibdeflate=OFF
    BUILD_COMMAND ${CMAKE_COMMAND} --build . --target tiff
    INSTALL_COMMAND ""
    BUILD_BYPRODUCTS ${TP_TIFF_LIB}
  )
tp_import(tp_tiff ep_tiff ${TP_TIFF_LIB}
    ${TP_DIR}/tiff/libtiff ${SDKROOT}/libtiff/libtiff)
set_property(TARGET tp_tiff PROPERTY INTERFACE_LINK_LIBRARIES tp_jpeg tp_zlib)
