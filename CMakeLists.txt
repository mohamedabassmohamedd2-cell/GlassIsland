cmake_minimum_required(VERSION 3.21)
project(GlassIsland VERSION 0.9.0 LANGUAGES CXX RC)

include(CTest)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
option(GLASSISLAND_WERROR "Treat compiler warnings as errors" OFF)
option(GLASSISLAND_ASAN "Enable AddressSanitizer" OFF)

set(GLASSISLAND_COMPILE_OPTS /W4 /permissive- /utf-8 /EHsc /we4715 /w15262)
if(GLASSISLAND_WERROR)
  list(APPEND GLASSISLAND_COMPILE_OPTS /WX)
endif()
if(GLASSISLAND_ASAN)
  list(APPEND GLASSISLAND_COMPILE_OPTS /fsanitize=address /Zi)
endif()
# Static CRT: no VC++ redistributable needed, fewer DLLs loaded at runtime.
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()

# HLSL shaders are compiled at build time into headers (embedded bytecode),
# so the app never loads the shader compiler DLL at runtime.
find_program(FXC fxc REQUIRED)
set(SHADER_OUT ${CMAKE_CURRENT_BINARY_DIR}/shaders)
file(MAKE_DIRECTORY ${SHADER_OUT})
function(compile_shader name profile)
  add_custom_command(
    OUTPUT ${SHADER_OUT}/${name}.h
    COMMAND ${FXC} /nologo /O3 /T ${profile} /E main /Vn g_${name}
            /Fh ${SHADER_OUT}/${name}.h ${CMAKE_CURRENT_SOURCE_DIR}/shaders/${name}.hlsl
    DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/shaders/${name}.hlsl
    VERBATIM)
endfunction()
compile_shader(GlassVS vs_4_0)
compile_shader(GlassPS ps_4_0)

# The library that restyles Explorer's right-click menus. Its WinUI headers are generated from the
# metadata of the WinUI that ships with Windows (the one Explorer uses), so nothing is downloaded.
file(GLOB WINUI_RUNTIMES "$ENV{SystemRoot}/SystemApps/Microsoft.WindowsAppRuntime.CBS*")
list(SORT WINUI_RUNTIMES COMPARE NATURAL ORDER DESCENDING)
find_file(WINUI_XAML_WINMD Microsoft.UI.Xaml.winmd PATHS ${WINUI_RUNTIMES} NO_DEFAULT_PATH REQUIRED)
get_filename_component(WINUI_DIR ${WINUI_XAML_WINMD} DIRECTORY)
find_program(CPPWINRT cppwinrt REQUIRED)
set(WINUI_GEN ${CMAKE_CURRENT_BINARY_DIR}/winui)
set(WINUI_INPUT)
foreach(name Microsoft.UI.Xaml Microsoft.UI Microsoft.UI.Text Microsoft.Graphics Microsoft.Foundation Microsoft.Web.WebView2.Core Microsoft.Windows.ApplicationModel.Resources)
  if(EXISTS ${WINUI_DIR}/${name}.winmd)
    list(APPEND WINUI_INPUT -in ${WINUI_DIR}/${name}.winmd)
  endif()
endforeach()
add_custom_command(
  OUTPUT ${WINUI_GEN}/winrt/Microsoft.UI.Xaml.h
  COMMAND ${CPPWINRT} ${WINUI_INPUT} -ref sdk -out ${WINUI_GEN}
  VERBATIM)
add_library(GlassIslandMenus SHARED hook/MenuTap.cpp hook/MenuTap.def ${WINUI_GEN}/winrt/Microsoft.UI.Xaml.h)
target_include_directories(GlassIslandMenus PRIVATE ${WINUI_GEN})
target_compile_definitions(GlassIslandMenus PRIVATE UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX _WIN32_WINNT=0x0A00)
target_compile_options(GlassIslandMenus PRIVATE ${GLASSISLAND_COMPILE_OPTS} /bigobj)
target_link_libraries(GlassIslandMenus PRIVATE windowsapp ole32 oleaut32 user32)
set(MENUS_DLL_DIR ${CMAKE_CURRENT_BINARY_DIR}/hook)
set_target_properties(GlassIslandMenus PROPERTIES RUNTIME_OUTPUT_DIRECTORY ${MENUS_DLL_DIR})

