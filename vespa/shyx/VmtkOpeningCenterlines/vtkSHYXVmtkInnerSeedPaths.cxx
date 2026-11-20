#include "vtkSHYXVmtkInnerSeedPaths.h"
#include "vtkSHYXVmtkCenterlineSolver.h"
#include "vtkSHYXVmtkVoronoiData.h"

#include <vtkvmtkNonManifoldSteepestDescent.h>

#include <vtkAppendPolyData.h>
#include <vtkCellArray.h>
#include <vtkCellData.h>
#include <vtkCleanPolyData.h>
#include <vtkDataArray.h>
#include <vtkDoubleArray.h>
#include <vtkIdList.h>
#include <vtkIntArray.h>
#include <vtkMath.h>
#include <vtkNew.h>
#include <vtkObjectFactory.h>
#include <vtkPointData.h>
#include <vtkPoints.h>
#include <vtkPolyData.h>
#include <vtkStaticPointLocator.h>

#include <algorithm>
#include <cmath>
#include <limits>

namespace
{
constexpr const char* RadiusName = "MaximumInscribedSphereRadius";
constexpr const char* EdgeName = "EdgeArray";
constexpr const char* CoordName = "EdgePCoordArray";

struct Location
{
  vtkIdType Edge[2] = { -1, -1 };
  double S = 0.0;
};

struct Sample
{
  std::array<double, 3> Point;
  double Radius;
  Location Where;
};

bool Usable(const SHYXVmtkVoronoiData& data, vtkIdType point)
{
  return point >= 0 && point < static_cast<vtkIdType>(data.Points.size()) &&
    std::all_of(data.Points[point].begin(), data.Points[point].end(),
      [](double x) { return std::isfinite(x); }) &&
    std::isfinite(data.Cost[point]) && data.Cost[point] > 0 &&
    data.NeighborOffsets[point + 1] > data.NeighborOffsets[point];
}

// Use VMTK's numerical descent on its polygonal Voronoi surface. Unlike the
// standard tracer's vertex-only entry point, this starts at an existing sample
// on a Voronoi edge, so an endpoint does not jump to an adjacent graph vertex.
class vtkSHYXInnerPathTracer final : public vtkvmtkNonManifoldSteepestDescent
{
public:
  static vtkSHYXInnerPathTracer* New();
  vtkTypeMacro(vtkSHYXInnerPathTracer, vtkvmtkNonManifoldSteepestDescent);

