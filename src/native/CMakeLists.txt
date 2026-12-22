cmake_minimum_required(VERSION 3.16)
project(UsbCamStudioNative LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

if(MSVC)
    add_compile_options(/O2 /W3 /EHsc /D_CRT_SECURE_NO_WARNINGS /DUNICODE /D_UNICODE)
else()
    add_compile_options(-O3 -Wall -Wno-unknown-pragmas -DUNICODE -D_UNICODE)
    set(EXTRA_LINK_FLAGS -static-libgcc -static-libstdc++)
endif()

# Real-time H.264 video engine DLL
add_library(UsbCamStudioEngine SHARED
    engine/UsbCamEngine.cpp
    engine/UsbCamEngine.def
)
target_include_directories(UsbCamStudioEngine PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/engine
    ${CMAKE_CURRENT_SOURCE_DIR}/common
    ${CMAKE_CURRENT_SOURCE_DIR}/../protocol
)
target_link_libraries(UsbCamStudioEngine PRIVATE
    mfplat mfuuid mf d3d11 dxgi ws2_32 ole32 oleaut32 uuid
    ${EXTRA_LINK_FLAGS}
)

# Pure-COM DirectShow Virtual Camera DLL
add_library(UsbCamStudioVCam SHARED
    vcam/UsbCamStudioVCam.cpp
    vcam/UsbCamStudioVCam.def
)
target_include_directories(UsbCamStudioVCam PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/vcam
    ${CMAKE_CURRENT_SOURCE_DIR}/engine
    ${CMAKE_CURRENT_SOURCE_DIR}/common
)
target_link_libraries(UsbCamStudioVCam PRIVATE
    strmiids ole32 oleaut32 uuid advapi32 winmm
    ${EXTRA_LINK_FLAGS}
)

# DirectShow Virtual Camera Enumeration & Frame Capture Probe Tool
add_executable(vcam_probe
    ../../tests/vcam_probe/vcam_probe.cpp
)
target_include_directories(vcam_probe PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/common
    ${CMAKE_CURRENT_SOURCE_DIR}/vcam
)
target_link_libraries(vcam_probe PRIVATE
    strmiids ole32 oleaut32 uuid
    ${EXTRA_LINK_FLAGS}
)
