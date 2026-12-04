set(classes
  vtkSIDyeCflStepProperty
  vtkSMDyeSubstepDomain)
vtk_module_add_module(vtkSMDyeSubstepDomain
  FORCE_STATIC
  CLASSES ${classes})
