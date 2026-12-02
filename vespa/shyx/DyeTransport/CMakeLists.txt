set(classes
  vtkSHYXDyeTransport)
# 强制静态链接，打包进 VESPAPlugin.dll
vtk_module_add_module(vtkSHYXDyeTransport
  FORCE_STATIC
  CLASSES ${classes}
)

vespa_plugin_xml(SHYXDyeTransport.xml)
