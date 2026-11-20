cmake_minimum_required(VERSION 3.22)
project(VespaAttributeTransferTests LANGUAGES CXX)
set(CMAKE_CXX_STANDARD 17)
enable_testing()
find_package(VTK REQUIRED COMPONENTS CommonCore CommonDataModel CommonExecutionModel
  FiltersCore FiltersSources FiltersGeometry IOXML)
get_filename_component(CORE_DIR "${CMAKE_CURRENT_LIST_DIR}/../.." ABSOLUTE)
file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/vtkVESPACoreModule.h"
  "#pragma once\n#define VTKVESPACORE_EXPORT\n")
add_executable(TestClosestCellQuery TestClosestCellQuery.cxx
  "${CORE_DIR}/vtkVESPAAttributeTransfer.cxx" "${CORE_DIR}/vespaLog.cxx")
target_include_directories(TestClosestCellQuery PRIVATE "${CORE_DIR}" "${CMAKE_CURRENT_BINARY_DIR}")
target_link_libraries(TestClosestCellQuery PRIVATE ${VTK_LIBRARIES})
if(MSVC)
  target_compile_options(TestClosestCellQuery PRIVATE /utf-8)
endif()
add_test(NAME ClosestCellQuery COMMAND TestClosestCellQuery)
add_test(NAME ClosestCellQuerySequential COMMAND TestClosestCellQuery --serial)
