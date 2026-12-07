# Third party libraries from the prebuilt libs package (see
# ThirdPartyPackages.cmake), as imported targets (tp_<name>). All are static
# libraries built with /MD.

set(TP_LIB ${OT_TP_LIBS_DIR}/lib)
set(TP_INCLUDE ${OT_TP_LIBS_DIR}/include)

function(tp_import target lib)
    if(NOT EXISTS ${TP_LIB}/${lib})
        message(FATAL_ERROR "${lib} is missing from ${OT_TP_LIBS_DIR}")
    endif()
    add_library(${target} STATIC IMPORTED GLOBAL)
    set_target_properties(${target} PROPERTIES
        IMPORTED_LOCATION ${TP_LIB}/${lib}
        INTERFACE_INCLUDE_DIRECTORIES ${TP_INCLUDE}
        INTERFACE_LINK_LIBRARIES "${ARGN}")
endfunction()

# zlib-ng, built with the zlib API
tp_import(tp_zlib zlibstatic.lib)
tp_import(tp_deflate deflatestatic.lib)
tp_import(tp_zstd zstd_static.lib)
tp_import(tp_jpeg jpeg-static.lib)
tp_import(tp_png libpng16_static.lib tp_zlib)
tp_import(tp_tiff tiff.lib tp_deflate tp_zstd tp_jpeg tp_zlib)
tp_import(tp_tinyexr tinyexr3.lib)

# Boost is used for its headers only
set(Boost_INCLUDE_DIR ${TP_INCLUDE})
