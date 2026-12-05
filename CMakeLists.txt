cmake_minimum_required(VERSION 3.20)
project(vespa VERSION 0.2.0)

## Testing
option(BUILD_TESTING "Build Testing" OFF)
if (BUILD_TESTING)
  enable_testing()
endif()

## Config

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)


set(Boost_DIR "C:/SoftWare/boost_1_82_0/lib64-msvc-14.2/cmake/Boost-1.82.0")
set(CGAL_DIR C:/SoftWare/CGAL-6.1.1)
set(ParaView_DIR C:/SoftWare/Paraview/install-qt6-tbb/lib/cmake/paraview-6.0)
set(Qt6_DIR C:/SoftWare/QT/msvc2022_64/lib/cmake/Qt6)
set(TBB_DIR "C:/SoftWare/oneapi-tbb-2021.12.0/lib/cmake/tbb")
set(MKL_DIR "C:/Program Files (x86)/Intel/oneAPI/mkl/2025.3/lib/cmake/mkl")
set(Eigen3_DIR C:/SoftWare/eigen-3.4.0/install/x64-Release/share/eigen3/cmake)


include(GNUInstallDirs)
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/${CMAKE_INSTALL_BINDIR}")
set(CMAKE_LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/${CMAKE_INSTALL_LIBDIR}")
set(CMAKE_ARCHIVE_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/${CMAKE_INSTALL_LIBDIR}")

get_property(generator_is_multi_config GLOBAL PROPERTY GENERATOR_IS_MULTI_CONFIG)
if (NOT CMAKE_BUILD_TYPE AND NOT generator_is_multi_config)
  message(STATUS "Setting build type to 'Release'.")
  set(CMAKE_BUILD_TYPE "Release" CACHE STRING "Choose the type of build." FORCE)
  set_property(CACHE CMAKE_BUILD_TYPE PROPERTY STRINGS "Debug" "Release" "RelWithDebInfo")
endif ()

option(BUILD_SHARED_LIBS "Build shared library" ON)
set(VESPA_BUILD_PV_PLUGIN ON CACHE BOOL "Build VESPA ParaView plugin")
# SMP (vtkSMPTools): ON for TBB ParaView, OFF for official ParaView (avoids crash)
if(ParaView_DIR MATCHES "tbb")
  set(VESPA_USE_SMP_DEFAULT ON)
else()
  set(VESPA_USE_SMP_DEFAULT OFF)
endif()
option(VESPA_USE_SMP "Use VTK SMP in supported filters, including remesh ICC and DensityBasedSampler (disable for incompatible ParaView builds)" ${VESPA_USE_SMP_DEFAULT})

option(VESPA_USE_CGAL "Build CGAL-backed modules (vespa/vespa, Algorithm helpers, SHYX filters that DEPENDS CGAL)" ON)
option(VESPA_USE_VMTK "Build SHYX VMTK-backed modules (centerlines, Centerline Merge, Image AntiAlias; VMTK must match ParaView VTK)" ON)
option(VESPA_USE_SNAPPYHEXMESH "Build SHYX SnappyHexMesh filter (in-tree shyx-snappyhex + FOAM_SOURCE_DIR)" ON)
set(VMTK_DIR "C:/SoftWare/vmtk-install" CACHE PATH
  "VMTK install prefix: include/vmtk, lib (vtkvmtk*.lib), and the ITK that ships with VMTK")

# Plugin 妯″紡涓嬪皢 vespa 妯″潡鍏ㄩ儴缂栬瘧涓洪潤鎬佸簱骞堕摼鎺ヨ繘 VESPAPlugin.dll锛屾棤闇€鍐嶉厤缃?build\bin\Release 鍒?PATH
if (VESPA_BUILD_PV_PLUGIN)
    set(BUILD_SHARED_LIBS OFF CACHE BOOL "Build shared libraries; OFF when building ParaView plugin so all modules are linked into VESPAPlugin.dll" FORCE)
    message(STATUS "VESPA: Building ParaView plugin with static vespa modules (all linked into VESPAPlugin.dll)")
endif()

include(CTest)

## Deps

find_package(Ceres 2.0 QUIET)
message(STATUS "Found Ceres ${Ceres_VERSION}")
option(USE_CERES "Use Ceres library" ${CERES_FOUND})
if (${USE_CERES} AND NOT ${CERES_FOUND})
  message(FATAL_ERROR "USE_CERES is set to ON, but Ceres in considered NOT found.")
endif()

find_package(Eigen3 3.2.0 REQUIRED)
message(STATUS "Found Eigen3 ${Eigen3_VERSION}")

option(VESPA_USE_MKL "Use Intel MKL for Clebsch Map Filter (Eigen BLAS/LAPACK + Pardiso)" ON)
# MKL 榛樿绾跨▼灞備负 intel_thread锛堜緷璧?libiomp5md锛夈€傝涓?tbb_thread 鍒欎笌 oneTBB 閾炬帴锛岄渶 TBB_DIR 鍙 find_package(TBB CONFIG) 鎵惧埌銆?option(VESPA_MKL_THREADING_TBB "Use oneTBB as Intel MKL threading layer (avoids Intel OpenMP runtime for MKL)" ON)
if (VESPA_USE_MKL)
  set(MKL_LINK "static" CACHE STRING "MKL link type: static, dynamic, or sdl")
  set(MKL_INTERFACE "lp64" CACHE STRING "MKL interface: lp64 or ilp64")
  if (VESPA_MKL_THREADING_TBB)
    set(MKL_THREADING "tbb_thread" CACHE STRING "oneMKL threading: intel_thread, gnu_thread, tbb_thread, sequential" FORCE)
    message(STATUS "VESPA: MKL threading layer set to tbb_thread (oneTBB)")
  else ()
    set(MKL_THREADING "intel_thread" CACHE STRING "oneMKL threading: intel_thread, gnu_thread, tbb_thread, sequential" FORCE)
    message(STATUS "VESPA: MKL threading layer set to intel_thread (Intel OpenMP)")
  endif ()
  find_package(MKL CONFIG QUIET PATHS ${MKL_DIR})
  if (MKL_FOUND)
    message(STATUS "VESPA_USE_MKL: Intel MKL found, Clebsch filter will use MKL acceleration")
  else()
    message(WARNING "VESPA_USE_MKL is ON but MKL not found. Set MKL_DIR (e.g. ${MKL_DIR})")
    set(VESPA_USE_MKL OFF)
  endif()
endif()

# TetGen library for tetrahedral meshing (SHYX TetGen filter)
add_subdirectory(${CMAKE_SOURCE_DIR}/TetGen-1.6.0 ${CMAKE_BINARY_DIR}/TetGen-1.6.0)
message(STATUS "TetGen: enabled for SHYX surface-to-volume meshing")
# tet must be in the export set because the exported vtkSHYXTetGen module links to it
install(TARGETS tet EXPORT vespa
  ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR}
  COMPONENT development
)

## VTK Module
## ----------


if (VESPA_BUILD_PV_PLUGIN)
  if(VTK_DIR AND NOT ParaView_DIR)
    # old VTK_DIR
    unset(VTK_DIR CACHE)
  endif()
  # Qt6 涓嶅啀鎻愪緵 xmlpatterns锛汸araView 6 鐢熸垚鎻掍欢甯姪鏂囨。鏃朵粛闇€瑕?Qt5 鐨?xmlpatterns.exe銆?  # 瑙?ParaView 瀹夎鏍戜腑 ParaViewClient.cmake锛坧araview_client_documentation锛夈€?  # 椤讳负銆孮t5 鏍圭洰褰曘€嶏細ParaView 浼氬湪 ${hint}/msvc2017_64/bin 绛夎矾寰勪笅鏌ユ壘 xmlpatterns銆?  set(_vespa_qt5_xmlpatterns_root "C:/SoftWare/QT")
  if (EXISTS "${_vespa_qt5_xmlpatterns_root}/msvc2017_64/bin/xmlpatterns.exe")
    set(ParaView_QT5_XMLPATTERNS_HINT "${_vespa_qt5_xmlpatterns_root}" CACHE PATH
      "Qt5 瀹夎鏍圭洰褰曪紙鍏朵笅 msvc*_64/bin 鍚?xmlpatterns.exe锛屼緵 Qt6 鐗?ParaView 鐨勬彃浠舵枃妗ｇ敓鎴愪娇鐢級" FORCE)
  elseif (NOT DEFINED ParaView_QT5_XMLPATTERNS_HINT)
    set(ParaView_QT5_XMLPATTERNS_HINT "${_vespa_qt5_xmlpatterns_root}" CACHE PATH
      "Qt5 瀹夎鏍圭洰褰曪紙鍏朵笅 msvc*_64/bin 鍚?xmlpatterns.exe锛屼緵 Qt6 鐗?ParaView 鐨勬彃浠舵枃妗ｇ敓鎴愪娇鐢級")
  endif()
  unset(_vespa_qt5_xmlpatterns_root)
  find_package(ParaView REQUIRED)
  message(STATUS "Found ParaView ${ParaView_VERSION}")
else()
  find_package(VTK
    COMPONENTS
      CommonCore
      CommonDataModel
      CommonExecutionModel
      FiltersCore
      FiltersExtraction
      FiltersGeometry
      freetype
      Python
    OPTIONAL_COMPONENTS
      CommonSystem
      IOXML
      TestingCore)
  message(STATUS "Found VTK ${VTK_VERSION}")
endif()

## Options
option(FORCE_STATIC_MODULES "Build VTK modules statically" OFF)
mark_as_advanced(FORCE_STATIC_MODULES)
if (FORCE_STATIC_MODULES)
  set(FORCE_STATIC_MODULES_STRING FORCE_STATIC)
else ()
  set(FORCE_STATIC_MODULES_STRING)
endif()

option(BUILD_PYTHON_WRAPPERS "Build python wrapping" OFF)
if(BUILD_PYTHON_WRAPPERS)
  vtk_module_python_default_destination(python_destination)
endif()

## Module build
# Recursively discover vtk.module under vespa/: Algorithm (shared), vespa/vespa (upstream CGAL),
# vespa/shyx, and any future author folder. CGAL is one backend, not the project identity.
# CONFIGURE_DEPENDS: adding/removing vespa/**/vtk.module re-runs Configure (VTK's
# vtk_module_find_modules uses a plain GLOB and can miss new modules until cache wipe).
file(GLOB_RECURSE vespa_module_files
  CONFIGURE_DEPENDS
  "${CMAKE_CURRENT_SOURCE_DIR}/vespa/vtk.module")
list(LENGTH vespa_module_files _vespa_n_module_files)
message(STATUS "VESPA: scanned ${_vespa_n_module_files} vtk.module file(s) under vespa/")
unset(_vespa_n_module_files)
if(NOT VESPA_USE_VMTK)
  list(FILTER vespa_module_files EXCLUDE REGEX "VmtkPolyDataCenterlines")
  list(FILTER vespa_module_files EXCLUDE REGEX "VmtkOpeningCenterlines")
  list(FILTER vespa_module_files EXCLUDE REGEX "VmtkCenterlineMerge")
  list(FILTER vespa_module_files EXCLUDE REGEX "ImageAntiAlias")
else()
  file(GLOB _vespa_vmtk_itk_cfg "${VMTK_DIR}/lib/cmake/ITK-*/ITKConfig.cmake")
  if(NOT _vespa_vmtk_itk_cfg)
    list(FILTER vespa_module_files EXCLUDE REGEX "ImageAntiAlias")
    message(WARNING "VESPA: no ITKConfig under VMTK_DIR (${VMTK_DIR}); skipping SHYX Image AntiAlias")
  endif()
  unset(_vespa_vmtk_itk_cfg)
endif()
set(SHYX_SNAPPYHEX_READY FALSE)
if(VESPA_USE_SNAPPYHEXMESH)
  include("${CMAKE_CURRENT_SOURCE_DIR}/CMake/SHYXSnappyHexInTree.cmake")
endif()
if(NOT VESPA_USE_SNAPPYHEXMESH OR NOT SHYX_SNAPPYHEX_READY)
  list(FILTER vespa_module_files EXCLUDE REGEX "SnappyHexMesh")
  list(FILTER vespa_module_files EXCLUDE REGEX "ExtendedFeatureEdgeMesh")
  if(VESPA_USE_SNAPPYHEXMESH AND NOT SHYX_SNAPPYHEX_READY)
    set(VESPA_USE_SNAPPYHEXMESH OFF)
  endif()
endif()
if(VESPA_USE_VMTK)
  message(STATUS "VESPA: VMTK-backed modules enabled (VMTK_DIR=${VMTK_DIR})")
endif()
# ParaView-only: Representation / SM Domain modules depend on ParaView::Remoting* (skip when building VTK-only)
if (NOT VESPA_BUILD_PV_PLUGIN)
  list(FILTER vespa_module_files EXCLUDE REGEX "Representation")
  list(FILTER vespa_module_files EXCLUDE REGEX "SelectionBoundsDomain")
  list(FILTER vespa_module_files EXCLUDE REGEX "DyeCacheTimeline")
endif ()

# CGAL is optional: only find_package when remaining modules actually DEPENDS vtkCGALAlgorithm / CGAL::CGAL.
set(_vespa_cgal_module_files)
foreach(_vespa_mf IN LISTS vespa_module_files)
  file(READ "${_vespa_mf}" _vespa_mf_content)
  if(_vespa_mf_content MATCHES "vtkCGALAlgorithm" OR _vespa_mf_content MATCHES "CGAL::CGAL")
    list(APPEND _vespa_cgal_module_files "${_vespa_mf}")
  endif()
  unset(_vespa_mf_content)
endforeach()
unset(_vespa_mf)

set(VESPA_ADAPTIVE_REMESHING OFF CACHE INTERNAL "vtkSHYXAdaptiveIsotropicRemesher state" FORCE)
set(VESPA_ALPHA_WRAPPING OFF CACHE INTERNAL "vtkCGALAlphaWrapping state" FORCE)
set(VESPA_MESH_SMOOTHING OFF CACHE INTERNAL "vtkCGALMeshSmoothing state" FORCE)
set(VESPA_BUILT_WITH_CGAL OFF CACHE INTERNAL "Whether this build found CGAL and kept CGAL modules" FORCE)

if(VESPA_USE_CGAL AND _vespa_cgal_module_files)
  find_package(CGAL 5.3.0 REQUIRED)
  message(STATUS "Found CGAL ${CGAL_VERSION}")
  include(CGAL_Eigen3_support)
  find_package(TBB QUIET)
  include(CGAL_TBB_support)
  if(TARGET CGAL::TBB_support)
    message(STATUS "CGAL TBB parallel support: ENABLED")
  else()
    message(STATUS "CGAL TBB parallel support: disabled (TBB not found)")
  endif()
  set(VESPA_BUILT_WITH_CGAL ON CACHE INTERNAL "Whether this build found CGAL and kept CGAL modules" FORCE)
  if (NOT CGAL_VERSION VERSION_GREATER_EQUAL 6.0)
    list(FILTER vespa_module_files EXCLUDE REGEX "AdaptiveIsotropicRemesher")
  else()
    set(VESPA_ADAPTIVE_REMESHING ON CACHE INTERNAL "vtkSHYXAdaptiveIsotropicRemesher state" FORCE)
  endif()
  if (NOT CGAL_VERSION VERSION_GREATER_EQUAL 5.5)
    list(FILTER vespa_module_files EXCLUDE REGEX "SelectionFillAlphaReunion")
    list(FILTER vespa_module_files EXCLUDE REGEX "AutoMeshRepair")
    list(FILTER vespa_module_files EXCLUDE REGEX "shyx.AlphaWrapping")
  endif()
elseif(NOT VESPA_USE_CGAL AND _vespa_cgal_module_files)
  list(REMOVE_ITEM vespa_module_files ${_vespa_cgal_module_files})
  list(LENGTH _vespa_cgal_module_files _vespa_cgal_skipped)
  message(STATUS "VESPA_USE_CGAL=OFF: skipped ${_vespa_cgal_skipped} CGAL-backed module(s); find_package(CGAL) not run")
  unset(_vespa_cgal_skipped)
else()
  message(STATUS "No CGAL-backed modules in the enabled set; skip find_package(CGAL)")
endif()
unset(_vespa_cgal_module_files)

if(BUILD_TESTING)
  set(_vespa_enable_tests "ON")
else()
  set(_vespa_enable_tests "OFF")
endif()

include("${CMAKE_CURRENT_SOURCE_DIR}/CMake/VespaPluginXml.cmake")

vtk_module_scan(
  MODULE_FILES     ${vespa_module_files}
  PROVIDES_MODULES vespa_provided_modules
  WANT_BY_DEFAULT  ON
  ENABLE_TESTS     ${_vespa_enable_tests})

vtk_module_build(
  MODULES         ${vespa_provided_modules}
  INSTALL_EXPORT  vespa
  INSTALL_HEADERS ON
  CMAKE_DESTINATION   "${CMAKE_INSTALL_LIBDIR}/cmake/vespa"
  HEADERS_DESTINATION "include")

if (TARGET vtkSHYXSnappyHexMesh AND TARGET shyx_snappyhex_ep)
  add_dependencies(vtkSHYXSnappyHexMesh shyx_snappyhex_ep)
endif()
if (TARGET vtkSHYXExtendedFeatureEdgeMesh AND TARGET shyx_snappyhex_ep)
  add_dependencies(vtkSHYXExtendedFeatureEdgeMesh shyx_snappyhex_ep)
endif()

## Install
set(vespaExport ${vespa_provided_modules})

include(CMakePackageConfigHelpers)

configure_package_config_file(
    ${PROJECT_SOURCE_DIR}/CMake/vespa.cmake.in
    ${PROJECT_BINARY_DIR}/vespa-config.cmake
    INSTALL_DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/vespa
)

write_basic_package_version_file(
    ${PROJECT_BINARY_DIR}/vespa-config-version.cmake
    VERSION ${PROJECT_VERSION}
    COMPATIBILITY AnyNewerVersion
)

install(
  FILES       ${CMAKE_BINARY_DIR}/vespa-config.cmake
              ${CMAKE_BINARY_DIR}/vespa-config-version.cmake
  DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/vespa
  COMPONENT   development)

## ParaView plugin
## ---------------

if (VESPA_BUILD_PV_PLUGIN)

  # disable unsupported python wrapping
  if (NOT TARGET VTK::PythonUsed)
    message(STATUS "ParaView has python disabled, no python wrapping available.")
    set(BUILD_PYTHON_WRAPPERS OFF CACHE BOOL "Python wrapping (disabled)" FORCE)
  endif()

  set("_paraview_plugin_default_${CMAKE_PROJECT_NAME}" ON)
  paraview_plugin_scan(
    PLUGIN_FILES      "${CMAKE_SOURCE_DIR}/ParaViewPlugin/paraview.plugin"
    ENABLE_BY_DEFAULT ON
    PROVIDES_PLUGINS  vespa_plugins
    REQUIRES_MODULES  vespa_required_modules)

  foreach (module IN LISTS vespa_required_modules)
    if (NOT TARGET "${module}")
      message("${CMAKE_PROJECT_NAME}: missing required module ${module}")
      return ()
    endif ()
  endforeach ()

  # 鎻掍欢鐩爣蹇呴』鏄?SHARED(DLL) 渚?ParaView 鍔犺浇锛泇espa 妯″潡宸插湪涓婇潰 vtk_module_build 鏃跺缓涓洪潤鎬佸簱锛屼細閾炬帴杩涙 DLL
  set(BUILD_SHARED_LIBS ON)

  paraview_plugin_build(
    TARGET VESPAPVPLUGIN
    PLUGINS ${vespa_plugins}
    INSTALL_HEADERS OFF
    RUNTIME_DESTINATION "${CMAKE_INSTALL_BINDIR}"
    LIBRARY_DESTINATION "${CMAKE_INSTALL_LIBDIR}"
    LIBRARY_SUBDIRECTORY "${PARAVIEW_PLUGIN_SUBDIR}"
  )


endif()


## Python wrapping
## ---------------

if(BUILD_PYTHON_WRAPPERS)
  vtk_module_wrap_python(
    MODULES         ${vespa_provided_modules}
    WRAPPED_MODULES vespa_wrapped_modules
    TARGET          VESPA::Python
    INSTALL_EXPORT  vespaPython
    PYTHON_PACKAGE  "vespa"
    MODULE_DESTINATION  "${python_destination}"
    CMAKE_DESTINATION   "${CMAKE_INSTALL_LIBDIR}/cmake/vespaPython"
    LIBRARY_DESTINATION "${CMAKE_INSTALL_LIBDIR}"
    INSTALL_HEADERS ON
    BUILD_STATIC    OFF)

  # Generate __init__.py
  set(python_modules)
  foreach(module ${vespa_wrapped_modules})
    list(APPEND python_modules "'${module}'")
  endforeach()

  set(InitContent "__all__ = ${python_modules}")

  file(GENERATE
    OUTPUT  "${CMAKE_BINARY_DIR}/${python_destination}/vespa/__init__.py"
    CONTENT "${InitContent}")
  install(
    FILES       "${CMAKE_BINARY_DIR}/${python_destination}/vespa/__init__.py"
    DESTINATION "${python_destination}/vespa/")

  # Install vespaPython
  export(
    EXPORT    vespaPython
    NAMESPACE VESPA::
    FILE "${CMAKE_BINARY_DIR}/${python_destination}/vespaPython/vespaPython-targets.cmake")
  install(
    EXPORT    vespaPython
    NAMESPACE VESPA::
    FILE      vespaPython-targets.cmake
    DESTINATION "${CMAKE_INSTALL_LIBDIR}/cmake/vespaPython")

endif()
