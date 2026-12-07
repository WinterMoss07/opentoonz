# Prebuilt third party packages, built once by
# https://github.com/WinterMoss07/opentoonz-thirdparty (see its README for the
# build parameters). Each package is downloaded at configure time, checked
# against its SHA-256 and extracted to OT_THIRDPARTY_DIR, once.
#
# To update a package: publish a new release there, then change its tag and
# hash here (the hash is in the release's SHA256SUMS).

set(OT_TP_URL "https://github.com/WinterMoss07/opentoonz-thirdparty/releases/download")

# Qt 5.15 with the WinTab / Windows Ink switch, MSVC 2019 x64
set(OT_TP_QT_TAG     qt-5.15.19-2)
set(OT_TP_QT_NAME    qt-5.15.19-wintab-msvc2019_64)
set(OT_TP_QT_SHA256  6b1ecbacc5fcea6fcde4b94e27c0c29280dda0e8a03f96addb65ecfd5f852fd8)

# zlib-ng, libdeflate, zstd, libjpeg-turbo, libpng, libtiff, tinyexr and the
# Boost headers, static, /MD
set(OT_TP_LIBS_TAG    libs-2)
set(OT_TP_LIBS_NAME   libs-msvc2019_64)
set(OT_TP_LIBS_SHA256 988a929ef5a353a4add323053b5b549738983d5a754379e2be8a4204d31c2dab)

# ffmpeg.exe and ffprobe.exe, shipped in the ffmpeg folder of the package
set(OT_TP_FFMPEG_TAG    ffmpeg-9.1-1)
set(OT_TP_FFMPEG_NAME   ffmpeg-9.1-win64)
set(OT_TP_FFMPEG_SHA256 b6dd6c70e9c416e784f0ed8b6a58c7e17f32d6eed34ad9797640798867378125)

set(OT_THIRDPARTY_DIR "${SDKROOT}/prebuilt" CACHE PATH
    "Where the prebuilt third party packages are extracted")

# Downloads and extracts the package <name>.7z of release <tag> unless it is
# already there; sets <var> to its folder.
function(ot_fetch_package var tag name sha256)
    set(dir ${OT_THIRDPARTY_DIR}/${name})
    set(stamp ${dir}/.sha256)
    if(EXISTS ${stamp})
        file(READ ${stamp} have)
    endif()
    if(NOT have STREQUAL sha256)
        set(archive ${OT_THIRDPARTY_DIR}/${name}.7z)
        message(STATUS "Downloading ${name}")
        file(DOWNLOAD ${OT_TP_URL}/${tag}/${name}.7z ${archive}
            EXPECTED_HASH SHA256=${sha256}
            TLS_VERIFY ON
            STATUS status)
        list(GET status 0 code)
        if(NOT code EQUAL 0)
            file(REMOVE ${archive})
            message(FATAL_ERROR "Cannot download ${name}: ${status}")
        endif()
        file(REMOVE_RECURSE ${dir})
        file(ARCHIVE_EXTRACT INPUT ${archive} DESTINATION ${OT_THIRDPARTY_DIR})
        file(REMOVE ${archive})
        if(NOT EXISTS ${dir})
            message(FATAL_ERROR "${name}.7z did not contain the folder ${name}")
        endif()
        file(WRITE ${stamp} ${sha256})
    endif()
    set(${var} ${dir} PARENT_SCOPE)
endfunction()

if(NOT MSVC)
    message(FATAL_ERROR "The prebuilt third party packages are for MSVC (Windows x64) only")
endif()

file(MAKE_DIRECTORY ${OT_THIRDPARTY_DIR})
ot_fetch_package(OT_TP_QT_DIR ${OT_TP_QT_TAG} ${OT_TP_QT_NAME} ${OT_TP_QT_SHA256})
ot_fetch_package(OT_TP_LIBS_DIR ${OT_TP_LIBS_TAG} ${OT_TP_LIBS_NAME} ${OT_TP_LIBS_SHA256})
ot_fetch_package(OT_TP_FFMPEG_DIR ${OT_TP_FFMPEG_TAG} ${OT_TP_FFMPEG_NAME} ${OT_TP_FFMPEG_SHA256})
