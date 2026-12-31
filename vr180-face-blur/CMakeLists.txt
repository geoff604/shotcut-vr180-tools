cmake_minimum_required(VERSION 3.16)
project(vr180_face_blur C ASM)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_EXTENSIONS ON)
if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE Release)
endif()
if(MSVC)
    message(FATAL_ERROR "This plugin needs GCC or Clang (on Windows: MinGW-w64).")
endif()

set(OFX_INCLUDE_DIR "${CMAKE_SOURCE_DIR}/openfx/include" CACHE PATH "Path to OpenFX include directory")
if(NOT EXISTS "${OFX_INCLUDE_DIR}/ofxImageEffect.h")
    message(FATAL_ERROR "OpenFX headers not found at ${OFX_INCLUDE_DIR}. Clone https://github.com/AcademySoftwareFoundation/openfx.git or pass -DOFX_INCLUDE_DIR=...")
endif()

file(GLOB ENGINE_SOURCES CONFIGURE_DEPENDS src/*.c)
add_library(engine OBJECT ${ENGINE_SOURCES} src/models.S)
set_target_properties(engine PROPERTIES POSITION_INDEPENDENT_CODE ON)
set_source_files_properties(src/models.S PROPERTIES
    COMPILE_OPTIONS "-Wa,-I${CMAKE_SOURCE_DIR}"
    OBJECT_DEPENDS "${CMAKE_SOURCE_DIR}/models/yunet.fbw;${CMAKE_SOURCE_DIR}/models/sface.fbw")
add_library(VR180FaceBlur MODULE ofx/vr180_face_blur_ofx.c $<TARGET_OBJECTS:engine>)
target_include_directories(VR180FaceBlur PRIVATE "${OFX_INCLUDE_DIR}")
foreach(target engine VR180FaceBlur)
    target_compile_options(${target} PRIVATE $<$<COMPILE_LANGUAGE:C>:-O3 -Wall -Wextra -fvisibility=hidden>)
    if(WIN32 AND CMAKE_C_COMPILER_ID STREQUAL "GNU")
        # GCC does not align 32-byte stack slots on Windows
        target_compile_options(${target} PRIVATE $<$<COMPILE_LANGUAGE:C>:-Wa,-muse-unaligned-vector-move>)
    endif()
endforeach()

if(WIN32)
    set(OFX_ARCH_DIR "Win64")
    target_link_options(VR180FaceBlur PRIVATE -static)
elseif(APPLE)
    set(OFX_ARCH_DIR "MacOS")
else()
    set(OFX_ARCH_DIR "Linux-x86-64")
    target_link_libraries(VR180FaceBlur PRIVATE m)
endif()
set(BUNDLE "${CMAKE_BINARY_DIR}/VR180FaceBlur.ofx.bundle/Contents")
set_target_properties(VR180FaceBlur PROPERTIES
    PREFIX "" OUTPUT_NAME "VR180FaceBlur" SUFFIX ".ofx"
    LIBRARY_OUTPUT_DIRECTORY "${BUNDLE}/${OFX_ARCH_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${BUNDLE}/${OFX_ARCH_DIR}")
configure_file(ofx/Info.plist "${BUNDLE}/Info.plist" COPYONLY)
configure_file(LICENSE "${BUNDLE}/Resources/LICENSE" COPYONLY)
configure_file(THIRD_PARTY_NOTICES.md "${BUNDLE}/Resources/THIRD_PARTY_NOTICES.md" COPYONLY)

# Engine library for tests/test_engine.py
find_package(Threads REQUIRED)
add_library(fbtest SHARED EXCLUDE_FROM_ALL tests/bench_lib.c $<TARGET_OBJECTS:engine>)
target_include_directories(fbtest PRIVATE src)
target_link_libraries(fbtest PRIVATE Threads::Threads)
if(WIN32)
    target_link_options(fbtest PRIVATE -static)
endif()
