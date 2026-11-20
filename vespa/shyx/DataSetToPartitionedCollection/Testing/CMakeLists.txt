cmake_minimum_required(VERSION 3.20)

# This directory can be configured independently; it never configures the main VESPA build.
if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
  project(SHYXExodusRegression LANGUAGES C CXX)
  set(CMAKE_CXX_STANDARD 17)
  set(CMAKE_CXX_STANDARD_REQUIRED ON)
  find_package(VTK REQUIRED COMPONENTS CommonCore CommonDataModel CommonExecutionModel
    CommonSystem FiltersCore FiltersExtraction FiltersGeometry IOIOSS IOXMLParser ParallelCore ioss)
  file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/vtkSHYXDataSetToPartitionedCollectionModule.h" "#pragma once\n")
  file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/vtkSHYXPartitionedCollectionWslSimulationModule.h"
    "#pragma once\n#define VTKSHYXPARTITIONEDCOLLECTIONWSLSIMULATION_EXPORT\n")
  add_library(shyx_exodus_under_test STATIC
    ../vtkSHYXDataSetToPartitionedCollection.cxx
    ../../PartitionedCollectionWslSimulation/vtkSHYXPartitionedCollectionWslSimulation.cxx)
  target_include_directories(shyx_exodus_under_test PUBLIC .. ../../PartitionedCollectionWslSimulation
    "${CMAKE_CURRENT_BINARY_DIR}")
  target_link_libraries(shyx_exodus_under_test PUBLIC ${VTK_LIBRARIES})
  if(MSVC)
    target_compile_options(shyx_exodus_under_test PRIVATE /utf-8)
  endif()
  enable_testing()
else()
  add_library(shyx_exodus_under_test INTERFACE)
  target_link_libraries(shyx_exodus_under_test INTERFACE
    vtkSHYXDataSetToPartitionedCollection vtkSHYXPartitionedCollectionWslSimulation
    VTK::IOIOSS VTK::IOXMLParser VTK::ParallelCore)
  target_include_directories(shyx_exodus_under_test INTERFACE .. ../../PartitionedCollectionWslSimulation)
endif()

foreach(test IN ITEMS TestExodusRoundTrip TestWslSimulationPreflight)
  add_executable(${test} ${test}.cxx)
  target_link_libraries(${test} PRIVATE shyx_exodus_under_test)
  if(MSVC)
    target_compile_options(${test} PRIVATE /utf-8)
  endif()
  vtk_module_autoinit(TARGETS ${test} MODULES VTK::IOIOSS)
  add_test(NAME SHYX_${test}
    COMMAND ${test} "${CMAKE_CURRENT_BINARY_DIR}/artifacts"
      "${CMAKE_CURRENT_SOURCE_DIR}/../../PartitionedCollectionWslSimulation/SHYXPartitionedCollectionWslSimulation.xml")
endforeach()
