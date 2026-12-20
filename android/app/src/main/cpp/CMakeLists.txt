cmake_minimum_required(VERSION 3.22.1)
project(darkness_android LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)

# Paths relative to android/app/src/main/cpp -> repository root
get_filename_component(REPO_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/../../../../.." ABSOLUTE)
set(SDK_DIR "${REPO_ROOT}/sdk")
set(COMPAT_DIR "${SDK_DIR}/harness/compat")

# Aggressive ARM64 release optimization flags for host runtime
if(CMAKE_ANDROID_ARCH_ABI STREQUAL "arm64-v8a")
    set(ARCH_FLAGS -march=armv8-a+simd)
else()
    set(ARCH_FLAGS "")
endif()

add_library(darkness_android SHARED
    android_platform.cpp
    android_perf.cpp
    android_audio.cpp
    android_input.cpp
    bc_decode.cpp
    jni_bridge.cpp
    ${SDK_DIR}/runtime/gpu/vulkan_api.cpp
    ${SDK_DIR}/runtime/kernel/crypto.cpp
    ${SDK_DIR}/runtime/xex/lzx.cpp
    ${SDK_DIR}/runtime/xex/xex.cpp
    ${SDK_DIR}/runtime/xex/package.cpp
)

target_include_directories(darkness_android PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}
    ${SDK_DIR}/runtime
    ${REPO_ROOT}/src
    ${COMPAT_DIR}
)

target_compile_definitions(darkness_android PRIVATE
    VK_NO_PROTOTYPES
    ANDROID_PORT=1
)

target_compile_options(darkness_android PRIVATE
    ${ARCH_FLAGS}
    -fno-strict-aliasing
    -fvisibility=hidden
    -Wall
    $<$<CONFIG:Release>:-O3>
    $<$<CONFIG:Release>:-fomit-frame-pointer>
    $<$<CONFIG:Release>:-flto=thin>
)

target_link_options(darkness_android PRIVATE
    -Wl,-z,max-page-size=16384  # Android 15+ 16 KB page-size compatibility
    $<$<CONFIG:Release>:-flto=thin>
)

target_link_libraries(darkness_android PRIVATE
    android
    aaudio
    log
    dl
    z
)

# Optional: compile statically recompiled game code into libdarkness_code.so when explicitly enabled.
# Disabled by default so prebuilt jniLibs/arm64-v8a/libdarkness_code.so (from build_game_code.py) never collides.
option(BUILD_GAME_CODE "Compile generated/game into libdarkness_code.so via CMake" OFF)
set(GEN_DIR "${REPO_ROOT}/generated/game" CACHE PATH "Path to xex_recomp generated/game output")
if(BUILD_GAME_CODE AND EXISTS "${GEN_DIR}/ppc_func_mapping.cpp")
    message(STATUS "Found generated game code in ${GEN_DIR}; adding target darkness_code")
    file(GLOB GEN_SOURCES "${GEN_DIR}/ppc_recomp.*.cpp" "${GEN_DIR}/ppc_func_mapping.cpp")
    add_library(darkness_code SHARED ${GEN_SOURCES})
    target_include_directories(darkness_code PRIVATE
        ${SDK_DIR}/runtime
        ${GEN_DIR}
        ${COMPAT_DIR}
    )
    target_compile_definitions(darkness_code PRIVATE PPC_GAME_CODE=1)
    # Match exact PowerPC FP semantics while aggressively optimizing ARM64 codegen
    target_compile_options(darkness_code PRIVATE
        ${ARCH_FLAGS}
        -O2
        -ffp-contract=off
        -fno-math-errno
        -fno-strict-aliasing
        -w
    )
    target_link_options(darkness_code PRIVATE -Wl,-z,max-page-size=16384)
    target_link_libraries(darkness_code PRIVATE darkness_android)
endif()
