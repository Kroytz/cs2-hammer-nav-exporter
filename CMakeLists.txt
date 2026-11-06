cmake_minimum_required(VERSION 3.24)
project(HammerNavExporter LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if(MSVC)
  set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
  add_compile_options(/W4 /permissive- /EHsc /utf-8)
endif()

add_library(HammerNavExport SHARED
  src/exporter_dll.cpp
  src/nav_extract.cpp
  src/official_nav.cpp
  src/signature_scan.cpp
)
set_target_properties(HammerNavExport PROPERTIES OUTPUT_NAME "HammerNavAutomationV16")
target_include_directories(HammerNavExport PRIVATE src)
target_compile_definitions(HammerNavExport PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX)

add_executable(HammerNavInjector
  src/injector.cpp
  src/runtime_config.cpp
)
target_include_directories(HammerNavInjector PRIVATE src)
target_compile_definitions(HammerNavInjector PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX UNICODE _UNICODE)

add_executable(HammerNavUiProbe
  src/ui_probe.cpp
  src/runtime_config.cpp
  src/signature_scan.cpp
)
target_include_directories(HammerNavUiProbe PRIVATE src)
target_compile_definitions(HammerNavUiProbe PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX UNICODE _UNICODE)
target_link_libraries(HammerNavUiProbe PRIVATE ole32 oleaut32)

add_executable(HammerNavExportTests
  tests/nav_extract_tests.cpp
  src/nav_extract.cpp
  src/runtime_config.cpp
)
target_include_directories(HammerNavExportTests PRIVATE src)
target_compile_definitions(HammerNavExportTests PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX)

enable_testing()
add_test(NAME synthetic_nav_export COMMAND HammerNavExportTests
  "${CMAKE_CURRENT_SOURCE_DIR}/config/cs2-build.ini")

add_executable(HammerNavConfigTests
  tests/runtime_config_tests.cpp
  src/runtime_config.cpp
)
target_include_directories(HammerNavConfigTests PRIVATE src)
target_compile_definitions(HammerNavConfigTests PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX)
add_test(NAME runtime_config_load COMMAND HammerNavConfigTests
  "${CMAKE_CURRENT_SOURCE_DIR}/config/cs2-build.ini")

add_executable(HammerNavSignatureTests
  tests/signature_scan_tests.cpp
  src/signature_scan.cpp
)
target_include_directories(HammerNavSignatureTests PRIVATE src)
target_compile_definitions(HammerNavSignatureTests PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX)
add_test(NAME signature_scan COMMAND HammerNavSignatureTests)

add_executable(HammerNavSignatureVerifier
  src/signature_verifier.cpp
  src/runtime_config.cpp
  src/signature_scan.cpp
)
target_include_directories(HammerNavSignatureVerifier PRIVATE src)
target_compile_definitions(HammerNavSignatureVerifier PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX UNICODE _UNICODE)

find_program(PWSH_EXECUTABLE NAMES pwsh)
if(PWSH_EXECUTABLE)
  add_test(NAME walkable_seed_staging COMMAND "${PWSH_EXECUTABLE}" -NoProfile
    -ExecutionPolicy Bypass -File
    "${CMAKE_CURRENT_SOURCE_DIR}/tests/walkable_seed_staging_tests.ps1")
  add_test(NAME config_recipe_coverage COMMAND "${PWSH_EXECUTABLE}" -NoProfile
    -ExecutionPolicy Bypass -File
    "${CMAKE_CURRENT_SOURCE_DIR}/tests/config_recipe_coverage_tests.ps1"
    -RepositoryRoot "${CMAKE_CURRENT_SOURCE_DIR}")
endif()
