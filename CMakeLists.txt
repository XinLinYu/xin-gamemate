cmake_minimum_required(VERSION 3.21)
set(CMAKE_CONFIGURATION_TYPES Release CACHE STRING "CEF minimal distribution configuration" FORCE)
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
project(XinGameMate VERSION 0.1.2 LANGUAGES C CXX)
if(NOT WIN32 OR NOT MSVC OR NOT CMAKE_SIZEOF_VOID_P EQUAL 8)
  message(FATAL_ERROR "Xin GameMate currently requires Windows x64 and Visual Studio 2022 / MSVC.")
endif()
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CEF_ROOT "${CMAKE_SOURCE_DIR}/.deps/cef" CACHE PATH "Pinned CEF binary distribution")
if(NOT EXISTS "${CEF_ROOT}/.gamemate-version")
  message(FATAL_ERROR "Run scripts/prepare-cef.ps1 first.")
endif()
file(READ "${CMAKE_SOURCE_DIR}/cmake/cef-version.json" CEF_PIN_JSON)
string(JSON CEF_PIN GET "${CEF_PIN_JSON}" version)
file(READ "${CEF_ROOT}/.gamemate-version" CEF_PREPARED_VERSION)
if(NOT CEF_PREPARED_VERSION STREQUAL CEF_PIN)
  message(FATAL_ERROR "Prepared CEF does not match cmake/cef-version.json.")
endif()
set(USE_SANDBOX ON CACHE BOOL "CEF sandbox is required" FORCE)
set(USE_ATL OFF CACHE BOOL "ATL is not used" FORCE)
list(APPEND CMAKE_MODULE_PATH "${CEF_ROOT}/cmake")
find_package(CEF REQUIRED)
add_subdirectory("${CEF_LIBCEF_DLL_WRAPPER_PATH}" libcef_dll_wrapper)
ADD_LOGICAL_TARGET(libcef_lib "${CEF_LIB_RELEASE}" "${CEF_LIB_RELEASE}")
find_program(NPM_EXECUTABLE NAMES npm.cmd npm REQUIRED)
find_program(POWERSHELL_EXECUTABLE NAMES pwsh REQUIRED)

add_custom_target(gamemate_ui
  COMMAND "${NPM_EXECUTABLE}" run build
  WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}/ui"
  COMMENT "Build local React interface"
  VERBATIM)

add_library(XinGameMate SHARED
  native/main.cpp native/runtime.cpp native/host_window.cpp native/shell_app.cpp native/game_library.cpp)
SET_LIBRARY_TARGET_PROPERTIES(XinGameMate)
target_compile_definitions(XinGameMate PRIVATE NOMINMAX UNICODE _UNICODE WINVER=0x0A00 _WIN32_WINNT=0x0A00)
target_compile_options(XinGameMate PRIVATE /EHsc /permissive- /utf-8)
target_link_options(XinGameMate PRIVATE /IGNORE:4199)
target_link_libraries(XinGameMate PRIVATE libcef_lib libcef_dll_wrapper ${CEF_STANDARD_LIBS} shell32 ole32 dwmapi winsqlite3)
set_target_properties(XinGameMate PROPERTIES
  RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/app"
  LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/app")
add_dependencies(XinGameMate gamemate_ui)

add_custom_target(gamemate_runtime ALL
  DEPENDS XinGameMate
  COMMAND "${CMAKE_COMMAND}" -E copy_if_different "${CEF_BINARY_DIR_RELEASE}/bootstrap.exe" "$<TARGET_FILE_DIR:XinGameMate>/XinGameMate.exe"
  COMMAND "${POWERSHELL_EXECUTABLE}" -NoProfile -NonInteractive -File "${CMAKE_SOURCE_DIR}/scripts/set-app-icon.ps1"
          -ExecutablePath "$<TARGET_FILE_DIR:XinGameMate>/XinGameMate.exe" -IconPath "${CMAKE_SOURCE_DIR}/native/resources/xingamemate.ico"
  COMMAND "${CMAKE_COMMAND}" -E copy_directory "${CMAKE_SOURCE_DIR}/ui/dist" "$<TARGET_FILE_DIR:XinGameMate>/ui"
  COMMAND "${CMAKE_COMMAND}" -E copy_directory "${CEF_RESOURCE_DIR}" "$<TARGET_FILE_DIR:XinGameMate>"
  COMMAND "${CMAKE_COMMAND}" -E make_directory "$<TARGET_FILE_DIR:XinGameMate>/licenses"
  COMMAND "${CMAKE_COMMAND}" -E copy_if_different "${CEF_ROOT}/LICENSE.txt" "$<TARGET_FILE_DIR:XinGameMate>/licenses/CEF.txt"
  COMMAND "${CMAKE_COMMAND}" -E copy_if_different "${CEF_ROOT}/README.txt" "$<TARGET_FILE_DIR:XinGameMate>/licenses/CEF-README.txt"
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
  VERBATIM)

enable_testing()
add_executable(policy_tests tests/policy_tests.cpp)
target_include_directories(policy_tests PRIVATE native)
target_compile_options(policy_tests PRIVATE /W4 /WX /utf-8)
add_test(NAME host_policy COMMAND policy_tests)
set_tests_properties(host_policy PROPERTIES TIMEOUT 15)

add_executable(game_library_tests tests/game_library_tests.cpp native/game_library.cpp native/runtime.cpp)
target_include_directories(game_library_tests PRIVATE native)
target_compile_definitions(game_library_tests PRIVATE NOMINMAX UNICODE _UNICODE)
target_compile_options(game_library_tests PRIVATE /EHsc /utf-8)
target_link_libraries(game_library_tests PRIVATE winsqlite3 shell32 ole32 advapi32 uuid)
add_test(NAME game_library COMMAND game_library_tests)
set_tests_properties(game_library PROPERTIES TIMEOUT 20)
