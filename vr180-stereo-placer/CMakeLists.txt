cmake_minimum_required(VERSION 3.16)
project(vr180_stereo_placer C)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)

option(VR180_BUILD_OFX "Build OpenFX 32-bit float plugin" ON)
option(VR180_BUILD_FREI0R "Build frei0r 8-bit plugin" OFF)
option(VR180_NO_BYTE_DEPTH "Disable 8-bit pixel depth negotiation in OFX plugin" OFF)
set(OFX_INCLUDE_DIR "${CMAKE_SOURCE_DIR}/openfx/include" CACHE PATH "Path to OpenFX include directory")

if(VR180_BUILD_OFX)
    if(NOT EXISTS "${OFX_INCLUDE_DIR}/ofxImageEffect.h")
        message(FATAL_ERROR "OpenFX headers not found at ${OFX_INCLUDE_DIR}. Clone https://github.com/AcademySoftwareFoundation/openfx.git or pass -DOFX_INCLUDE_DIR=...")
    endif()

    add_library(VR180StereoPlacer MODULE ofx/vr180_stereo_place_ofx.c)
    target_include_directories(VR180StereoPlacer PRIVATE "${OFX_INCLUDE_DIR}")
    target_compile_options(VR180StereoPlacer PRIVATE -O3 -Wall -Wextra -fvisibility=hidden)
    if(VR180_NO_BYTE_DEPTH)
        target_compile_definitions(VR180StereoPlacer PRIVATE VR180_NO_BYTE_DEPTH)
    endif()

    set_target_properties(VR180StereoPlacer PROPERTIES
        PREFIX ""
        OUTPUT_NAME "VR180StereoPlacer"
        SUFFIX ".ofx"
    )

    if(WIN32)
        set(OFX_ARCH_DIR "Win64")
        target_link_options(VR180StereoPlacer PRIVATE -static-libgcc)
    elseif(APPLE)
        set(OFX_ARCH_DIR "MacOS")
        target_link_libraries(VR180StereoPlacer PRIVATE m pthread)
    else()
        set(OFX_ARCH_DIR "Linux-x86-64")
        target_link_libraries(VR180StereoPlacer PRIVATE m pthread)
    endif()

    set_target_properties(VR180StereoPlacer PROPERTIES
        LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/VR180StereoPlacer.ofx.bundle/Contents/${OFX_ARCH_DIR}"
        RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/VR180StereoPlacer.ofx.bundle/Contents/${OFX_ARCH_DIR}"
    )
endif()

if(VR180_BUILD_FREI0R)
    add_library(vr180_stereo_place MODULE frei0r/vr180_stereo_place.c)
    set_target_properties(vr180_stereo_place PROPERTIES PREFIX "")
    if(WIN32)
        target_compile_definitions(vr180_stereo_place PRIVATE FREI0R_PLUGIN)
    else()
        target_link_libraries(vr180_stereo_place PRIVATE m)
    endif()
endif()