  bool Trace(const SHYXVmtkVoronoiData& data, vtkDoubleArray* times,
    Location start, vtkIdType source, std::vector<Sample>& samples)
  {
    this->DescentArray = times;
    this->SetDirectionToDownward();
    auto* radii = data.Diagram->GetPointData()->GetArray(RadiusName);
    samples.clear();
    Location current = start;
    Location previous[2];
    for (std::size_t step = 0; step < data.Points.size() * 4 + 16; ++step)
    {
      if (!Usable(data, current.Edge[0]) || !Usable(data, current.Edge[1]) ||
        !std::isfinite(current.S) || current.S < 0 || current.S > 1)
      {
        return false;
      }
      if ((times->GetValue(current.Edge[0]) <= 0 && current.Edge[0] != source) ||
        (times->GetValue(current.Edge[1]) <= 0 && current.Edge[1] != source))
      {
        return false; // An unreachable component has no meaningful descent.
      }
      Sample sample{};
      sample.Where = current;
      for (int axis = 0; axis < 3; ++axis)
      {
        sample.Point[axis] = (1 - current.S) * data.Points[current.Edge[0]][axis] +
          current.S * data.Points[current.Edge[1]][axis];
      }
      sample.Radius = (1 - current.S) * radii->GetTuple1(current.Edge[0]) +
        current.S * radii->GetTuple1(current.Edge[1]);
      samples.push_back(sample);
      if (current.Edge[0] == source || current.Edge[1] == source)
      {
        if (sample.Point != data.Points[source])
        {
          samples.push_back({ data.Points[source], radii->GetTuple1(source),
            { { source, source }, 0.0 } });
        }
        return true;
      }
      Location next;
      this->GetSteepestDescent(data.Diagram, current.Edge, current.S, next.Edge, next.S);
      // VMTK can stall or oscillate on degenerate edges. Never publish a partial
      // line as if it reached P, and bound the number of descent steps.
      const auto same = [](const Location& a, const Location& b)
      {
        return (a.Edge[0] == b.Edge[0] && a.Edge[1] == b.Edge[1] &&
                 std::abs(a.S - b.S) < 1e-12) ||
          (a.Edge[0] == b.Edge[1] && a.Edge[1] == b.Edge[0] &&
            std::abs(a.S + b.S - 1) < 1e-12);
      };
      if (same(next, current) || (step > 0 && same(next, previous[0])) ||
        (step > 1 && same(next, previous[1])))
      {
        return false;
      }
      previous[1] = previous[0];
      previous[0] = current;
      current = next;
    }
    return false;
  }
};
vtkStandardNewMacro(vtkSHYXInnerPathTracer);

vtkSmartPointer<vtkPolyData> MakePath(const std::vector<Sample>& samples, int pathId)
{
  auto path = vtkSmartPointer<vtkPolyData>::New();
  vtkNew<vtkPoints> points;
  points->SetDataTypeToDouble();
  vtkNew<vtkDoubleArray> radii;
  radii->SetName(RadiusName);
  vtkNew<vtkIntArray> edges;
  edges->SetName(EdgeName);
  edges->SetNumberOfComponents(2);
  vtkNew<vtkDoubleArray> coords;
  coords->SetName(CoordName);
  vtkNew<vtkCellArray> lines;
  lines->InsertNextCell(static_cast<vtkIdType>(samples.size()));
  for (const auto& sample : samples)
  {
    lines->InsertCellPoint(points->InsertNextPoint(sample.Point.data()));
    radii->InsertNextValue(sample.Radius);
    const int edge[2] = { static_cast<int>(sample.Where.Edge[0]),
      static_cast<int>(sample.Where.Edge[1]) };
    edges->InsertNextTypedTuple(edge);
    coords->InsertNextValue(sample.Where.S);
  }
  path->SetPoints(points);
  path->SetLines(lines);
  path->GetPointData()->AddArray(radii);
  path->GetPointData()->AddArray(edges);
  path->GetPointData()->AddArray(coords);
  vtkNew<vtkIntArray> ids;
  ids->SetName("InnerSeedPathId");
  ids->InsertNextValue(pathId);
  path->GetCellData()->AddArray(ids);
  return path;
}
}

