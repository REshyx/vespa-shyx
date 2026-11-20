#ifndef vtkSHYXVmtkInnerSeedPaths_h
#define vtkSHYXVmtkInnerSeedPaths_h

#include <vtkType.h>

#include <array>
#include <string>
#include <vector>

struct SHYXVmtkVoronoiData;
class vtkPolyData;

// One editable path is always A xyz, P xyz, B xyz. Requests are never replaced
// by snapped coordinates; the latter are returned separately for the editor.
using SHYXVmtkInnerSeedPath = std::array<double, 9>;

struct SHYXVmtkInnerSeedResult
{
  std::string Status;
  SHYXVmtkInnerSeedPath Resolved{};
  vtkIdType Pole = -1;
};

void SHYXAppendVmtkInnerSeedPaths(const SHYXVmtkVoronoiData& data,
  vtkPolyData* anchors, const std::vector<SHYXVmtkInnerSeedPath>& requests,
  vtkPolyData* output, std::vector<SHYXVmtkInnerSeedResult>& results);

#endif
