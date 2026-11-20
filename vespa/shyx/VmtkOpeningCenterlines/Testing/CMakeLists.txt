cmake_minimum_required(VERSION 3.22)
project(VmtkDelaunayTests LANGUAGES CXX)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
enable_testing()

find_package(VTK REQUIRED COMPONENTS CommonCore CommonDataModel FiltersCore)
find_package(CGAL REQUIRED)
find_package(TBB REQUIRED)
include(CGAL_TBB_support)
if(NOT TARGET CGAL::TBB_support)
  message(FATAL_ERROR "The parallel backend test requires CGAL::TBB_support")
endif()

file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/vtkVESPACoreModule.h"
  "#pragma once\n#define VTKVESPACORE_EXPORT\n")
set(_sources TestCGALDelaunay.cxx ../vtkSHYXVmtkCGALDelaunay.cxx
  ../vtkSHYXVmtkTimingLog.cxx ../../../Core/vespaLog.cxx)
foreach(_target TestCGALDelaunay TestCGALDelaunayUnavailable)
  add_executable(${_target} ${_sources})
  target_include_directories(${_target} PRIVATE .. ../../../Core "${CMAKE_CURRENT_BINARY_DIR}")
  target_link_libraries(${_target} PRIVATE VTK::CommonCore VTK::CommonDataModel)
  if(MSVC)
    target_compile_options(${_target} PRIVATE /utf-8 /bigobj)
  endif()
  add_test(NAME ${_target} COMMAND ${_target})
endforeach()
target_compile_definitions(TestCGALDelaunay PRIVATE VESPA_VMTK_CGAL_PARALLEL EXPECT_PARALLEL=1)
target_link_libraries(TestCGALDelaunay PRIVATE CGAL::CGAL CGAL::TBB_support)
target_compile_definitions(TestCGALDelaunayUnavailable PRIVATE EXPECT_PARALLEL=0)

add_executable(TestCGALLockRecovery TestCGALLockRecovery.cxx)
target_include_directories(TestCGALLockRecovery PRIVATE ..)
target_link_libraries(TestCGALLockRecovery PRIVATE CGAL::CGAL CGAL::TBB_support)
if(MSVC)
  target_compile_options(TestCGALLockRecovery PRIVATE /utf-8 /bigobj)
endif()
add_test(NAME TestCGALLockRecovery COMMAND TestCGALLockRecovery)

add_executable(TestExtraScheduling TestExtraScheduling.cxx)
target_include_directories(TestExtraScheduling PRIVATE ..)
add_test(NAME TestExtraScheduling COMMAND TestExtraScheduling)

set(VMTK_DIR "C:/SoftWare/vmtk-install" CACHE PATH "VMTK install prefix")
add_executable(TestInnerSeedPaths TestInnerSeedPaths.cxx
  ../vtkSHYXVmtkInnerSeedPaths.cxx ../vtkSHYXVmtkCenterlineSolver.cxx)
target_include_directories(TestInnerSeedPaths PRIVATE .. "${VMTK_DIR}/include/vmtk")
find_library(_inner_vmtk_geometry NAMES vtkvmtkComputationalGeometry
  PATHS "${VMTK_DIR}/lib" NO_DEFAULT_PATH REQUIRED)
find_library(_inner_vmtk_common NAMES vtkvmtkCommon
  PATHS "${VMTK_DIR}/lib" NO_DEFAULT_PATH REQUIRED)
target_link_libraries(TestInnerSeedPaths PRIVATE VTK::CommonCore VTK::CommonDataModel VTK::FiltersCore
  "${_inner_vmtk_geometry}" "${_inner_vmtk_common}")
add_test(NAME TestInnerSeedPaths COMMAND TestInnerSeedPaths)
if(MSVC)
  target_compile_options(TestInnerSeedPaths PRIVATE /utf-8)
endif()

set(_runtime "PATH=path_list_prepend:$<TARGET_FILE_DIR:VTK::CommonCore>"
  "PATH=path_list_prepend:$<TARGET_FILE_DIR:TBB::tbb>")
set_tests_properties(TestCGALDelaunay TestCGALDelaunayUnavailable TestCGALLockRecovery PROPERTIES
  ENVIRONMENT_MODIFICATION "${_runtime}" TIMEOUT 60)
set_tests_properties(TestInnerSeedPaths PROPERTIES ENVIRONMENT_MODIFICATION
  "${_runtime};PATH=path_list_prepend:${VMTK_DIR}/bin" TIMEOUT 60)
