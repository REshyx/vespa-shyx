#ifndef vtkSHYXVmtkCGALDelaunay_h
#define vtkSHYXVmtkCGALDelaunay_h

#include <vtkSmartPointer.h>
#include <vtkType.h>

#include <vector>

class vtkPolyData;
class vtkUnstructuredGrid;
class SHYXVmtkTimingLog;

bool SHYXHasCGALParallelDelaunay();

// Keep the original surface point IDs, including a mapping for exact duplicates.
// Throws on unavailable support, invalid coordinates, or a non-volume point set.
vtkSmartPointer<vtkUnstructuredGrid> SHYXBuildCGALParallelDelaunay(vtkPolyData* surface,
  std::vector<vtkIdType>& pointRepresentatives, SHYXVmtkTimingLog& timingLog);

#endif
