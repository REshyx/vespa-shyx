set(classes
  vtkSHYXAdaptiveIsotropicRemesher
  vtkSHYXRemeshWithEndpoint)
vtk_module_add_module(vtkSHYXAdaptiveIsotropicRemesher
  FORCE_STATIC
  CLASSES ${classes})

vtk_module_link(vtkSHYXAdaptiveIsotropicRemesher PRIVATE CGAL::Eigen3_support)
if(VESPA_USE_SMP)
  target_compile_definitions(vtkSHYXAdaptiveIsotropicRemesher PRIVATE VESPA_USE_SMP)
endif()
if(MSVC)
  target_compile_options(vtkSHYXAdaptiveIsotropicRemesher PRIVATE /utf-8)
endif()

vespa_plugin_xml(
  SHYXAdaptiveIsotropicRemesher.xml
  SHYXRemeshWithEndpoint.xml)
