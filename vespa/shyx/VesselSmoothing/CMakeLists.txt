vtk_module_add_module(vtkSHYXVesselSmoothing
  FORCE_STATIC
  CLASSES vtkSHYXVesselSmoothing)

vtk_module_link(vtkSHYXVesselSmoothing PRIVATE Eigen3::Eigen)
vespa_plugin_xml(SHYXVesselSmoothing.xml)
