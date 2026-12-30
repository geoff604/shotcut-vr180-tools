cmake_minimum_required(VERSION 3.16)
project(vr180_anaglyph_preview C)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)

option(VR180_BUILD_OFX "Build OpenFX plugin (8/16/32f)" ON)
option(VR180_BUILD_FREI0R "Build frei0r 8-bit fallback plugin" OFF)
set(OFX_INCLUDE_DIR "${CMAKE_SOURCE_DIR}/openfx/include" CACHE PATH "Path to OpenFX include directory")

if(VR180_BUILD_OFX)
    if(NOT EXISTS "${OFX_INCLUDE_DIR}/ofxImageEffect.h")
        message(FATAL_ERROR "OpenFX headers not found at ${OFX_INCLUDE_DIR}. Clone https://github.com/AcademySoftwareFoundation/openfx.git or pass -DOFX_INCLUDE_DIR=...")
    endif()

    add_library(VR180AnaglyphPreview MODULE ofx/vr180_anaglyph_ofx.c)
    target_include_directories(VR180AnaglyphPreview PRIVATE "${OFX_INCLUDE_DIR}" "${CMAKE_SOURCE_DIR}")
    target_compile_options(VR180AnaglyphPreview PRIVATE -O3 -Wall -Wextra -fvisibility=hidden)

    set_target_properties(VR180AnaglyphPreview PROPERTIES
        PREFIX ""
        OUTPUT_NAME "VR180AnaglyphPreview"
        SUFFIX ".ofx"
    )

    if(WIN32)
        set(OFX_ARCH_DIR "Win64")
        target_link_options(VR180AnaglyphPreview PRIVATE -static-libgcc)
    elseif(APPLE)
        set(OFX_ARCH_DIR "MacOS")
        target_link_libraries(VR180AnaglyphPreview PRIVATE m)
    else()
        set(OFX_ARCH_DIR "Linux-x86-64")
        target_link_libraries(VR180AnaglyphPreview PRIVATE m)
    endif()

    set_target_properties(VR180AnaglyphPreview PROPERTIES
        LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/VR180AnaglyphPreview.ofx.bundle/Contents/${OFX_ARCH_DIR}"
        RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/VR180AnaglyphPreview.ofx.bundle/Contents/${OFX_ARCH_DIR}"
    )
endif()

if(VR180_BUILD_FREI0R)
    add_library(vr180_anaglyph_preview MODULE frei0r/vr180_anaglyph_preview.c)
    target_include_directories(vr180_anaglyph_preview PRIVATE "${CMAKE_SOURCE_DIR}")
    set_target_properties(vr180_anaglyph_preview PROPERTIES PREFIX "")
    if(WIN32)
        target_link_options(vr180_anaglyph_preview PRIVATE -static-libgcc)
    else()
        target_link_libraries(vr180_anaglyph_preview PRIVATE m)
    endif()
endif()
