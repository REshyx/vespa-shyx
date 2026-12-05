set(classes
  vtkSIDyeCacheTimelineProperty
  vtkSIDyeCacheUsageProperty)
vtk_module_add_module(vtkSIDyeCacheTimeline
  FORCE_STATIC
  CLASSES ${classes}
)
