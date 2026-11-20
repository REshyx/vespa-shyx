set(classes
  vtkVESPAAttributeTransfer)

vtk_module_add_module(vtkVESPACore
  ${FORCE_STATIC_MODULES_STRING}
  CLASSES ${classes}
  SOURCES vespaLog.cxx
  NOWRAP_HEADERS vespaLog.h
)

if(MSVC)
  target_compile_options(vtkVESPACore PRIVATE /utf-8)
endif()
