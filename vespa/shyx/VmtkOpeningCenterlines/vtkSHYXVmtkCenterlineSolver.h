#ifndef vtkSHYXVmtkCenterlineSolver_h
#define vtkSHYXVmtkCenterlineSolver_h

#include <vtkSmartPointer.h>

struct SHYXVmtkVoronoiData;
class vtkDoubleArray;
class vtkIdList;
class vtkPolyData;

vtkSmartPointer<vtkDoubleArray> SHYXSolveVmtkFastMarching(
  const SHYXVmtkVoronoiData& data, vtkIdList* sources, vtkIdList* stopTargets);

void SHYXTraceVmtkCenterlines(const SHYXVmtkVoronoiData& data, vtkDoubleArray* times,
  vtkIdList* sourcePoles, vtkIdList* targetPoles, vtkIdList* surfaceTargets,
  const char* radiusArrayName, const char* edgeArrayName, const char* edgePCoordArrayName,
  vtkPolyData* output, vtkIdList* hitTargets);

#endif
