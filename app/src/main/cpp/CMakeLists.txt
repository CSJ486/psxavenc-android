cmake_minimum_required(VERSION 3.22.1)
project(psxavenc_android C)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS OFF)

# Option 1: Per-ABI custom FFmpeg produced by scripts/build_ffmpeg_android.sh
set(FFMPEG_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/ffmpeg/${ANDROID_ABI}")
set(FFMPEG_INCLUDE_DIR "${FFMPEG_ROOT}/include")
set(FFMPEG_LIB_DIR "${FFMPEG_ROOT}/lib")

set(USE_LOCAL_FFMPEG OFF)
if(EXISTS "${FFMPEG_INCLUDE_DIR}/libavformat/avformat.h")
    set(USE_LOCAL_FFMPEG ON)
    message(STATUS "psxavenc: Using local cross-compiled FFmpeg at ${FFMPEG_ROOT}")

    function(import_ffmpeg_lib LIB_NAME)
        set(SO_PATH "${FFMPEG_LIB_DIR}/lib${LIB_NAME}.so")
        set(A_PATH "${FFMPEG_LIB_DIR}/lib${LIB_NAME}.a")

        if(EXISTS "${SO_PATH}")
            add_library(ffmpeg_${LIB_NAME} SHARED IMPORTED)
            set_target_properties(ffmpeg_${LIB_NAME} PROPERTIES
                IMPORTED_LOCATION "${SO_PATH}"
                INTERFACE_INCLUDE_DIRECTORIES "${FFMPEG_INCLUDE_DIR}"
            )
        elseif(EXISTS "${A_PATH}")
            add_library(ffmpeg_${LIB_NAME} STATIC IMPORTED)
            set_target_properties(ffmpeg_${LIB_NAME} PROPERTIES
                IMPORTED_LOCATION "${A_PATH}"
                INTERFACE_INCLUDE_DIRECTORIES "${FFMPEG_INCLUDE_DIR}"
            )
        else()
            message(FATAL_ERROR "Missing lib${LIB_NAME}.so/.a in ${FFMPEG_LIB_DIR}")
        endif()
    endfunction()

    import_ffmpeg_lib(avutil)
    import_ffmpeg_lib(swresample)
    import_ffmpeg_lib(swscale)
    import_ffmpeg_lib(avcodec)
    import_ffmpeg_lib(avformat)
    set(FFMPEG_LINK_LIBS
        ffmpeg_avformat
        ffmpeg_avcodec
        ffmpeg_swscale
        ffmpeg_swresample
        ffmpeg_avutil
    )
else()
    # Option 2: Prebuilt FFmpeg Android AAR via Gradle Prefab (io.github.yearsyan:ffmpeg-standard)
    message(STATUS "psxavenc: Resolving FFmpeg via Android Prefab package")
    find_package(ffmpeg REQUIRED CONFIG)
    set(FFMPEG_LINK_LIBS ffmpeg::ffmpeg)
endif()

# Static library: libpsxav (standard engine)
add_library(psxav STATIC
    libpsxav/adpcm.c
    libpsxav/cdrom.c
    libpsxav/libpsxav.h
)

target_include_directories(psxav PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/libpsxav"
)

target_compile_definitions(psxav PRIVATE
    _POSIX_C_SOURCE=201112L
)

target_compile_options(psxav PRIVATE
    -O3
    -ffp-contract=fast
    -funroll-loops
    -fno-math-errno
    -fno-trapping-math
    -fomit-frame-pointer
    -fPIC
    -Wall
)

if(ANDROID_ABI STREQUAL "armeabi-v7a")
    target_compile_options(psxav PRIVATE -mfpu=neon -mfloat-abi=softfp)
elseif(ANDROID_ABI STREQUAL "arm64-v8a")
    target_compile_options(psxav PRIVATE -march=armv8-a+simd)
endif()

# Static library: libpsxav_hd (psxavenc-hd dedicated engine)
add_library(psxav_hd STATIC
    psxavenc-hd/libpsxav/adpcm.c
    psxavenc-hd/libpsxav/cdrom.c
    psxavenc-hd/libpsxav/libpsxav.h
)

target_include_directories(psxav_hd PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/psxavenc-hd/libpsxav"
)

target_compile_definitions(psxav_hd PRIVATE
    _POSIX_C_SOURCE=201112L
)

target_compile_options(psxav_hd PRIVATE
    -O3
    -ffp-contract=fast
    -funroll-loops
    -fno-math-errno
    -fno-trapping-math
    -fomit-frame-pointer
    -fPIC
    -Wall
)

if(ANDROID_ABI STREQUAL "armeabi-v7a")
    target_compile_options(psxav_hd PRIVATE -mfpu=neon -mfloat-abi=softfp)
elseif(ANDROID_ABI STREQUAL "arm64-v8a")
    target_compile_options(psxav_hd PRIVATE -march=armv8-a+simd)
endif()

find_library(ANDROID_LOG_LIB log)
find_library(ZLIB_LIB z)

# Configure dual native engine targets:
# 1. psxavenc (libpsxavenc.so) - Standard WonderfulToolchain engine (cpp/psxavenc + cpp/libpsxav)
# 2. psxavenc_hd (libpsxavenc_hd.so) - Dedicated High-Definition engine (cpp/psxavenc-hd)
function(configure_psxavenc_target TARGET_NAME BUILD_HD_FLAG)
    if(BUILD_HD_FLAG)
        add_library(${TARGET_NAME} SHARED
            psxavenc-hd/psxavenc/cdrom.c
            psxavenc-hd/psxavenc/decoding.c
            psxavenc-hd/psxavenc/filefmt.c
            psxavenc-hd/psxavenc/mdec.c
            psxavenc-hd/psxavenc/psxavenc.c
            psxavenc/psx_converter.c
            psxavenc_jni.c
        )

        target_include_directories(${TARGET_NAME} PRIVATE
            "${CMAKE_CURRENT_SOURCE_DIR}"
            "${CMAKE_CURRENT_SOURCE_DIR}/psxavenc-hd/psxavenc"
            "${CMAKE_CURRENT_SOURCE_DIR}/psxavenc-hd/libpsxav"
        )

        target_compile_definitions(${TARGET_NAME} PRIVATE
            _POSIX_C_SOURCE=201112L
            PSXAVENC_ANDROID=1
            PSXAVENC_BUILD_HD=1
        )
        set(ENGINE_PSXAV_LIB psxav_hd)
    else()
        add_library(${TARGET_NAME} SHARED
            psxavenc/args.c
            psxavenc/decoding.c
            psxavenc/filefmt.c
            psxavenc/main.c
            psxavenc/mdec.c
            psxavenc/psx_converter.c
            psxavenc_jni.c
        )

        target_include_directories(${TARGET_NAME} PRIVATE
            "${CMAKE_CURRENT_SOURCE_DIR}"
            "${CMAKE_CURRENT_SOURCE_DIR}/psxavenc"
            "${CMAKE_CURRENT_SOURCE_DIR}/libpsxav"
        )

        target_compile_definitions(${TARGET_NAME} PRIVATE
            _POSIX_C_SOURCE=201112L
            PSXAVENC_ANDROID=1
            PSXAVENC_BUILD_STANDARD=1
            VERSION="android"
        )
        set(ENGINE_PSXAV_LIB psxav)
    endif()

    if(USE_LOCAL_FFMPEG)
        target_include_directories(${TARGET_NAME} PRIVATE "${FFMPEG_INCLUDE_DIR}")
    endif()

    target_compile_options(${TARGET_NAME} PRIVATE
        -O3
        -ffp-contract=fast
        -funroll-loops
        -fvectorize
        -fno-math-errno
        -fno-trapping-math
        -fomit-frame-pointer
        -fPIC
        -Wall
        -Wno-unused-function
    )

    if(ANDROID_ABI STREQUAL "armeabi-v7a")
        target_compile_options(${TARGET_NAME} PRIVATE -mfpu=neon -mfloat-abi=softfp)
    elseif(ANDROID_ABI STREQUAL "arm64-v8a")
        target_compile_options(${TARGET_NAME} PRIVATE -march=armv8-a+simd)
    endif()

    # Android 15+ 16KB page-size alignment for native shared libraries
    target_link_options(${TARGET_NAME} PRIVATE
        "-Wl,-z,max-page-size=16384"
    )

    target_link_libraries(${TARGET_NAME} PRIVATE
        ${ENGINE_PSXAV_LIB}
        ${FFMPEG_LINK_LIBS}
        ${ANDROID_LOG_LIB}
        ${ZLIB_LIB}
        m
    )
endfunction()

# Target 1: libpsxavenc.so
configure_psxavenc_target(psxavenc FALSE)

# Target 2: libpsxavenc_hd.so
configure_psxavenc_target(psxavenc_hd TRUE)
