cmake_minimum_required(VERSION 3.22)
if(NOT CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
  vtk_add_test_cxx(vtkVESPACoreCxxTests tests NO_DATA NO_VALID NO_OUTPUT TestVespaLog.cxx)
  vtk_test_cxx_executable(vtkVESPACoreCxxTests tests)
  find_package(Threads REQUIRED)
  target_link_libraries(vtkVESPACoreCxxTests PRIVATE Threads::Threads)
  return()
endif()

project(VespaLogTests LANGUAGES CXX)
set(CMAKE_CXX_STANDARD 17)
enable_testing()
find_package(VTK REQUIRED COMPONENTS CommonCore)
find_package(Threads REQUIRED)
get_filename_component(VESPA_SOURCE_DIR "${CMAKE_CURRENT_LIST_DIR}/../../.." ABSOLUTE)
file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/vtkVESPACoreModule.h"
  "#pragma once\n#define VTKVESPACORE_EXPORT\n")
add_executable(TestVespaLog TestVespaLog.cxx ../vespaLog.cxx)
target_compile_definitions(TestVespaLog PRIVATE VESPA_LOG_STANDALONE)
target_include_directories(TestVespaLog PRIVATE .. "${CMAKE_CURRENT_BINARY_DIR}")
target_link_libraries(TestVespaLog PRIVATE VTK::CommonCore Threads::Threads)
add_test(NAME VespaLog COMMAND TestVespaLog)

add_executable(TestLogAdapters
  "${VESPA_SOURCE_DIR}/vespa/shyx/AdaptiveIsotropicRemesher/Testing/TestRemeshTimingLog.cxx"
  "${VESPA_SOURCE_DIR}/vespa/shyx/VmtkOpeningCenterlines/vtkSHYXVmtkTimingLog.cxx"
  ../vespaLog.cxx)
target_compile_definitions(TestLogAdapters PRIVATE VESPA_REMESH_STANDALONE VESPA_TEST_CENTERLINE_LOG)
target_include_directories(TestLogAdapters PRIVATE .. "${CMAKE_CURRENT_BINARY_DIR}"
  "${VESPA_SOURCE_DIR}/vespa/shyx/AdaptiveIsotropicRemesher"
  "${VESPA_SOURCE_DIR}/vespa/shyx/VmtkOpeningCenterlines")
target_link_libraries(TestLogAdapters PRIVATE VTK::CommonCore Threads::Threads)
add_test(NAME VespaLogAdapters COMMAND TestLogAdapters)
set(_runtime_paths "PATH=path_list_prepend:$<TARGET_FILE_DIR:VTK::CommonCore>")
if(TARGET TBB::tbb)
  list(APPEND _runtime_paths "PATH=path_list_prepend:$<TARGET_FILE_DIR:TBB::tbb>")
endif()
set_tests_properties(VespaLog VespaLogAdapters PROPERTIES
  ENVIRONMENT_MODIFICATION "${_runtime_paths}")
if(MSVC)
  target_compile_options(TestVespaLog PRIVATE /utf-8)
  target_compile_options(TestLogAdapters PRIVATE /utf-8)
endif()
