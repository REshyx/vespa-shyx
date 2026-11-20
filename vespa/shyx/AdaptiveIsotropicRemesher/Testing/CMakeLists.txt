cmake_minimum_required(VERSION 3.20)
if(NOT CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
  vtk_add_test_cxx(vtkSHYXRemeshCxxTests tests NO_DATA NO_VALID NO_OUTPUT
    TestRemeshPerformance.cxx TestRemeshTimingLog.cxx)
  vtk_test_cxx_executable(vtkSHYXRemeshCxxTests tests)
  target_compile_definitions(vtkSHYXRemeshCxxTests PRIVATE VESPA_REMESH_OPTIMIZED)
  find_package(Threads REQUIRED)
  target_link_libraries(vtkSHYXRemeshCxxTests PRIVATE Threads::Threads)
  return()
endif()
project(SHYXRemeshPerformanceTests LANGUAGES CXX)
enable_testing()
set(CMAKE_CXX_STANDARD 17)
get_filename_component(VESPA_SOURCE_DIR "${CMAKE_CURRENT_LIST_DIR}/../../../.." ABSOLUTE)
set(REMESH_SOURCE_DIR "${CMAKE_CURRENT_LIST_DIR}/.." CACHE PATH "Remesh implementation to test")
option(REMESH_OPTIMIZED "Test the optimized preview API" ON)
find_package(VTK REQUIRED COMPONENTS CommonCore CommonDataModel CommonExecutionModel
  FiltersCore FiltersGeneral FiltersGeometry FiltersExtraction FiltersSources IOXML)
find_package(CGAL REQUIRED)
find_package(Eigen3 REQUIRED)
find_package(TBB REQUIRED)
find_package(Threads REQUIRED)
include(CGAL_Eigen3_support)
file(MAKE_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/exports")
foreach(module IN ITEMS vtkCGALAlgorithm vtkVESPACore vtkSHYXAdaptiveIsotropicRemesher)
  string(TOUPPER "${module}_EXPORT" export_macro)
  file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/exports/${module}Module.h" "#define ${export_macro}\n")
endforeach()
add_executable(TestRemeshPerformance
  TestRemeshPerformance.cxx
  "${REMESH_SOURCE_DIR}/vtkSHYXAdaptiveIsotropicRemesher.cxx"
  "${REMESH_SOURCE_DIR}/vtkSHYXRemeshWithEndpoint.cxx"
  "${VESPA_SOURCE_DIR}/vespa/Algorithm/vtkCGALHelper.cxx"
  "${VESPA_SOURCE_DIR}/vespa/Algorithm/vtkCGALPolyDataAlgorithm.cxx"
  "${VESPA_SOURCE_DIR}/vespa/Core/vtkVESPAAttributeTransfer.cxx"
  "${VESPA_SOURCE_DIR}/vespa/Core/vespaLog.cxx")
target_include_directories(TestRemeshPerformance PRIVATE
  "${CMAKE_CURRENT_BINARY_DIR}/exports" "${REMESH_SOURCE_DIR}"
  "${VESPA_SOURCE_DIR}/vespa/Algorithm" "${VESPA_SOURCE_DIR}/vespa/Core")
target_link_libraries(TestRemeshPerformance PRIVATE
  CGAL::CGAL CGAL::Eigen3_support TBB::tbb
  VTK::CommonCore VTK::CommonDataModel VTK::CommonExecutionModel
  VTK::FiltersCore VTK::FiltersGeneral VTK::FiltersGeometry VTK::FiltersExtraction
  VTK::FiltersSources VTK::IOXML)
target_compile_definitions(TestRemeshPerformance PRIVATE VESPA_USE_SMP VESPA_REMESH_STANDALONE
  VESPA_REMESH_VALIDATE_TOPOLOGY_CACHE VESPA_REMESH_VALIDATE_MOVE_CHECKS)
if(REMESH_OPTIMIZED)
  target_compile_definitions(TestRemeshPerformance PRIVATE VESPA_REMESH_OPTIMIZED)
endif()
if(MSVC)
  target_compile_options(TestRemeshPerformance PRIVATE /utf-8 /bigobj)
endif()
add_test(NAME RemeshRegression COMMAND TestRemeshPerformance)
add_test(NAME RemeshRegressionSequential COMMAND TestRemeshPerformance --serial)
add_test(NAME RemeshRegressionColdApply COMMAND TestRemeshPerformance --cold-apply)

add_executable(TestRemeshTimingLog TestRemeshTimingLog.cxx
  "${VESPA_SOURCE_DIR}/vespa/Core/vespaLog.cxx")
target_include_directories(TestRemeshTimingLog PRIVATE "${CMAKE_CURRENT_LIST_DIR}/.."
  "${VESPA_SOURCE_DIR}/vespa/Core" "${CMAKE_CURRENT_BINARY_DIR}/exports")
target_compile_definitions(TestRemeshTimingLog PRIVATE VESPA_REMESH_STANDALONE)
target_link_libraries(TestRemeshTimingLog PRIVATE VTK::CommonCore Threads::Threads)
if(MSVC)
  target_compile_options(TestRemeshTimingLog PRIVATE /utf-8)
endif()
add_test(NAME RemeshTimingFileLog COMMAND TestRemeshTimingLog)
