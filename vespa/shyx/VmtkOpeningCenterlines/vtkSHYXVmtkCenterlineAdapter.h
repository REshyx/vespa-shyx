#ifndef vtkSHYXVmtkCenterlineAdapter_h
#define vtkSHYXVmtkCenterlineAdapter_h

#include "vtkvmtkPolyDataCenterlines.h"

class vtkPolyDataNormals;

// Opening Centerlines uses surface point seeds on a closed surface and traces the
// full Voronoi diagram without resampling. Reuse VMTK's endpoint and line ordering.
class vtkSHYXVmtkCenterlineAdapter final : public vtkvmtkPolyDataCenterlines
{
public:
  static vtkSHYXVmtkCenterlineAdapter* New();
  vtkTypeMacro(vtkSHYXVmtkCenterlineAdapter, vtkvmtkPolyDataCenterlines);

protected:
  int RequestData(vtkInformation*, vtkInformationVector**, vtkInformationVector*) override;

private:
  bool BuildInternalTetrahedra(vtkPolyDataNormals* surfaceNormals);
  void BuildVoronoi();
};

#endif
