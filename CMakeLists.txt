cmake_minimum_required(VERSION 3.20)
project(macOS-for-Windows VERSION 1.0.18 LANGUAGES CXX)
if(NOT WIN32 OR NOT MSVC)
  message(FATAL_ERROR "Configure on Windows with MSVC.")
endif()
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
include(FetchContent)
set(JSON_BuildTests OFF CACHE BOOL "" FORCE)
FetchContent_Declare(nlohmann_json
  GIT_REPOSITORY https://github.com/nlohmann/json.git
  GIT_TAG 9cca280a4d0ccf0c08f47a99aa71d1b0e52f8d03)
FetchContent_MakeAvailable(nlohmann_json)
enable_language(RC)
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS src/app.ico)
configure_file(src/Version.rc.in Version.rc @ONLY)
add_executable(macOS-for-Windows WIN32
  src/main.cpp src/MonitorManager.cpp src/TaskbarController.cpp src/WindowTracker.cpp
  src/Renderer.cpp src/Overlay.cpp src/Launcher.cpp src/InstalledApps.cpp src/Media.cpp src/Config.cpp src/ShellPins.cpp
  src/WindowAnimator.cpp src/Glass.cpp src/Weather.cpp src/TrayOverflow.cpp app.manifest "${CMAKE_CURRENT_BINARY_DIR}/Version.rc")
set_source_files_properties("${CMAKE_CURRENT_BINARY_DIR}/Version.rc" PROPERTIES
  OBJECT_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/src/app.ico")
target_include_directories(macOS-for-Windows PRIVATE src)
target_compile_features(macOS-for-Windows PRIVATE cxx_std_20)
target_compile_definitions(macOS-for-Windows PRIVATE UNICODE _UNICODE NOMINMAX WIN32_LEAN_AND_MEAN
  _WIN32_WINNT=0x0A00 WINVER=0x0A00)
target_compile_options(macOS-for-Windows PRIVATE "$<$<COMPILE_LANGUAGE:CXX>:/W4;/EHsc;/permissive-;/utf-8;/bigobj>")
target_link_libraries(macOS-for-Windows PRIVATE nlohmann_json::nlohmann_json
  d3d11 d3dcompiler dxgi d2d1 dcomp dwrite dwmapi windowscodecs shcore shell32 shlwapi
  advapi32 comctl32 ole32 oleaut32 uuid user32 gdi32 powrprof windowsapp winhttp delayimp)
target_link_options(macOS-for-Windows PRIVATE /DELAYLOAD:d3d11.dll /DELAYLOAD:d2d1.dll
  /DELAYLOAD:dcomp.dll /DELAYLOAD:dwrite.dll /DELAYLOAD:dwmapi.dll /DELAYLOAD:shell32.dll /DELAYLOAD:winhttp.dll)
install(TARGETS macOS-for-Windows RUNTIME DESTINATION ".")
enable_testing()
add_executable(StartupChecks tests/Startup.cpp)
target_include_directories(StartupChecks PRIVATE src)
target_compile_features(StartupChecks PRIVATE cxx_std_20)
target_compile_definitions(StartupChecks PRIVATE UNICODE _UNICODE NOMINMAX WIN32_LEAN_AND_MEAN _WIN32_WINNT=0x0A00)
target_compile_options(StartupChecks PRIVATE /W4 /EHsc /permissive- /utf-8)
target_link_libraries(StartupChecks PRIVATE advapi32 ole32)
add_test(NAME StartupChecks COMMAND StartupChecks)
add_test(NAME NativeChecks COMMAND macOS-for-Windows --self-test)
set(CPACK_GENERATOR NSIS)
set(CPACK_VERBATIM_VARIABLES TRUE)
set(CPACK_PACKAGE_NAME "macOS-for-Windows")
set(CPACK_PACKAGE_VENDOR "macOS-for-Windows")
set(CPACK_PACKAGE_INSTALL_DIRECTORY "macOS-for-Windows")
set(CPACK_PACKAGE_FILE_NAME "macOS-for-Windows-Setup")
set(CPACK_NSIS_INSTALL_ROOT "$PROGRAMFILES64")
set(CPACK_NSIS_DISPLAY_NAME "macOS-for-Windows")
set(CPACK_NSIS_MUI_ICON "${CMAKE_CURRENT_SOURCE_DIR}/src/app.ico")
set(CPACK_NSIS_MUI_UNIICON "${CMAKE_CURRENT_SOURCE_DIR}/src/app.ico")
set(CPACK_NSIS_EXECUTABLES_DIRECTORY ".")
set(CPACK_PACKAGE_EXECUTABLES "macOS-for-Windows" "macOS-for-Windows")
set(CPACK_RESOURCE_FILE_LICENSE "${nlohmann_json_SOURCE_DIR}/LICENSE.MIT")
set(CPACK_NSIS_EXTRA_INSTALL_COMMANDS [=[
  MessageBox MB_YESNO|MB_DEFBUTTON2 "Запускать macOS-for-Windows при входе в Windows для текущего пользователя?" /SD IDNO IDNO skipStartup
  SetRegView 64
  WriteRegStr HKCU "Software\Microsoft\Windows\CurrentVersion\Run" "macOS-for-Windows" '"$INSTDIR\macOS-for-Windows.exe"'
  SetRegView lastused
  skipStartup:
]=])
set(CPACK_NSIS_EXTRA_UNINSTALL_COMMANDS [=[
  ClearErrors
  ExecWait '"$INSTDIR\macOS-for-Windows.exe" --quit' $0
  IfErrors closeFailed
  StrCmp $0 0 +3
  closeFailed:
    MessageBox MB_ICONSTOP "Перед удалением закройте macOS-for-Windows." /SD IDOK
    Abort
  SetRegView 64
  ReadRegStr $0 HKCU "Software\Microsoft\Windows\CurrentVersion\Run" "macOS-for-Windows"
  StrCmp $0 '"$INSTDIR\macOS-for-Windows.exe"' 0 +2
  DeleteRegValue HKCU "Software\Microsoft\Windows\CurrentVersion\Run" "macOS-for-Windows"
  ReadRegStr $0 HKLM "Software\Microsoft\Windows\CurrentVersion\Run" "macOS-for-Windows"
  StrCmp $0 '"$INSTDIR\macOS-for-Windows.exe"' 0 +2
  DeleteRegValue HKLM "Software\Microsoft\Windows\CurrentVersion\Run" "macOS-for-Windows"
  SetRegView lastused
]=])
include(CPack)
