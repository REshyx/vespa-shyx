set(classes
  vtkSHYXDyeTransport)
# 强制静态链接，打包进 VESPAPlugin.dll
vtk_module_add_module(vtkSHYXDyeTransport
  FORCE_STATIC
  CLASSES ${classes}
)
# 可选的 GPU 子步循环：OpenCL 由驱动在运行时编译并加载，构建不需要任何 SDK。
vtk_module_sources(vtkSHYXDyeTransport PRIVATE vtkSHYXDyeGpuBackend.cxx)

vespa_plugin_xml(SHYXDyeTransport.xml)
