#ifndef vtkSHYXVmtkInnerSeedPaths_h
#define vtkSHYXVmtkInnerSeedPaths_h

#include <vtkType.h>
#include <vtkSmartPointer.h>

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

struct SHYXVmtkInnerSeedCache
{
  struct Entry
  {
    SHYXVmtkInnerSeedPath Request;
    SHYXVmtkInnerSeedResult Result;
    vtkSmartPointer<vtkPolyData> Path;
  };
  const SHYXVmtkVoronoiData* Geometry = nullptr;
  vtkSmartPointer<vtkPolyData> Diagram;
  vtkMTimeType DiagramTime = 0;
  vtkSmartPointer<vtkPolyData> Base;
  std::vector<Entry> Entries;
};

struct SHYXVmtkInnerSeedStats
{
  std::size_t Reused = 0;
  std::size_t Recomputed = 0;
  std::size_t FastMarchingSolves = 0;
  double PreparationMs = 0;
  double FastMarchingMs = 0;
  double BacktracingMs = 0;
  double MergeMs = 0;
};

void SHYXAppendVmtkInnerSeedPaths(const SHYXVmtkVoronoiData& data,
  vtkPolyData* anchors, const std::vector<SHYXVmtkInnerSeedPath>& requests,
  vtkPolyData* output, std::vector<SHYXVmtkInnerSeedResult>& results,
  SHYXVmtkInnerSeedCache* cache = nullptr, SHYXVmtkInnerSeedStats* stats = nullptr);

#endif
