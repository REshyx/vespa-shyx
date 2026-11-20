set(classes
  vtkSHYXVmtkOpeningCenterlines)

vtk_module_add_module(vtkSHYXVmtkOpeningCenterlines
  FORCE_STATIC
  CLASSES ${classes}
  SOURCES vtkSHYXVmtkCenterlineAdapter.cxx vtkSHYXVmtkVoronoiData.cxx vtkSHYXVmtkCenterlineSolver.cxx
          vtkSHYXVmtkTimingLog.cxx vtkSHYXVmtkCGALDelaunay.cxx vtkSHYXVmtkInnerSeedPaths.cxx
  PRIVATE_HEADERS vtkSHYXVmtkCenterlineAdapter.h vtkSHYXVmtkVoronoiData.h vtkSHYXVmtkCenterlineSolver.h
                  vtkSHYXVmtkTimingLog.h vtkSHYXVmtkCGALDelaunay.h vtkSHYXVmtkCGALInsertion.h
                  vtkSHYXVmtkExtraScheduling.h vtkSHYXVmtkInnerSeedPaths.h)

# Keep the VMTK/VTK backend available in builds without CGAL or TBB.
set(VESPA_VMTK_DEFAULT_DELAUNAY_BACKEND 0)
if(VESPA_USE_CGAL AND TARGET CGAL::TBB_support)
  set(VESPA_VMTK_DEFAULT_DELAUNAY_BACKEND 1)
  target_compile_definitions(vtkSHYXVmtkOpeningCenterlines PRIVATE VESPA_VMTK_CGAL_PARALLEL)
  vtk_module_link(vtkSHYXVmtkOpeningCenterlines PRIVATE CGAL::CGAL CGAL::TBB_support)
  message(STATUS "VMTK Opening Centerlines: parallel CGAL Delaunay backend enabled")
endif()

set(_vmtk_root "${VMTK_DIR}")
if(NOT EXISTS "${_vmtk_root}/include/vmtk/vtkvmtkPolyDataCenterlines.h")
  message(FATAL_ERROR
    "VMTK headers not found at \"${_vmtk_root}/include/vmtk\". Set VMTK_DIR to your VMTK install root.")
endif()

target_include_directories(vtkSHYXVmtkOpeningCenterlines
  PRIVATE
    "${_vmtk_root}/include/vmtk")

set(_vmtk_vtk_libs
  vtkvmtkCommon
  vtkvmtkComputationalGeometry
  vtkvmtkContrib
  vtkvmtkDifferentialGeometry
  vtkvmtkIO
  vtkvmtkMisc
  vtkvmtkSegmentation
  vtkvmtkITK)

foreach(_vmtk_lib IN LISTS _vmtk_vtk_libs)
  find_library(_vespa_vmtk_lib_${_vmtk_lib} NAMES "${_vmtk_lib}"
    PATHS "${_vmtk_root}/lib" NO_DEFAULT_PATH REQUIRED)
  target_link_libraries(vtkSHYXVmtkOpeningCenterlines PRIVATE "${_vespa_vmtk_lib_${_vmtk_lib}}")
endforeach()

find_library(_vespa_vmtk_nl NAMES nl PATHS "${_vmtk_root}/lib" NO_DEFAULT_PATH REQUIRED)
target_link_libraries(vtkSHYXVmtkOpeningCenterlines PRIVATE "${_vespa_vmtk_nl}")

if(MSVC)
  target_compile_options(vtkSHYXVmtkOpeningCenterlines PRIVATE /utf-8)
endif()

# Match the proxy default to the C++ constructor in optional-backend builds.
configure_file(SHYXVmtkOpeningCenterlines.xml
  "${CMAKE_CURRENT_BINARY_DIR}/SHYXVmtkOpeningCenterlines.xml" @ONLY)
vespa_plugin_xml("${CMAKE_CURRENT_BINARY_DIR}/SHYXVmtkOpeningCenterlines.xml")
