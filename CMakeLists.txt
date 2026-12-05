cmake_minimum_required(VERSION 3.21)

project(WLEDScreenCap VERSION 3.0.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

if(NOT WIN32)
    message(FATAL_ERROR "WLEDScreenCap uses DXGI desktop duplication and only builds on Windows.")
endif()

# Must be set before find_package(Slint): SlintConfig.cmake only provides a default.
set(SLINT_STYLE "fluent-dark" CACHE STRING "Slint widget style")

# Automatically download third-party dependencies (Slint SDK and ok_color.h) when not already present.
set(THIRD_PARTY_DIR "${CMAKE_CURRENT_SOURCE_DIR}/third_party")
set(SLINT_VERSION "1.18.1")
set(SLINT_DIR "${THIRD_PARTY_DIR}/slint")
set(OKLAB_HEADER "${THIRD_PARTY_DIR}/oklab/ok_color.h")

if(NOT EXISTS "${OKLAB_HEADER}")
    message(STATUS "Downloading ok_color.h...")
    file(MAKE_DIRECTORY "${THIRD_PARTY_DIR}/oklab")
    file(DOWNLOAD
        "https://raw.githubusercontent.com/hyperion-project/hyperion.ng/master/dependencies/include/oklab/ok_color.h"
        "${OKLAB_HEADER}"
        EXPECTED_HASH SHA256=29184c7f4bd95d91de836c071eeceae59e538fac5d5960408a7af04075eed8b9
        TLS_VERIFY ON
        STATUS OKLAB_STATUS
    )
    list(GET OKLAB_STATUS 0 OKLAB_CODE)
    if(NOT OKLAB_CODE EQUAL 0)
        file(REMOVE "${OKLAB_HEADER}")
        list(GET OKLAB_STATUS 1 OKLAB_ERR)
        message(FATAL_ERROR "Failed to download ok_color.h: ${OKLAB_ERR}")
    endif()
endif()

if(NOT EXISTS "${SLINT_DIR}/lib/cmake/Slint/SlintConfig.cmake")
    set(SLINT_INSTALLER "${CMAKE_CURRENT_BINARY_DIR}/Slint-cpp-${SLINT_VERSION}-win64-MSVC-AMD64.exe")
    message(STATUS "Downloading Slint ${SLINT_VERSION} C++ SDK...")
    file(DOWNLOAD
        "https://github.com/slint-ui/slint/releases/download/v${SLINT_VERSION}/Slint-cpp-${SLINT_VERSION}-win64-MSVC-AMD64.exe"
        "${SLINT_INSTALLER}"
        EXPECTED_HASH SHA256=eea71789a54982bc1c164d9e1d2c7f00fead1415e9ac396ccb48676f2f66a7a9
        TLS_VERIFY ON
        SHOW_PROGRESS
        STATUS SLINT_STATUS
    )
    list(GET SLINT_STATUS 0 SLINT_CODE)
    if(NOT SLINT_CODE EQUAL 0)
        file(REMOVE "${SLINT_INSTALLER}")
        list(GET SLINT_STATUS 1 SLINT_ERR)
        message(FATAL_ERROR "Failed to download Slint ${SLINT_VERSION}: ${SLINT_ERR}")
    endif()

    message(STATUS "Extracting Slint ${SLINT_VERSION} into ${SLINT_DIR}...")
    file(MAKE_DIRECTORY "${SLINT_DIR}")
    file(TO_NATIVE_PATH "${SLINT_INSTALLER}" SLINT_INSTALLER_NATIVE)
    file(TO_NATIVE_PATH "${SLINT_DIR}" SLINT_DIR_NATIVE)
    set(SLINT_EXTRACT_BAT "${CMAKE_CURRENT_BINARY_DIR}/extract_slint.cmd")
    file(WRITE "${SLINT_EXTRACT_BAT}"
        "@echo off\n"
        "set __COMPAT_LAYER=RunAsInvoker\n"
        "\"${SLINT_INSTALLER_NATIVE}\" /S /D=${SLINT_DIR_NATIVE}\n"
    )
    execute_process(
        COMMAND cmd /c "${SLINT_EXTRACT_BAT}"
        RESULT_VARIABLE SLINT_EXTRACT_RESULT
    )
    file(REMOVE "${SLINT_INSTALLER}" "${SLINT_EXTRACT_BAT}")
    if(NOT SLINT_EXTRACT_RESULT EQUAL 0 OR NOT EXISTS "${SLINT_DIR}/lib/cmake/Slint/SlintConfig.cmake")
        message(FATAL_ERROR "Failed to extract Slint ${SLINT_VERSION} (exit code ${SLINT_EXTRACT_RESULT}).")
    endif()
endif()

list(PREPEND CMAKE_PREFIX_PATH "${SLINT_DIR}")
find_package(Slint 1.18 REQUIRED)

add_executable(WLEDScreenCap WIN32
    src/main.cpp
    src/application.h
    src/controller.cpp
    src/controller.h
    src/host_window.cpp
    src/host_window.h
    src/settings.cpp
    src/settings.h
    src/monitors.cpp
    src/monitors.h
    src/log.cpp
    src/log.h
    src/util.cpp
    src/util.h
    src/frame_exchange.h
    src/capture/capture_engine.cpp
    src/capture/capture_engine.h
    src/capture/duplication.cpp
    src/capture/duplication.h
    src/capture/gpu_device.cpp
    src/capture/gpu_device.h
    src/capture/layout.cpp
    src/capture/layout.h
    src/capture/black_bars.cpp
    src/capture/black_bars.h
    src/capture/resampler.cpp
    src/capture/resampler.h
    src/leds/classic_layout.cpp
    src/leds/classic_layout.h
    src/leds/color_calibration.cpp
    src/leds/color_calibration.h
    src/leds/led_mapper.cpp
    src/leds/led_mapper.h
    src/net/ddp.cpp
    src/net/ddp.h
    src/net/json_lite.cpp
    src/net/json_lite.h
    src/net/wled_api.cpp
    src/net/wled_api.h
    src/net/wled_client.cpp
    src/net/wled_client.h
    src/net/hyperion_client.cpp
    src/net/hyperion_client.h
    src/net/hyperion_proto.cpp
    src/net/hyperion_proto.h
    resources/app.rc
    resources/app.manifest
)

slint_target_sources(WLEDScreenCap ui/main_window.slint)

target_include_directories(WLEDScreenCap PRIVATE src resources third_party/oklab)

target_compile_definitions(WLEDScreenCap PRIVATE
    WIN32_LEAN_AND_MEAN
    NOMINMAX
    UNICODE
    _UNICODE
    _WIN32_WINNT=0x0A00
    APP_VERSION="${PROJECT_VERSION}"
)

if(MSVC)
    target_compile_options(WLEDScreenCap PRIVATE /MP /permissive- /utf-8 /Zc:__cplusplus)
    # Strict warnings for our code only; the Slint-generated sources are noisy at /W4.
    get_target_property(app_sources WLEDScreenCap SOURCES)
    list(FILTER app_sources INCLUDE REGEX "^src/.*\.cpp$")
    set_source_files_properties(${app_sources} PROPERTIES COMPILE_OPTIONS "/W4")
endif()

target_link_libraries(WLEDScreenCap PRIVATE
    Slint::Slint
    d3d11
    dxgi
    d3dcompiler
    ws2_32
    winhttp
    avrt
    comctl32
    shell32
    user32
    advapi32
    ole32
    wtsapi32
    shcore
)

# slint_cpp.dll has to live next to the executable.
add_custom_command(TARGET WLEDScreenCap POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        $<TARGET_RUNTIME_DLLS:WLEDScreenCap> $<TARGET_FILE_DIR:WLEDScreenCap>
    COMMAND_EXPAND_LISTS
)

install(TARGETS WLEDScreenCap RUNTIME DESTINATION .)
install(FILES $<TARGET_RUNTIME_DLLS:WLEDScreenCap> DESTINATION .)

# Self-checks for the protocol encoder, layout and image processing (no GPU or UI needed).
add_executable(wled_selftest
    tests/proto_test.cpp
    src/capture/black_bars.cpp
    src/capture/layout.cpp
    src/capture/resampler.cpp
    src/net/hyperion_proto.cpp
    src/leds/classic_layout.cpp
    src/leds/color_calibration.cpp
    src/leds/led_mapper.cpp
    src/net/ddp.cpp
    src/net/json_lite.cpp
    src/net/wled_api.cpp
    src/util.cpp
)
target_include_directories(wled_selftest PRIVATE src third_party/oklab)
target_link_libraries(wled_selftest PRIVATE winhttp shell32 ole32)
target_compile_definitions(wled_selftest PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX UNICODE _UNICODE)
if(MSVC)
    target_compile_options(wled_selftest PRIVATE /W4 /permissive- /utf-8)
endif()
enable_testing()
add_test(NAME selftest COMMAND wled_selftest ${CMAKE_CURRENT_BINARY_DIR})
