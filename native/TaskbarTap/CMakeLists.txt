cmake_minimum_required(VERSION 3.25)
project(WindowFixTaskbar LANGUAGES CXX RC)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
# Static runtime: the DLL runs inside explorer.exe and must not depend on a VC++ redistributable.
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded")

add_compile_options(
  "$<$<COMPILE_LANGUAGE:CXX>:/W4;/WX;/permissive-;/utf-8;/EHsc;/guard:cf;/Zc:__cplusplus;/external:anglebrackets;/external:W0;/Brepro>")
add_compile_definitions(UNICODE _UNICODE NOMINMAX WIN32_LEAN_AND_MEAN _WIN32_WINNT=0x0A00 WINVER=0x0A00 NTDDI_VERSION=0x0A00000C)
add_link_options(/guard:cf /CETCOMPAT /Brepro /DEBUG:FULL /OPT:REF /OPT:ICF)

# Everything that does not need XAML, shared by the DLL and the console tests.
add_library(wf_transport STATIC src/server.cpp src/host_client.cpp)
target_include_directories(wf_transport PUBLIC include src)

add_library(WindowFixTaskbar SHARED
  src/exports.cpp src/injector.cpp src/painter.cpp src/tap.cpp src/exports.def src/version.rc)
target_link_libraries(WindowFixTaskbar PRIVATE wf_transport windowsapp)

add_executable(unit_tests tests/unit_tests.cpp)
target_link_libraries(unit_tests PRIVATE wf_transport)
add_dependencies(unit_tests WindowFixTaskbar)

add_executable(integration_tests tests/integration_tests.cpp)
target_link_libraries(integration_tests PRIVATE wf_transport advapi32 psapi)
add_dependencies(integration_tests WindowFixTaskbar)

# Stand-in for explorer.exe: XAML islands with the same element names as the real taskbar.
add_executable(fake_taskbar WIN32 tests/fake_taskbar.cpp tests/fake_taskbar.manifest)
target_link_libraries(fake_taskbar PRIVATE windowsapp)

# The real Explorer; refuses to run outside a throw-away CI machine.
add_executable(explorer_tests tests/explorer_tests.cpp)
target_link_libraries(explorer_tests PRIVATE wf_transport advapi32 psapi gdiplus)
add_dependencies(explorer_tests WindowFixTaskbar)

# Stand-in for the DLL of another taskbar tool that is already inside Explorer.
add_library(other_tap SHARED tests/other_tap.cpp tests/other_tap.def)
target_link_libraries(other_tap PRIVATE windowsapp)

set_target_properties(WindowFixTaskbar unit_tests integration_tests explorer_tests fake_taskbar other_tap PROPERTIES
  RUNTIME_OUTPUT_DIRECTORY "$<1:${CMAKE_BINARY_DIR}/out>"
  PDB_OUTPUT_DIRECTORY "$<1:${CMAKE_BINARY_DIR}/out>")
