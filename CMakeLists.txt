cmake_minimum_required(VERSION 3.16)
project(FanPin VERSION 1.0.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTORCC ON)
set(CMAKE_AUTOUIC OFF)

find_package(Qt6 REQUIRED COMPONENTS Core Gui Widgets Network DBus)
find_package(X11 REQUIRED)

find_library(XCOMPOSITE_LIB Xcomposite)
if(XCOMPOSITE_LIB)
    message(STATUS "FanPin: XComposite per-window capture enabled (${XCOMPOSITE_LIB})")
endif()

if(NOT X11_XTest_FOUND)
    find_library(X11_XTest_LIB Xtst REQUIRED)
endif()

# Optional native ONNX Runtime (enables PP-OCRv4 C++ offline OCR)
set(ONNXRUNTIME_ROOT "" CACHE PATH "Path to ONNX Runtime directory containing include/ and lib/")
set(FANPIN_HAS_ORT OFF)
if(ONNXRUNTIME_ROOT AND (EXISTS "${ONNXRUNTIME_ROOT}/include/onnxruntime_cxx_api.h" OR EXISTS "${ONNXRUNTIME_ROOT}/include/core/session/onnxruntime_cxx_api.h"))
    find_library(ORT_LIB onnxruntime PATHS "${ONNXRUNTIME_ROOT}/lib" NO_DEFAULT_PATH REQUIRED)
    set(FANPIN_HAS_ORT ON)
    message(STATUS "FanPin: Native ONNX Runtime enabled (${ORT_LIB})")
else()
    find_path(ORT_INC onnxruntime_cxx_api.h PATHS /usr/include /usr/local/include /usr/include/onnxruntime)
    find_library(ORT_LIB onnxruntime PATHS /usr/lib /usr/local/lib /usr/lib/x86_64-linux-gnu)
    if(ORT_INC AND ORT_LIB)
        set(FANPIN_HAS_ORT ON)
        message(STATUS "FanPin: System ONNX Runtime enabled (${ORT_LIB})")
    else()
        message(STATUS "FanPin: ONNX Runtime not found; building with Tesseract fallback only")
    endif()
endif()

set(FANPIN_CORE_SOURCES
    src/core/reliability.h
    src/core/reliability.cpp
    src/core/platform.h
    src/core/platform.cpp
    src/core/config.h
    src/core/config.cpp
    src/core/clipboard.h
    src/core/clipboard.cpp
    src/annotation/annotation_engine.h
    src/annotation/annotation_engine.cpp
    src/capture/stitcher.h
    src/capture/stitcher.cpp
    src/capture/ui_detector.h
    src/capture/ui_detector.cpp
    src/ocr/ocr_engine.h
    src/ocr/ocr_engine.cpp
    src/ocr/qr_decoder.h
    src/ocr/qr_decoder.cpp
    src/recorder/screen_recorder.h
    src/recorder/screen_recorder.cpp
    src/ui/theme.h
    src/ui/theme.cpp
    src/ui/icons.h
    src/ui/icons.cpp
    src/x11/x11_helper.h
    src/x11/x11_helper.cpp
    src/x11/global_hotkeys.h
    src/x11/global_hotkeys.cpp
)

add_library(fanpin_core STATIC ${FANPIN_CORE_SOURCES})
target_include_directories(fanpin_core PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src ${X11_INCLUDE_DIR})
target_link_libraries(fanpin_core PUBLIC
    Qt6::Core
    Qt6::Gui
    Qt6::Widgets
    Qt6::Network
    Qt6::DBus
    ${X11_LIBRARIES}
    ${X11_XTest_LIB}
)
if(XCOMPOSITE_LIB)
    target_compile_definitions(fanpin_core PUBLIC FANPIN_USE_XCOMPOSITE=1)
    target_link_libraries(fanpin_core PUBLIC ${XCOMPOSITE_LIB})
endif()

if(FANPIN_HAS_ORT)
    target_compile_definitions(fanpin_core PUBLIC FANPIN_USE_ONNXRUNTIME=1)
    if(ONNXRUNTIME_ROOT)
        target_include_directories(fanpin_core PUBLIC "${ONNXRUNTIME_ROOT}/include" "${ONNXRUNTIME_ROOT}/include/core/session")
        set(CMAKE_INSTALL_RPATH "${ONNXRUNTIME_ROOT}/lib")
        set(CMAKE_BUILD_RPATH "${ONNXRUNTIME_ROOT}/lib")
    else()
        target_include_directories(fanpin_core PUBLIC "${ORT_INC}")
    endif()
    target_link_libraries(fanpin_core PUBLIC "${ORT_LIB}")
endif()


find_path(ZBAR_INCLUDE_DIR zbar.h PATHS /usr/include /usr/local/include)
find_library(ZBAR_LIB zbar PATHS /usr/lib /usr/local/lib /usr/lib/x86_64-linux-gnu)
if(ZBAR_INCLUDE_DIR AND ZBAR_LIB)
    target_compile_definitions(fanpin_core PUBLIC FANPIN_USE_ZBAR=1)
    target_include_directories(fanpin_core PUBLIC "${ZBAR_INCLUDE_DIR}")
    target_link_libraries(fanpin_core PUBLIC "${ZBAR_LIB}")
    message(STATUS "FanPin: Native ZBar QR decoder enabled (${ZBAR_LIB})")
else()
    message(STATUS "FanPin: libzbar not found; QR decoding disabled")
endif()

set(FANPIN_UI_SOURCES
    src/ui/components.h
    src/ui/components.cpp
    src/ui/toolbar.h
    src/ui/toolbar.cpp
    src/ui/settings_dialog.h
    src/ui/settings_dialog.cpp
    src/ocr/ocr_dialog.h
    src/ocr/ocr_dialog.cpp
    src/ocr/qr_dialog.h
    src/ocr/qr_dialog.cpp
    src/pin/pin_window.h
    src/pin/pin_window.cpp
    src/capture/overlay.h
    src/capture/overlay.cpp
    src/capture/long_capture.h
    src/capture/long_capture.cpp
    src/recorder/recorder_overlay.h
    src/recorder/recorder_overlay.cpp
    src/app_controller.h
    src/app_controller.cpp
    src/ui/ui_assets.qrc
    src/main.cpp
)

add_executable(fanpin ${FANPIN_UI_SOURCES})
target_link_libraries(fanpin PRIVATE fanpin_core)

find_package(LayerShellQt QUIET)
if(LayerShellQt_FOUND)
    target_compile_definitions(fanpin PRIVATE FANPIN_USE_LAYERSHELLQT=1)
    target_link_libraries(fanpin PRIVATE LayerShellQt::Interface)
    message(STATUS "FanPin: LayerShellQt overlay support enabled")
endif()

install(TARGETS fanpin RUNTIME DESTINATION bin)

enable_testing()
add_executable(fanpin_tests tests/test_core.cpp)
target_link_libraries(fanpin_tests PRIVATE fanpin_core)
add_test(NAME fanpin_core_tests COMMAND fanpin_tests)
