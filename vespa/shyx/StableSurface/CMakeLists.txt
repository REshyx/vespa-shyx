set(classes
  vtkSHYXStableSurface)
vtk_module_add_module(vtkSHYXStableSurface
  FORCE_STATIC
  CLASSES ${classes})

vespa_plugin_xml(SHYXStableSurface.xml)