add_executable(GlassIsland WIN32
  ${SHADER_OUT}/GlassVS.h
  ${SHADER_OUT}/GlassPS.h
  src/Backdrop.cpp
  src/BackgroundTasks.cpp
  src/Dock.cpp
  src/DockRender.cpp
  src/Gpu.cpp
  src/Privacy.cpp
  src/Installer.cpp
  src/SettingsWindow.cpp
  src/SettingsFields.cpp
  src/SettingsWizard.cpp
  src/main.cpp
  src/ActivityActions.cpp
  src/App.cpp
  src/AppServices.cpp
  src/AppWindowTracking.cpp
  src/Island.cpp
  src/IslandMonitor.cpp
  src/IslandViews.cpp
  src/IslandClips.cpp
  src/IslandLive.cpp
  src/Renderer.cpp
  src/NativeGlass.cpp
  src/Crash.cpp
  src/LiveServer.cpp
  src/LiveJson.cpp
  src/Downloads.cpp
  src/BluetoothWatch.cpp
  src/Drives.cpp
  src/Agenda.cpp
  src/AudioMixer.cpp
  src/VirtualDesktops.cpp
  src/Weather.cpp
  src/Lyrics.cpp
  src/Focus.cpp
  src/SnapZone.cpp
  src/Convert.cpp
  src/ScreenTools.cpp
  src/ShelfActions.cpp
  src/L10n.cpp
  src/Settings.cpp
  src/ShellAsync.cpp
  src/FrameClock.cpp
  src/Secret.cpp
  src/Studio.cpp
  src/Tray.cpp
  src/Startup.cpp
  src/Shell.cpp
  src/TrayHost.cpp
  src/TopBar.cpp
  src/WinKey.cpp
  src/LauncherData.cpp
  src/Launcher.cpp
  src/LauncherState.cpp
  src/LauncherRender.cpp
  src/LauncherViews.cpp
  src/LauncherCalc.cpp
  src/LauncherSearch.cpp
  src/SysControls.cpp
  src/ControlCenter.cpp
  src/NotificationStore.cpp
  src/CpuWatch.cpp
  src/SysMonitor.cpp
  src/PulsePanel.cpp
  src/DockPopup.cpp
  src/GlassMenu.cpp
  src/HotCorners.cpp
  src/TaskbarClicks.cpp
  src/AppBarAsync.cpp
  src/GameOverlay.cpp
  src/ClipboardHistory.cpp
  src/ClipKind.cpp
  src/WallpaperAccent.cpp
  src/QuickLook.cpp
  src/ExplorerMenus.cpp
  src/NotificationCenter.cpp
  src/Media.cpp
  src/Audio.cpp
  res/app.manifest
  res/app.rc
)

set_source_files_properties(res/app.rc PROPERTIES
  OBJECT_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/lang/ar-EG.lang;${CMAKE_CURRENT_SOURCE_DIR}/res/app.ico;${CMAKE_CURRENT_SOURCE_DIR}/res/app.manifest;${MENUS_DLL_DIR}/GlassIslandMenus.dll")
add_dependencies(GlassIsland GlassIslandMenus)
target_include_directories(GlassIsland PRIVATE ${SHADER_OUT} ${MENUS_DLL_DIR})
target_compile_definitions(GlassIsland PRIVATE
  UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX _WIN32_WINNT=0x0A00)
target_compile_options(GlassIsland PRIVATE ${GLASSISLAND_COMPILE_OPTS})
target_link_libraries(GlassIsland PRIVATE
  d3d11 dxgi d2d1 dwrite dcomp user32 gdi32 shell32 ole32 advapi32 psapi
  windowscodecs windowsapp CoreMessaging dwmapi comctl32 iphlpapi shlwapi secur32 powrprof wlanapi pdh version shcore dbghelp wtsapi32 setupapi cfgmgr32 winhttp msimg32 comdlg32 oleaut32 uuid crypt32 mf mfplat mfreadwrite mfuuid taskschd)

if(BUILD_TESTING)
  add_executable(GlassIslandUnitTests
    tests/UnitTests.cpp
    src/Convert.cpp
    src/LauncherSearch.cpp
    src/LauncherCalc.cpp
    src/LiveJson.cpp
    src/BackgroundTasks.cpp
    src/ClipKind.cpp
    src/TaskbarClicks.cpp
    src/AudioMixer.cpp
    src/ActivityActions.cpp
    src/ClipboardHistory.cpp
    src/Focus.cpp
    src/L10n.cpp
    src/Lyrics.cpp
    src/SettingsFields.cpp)
  target_compile_definitions(GlassIslandUnitTests PRIVATE
    UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX _WIN32_WINNT=0x0A00
    GLASSISLAND_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}")
  target_compile_options(GlassIslandUnitTests PRIVATE ${GLASSISLAND_COMPILE_OPTS})
  target_include_directories(GlassIslandUnitTests PRIVATE src)
  target_sources(GlassIslandUnitTests PRIVATE src/Settings.cpp)
  target_sources(GlassIslandUnitTests PRIVATE src/Secret.cpp)
  target_link_libraries(GlassIslandUnitTests PRIVATE crypt32)
  target_link_libraries(GlassIslandUnitTests PRIVATE shell32 ole32 oleaut32 uuid version dwrite winhttp windowscodecs)
  add_test(NAME GlassIsland.UnitTests COMMAND GlassIslandUnitTests)
endif()
