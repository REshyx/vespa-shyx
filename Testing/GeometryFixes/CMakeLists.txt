cmake_minimum_required(VERSION 3.24)
project(VespaGeometryFixTests LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

get_filename_component(_vespa_default_source_dir "${CMAKE_CURRENT_LIST_DIR}/../.." ABSOLUTE)
set(VESPA_SOURCE_DIR "${_vespa_default_source_dir}" CACHE PATH "VESPA repository to test")
set(VESPA_GENERATED_HEADERS_DIR "" CACHE PATH
  "Optional existing VESPA build root (or flat directory) containing module export headers")
set(VESPA_TEST_RUNTIME_DIRS "" CACHE STRING
  "Additional runtime DLL directories for the standalone tests (semicolon-separated)")

if(NOT EXISTS "${VESPA_SOURCE_DIR}/vespa/Algorithm/vtkCGALHelper.cxx")
  message(FATAL_ERROR "VESPA_SOURCE_DIR must point to a VESPA repository")
endif()

# Use the usual VTK_DIR, CGAL_DIR, Boost_DIR, Eigen3_DIR, TBB_DIR or CMAKE_PREFIX_PATH.
# This project deliberately does not add_subdirectory() the plugin's main build.
find_package(VTK REQUIRED COMPONENTS
  CommonCore CommonDataModel CommonExecutionModel
  FiltersCore FiltersGeneral FiltersGeometry FiltersModeling FiltersSources FiltersExtraction)
find_package(Boost REQUIRED CONFIG)
find_package(Eigen3 3.2 REQUIRED NO_MODULE)
find_package(CGAL REQUIRED)
include(CGAL_Eigen3_support)
enable_testing()

set(_vespa_module_dirs
  vespa/Algorithm
  vespa/Core
  vespa/shyx/ConvexHullFilter
  vespa/shyx/EnhancedRuler
  vespa/shyx/SelectionFillAlphaReunion
  vespa/shyx/HoleFill
  vespa/vespa/ShapeReconstruction
  vespa/vespa/PolygonMeshProcessing)
set(_vespa_module_names
  vtkCGALAlgorithm
  vtkVESPACore
  vtkSHYXConvexHullFilter
  vtkSHYXEnhancedRuler
  vtkSHYXSelectionFillAlphaReunionFilter
  vtkSHYXHoleFillFilter
  vtkCGALSR
  vtkCGALPMP)

set(_vespa_includes)
list(LENGTH _vespa_module_names _vespa_module_count)
math(EXPR _vespa_last_module "${_vespa_module_count} - 1")
foreach(_index RANGE ${_vespa_last_module})
  list(GET _vespa_module_dirs ${_index} _module_dir)
  list(GET _vespa_module_names ${_index} _module_name)
  list(APPEND _vespa_includes "${VESPA_SOURCE_DIR}/${_module_dir}")

  if(VESPA_GENERATED_HEADERS_DIR)
    if(EXISTS "${VESPA_GENERATED_HEADERS_DIR}/${_module_dir}/${_module_name}Module.h")
      list(APPEND _vespa_includes "${VESPA_GENERATED_HEADERS_DIR}/${_module_dir}")
    elseif(EXISTS "${VESPA_GENERATED_HEADERS_DIR}/${_module_name}Module.h")
      list(APPEND _vespa_includes "${VESPA_GENERATED_HEADERS_DIR}")
    else()
      message(FATAL_ERROR
        "Missing ${_module_name}Module.h under VESPA_GENERATED_HEADERS_DIR; "
        "omit that option to generate standalone static export headers")
    endif()
  else()
    # All production code in this small test project is linked statically. Generating the
    # empty export macros makes a fresh checkout independent of the main plugin build.
    string(TOUPPER "${_module_name}" _export_prefix)
    file(GENERATE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/generated/${_module_name}Module.h"
      CONTENT "#pragma once\n#define ${_export_prefix}_EXPORT\n#define ${_export_prefix}_NO_EXPORT\n")
  endif()
endforeach()
if(NOT VESPA_GENERATED_HEADERS_DIR)
  list(APPEND _vespa_includes "${CMAKE_CURRENT_BINARY_DIR}/generated")
endif()
list(REMOVE_DUPLICATES _vespa_includes)

add_library(vespa_geometry_test_common STATIC
  "${VESPA_SOURCE_DIR}/vespa/Algorithm/vtkCGALHelper.cxx"
  "${VESPA_SOURCE_DIR}/vespa/Algorithm/vtkCGALPolyDataAlgorithm.cxx"
  "${VESPA_SOURCE_DIR}/vespa/Core/vtkVESPAAttributeTransfer.cxx")
target_include_directories(vespa_geometry_test_common PUBLIC ${_vespa_includes})
target_link_libraries(vespa_geometry_test_common PUBLIC
  ${VTK_LIBRARIES} CGAL::CGAL CGAL::Eigen3_support)
if(MSVC)
  # CGAL template translation units have a high optimization memory cost. This is local
  # to the standalone validation project and does not alter the plugin compiler flags.
  target_compile_options(vespa_geometry_test_common PUBLIC
    /bigobj /utf-8 "$<$<CONFIG:Release>:/O1>")
endif()

function(vespa_geometry_add_test name test_file)
  set(_runner "${CMAKE_CURRENT_BINARY_DIR}/runners/${name}.cxx")
  file(GENERATE OUTPUT "${_runner}" CONTENT
    "int ${name}(int, char*[]);\nint main(int argc, char* argv[]) { return ${name}(argc, argv); }\n")
  add_executable(${name} "${_runner}" "${VESPA_SOURCE_DIR}/${test_file}" ${ARGN})
  target_link_libraries(${name} PRIVATE vespa_geometry_test_common)
  add_test(NAME ${name} COMMAND ${name})
  set_tests_properties(${name} PROPERTIES TIMEOUT 60)

  if(WIN32)
    set(_runtime_dirs "$<TARGET_FILE_DIR:VTK::CommonCore>" ${VESPA_TEST_RUNTIME_DIRS})
    if(TARGET TBB::tbb)
      list(APPEND _runtime_dirs "$<TARGET_FILE_DIR:TBB::tbb>")
    endif()
    foreach(_runtime_dir IN LISTS _runtime_dirs)
      set_property(TEST ${name} APPEND PROPERTY ENVIRONMENT_MODIFICATION
        "PATH=path_list_prepend:${_runtime_dir}")
    endforeach()
  endif()
endfunction()

vespa_geometry_add_test(TestSHYXConvexHullPointCloud
  vespa/shyx/ConvexHullFilter/Testing/TestSHYXConvexHullPointCloud.cxx
  "${VESPA_SOURCE_DIR}/vespa/shyx/ConvexHullFilter/vtkSHYXConvexHullFilter.cxx")
vespa_geometry_add_test(TestSHYXEnhancedRulerDataSets
  vespa/shyx/EnhancedRuler/Testing/TestSHYXEnhancedRulerDataSets.cxx
  "${VESPA_SOURCE_DIR}/vespa/shyx/EnhancedRuler/vtkSHYXEnhancedRuler.cxx")
vespa_geometry_add_test(TestSRAdvancingFrontConnectivity
  vespa/vespa/ShapeReconstruction/Testing/TestSRAdvancingFrontConnectivity.cxx
  "${VESPA_SOURCE_DIR}/vespa/vespa/ShapeReconstruction/vtkCGALAdvancingFrontSurfaceReconstruction.cxx")
vespa_geometry_add_test(TestPMPSignedDistancePadding
  vespa/vespa/PolygonMeshProcessing/Testing/TestPMPSignedDistancePadding.cxx
  "${VESPA_SOURCE_DIR}/vespa/vespa/PolygonMeshProcessing/vtkCGALSignedDistanceFunction.cxx")

add_library(vespa_geometry_test_reunion STATIC
  "${VESPA_SOURCE_DIR}/vespa/shyx/SelectionFillAlphaReunion/vtkSHYXSelectionFillAlphaReunionFilter.cxx"
  "${VESPA_SOURCE_DIR}/vespa/shyx/HoleFill/vtkSHYXHoleFillFilter.cxx"
  "${VESPA_SOURCE_DIR}/vespa/vespa/PolygonMeshProcessing/vtkCGALPatchFilling.cxx"
  "${VESPA_SOURCE_DIR}/vespa/vespa/PolygonMeshProcessing/vtkCGALAlphaWrapping.cxx")
target_link_libraries(vespa_geometry_test_reunion PUBLIC vespa_geometry_test_common)
vespa_geometry_add_test(TestSHYXSelectionFillInputMapping
  vespa/shyx/SelectionFillAlphaReunion/Testing/TestSHYXSelectionFillInputMapping.cxx)
target_link_libraries(TestSHYXSelectionFillInputMapping PRIVATE vespa_geometry_test_reunion)

vtk_module_autoinit(TARGETS
  TestSHYXConvexHullPointCloud
  TestSHYXEnhancedRulerDataSets
  TestSRAdvancingFrontConnectivity
  TestPMPSignedDistancePadding
  TestSHYXSelectionFillInputMapping
  MODULES ${VTK_LIBRARIES})
