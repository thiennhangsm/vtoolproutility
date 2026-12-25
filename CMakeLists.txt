cmake_minimum_required(VERSION 3.20)
project(VToolProMD LANGUAGES CXX RC)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

add_executable(V-Tool-Pro-MDM-Bypass WIN32
    src/main.cpp
    src/WinUtil.cpp
    src/AppPaths.cpp
    src/HttpClient.cpp
    src/ZipUtil.cpp
    src/VToolServices.cpp
    src/ToolRunner.cpp
    src/ToolPaths.cpp
    src/MdmKitInstaller.cpp
    src/VToolDialog.cpp
    src/MainWindow.cpp
    src/Theme.cpp
    src/AutoUpdater.cpp
    src/vtool_usb/util.cpp
    src/vtool_usb/protect.cpp
    src/vtool_usb/plist_mini.cpp
    src/vtool_usb/tweaks.cpp
    src/vtool_usb/backup.cpp
    src/vtool_usb/device.cpp
    src/vtool_usb/dl.cpp
    src/vtool_usb/restore.cpp
    src/vtool_usb/app.cpp
    src/vtool_usb/airtraffic.cpp
    src/vtool_usb/extra_tools.cpp
    src/vtool_usb/notify.cpp
    src/vtool_usb/autosign.cpp
    resources.rc
)

target_include_directories(V-Tool-Pro-MDM-Bypass PRIVATE include src/vtool_usb ${CMAKE_SOURCE_DIR})

target_compile_definitions(V-Tool-Pro-MDM-Bypass PRIVATE
    UNICODE _UNICODE NOMINMAX WIN32_LEAN_AND_MEAN
)

target_link_libraries(V-Tool-Pro-MDM-Bypass PRIVATE
    gdiplus
    winhttp
    comctl32
    shell32
    ole32
    oleaut32
    uuid
    dwmapi
    uxtheme
    shlwapi
    ws2_32
    secur32
    crypt32
    advapi32
    ncrypt
    wininet
    bcrypt
)

if(MSVC)
    target_compile_options(V-Tool-Pro-MDM-Bypass PRIVATE /utf-8 /W4 /permissive- /guard:cf)
    set_target_properties(V-Tool-Pro-MDM-Bypass PROPERTIES
        OUTPUT_NAME "V-Tool Pro Utility V4.0"
        LINK_FLAGS "/GUARD:CF /DEBUG:NONE /OPT:REF /OPT:ICF /NXCOMPAT /DYNAMICBASE /HIGHENTROPYVA /MANIFEST:EMBED /MANIFESTINPUT:\"${CMAKE_SOURCE_DIR}/app.manifest\" /MANIFESTUAC:\"level='requireAdministrator' uiAccess='false'\""
    )
endif()
