cmake_minimum_required(VERSION 3.20)
project(VESPAImplementationFixTests LANGUAGES CXX)
set(CMAKE_CXX_STANDARD 17)
if(MSVC)
  add_compile_options(/utf-8)
endif()
enable_testing()

get_filename_component(VESPA_SOURCE_DIR "${CMAKE_CURRENT_LIST_DIR}/../../.." ABSOLUTE)
find_package(ParaView REQUIRED)
find_package(Qt6 REQUIRED COMPONENTS Core Widgets)
find_package(Eigen3 3.2 REQUIRED)

add_executable(TestClientFixes TestClientFixes.cxx)
target_include_directories(TestClientFixes PRIVATE "${VESPA_SOURCE_DIR}/ParaViewPlugin")
target_link_libraries(TestClientFixes PRIVATE Qt6::Core ParaView::RemotingApplication)
add_test(NAME ClientAtomicCheckpointAndProxyNames COMMAND TestClientFixes)

add_executable(TestCheckpointSessions TestCheckpointSessions.cxx)
target_include_directories(TestCheckpointSessions PRIVATE "${VESPA_SOURCE_DIR}/ParaViewPlugin")
target_link_libraries(TestCheckpointSessions PRIVATE Qt6::Core)
add_test(NAME ClientCheckpointSessions COMMAND TestCheckpointSessions)

add_executable(TestCheckpointPlugin TestCheckpointPlugin.cxx)
target_include_directories(TestCheckpointPlugin PRIVATE "${VESPA_SOURCE_DIR}/ParaViewPlugin")
target_link_libraries(TestCheckpointPlugin PRIVATE ParaView::pqApplicationComponents Qt6::Widgets)
set(VESPA_PLUGIN "" CACHE FILEPATH "Rebuilt VESPAPlugin DLL for checkpoint integration testing")
if(VESPA_PLUGIN)
  add_test(NAME ClientCheckpointPlugin COMMAND TestCheckpointPlugin "${VESPA_PLUGIN}")
  set_tests_properties(ClientCheckpointPlugin PROPERTIES
    PASS_REGULAR_EXPRESSION "CHECKPOINT_PLUGIN_PASS:")
endif()

# Compile the actual algorithm sources in both configurations. Test-generated
# export headers are empty because these classes are linked directly into the exe.
file(MAKE_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/exports")
file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/exports/vtkVESPACoreModule.h"
  "#define VTKVESPACORE_EXPORT\n")
foreach(module IN ITEMS DensityBasedSampler ClebschMapFilter)
  string(TOUPPER "VTKSHYX${module}_EXPORT" export_macro)
  file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/exports/vtkSHYX${module}Module.h"
    "#define ${export_macro}\n")
endforeach()
foreach(mode IN ITEMS Serial SMP)
  set(test_target "TestStableRandom${mode}")
  add_executable(${test_target}
    TestStableRandom.cxx
    "${VESPA_SOURCE_DIR}/vespa/shyx/DensityBasedSampler/vtkSHYXDensityBasedSampler.cxx"
    "${VESPA_SOURCE_DIR}/vespa/shyx/ClebschMapFilter/vtkSHYXClebschMapFilter.cxx"
    "${VESPA_SOURCE_DIR}/vespa/Core/vespaLog.cxx")
  target_include_directories(${test_target} PRIVATE
    "${CMAKE_CURRENT_BINARY_DIR}/exports"
    "${VESPA_SOURCE_DIR}/vespa/shyx/DensityBasedSampler"
    "${VESPA_SOURCE_DIR}/vespa/shyx/ClebschMapFilter"
    "${VESPA_SOURCE_DIR}/vespa/Core")
  target_link_libraries(${test_target} PRIVATE Eigen3::Eigen
    VTK::CommonCore VTK::CommonDataModel VTK::CommonExecutionModel
    VTK::FiltersCore VTK::FiltersGeneral VTK::FiltersGeometry)
  if(mode STREQUAL "SMP")
    target_compile_definitions(${test_target} PRIVATE VESPA_USE_SMP)
  endif()
  add_test(NAME ${test_target} COMMAND ${test_target} 1)
endforeach()
add_test(NAME TestStableRandomSMP4 COMMAND TestStableRandomSMP 4)
find_package(Python3 REQUIRED COMPONENTS Interpreter)
add_test(NAME SerialSMPReproducibility COMMAND "${Python3_EXECUTABLE}"
  "${CMAKE_CURRENT_LIST_DIR}/compare_random.py"
  "$<TARGET_FILE:TestStableRandomSerial>" "$<TARGET_FILE:TestStableRandomSMP>")
