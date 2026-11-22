#include "vtkSHYXVmtkInnerSeedPaths.h"
#include "vtkSHYXVmtkVoronoiData.h"

#include <vtkCellArray.h>
#include <vtkCellData.h>
#include <vtkDoubleArray.h>
#include <vtkIdList.h>
#include <vtkIntArray.h>
#include <vtkNew.h>
#include <vtkPointData.h>
#include <vtkPoints.h>
#include <vtkPolyData.h>
#include <vtkTypeInt64Array.h>

#include <algorithm>
#include <cmath>
#include <iostream>
#include <limits>
#include <set>
#include <stdexcept>
#include <vector>

namespace
{
void require(bool condition, const char* message)
{
  if (!condition) throw std::runtime_error(message);
}

SHYXVmtkVoronoiData makeRing()
{
  SHYXVmtkVoronoiData data;
  data.Diagram = vtkSmartPointer<vtkPolyData>::New();
  vtkNew<vtkPoints> points;
  points->SetDataTypeToDouble();
  for (int circle = 0; circle < 2; ++circle)
    for (int i = 0; i < 8; ++i)
    {
      const double angle = i * std::acos(-1.0) / 4;
      const std::array<double, 3> point = { (3 + circle) * std::cos(angle),
        (3 + circle) * std::sin(angle), 0 };
      points->InsertNextPoint(point.data());
      data.Points.push_back(point);
    }
  // An isolated node closer to requested P must not become a seed.
  points->InsertNextPoint(0, 3.1, 0.15);
  data.Points.push_back({ 0, 3.1, 0.15 });
  // A valid but disconnected polygon tests rejection of unreachable anchors.
  for (const auto& point : { std::array<double, 3>{100, 0, 0}, {101, 0, 0}, {101, 1, 0}, {100, 1, 0} })
  {
    points->InsertNextPoint(point.data());
    data.Points.push_back(point);
  }
  vtkNew<vtkCellArray> polys;
  for (vtkIdType i = 0; i < 8; ++i)
  {
    const vtkIdType quad[] = { i, (i + 1) % 8, (i + 1) % 8 + 8, i + 8 };
    polys->InsertNextCell(4, quad);
  }
  const vtkIdType separate[] = { 17, 18, 19, 20 };
  polys->InsertNextCell(4, separate);
  polys->ConvertTo64BitStorage();
  data.Diagram->SetPoints(points);
  data.Diagram->SetPolys(polys);
  data.CellOffsets = polys->GetOffsetsArray64()->GetPointer(0);
  data.Cells = polys->GetConnectivityArray64()->GetPointer(0);
  std::vector<std::vector<vtkIdType>> cells(data.Points.size());
  std::vector<std::set<vtkIdType>> neighbors(data.Points.size());
  for (vtkIdType cell = 0; cell < polys->GetNumberOfCells(); ++cell)
    for (auto i = data.CellOffsets[cell]; i < data.CellOffsets[cell + 1]; ++i)
    {
      const auto a = data.Cells[i];
      cells[a].push_back(cell);
      for (auto j = data.CellOffsets[cell]; j < data.CellOffsets[cell + 1]; ++j)
        if (data.Cells[j] != a) neighbors[a].insert(data.Cells[j]);
    }
  data.PointCellOffsets.push_back(0);
  data.NeighborOffsets.push_back(0);
  for (size_t i = 0; i < data.Points.size(); ++i)
  {
    data.PointCells.insert(data.PointCells.end(), cells[i].begin(), cells[i].end());
    data.Neighbors.insert(data.Neighbors.end(), neighbors[i].begin(), neighbors[i].end());
    data.PointCellOffsets.push_back(data.PointCells.size());
    data.NeighborOffsets.push_back(data.Neighbors.size());
  }
  data.Cost.assign(data.Points.size(), 1.0);
  for (const auto* name : { "MaximumInscribedSphereRadius", "CostFunctionArray" })
  {
    vtkNew<vtkDoubleArray> array;
    array->SetName(name);
    array->SetNumberOfValues(data.Points.size());
    array->FillValue(1);
    data.Diagram->GetPointData()->AddArray(array);
  }
  return data;
}

vtkSmartPointer<vtkPolyData> makeAnchors(const SHYXVmtkVoronoiData& data)
{
  auto anchors = vtkSmartPointer<vtkPolyData>::New();
  vtkNew<vtkPoints> points;
  points->SetDataTypeToDouble();
  vtkNew<vtkIntArray> edges;
  edges->SetName("EdgeArray"); edges->SetNumberOfComponents(2);
  vtkNew<vtkDoubleArray> coords;
  coords->SetName("EdgePCoordArray");
  vtkNew<vtkDoubleArray> radii;
  radii->SetName("MaximumInscribedSphereRadius");
  for (int i : {4, 5, 6, 7, 0})
  {
    const auto& a = data.Points[i];
    const auto& b = data.Points[i + 8];
    points->InsertNextPoint((a[0] + b[0]) * 0.5, (a[1] + b[1]) * 0.5, 0);
    const int edge[] = {i, i + 8};
    edges->InsertNextTypedTuple(edge);
    coords->InsertNextValue(0.5);
    radii->InsertNextValue(1);
  }
  vtkNew<vtkCellArray> lines;
  const vtkIdType line[] = {0, 1, 2, 3, 4};
  lines->InsertNextCell(5, line);
  anchors->SetPoints(points); anchors->SetLines(lines);
  anchors->GetPointData()->AddArray(edges);
  anchors->GetPointData()->AddArray(coords);
  anchors->GetPointData()->AddArray(radii);
  return anchors;
}
}