void SHYXAppendVmtkInnerSeedPaths(const SHYXVmtkVoronoiData& data,
  vtkPolyData* anchors, const std::vector<SHYXVmtkInnerSeedPath>& requests,
  vtkPolyData* output, std::vector<SHYXVmtkInnerSeedResult>& results)
{
  results.assign(requests.size(), {});
  output->Initialize();
  if (anchors) output->ShallowCopy(anchors);
  if (!anchors || anchors->GetNumberOfLines() == 0)
  {
    for (auto& result : results) result.Status = "no_centerlines";
    return;
  }
  auto* edges = anchors->GetPointData()->GetArray(EdgeName);
  auto* coords = anchors->GetPointData()->GetArray(CoordName);
  auto* anchorRadii = anchors->GetPointData()->GetArray(RadiusName);
  auto* voronoiRadii = data.Diagram->GetPointData()->GetArray(RadiusName);
  if (!edges || !coords || !anchorRadii || !voronoiRadii ||
    edges->GetNumberOfTuples() != anchors->GetNumberOfPoints() ||
    coords->GetNumberOfTuples() != anchors->GetNumberOfPoints())
  {
    for (auto& result : results) result.Status = "missing_voronoi_mapping";
    return;
  }

  vtkNew<vtkStaticPointLocator> anchorLocator;
  anchorLocator->SetDataSet(anchors);
  anchorLocator->BuildLocator();
  vtkNew<vtkPoints> validPoints;
  validPoints->SetDataTypeToDouble();
  std::vector<vtkIdType> validIds;
  for (vtkIdType id = 0; id < static_cast<vtkIdType>(data.Points.size()); ++id)
  {
    if (Usable(data, id) && std::isfinite(voronoiRadii->GetTuple1(id)) &&
      voronoiRadii->GetTuple1(id) > 0)
    {
      validPoints->InsertNextPoint(data.Points[id].data());
      validIds.push_back(id);
    }
  }
  if (validIds.empty())
  {
    for (auto& result : results) result.Status = "no_valid_voronoi_nodes";
    return;
  }
  vtkNew<vtkPolyData> validDiagram;
  validDiagram->SetPoints(validPoints);
  vtkNew<vtkStaticPointLocator> poleLocator;
  poleLocator->SetDataSet(validDiagram);
  poleLocator->BuildLocator();
  // Complete lazy connectivity before any descent; cached numeric geometry is
  // immutable and no Delaunay/Voronoi reconstruction is needed for an edit.
  data.Diagram->BuildCells();
  data.Diagram->BuildLinks();

  vtkNew<vtkPolyData> base;
  base->ShallowCopy(anchors);
  vtkNew<vtkIntArray> baseIds;
  baseIds->SetName("InnerSeedPathId");
  baseIds->SetNumberOfValues(base->GetNumberOfCells());
  baseIds->FillValue(-1);
  base->GetCellData()->AddArray(baseIds);
  vtkNew<vtkAppendPolyData> append;
  append->SetOutputPointsPrecision(vtkAlgorithm::DOUBLE_PRECISION);
  append->AddInputData(base);
  int added = 0;
  for (std::size_t index = 0; index < requests.size(); ++index)
  {
    const auto& request = requests[index];
    auto& result = results[index];
    result.Resolved = request;
    if (!std::all_of(request.begin(), request.end(), [](double v) { return std::isfinite(v); }))
    {
      result.Status = "invalid_coordinates";
      continue;
    }
    const vtkIdType a = anchorLocator->FindClosestPoint(request.data());
    const vtkIdType b = anchorLocator->FindClosestPoint(request.data() + 6);
    anchors->GetPoint(a, result.Resolved.data());
    anchors->GetPoint(b, result.Resolved.data() + 6);
    result.Pole = validIds[poleLocator->FindClosestPoint(request.data() + 3)];
    std::copy(data.Points[result.Pole].begin(), data.Points[result.Pole].end(),
      result.Resolved.begin() + 3);
    if (a == b)
    {
      result.Status = "same_endpoints";
      continue;
    }
    const auto location = [&](vtkIdType id)
    {
      return Location{ { static_cast<vtkIdType>(edges->GetComponent(id, 0)),
        static_cast<vtkIdType>(edges->GetComponent(id, 1)) }, coords->GetTuple1(id) };
    };
    vtkNew<vtkIdList> sources;
    sources->InsertNextId(result.Pole);
    auto times = SHYXSolveVmtkFastMarching(data, sources, nullptr);
    vtkNew<vtkSHYXInnerPathTracer> tracer;
    std::vector<Sample> first, second;
    if (!tracer->Trace(data, times, location(a), result.Pole, first) ||
      !tracer->Trace(data, times, location(b), result.Pole, second))
    {
      result.Status = "unreachable_or_stalled";
      continue;
    }
    // Preserve picked endpoints exactly (also handles the optional cap stubs).
    const auto exactEndpoint = [&](vtkIdType id)
    {
      Sample sample{};
      anchors->GetPoint(id, sample.Point.data());
      sample.Radius = anchorRadii->GetTuple1(id);
      sample.Where = location(id);
      return sample;
    };
    std::vector<Sample> joined;
    const auto push = [&](const Sample& sample)
    {
      if (joined.empty() || joined.back().Point != sample.Point) joined.push_back(sample);
    };
    push(exactEndpoint(a));
    for (const auto& sample : first) push(sample);
    for (auto it = second.rbegin(); it != second.rend(); ++it) push(*it);
    push(exactEndpoint(b));
    if (joined.size() < 3)
    {
      result.Status = "collapsed_path";
      continue;
    }
    append->AddInputData(MakePath(joined, static_cast<int>(index)));
    result.Status = "ok";
    ++added;
  }
  if (added > 0)
  {
    // Only exact coincidences are joined. A/B were copied from the anchor
    // samples, so they become shared vertices without welding nearby vessels.
    vtkNew<vtkCleanPolyData> clean;
    clean->SetInputConnection(append->GetOutputPort());
    clean->ToleranceIsAbsoluteOn();
    clean->SetAbsoluteTolerance(0.0);
    clean->SetOutputPointsPrecision(vtkAlgorithm::DOUBLE_PRECISION);
    clean->ConvertLinesToPointsOff();
    clean->ConvertPolysToLinesOff();
    clean->ConvertStripsToPolysOff();
    clean->Update();
    output->ShallowCopy(clean->GetOutput());
  }
}
