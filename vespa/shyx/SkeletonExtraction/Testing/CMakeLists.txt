cmake_minimum_required(VERSION 3.20)
if(NOT CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
  vtk_add_test_cxx(vtkSHYXSkeletonCxxTests tests NO_DATA NO_VALID NO_OUTPUT
    TestSkeletonContraction.cxx)
  vtk_test_cxx_executable(vtkSHYXSkeletonCxxTests tests)
  target_link_libraries(vtkSHYXSkeletonCxxTests PRIVATE CGAL::Eigen3_support)
  return()
endif()

project(SHYXSkeletonTests LANGUAGES CXX)
enable_testing()
set(CMAKE_CXX_STANDARD 17)
get_filename_component(VESPA_SOURCE_DIR "${CMAKE_CURRENT_LIST_DIR}/../../../.." ABSOLUTE)
find_package(VTK REQUIRED COMPONENTS CommonCore CommonDataModel CommonExecutionModel
  FiltersCore FiltersGeneral FiltersGeometry FiltersExtraction IOXML)
find_package(CGAL REQUIRED)
find_package(Eigen3 REQUIRED)
include(CGAL_Eigen3_support)
file(MAKE_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/exports")
foreach(module IN ITEMS vtkCGALAlgorithm vtkVESPACore vtkSHYXSkeletonExtraction)
  string(TOUPPER "${module}_EXPORT" export_macro)
  file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/exports/${module}Module.h" "#define ${export_macro}\n")
endforeach()
set(test_libraries CGAL::CGAL CGAL::Eigen3_support
  VTK::CommonCore VTK::CommonDataModel VTK::CommonExecutionModel
  VTK::FiltersCore VTK::FiltersGeneral VTK::FiltersGeometry VTK::FiltersExtraction VTK::IOXML)
add_executable(TestSkeletonContraction TestSkeletonContraction.cxx
  "${VESPA_SOURCE_DIR}/vespa/Algorithm/vtkCGALHelper.cxx")
target_compile_definitions(TestSkeletonContraction PRIVATE VESPA_SKELETON_STANDALONE)
foreach(target IN ITEMS TestSkeletonBaseline TestSkeletonOptimized)
  add_executable(${target} TestSkeletonPerformance.cxx
    "../vtkCGALSkeletonExtraction.cxx"
    "${VESPA_SOURCE_DIR}/vespa/Algorithm/vtkCGALHelper.cxx"
    "${VESPA_SOURCE_DIR}/vespa/Algorithm/vtkCGALPolyDataAlgorithm.cxx"
    "${VESPA_SOURCE_DIR}/vespa/Core/vtkVESPAAttributeTransfer.cxx"
    "${VESPA_SOURCE_DIR}/vespa/Core/vespaLog.cxx")
endforeach()
target_compile_definitions(TestSkeletonBaseline PRIVATE VESPA_SKELETON_BASELINE)
foreach(target IN ITEMS TestSkeletonContraction TestSkeletonBaseline TestSkeletonOptimized)
  target_include_directories(${target} PRIVATE ".." "${VESPA_SOURCE_DIR}/vespa/Algorithm"
    "${VESPA_SOURCE_DIR}/vespa/Core" "${CMAKE_CURRENT_BINARY_DIR}/exports")
  target_link_libraries(${target} PRIVATE ${test_libraries})
  if(MSVC)
    target_compile_options(${target} PRIVATE /utf-8 /bigobj)
  endif()
endforeach()
add_test(NAME SkeletonContractionExact COMMAND TestSkeletonContraction)
