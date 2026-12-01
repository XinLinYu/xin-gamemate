cmake_minimum_required(VERSION 3.21)
set(CMAKE_CONFIGURATION_TYPES Release CACHE STRING "CEF minimal distribution configuration" FORCE)
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
project(XinGameMate VERSION 1.3.0 LANGUAGES C CXX)
if(NOT WIN32 OR NOT MSVC OR NOT (CMAKE_SIZEOF_VOID_P EQUAL 8 OR CMAKE_SIZEOF_VOID_P EQUAL 4))
  message(FATAL_ERROR "Xin GameMate requires Windows x64 or x86 (overlay-only) with Visual Studio 2022 / MSVC.")
endif()
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

include(FetchContent)
FetchContent_Declare(minhook
  URL "https://codeload.github.com/TsudaKageyu/minhook/tar.gz/refs/tags/v1.3.4"
  URL_HASH SHA256=1aebeae4ca898330c507860acc2fca2eb335fe446a3a2b8444c3bf8b2660a14e
  SOURCE_DIR "${CMAKE_SOURCE_DIR}/.deps/minhook"
  DOWNLOAD_EXTRACT_TIMESTAMP TRUE)
FetchContent_MakeAvailable(minhook)

if(CMAKE_SIZEOF_VOID_P EQUAL 4)
  add_library(gamemate_overlay_x86 SHARED
    native/overlay_hook.cpp native/overlay_renderer.cpp native/overlay_d3d9.cpp native/overlay_opengl.cpp native/overlay_ime_candidates.cpp
    native/overlay_exports_x86.def native/resources/overlay_x86_version.rc)
  target_compile_definitions(gamemate_overlay_x86 PRIVATE NOMINMAX UNICODE _UNICODE WINVER=0x0A00 _WIN32_WINNT=0x0A00)
  target_compile_options(gamemate_overlay_x86 PRIVATE /EHsc /permissive- /utf-8)
  target_link_libraries(gamemate_overlay_x86 PRIVATE minhook d3d11 d3d12 dxgi d3dcompiler opengl32 imm32 oleaut32)
  set_target_properties(gamemate_overlay_x86 PROPERTIES OUTPUT_NAME "XinGameMate.Overlay.x86"
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/app")

  add_executable(gamemate_overlay_helper_x86 WIN32
    native/overlay_helper_x86.cpp native/resources/overlay_helper_x86_version.rc)
  target_compile_definitions(gamemate_overlay_helper_x86 PRIVATE NOMINMAX UNICODE _UNICODE WINVER=0x0A00 _WIN32_WINNT=0x0A00)
  target_compile_options(gamemate_overlay_helper_x86 PRIVATE /EHsc /permissive- /utf-8)
  target_link_libraries(gamemate_overlay_helper_x86 PRIVATE shell32)
  set_target_properties(gamemate_overlay_helper_x86 PROPERTIES OUTPUT_NAME "XinGameMate.OverlayHelper.x86"
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/app")

  enable_testing()
  add_executable(overlay_tests_x86 tests/overlay_tests.cpp native/overlay_renderer.cpp)
  target_include_directories(overlay_tests_x86 PRIVATE native)
  target_compile_definitions(overlay_tests_x86 PRIVATE NOMINMAX UNICODE _UNICODE WINVER=0x0A00 _WIN32_WINNT=0x0A00)
  target_compile_options(overlay_tests_x86 PRIVATE /EHsc /utf-8)
  target_link_libraries(overlay_tests_x86 PRIVATE d3d11 d3d12 dxgi d3dcompiler d3d9 opengl32 imm32 advapi32 ole32 oleaut32)
  add_dependencies(overlay_tests_x86 gamemate_overlay_x86 gamemate_overlay_helper_x86)
  add_test(NAME native_overlay_protocol_x86 COMMAND overlay_tests_x86 --protocol-only)
  set_tests_properties(native_overlay_protocol_x86 PROPERTIES TIMEOUT 15)
  add_test(NAME native_overlay_d3d9_hooks_x86 COMMAND overlay_tests_x86 --d3d9-hooks "$<TARGET_FILE:gamemate_overlay_x86>")
  set_tests_properties(native_overlay_d3d9_hooks_x86 PROPERTIES TIMEOUT 60)
  add_test(NAME native_overlay_opengl_hooks_x86 COMMAND overlay_tests_x86 --opengl-hooks "$<TARGET_FILE:gamemate_overlay_x86>")
  set_tests_properties(native_overlay_opengl_hooks_x86 PROPERTIES TIMEOUT 60)
  return()
endif()

set(CEF_ROOT "${CMAKE_SOURCE_DIR}/.deps/cef-media" CACHE PATH "Pinned CEF binary distribution")
if(NOT EXISTS "${CEF_ROOT}/.gamemate-version")
  message(FATAL_ERROR "Run scripts/prepare-cef.ps1 first.")
endif()
file(READ "${CMAKE_SOURCE_DIR}/cmake/cef-version.json" CEF_PIN_JSON)
string(JSON CEF_PIN GET "${CEF_PIN_JSON}" version)
file(READ "${CEF_ROOT}/.gamemate-version" CEF_PREPARED_VERSION)
if(NOT CEF_PREPARED_VERSION STREQUAL CEF_PIN)
  message(FATAL_ERROR "Prepared CEF does not match cmake/cef-version.json.")
endif()
if(EXISTS "${CEF_ROOT}/.gamemate-media-build.json")
  file(READ "${CEF_ROOT}/.gamemate-media-build.json" CEF_MEDIA_JSON)
  string(JSON CEF_MEDIA_VERSION GET "${CEF_MEDIA_JSON}" CefVersion)
  string(JSON CEF_MEDIA_CODECS GET "${CEF_MEDIA_JSON}" GnArguments proprietary_codecs)
  string(JSON CEF_MEDIA_BRANDING GET "${CEF_MEDIA_JSON}" GnArguments ffmpeg_branding)
  string(REPLACE "\"" "" CEF_MEDIA_BRANDING "${CEF_MEDIA_BRANDING}")
  if(NOT CEF_MEDIA_VERSION STREQUAL CEF_PIN OR NOT CEF_MEDIA_CODECS OR NOT CEF_MEDIA_BRANDING STREQUAL "Chrome")
    message(FATAL_ERROR "Selected media CEF does not match the version and H.264/AAC build requirements.")
  endif()
  message(STATUS "CEF distribution: media (H.264/AAC); root: ${CEF_ROOT}")
elseif(CEF_ROOT STREQUAL "${CMAKE_SOURCE_DIR}/.deps/cef-media")
  message(FATAL_ERROR "Media CEF manifest is missing. Run scripts/prepare-cef.ps1 to import the local media SDK.")
else()
  message(WARNING "Explicit non-media CEF selected: ${CEF_ROOT}. Video codecs may be unavailable.")
endif()
set(USE_SANDBOX ON CACHE BOOL "CEF sandbox is required" FORCE)
set(USE_ATL OFF CACHE BOOL "ATL is not used" FORCE)
list(APPEND CMAKE_MODULE_PATH "${CEF_ROOT}/cmake")
find_package(CEF REQUIRED)
add_subdirectory("${CEF_LIBCEF_DLL_WRAPPER_PATH}" libcef_dll_wrapper)
ADD_LOGICAL_TARGET(libcef_lib "${CEF_LIB_RELEASE}" "${CEF_LIB_RELEASE}")
find_program(NPM_EXECUTABLE NAMES npm.cmd npm REQUIRED)
find_program(POWERSHELL_EXECUTABLE NAMES pwsh REQUIRED)
execute_process(
  COMMAND "${POWERSHELL_EXECUTABLE}" -NoProfile -NonInteractive -Command "if ($PSVersionTable.PSVersion.Major -lt 7) { exit 1 }; [Diagnostics.Process]::GetCurrentProcess().MainModule.FileName"
  RESULT_VARIABLE POWERSHELL_PROBE_EXIT
  OUTPUT_VARIABLE POWERSHELL_RESOLVED
  OUTPUT_STRIP_TRAILING_WHITESPACE)
if(NOT POWERSHELL_PROBE_EXIT EQUAL 0 OR NOT EXISTS "${POWERSHELL_RESOLVED}")
  message(FATAL_ERROR "PowerShell 7 cannot be executed. Set POWERSHELL_EXECUTABLE to its real pwsh.exe path, not a WindowsApps execution alias.")
endif()
file(TO_CMAKE_PATH "${POWERSHELL_RESOLVED}" POWERSHELL_RESOLVED)
set(POWERSHELL_EXECUTABLE "${POWERSHELL_RESOLVED}" CACHE FILEPATH "Resolved PowerShell 7 executable" FORCE)
FetchContent_Declare(vulkan_headers
  URL "https://codeload.github.com/KhronosGroup/Vulkan-Headers/tar.gz/refs/tags/v1.4.357"
  SOURCE_DIR "${CMAKE_SOURCE_DIR}/.deps/vulkan-headers"
  SOURCE_SUBDIR include
  DOWNLOAD_EXTRACT_TIMESTAMP TRUE)
FetchContent_MakeAvailable(vulkan_headers)
if(NOT EXISTS "${vulkan_headers_SOURCE_DIR}/include/vulkan/vulkan.h")
  message(FATAL_ERROR "Vulkan headers v1.4.357 are missing. Configure once with FETCHCONTENT_FULLY_DISCONNECTED=OFF to prepare this new dependency.")
endif()

add_custom_target(gamemate_ui
  COMMAND "${NPM_EXECUTABLE}" run build
  WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}/ui"
  COMMENT "Build local React interface"
  VERBATIM)

add_library(XinGameMate SHARED
  native/main.cpp native/runtime.cpp native/host_window.cpp native/shell_app.cpp native/game_library.cpp native/local_data.cpp
  native/ai_attachments.cpp native/ai_models.cpp native/ai_chat.cpp native/offscreen_view.cpp native/web_client.cpp native/overlay_session.cpp native/game_sessions.cpp native/steam_metadata.cpp native/vulkan_integration.cpp native/app_updater.cpp
  native/resources/version.rc)
SET_LIBRARY_TARGET_PROPERTIES(XinGameMate)
target_compile_definitions(XinGameMate PRIVATE NOMINMAX UNICODE _UNICODE WINVER=0x0A00 _WIN32_WINNT=0x0A00)
target_compile_options(XinGameMate PRIVATE /EHsc /permissive- /utf-8)
target_link_options(XinGameMate PRIVATE /IGNORE:4199)
target_link_libraries(XinGameMate PRIVATE libcef_lib libcef_dll_wrapper ${CEF_STANDARD_LIBS} shell32 ole32 oleaut32 windowscodecs dwmapi winsqlite3 imm32 crypt32 winhttp bcrypt advapi32)
set_target_properties(XinGameMate PROPERTIES
  RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/app"
  LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/app")
add_dependencies(XinGameMate gamemate_ui)

add_library(gamemate_overlay SHARED native/overlay_hook.cpp native/overlay_renderer.cpp native/overlay_d3d9.cpp native/overlay_opengl.cpp native/overlay_ime_candidates.cpp native/overlay_vulkan.cpp native/overlay_exports.def native/resources/overlay_version.rc)
target_include_directories(gamemate_overlay PRIVATE "${vulkan_headers_SOURCE_DIR}/include")
target_compile_definitions(gamemate_overlay PRIVATE GAMEMATE_ENABLE_VULKAN VK_USE_PLATFORM_WIN32_KHR VK_NO_PROTOTYPES)
target_compile_definitions(gamemate_overlay PRIVATE NOMINMAX UNICODE _UNICODE WINVER=0x0A00 _WIN32_WINNT=0x0A00)
target_compile_options(gamemate_overlay PRIVATE /EHsc /permissive- /utf-8)
target_link_libraries(gamemate_overlay PRIVATE minhook d3d11 d3d12 dxgi d3dcompiler opengl32 imm32 oleaut32)
set_target_properties(gamemate_overlay PROPERTIES OUTPUT_NAME "XinGameMate.Overlay"
  RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/app")
set(GAMEMATE_X86_OVERLAY_DIR "${CMAKE_SOURCE_DIR}/out/build/windows-x86/app/Release" CACHE PATH "Prebuilt x86 overlay artifacts directory")
file(GENERATE OUTPUT "$<TARGET_FILE_DIR:gamemate_overlay>/XinGameMate.Vulkan.json" CONTENT
"{\"file_format_version\":\"1.2.0\",\"layer\":{\"name\":\"VK_LAYER_XinGameMate_overlay\",\"type\":\"GLOBAL\",\"library_path\":\".\\\\$<TARGET_FILE_NAME:gamemate_overlay>\",\"api_version\":\"1.4.0\",\"implementation_version\":\"1\",\"description\":\"Xin GameMate imported-game companion\"}}\n")

add_custom_target(gamemate_runtime ALL
  DEPENDS XinGameMate gamemate_overlay
  COMMAND "${CMAKE_COMMAND}" -E copy_if_different "${CEF_BINARY_DIR_RELEASE}/bootstrap.exe" "$<TARGET_FILE_DIR:XinGameMate>/XinGameMate.exe"
  COMMAND "${POWERSHELL_EXECUTABLE}" -NoProfile -NonInteractive -File "${CMAKE_SOURCE_DIR}/scripts/set-app-icon.ps1"
          -ExecutablePath "$<TARGET_FILE_DIR:XinGameMate>/XinGameMate.exe" -IconPath "${CMAKE_SOURCE_DIR}/native/resources/xingamemate.ico"
          -ProductName "Xin GameMate" -CompanyName "Xinlindeyu" -FileDescription "Xin GameMate"
          -FileVersion "1.3.0.0" -ProductVersion "1.3.0" -OriginalFilename "XinGameMate.exe"
  COMMAND "${CMAKE_COMMAND}" -E rm -rf "$<TARGET_FILE_DIR:XinGameMate>/ui"
  COMMAND "${CMAKE_COMMAND}" -E copy_directory "${CMAKE_SOURCE_DIR}/ui/dist" "$<TARGET_FILE_DIR:XinGameMate>/ui"
  COMMAND "${CMAKE_COMMAND}" -E copy_directory "${CEF_RESOURCE_DIR}" "$<TARGET_FILE_DIR:XinGameMate>"
  COMMAND "${CMAKE_COMMAND}" -E make_directory "$<TARGET_FILE_DIR:XinGameMate>/licenses"
  COMMAND "${CMAKE_COMMAND}" -E copy_if_different "${CEF_ROOT}/LICENSE.txt" "$<TARGET_FILE_DIR:XinGameMate>/licenses/CEF.txt"
  COMMAND "${CMAKE_COMMAND}" -E copy_if_different "${CEF_ROOT}/README.txt" "$<TARGET_FILE_DIR:XinGameMate>/licenses/CEF-README.txt"
  COMMAND "${CMAKE_COMMAND}" -E copy_if_different "${CEF_ROOT}/CREDITS.html" "$<TARGET_FILE_DIR:XinGameMate>/licenses/Chromium-CREDITS.html"
  COMMAND "${CMAKE_COMMAND}" -E copy_if_different "${minhook_SOURCE_DIR}/LICENSE.txt" "$<TARGET_FILE_DIR:XinGameMate>/licenses/MinHook.txt"
  COMMAND "${CMAKE_COMMAND}" -E copy_if_different "${vulkan_headers_SOURCE_DIR}/LICENSE.md" "$<TARGET_FILE_DIR:XinGameMate>/licenses/Vulkan-Headers.txt"
  COMMAND "${CMAKE_COMMAND}" -E copy_if_different "${CMAKE_SOURCE_DIR}/native/licenses/ImGui.txt" "$<TARGET_FILE_DIR:XinGameMate>/licenses/ImGui.txt"
  VERBATIM)
foreach(binary ${CEF_BINARY_FILES})
  add_custom_command(TARGET gamemate_runtime POST_BUILD
    COMMAND "${CMAKE_COMMAND}" -E copy_if_different "${CEF_BINARY_DIR_RELEASE}/${binary}" "$<TARGET_FILE_DIR:XinGameMate>/${binary}"
    VERBATIM)
endforeach()
foreach(package react react-dom scheduler lucide-react)
  add_custom_command(TARGET gamemate_runtime POST_BUILD
    COMMAND "${CMAKE_COMMAND}" -E copy_if_different "${CMAKE_SOURCE_DIR}/ui/node_modules/${package}/LICENSE" "$<TARGET_FILE_DIR:XinGameMate>/licenses/${package}.txt"
    VERBATIM)
endforeach()
add_custom_command(TARGET gamemate_runtime POST_BUILD
  COMMAND "${CMAKE_COMMAND}" -E copy_if_different "${CMAKE_SOURCE_DIR}/ui/node_modules/vite/LICENSE.md" "$<TARGET_FILE_DIR:XinGameMate>/licenses/vite.txt"
  COMMAND "${POWERSHELL_EXECUTABLE}" -NoProfile -NonInteractive -Command
          "foreach ($f in @('XinGameMate.Overlay.x86.dll','XinGameMate.OverlayHelper.x86.exe')) { $src = Join-Path '${GAMEMATE_X86_OVERLAY_DIR}' $f; if (Test-Path -LiteralPath $src) { Copy-Item -LiteralPath $src -Destination (Join-Path '$<TARGET_FILE_DIR:XinGameMate>' $f) -Force } }"
  VERBATIM)

enable_testing()
add_executable(vulkan_overlay_tests tests/vulkan_overlay_tests.cpp)
target_include_directories(vulkan_overlay_tests PRIVATE native "${vulkan_headers_SOURCE_DIR}/include")
target_compile_definitions(vulkan_overlay_tests PRIVATE NOMINMAX UNICODE _UNICODE VK_USE_PLATFORM_WIN32_KHR VK_NO_PROTOTYPES)
target_compile_options(vulkan_overlay_tests PRIVATE /EHsc /utf-8)
target_link_libraries(vulkan_overlay_tests PRIVATE imm32 advapi32)
add_dependencies(vulkan_overlay_tests gamemate_overlay)
add_test(NAME native_vulkan_overlay COMMAND vulkan_overlay_tests "$<TARGET_FILE:gamemate_overlay>")
set_tests_properties(native_vulkan_overlay PROPERTIES TIMEOUT 90 ENVIRONMENT "VK_LAYER_PATH=$<TARGET_FILE_DIR:gamemate_overlay>")
add_test(NAME vulkan_loader_allowlist COMMAND vulkan_overlay_tests --loader-allowed "$<TARGET_FILE:gamemate_overlay>")
add_test(NAME vulkan_loader_unimported COMMAND vulkan_overlay_tests --loader-unimported "$<TARGET_FILE:gamemate_overlay>")
set_tests_properties(vulkan_loader_allowlist vulkan_loader_unimported PROPERTIES TIMEOUT 90 ENVIRONMENT "VK_LAYER_PATH=")
add_executable(policy_tests tests/policy_tests.cpp)
target_include_directories(policy_tests PRIVATE native)
target_compile_options(policy_tests PRIVATE /W4 /WX /utf-8)
add_test(NAME host_policy COMMAND policy_tests)
set_tests_properties(host_policy PROPERTIES TIMEOUT 15)

add_executable(game_library_tests tests/game_library_tests.cpp native/game_library.cpp native/local_data.cpp native/ai_attachments.cpp native/runtime.cpp)
target_include_directories(game_library_tests PRIVATE native)
target_compile_definitions(game_library_tests PRIVATE NOMINMAX UNICODE _UNICODE)
target_compile_options(game_library_tests PRIVATE /EHsc /utf-8)
target_link_libraries(game_library_tests PRIVATE winsqlite3 shell32 ole32 oleaut32 windowscodecs advapi32 uuid crypt32)
add_test(NAME game_library COMMAND game_library_tests)
set_tests_properties(game_library PROPERTIES TIMEOUT 20)

add_executable(local_data_tests tests/local_data_tests.cpp native/game_library.cpp native/local_data.cpp native/ai_attachments.cpp native/runtime.cpp)
target_include_directories(local_data_tests PRIVATE native)
target_compile_definitions(local_data_tests PRIVATE NOMINMAX UNICODE _UNICODE)
target_compile_options(local_data_tests PRIVATE /EHsc /W4 /WX /utf-8)
target_link_libraries(local_data_tests PRIVATE winsqlite3 shell32 ole32 oleaut32 windowscodecs advapi32 uuid crypt32)
add_test(NAME local_data COMMAND local_data_tests)
set_tests_properties(local_data PROPERTIES TIMEOUT 30)

add_executable(overlay_tests tests/overlay_tests.cpp native/overlay_renderer.cpp)
target_include_directories(overlay_tests PRIVATE native)
target_compile_definitions(overlay_tests PRIVATE NOMINMAX UNICODE _UNICODE)
target_compile_options(overlay_tests PRIVATE /EHsc /utf-8)
target_link_libraries(overlay_tests PRIVATE d3d11 d3d12 dxgi d3dcompiler opengl32 imm32 advapi32 ole32 oleaut32)
add_dependencies(overlay_tests gamemate_overlay)
add_test(NAME native_overlay_protocol COMMAND overlay_tests --protocol-only)
set_tests_properties(native_overlay_protocol PROPERTIES TIMEOUT 15)
add_test(NAME native_overlay_dx12_hooks COMMAND overlay_tests --dx12-hooks "$<TARGET_FILE:gamemate_overlay>")
set_tests_properties(native_overlay_dx12_hooks PROPERTIES TIMEOUT 60)
add_test(NAME native_overlay_d3d9_hooks COMMAND overlay_tests --d3d9-hooks "$<TARGET_FILE:gamemate_overlay>")
set_tests_properties(native_overlay_d3d9_hooks PROPERTIES TIMEOUT 60)
add_test(NAME native_overlay_opengl_hooks COMMAND overlay_tests --opengl-hooks "$<TARGET_FILE:gamemate_overlay>")
set_tests_properties(native_overlay_opengl_hooks PROPERTIES TIMEOUT 60)
if(EXISTS "${CMAKE_SOURCE_DIR}/out/build/windows-x86/Release/overlay_tests_x86.exe")
  add_test(NAME native_overlay_x86_helper_e2e COMMAND overlay_tests --helper-x86-e2e "$<TARGET_FILE_DIR:XinGameMate>/XinGameMate.OverlayHelper.x86.exe" "${CMAKE_SOURCE_DIR}/out/build/windows-x86/Release/overlay_tests_x86.exe")
  set_tests_properties(native_overlay_x86_helper_e2e PROPERTIES TIMEOUT 60)
endif()
add_test(NAME native_overlay COMMAND overlay_tests "$<TARGET_FILE:gamemate_overlay>")
set_tests_properties(native_overlay PROPERTIES TIMEOUT 180)

foreach(fixture GameMateSessionGame GameMateSessionGameOther GameMateSessionLauncher)
  add_executable(${fixture} WIN32 tests/session_fixture.cpp)
  target_compile_definitions(${fixture} PRIVATE NOMINMAX UNICODE _UNICODE)
  target_compile_options(${fixture} PRIVATE /EHsc /utf-8)
  target_link_libraries(${fixture} PRIVATE shell32)
endforeach()
target_compile_definitions(GameMateSessionLauncher PRIVATE SESSION_LAUNCHER)
add_executable(game_sessions_tests tests/game_sessions_tests.cpp native/game_sessions.cpp native/game_library.cpp native/local_data.cpp native/ai_attachments.cpp native/runtime.cpp)
target_include_directories(game_sessions_tests PRIVATE native)
target_compile_definitions(game_sessions_tests PRIVATE NOMINMAX UNICODE _UNICODE)
target_compile_options(game_sessions_tests PRIVATE /EHsc /W4 /WX /utf-8)
target_link_libraries(game_sessions_tests PRIVATE winsqlite3 shell32 ole32 oleaut32 windowscodecs advapi32 uuid crypt32)
add_dependencies(game_sessions_tests GameMateSessionGame GameMateSessionGameOther GameMateSessionLauncher)
add_test(NAME game_sessions COMMAND game_sessions_tests "$<TARGET_FILE:GameMateSessionGame>" "$<TARGET_FILE:GameMateSessionGameOther>" "$<TARGET_FILE:GameMateSessionLauncher>")
set_tests_properties(game_sessions PROPERTIES TIMEOUT 45)

add_executable(companion_tests tests/companion_tests.cpp)
target_include_directories(companion_tests PRIVATE native)
target_compile_definitions(companion_tests PRIVATE NOMINMAX UNICODE _UNICODE)
target_compile_options(companion_tests PRIVATE /EHsc /W4 /WX /utf-8)
target_link_libraries(companion_tests PRIVATE ole32 uuid)
add_test(NAME companion_windows COMMAND companion_tests)
set_tests_properties(companion_windows PROPERTIES TIMEOUT 15)

add_executable(ai_models_tests tests/ai_models_tests.cpp native/ai_models.cpp native/local_data.cpp native/ai_attachments.cpp native/runtime.cpp)
target_include_directories(ai_models_tests PRIVATE native)
target_compile_definitions(ai_models_tests PRIVATE NOMINMAX UNICODE _UNICODE)
target_compile_options(ai_models_tests PRIVATE /EHsc /W4 /WX /utf-8)
target_link_libraries(ai_models_tests PRIVATE winsqlite3 crypt32 winhttp ole32 oleaut32 windowscodecs uuid)
add_test(NAME ai_models COMMAND ai_models_tests)
set_tests_properties(ai_models PROPERTIES TIMEOUT 30)

add_executable(ai_chat_tests tests/ai_chat_tests.cpp native/ai_chat.cpp native/ai_models.cpp native/game_library.cpp native/local_data.cpp native/ai_attachments.cpp native/runtime.cpp)
target_include_directories(ai_chat_tests PRIVATE native)
target_compile_definitions(ai_chat_tests PRIVATE NOMINMAX UNICODE _UNICODE)
target_compile_options(ai_chat_tests PRIVATE /EHsc /W4 /WX /utf-8)
target_link_libraries(ai_chat_tests PRIVATE winsqlite3 shell32 advapi32 crypt32 winhttp ole32 oleaut32 windowscodecs uuid)
add_test(NAME ai_chat COMMAND ai_chat_tests)
set_tests_properties(ai_chat PROPERTIES TIMEOUT 45)

add_executable(vulkan_cleanup_tests tests/vulkan_cleanup_tests.cpp)
target_include_directories(vulkan_cleanup_tests PRIVATE native)
target_compile_definitions(vulkan_cleanup_tests PRIVATE NOMINMAX UNICODE _UNICODE)
target_compile_options(vulkan_cleanup_tests PRIVATE /EHsc /W4 /WX /utf-8)
target_link_libraries(vulkan_cleanup_tests PRIVATE advapi32)
add_test(NAME vulkan_cleanup COMMAND vulkan_cleanup_tests)
set_tests_properties(vulkan_cleanup PROPERTIES TIMEOUT 20)

add_executable(app_updater_tests tests/app_updater_tests.cpp native/app_updater.cpp native/runtime.cpp)
target_include_directories(app_updater_tests PRIVATE native)
target_compile_definitions(app_updater_tests PRIVATE NOMINMAX UNICODE _UNICODE WINVER=0x0A00 _WIN32_WINNT=0x0A00)
target_compile_options(app_updater_tests PRIVATE /EHsc /W4 /WX /utf-8)
target_link_libraries(app_updater_tests PRIVATE winhttp bcrypt ws2_32 shell32)
add_test(NAME app_updater COMMAND app_updater_tests)
set_tests_properties(app_updater PROPERTIES TIMEOUT 45)
