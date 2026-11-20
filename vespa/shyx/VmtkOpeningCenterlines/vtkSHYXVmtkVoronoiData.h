#ifndef vtkSHYXVmtkVoronoiData_h
#define vtkSHYXVmtkVoronoiData_h

#include <vtkSmartPointer.h>
#include <vtkType.h>

#include <array>
#include <memory>
#include <vector>

class vtkPolyData;
class vtkIdList;
class SHYXVmtkTimingLog;

// Shared read-only geometry. Propagation times and trace outputs belong to each solve.
struct SHYXVmtkVoronoiData
{
  vtkSmartPointer<vtkPolyData>       Diagram;
  vtkSmartPointer<vtkIdList>         PoleIds;
  std::vector<std::array<double, 3>> Points;
  std::vector<double>                Cost;
  std::vector<vtkIdType>             PointCellOffsets;
  std::vector<vtkIdType>             PointCells;
  std::vector<vtkIdType>             NeighborOffsets;
  std::vector<vtkIdType>             Neighbors;
  const vtkIdType*                   CellOffsets        = nullptr;
  const vtkIdType*                   Cells              = nullptr;
  vtkIdType                          DelaunayTetrahedra = 0;
  vtkIdType                          InternalTetrahedra = 0;
};

std::shared_ptr<const SHYXVmtkVoronoiData> SHYXBuildVmtkVoronoi(vtkPolyData* surface,
  bool flipNormals, double tolerance, const char* radiusArrayName, bool useOctreeDelaunay,
  int delaunayBackend,
  SHYXVmtkTimingLog& timingLog);

#endif