int main()
{
  try
  {
    auto data = makeRing();
    auto anchors = makeAnchors(data);
    SHYXVmtkInnerSeedPath request{};
    anchors->GetPoint(0, request.data());
    request[3] = 0; request[4] = 3.1; request[5] = 0.15;
    anchors->GetPoint(4, request.data() + 6);
    vtkNew<vtkPolyData> output;
    std::vector<SHYXVmtkInnerSeedResult> results;
    SHYXAppendVmtkInnerSeedPaths(data, anchors, {request}, output, results);
    require(results.size() == 1 && results[0].Status == "ok", "Ring trace did not reach P");
    require(results[0].Pole == 2, "Nearest valid node was not selected (isolated node must be ignored)");
    require(request[4] == 3.1 && request[5] == 0.15, "Editable P was overwritten");
    require(output->GetNumberOfLines() == 2, "Expected the original and one extra path");
    require(anchors->GetNumberOfLines() == 1 && anchors->GetNumberOfPoints() == 5,
      "Read-only anchors were mutated");
    vtkNew<vtkIdList> first;
    vtkNew<vtkIdList> second;
    output->GetCellPoints(0, first); output->GetCellPoints(1, second);
    require(first->GetId(0) == second->GetId(0) &&
      first->GetId(first->GetNumberOfIds() - 1) == second->GetId(second->GetNumberOfIds() - 1),
      "Endpoints are not shared vertices");
    bool passesP = false;
    for (vtkIdType i = 0; i < second->GetNumberOfIds(); ++i)
    {
      double point[3]; output->GetPoint(second->GetId(i), point);
      require(point[1] > -1e-8, "Extra path returned through the existing lower arm");
      passesP |= std::abs(point[0]) < 1e-8 && std::abs(point[1] - 3) < 1e-8;
    }
    require(passesP, "New path does not pass through snapped P");
    std::set<std::pair<vtkIdType, vtkIdType>> graphEdges;
    std::set<vtkIdType> vertices;
    for (vtkIdType cell = 0; cell < output->GetNumberOfCells(); ++cell)
    {
      output->GetCellPoints(cell, first);
      for (vtkIdType i = 0; i + 1 < first->GetNumberOfIds(); ++i)
      {
        const auto a = first->GetId(i), b = first->GetId(i + 1);
        if (a != b) { vertices.insert(a); vertices.insert(b); graphEdges.insert(std::minmax(a, b)); }
      }
    }
    require(graphEdges.size() == vertices.size(), "Output is not a single connected cycle");
    require(output->GetCellData()->GetArray("InnerSeedPathId")->GetTuple1(1) == 0,
      "Missing path identity for highlighting");
    auto chained = request;
    std::copy(results[0].Resolved.begin() + 3, results[0].Resolved.begin() + 6, chained.begin());
    chained[3] = 2.2; chained[4] = 2.2; chained[5] = 0.1;
    SHYXAppendVmtkInnerSeedPaths(data, anchors, {request, chained}, output, results);
    require(results[1].Status == "ok" && std::equal(chained.begin(), chained.begin() + 3,
      results[1].Resolved.begin()), "Later path did not retain its anchor on an earlier inner path");
    require(output->GetNumberOfLines() == 3, "Chained path was not added");
    output->GetCellPoints(1, first); output->GetCellPoints(2, second);
    require(first->IsId(second->GetId(0)) >= 0, "Chained endpoint is not shared with the earlier path");
    // Cache the compact raw per-item paths, not propagation arrays or a full
    // growing graph snapshot for every prefix.
    SHYXVmtkInnerSeedCache cache;
    SHYXVmtkInnerSeedStats stats;
    const auto cached = [&](const std::vector<SHYXVmtkInnerSeedPath>& paths)
    {
      SHYXAppendVmtkInnerSeedPaths(data, anchors, paths, output, results, &cache, &stats);
    };
    cached({request});
    require(stats.Reused == 0 && stats.FastMarchingSolves == 1, "Initial cache miss did not solve once");
    auto* firstPath = cache.Entries[0].Path.GetPointer();
    cached({request, chained});
    require(stats.Reused == 1 && stats.Recomputed == 1 && stats.FastMarchingSolves == 1 &&
      cache.Entries[0].Path == firstPath, "Appending a path recomputed the unchanged prefix");
    vtkNew<vtkPolyData> expected;
    expected->DeepCopy(output);
    cached({request, chained});
    require(stats.Reused == 2 && stats.FastMarchingSolves == 0 && stats.BacktracingMs == 0,
      "Unchanged Apply still ran propagation or backtracing");
    require(output->GetNumberOfPoints() == expected->GetNumberOfPoints() &&
      output->GetNumberOfLines() == expected->GetNumberOfLines(), "Cache changed output size");
    for (vtkIdType id = 0; id < output->GetNumberOfPoints(); ++id)
    {
      double a[3], b[3]; output->GetPoint(id, a); expected->GetPoint(id, b);
      require(std::equal(a, a + 3, b), "Cached geometry differs from uncached geometry");
    }
    output->GetPoints()->SetPoint(0, 99, 99, 99);
    cached({request, chained});
    double a[3], b[3]; output->GetPoint(0, a); expected->GetPoint(0, b);
    require(std::equal(a, a + 3, b), "Output edits corrupted cached paths");
    auto editedLast = chained; editedLast[5] += 0.01;
    cached({request, editedLast});
    require(stats.Reused == 1 && stats.FastMarchingSolves == 1, "Editing the last path recomputed its prefix");
    auto editedFirst = request; editedFirst[5] += 0.01;
    cached({editedFirst, editedLast});
    require(stats.Reused == 0 && stats.FastMarchingSolves == 2, "Editing the first path retained a dependent suffix");
    cached({request, chained, request});
    cached({request, request});
    require(stats.Reused == 1 && stats.FastMarchingSolves == 1 && cache.Entries.size() == 2,
      "Deleting a middle item did not invalidate and reindex its suffix");
    cached({request});
    require(stats.Reused == 1 && stats.FastMarchingSolves == 0 && output->GetNumberOfLines() == 2,
      "Truncating the list recomputed the surviving prefix or retained a deleted line");
    data.Diagram->Modified();
    cached({request});
    require(stats.Reused == 0 && stats.FastMarchingSolves == 1, "Changed Voronoi reused stale paths");
    anchors->GetPointData()->GetArray("MaximumInscribedSphereRadius")->SetTuple1(0, 0.9);
    cached({request});
    require(stats.Reused == 0 && stats.FastMarchingSolves == 1, "Changed base radii reused stale paths");
    anchors->GetPointData()->GetArray("MaximumInscribedSphereRadius")->SetTuple1(0, 1);
    cached({request});
    vtkNew<vtkPolyData> identicalBase;
    identicalBase->DeepCopy(anchors);
    SHYXAppendVmtkInnerSeedPaths(data, identicalBase, {request}, output, results, &cache, &stats);
    require(stats.Reused == 1 && stats.FastMarchingSolves == 0, "An identical deep-copied base invalidated the cache");
    double originalPoint[3]; anchors->GetPoint(0, originalPoint);
    anchors->GetPoints()->SetPoint(0, originalPoint[0] + 0.001, originalPoint[1], originalPoint[2]);
    cached({request});
    require(stats.Reused == 0 && stats.FastMarchingSolves == 1, "Changed base coordinates reused stale paths");
    anchors->GetPoints()->SetPoint(0, originalPoint);
    cached({request});
    vtkSmartPointer<vtkCellArray> originalLines = anchors->GetLines();
    vtkNew<vtkCellArray> reversed;
    const vtkIdType reverseIds[] = {4, 3, 2, 1, 0};
    reversed->InsertNextCell(5, reverseIds); anchors->SetLines(reversed);
    cached({request});
    require(stats.Reused == 0 && stats.FastMarchingSolves == 1, "Changed base topology reused stale paths");
    anchors->SetLines(originalLines);
    cached({});
    require(cache.Entries.empty() && output->GetNumberOfLines() == 1 && stats.FastMarchingSolves == 0,
      "Clearing paths retained stale cache entries");
    auto disconnected = request;
    disconnected[3] = 100.1; disconnected[4] = 0.1; disconnected[5] = 0;
    auto invalid = request; invalid[3] = std::numeric_limits<double>::quiet_NaN();
    SHYXAppendVmtkInnerSeedPaths(data, anchors, {disconnected, request, invalid}, output, results);
    require(results[0].Status == "unreachable_or_stalled" && results[1].Status == "ok" &&
      results[2].Status == "invalid_coordinates", "Mixed-list errors were not isolated");
    require(output->GetNumberOfLines() == 2 &&
      output->GetCellData()->GetArray("InnerSeedPathId")->GetTuple1(1) == 1,
      "Failed items broke stable list indices");
    cached({disconnected, request});
    cached({disconnected, request});
    require(stats.Reused == 2 && stats.FastMarchingSolves == 0 &&
      results[0].Status == "unreachable_or_stalled" && output->GetNumberOfLines() == 2,
      "An unchanged failed item prevented prefix reuse");
    SHYXAppendVmtkInnerSeedPaths(data, anchors, {}, output, results);
    require(output->GetNumberOfLines() == 1 && results.empty(), "Deleting all items did not restore the base");
    std::cout << "INNER_SEED_PATHS_PASS: nearest valid P, exact edge anchors, shared endpoints, "
      "connected cycle, requested coordinates retained, disconnected/invalid items, remove all\n";
    return 0;
  }
  catch (const std::exception& error)
  {
    std::cerr << "INNER_SEED_PATHS_FAIL: " << error.what() << '\n';
    return 1;
  }
}
