#include "vtkSHYXVmtkVoronoiData.h"
#include "vtkSHYXVmtkTimingLog.h"
#include "vtkSHYXVmtkCGALDelaunay.h"

#include "vtkvmtkConstants.h"

#include <vtkArrayCalculator.h>
#include <vtkCellArray.h>
#include <vtkDataArray.h>
#include <vtkDelaunay3D.h>
#include <vtkDoubleArray.h>
#include <vtkIdList.h>
#include <vtkIdTypeArray.h>
#include <vtkIncrementalOctreePointLocator.h>
#include <vtkMath.h>
#include <vtkNew.h>
#include <vtkPointData.h>
#include <vtkPointLocator.h>
#include <vtkPoints.h>
#include <vtkPolyData.h>
#include <vtkPolyDataNormals.h>
#include <vtkSMPTools.h>
#include <vtkTetra.h>
#include <vtkUnstructuredGrid.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <exception>
#include <iomanip>
#include <sstream>
#include <unordered_set>
#include <utility>

// The normal test, edge traversal and pole tie rules follow VMTK's
// vtkvmtkInternalTetrahedraExtractor and vtkvmtkVoronoiDiagram3D.
// Copyright (c) Luca Antiga, David Steinman. See the VMTK license.
namespace
{
using Clock = std::chrono::steady_clock;
using Tetra = std::array<vtkIdType, 4>;

void LogStage(SHYXVmtkTimingLog& log, const char* stage, Clock::time_point start,
  const std::string& details = {})
{
  log.Timing(stage, std::chrono::duration<double, std::milli>(
    Clock::now() - start).count(), details);
}

// Cell incidence is filled in ascending cell order, matching VTK's cell links.
template <typename CellPoints>
void BuildPointCells(vtkIdType numberOfPoints, vtkIdType numberOfCells,
  const CellPoints& cellPoints, std::vector<vtkIdType>& pointOffsets,
  std::vector<vtkIdType>& pointCells)
{
  pointOffsets.assign(numberOfPoints + 1, 0);
  for (vtkIdType cell = 0; cell < numberOfCells; ++cell)
  {
    const auto range = cellPoints(cell);
    for (auto point = range.first; point != range.second; ++point)
    {
      ++pointOffsets[*point + 1];
    }
  }
  for (vtkIdType i = 0; i < numberOfPoints; ++i)
  {
    pointOffsets[i + 1] += pointOffsets[i];
  }
  pointCells.resize(pointOffsets.back());
  auto cursor = pointOffsets;
  for (vtkIdType cell = 0; cell < numberOfCells; ++cell)
  {
    const auto range = cellPoints(cell);
    for (auto point = range.first; point != range.second; ++point)
    {
      pointCells[cursor[*point]++] = cell;
    }
  }
}

bool Contains(const Tetra& tetra, vtkIdType point)
{
  return std::find(tetra.begin(), tetra.end(), point) != tetra.end();
}

vtkSmartPointer<vtkCellArray> BuildPolygons(const std::vector<Tetra>& tetrahedra,
  vtkIdType numberOfPoints, std::vector<vtkIdType>& pointOffsets,
  std::vector<vtkIdType>& pointTetrahedra)
{
  const vtkIdType numberOfTetrahedra = static_cast<vtkIdType>(tetrahedra.size());
  BuildPointCells(
    numberOfPoints, numberOfTetrahedra, [&](vtkIdType cell)
    { return std::make_pair(tetrahedra[cell].data(), tetrahedra[cell].data() + 4); }, pointOffsets,
    pointTetrahedra);

  // Cache the opposite tetrahedron of each face once. Each Voronoi polygon
  // subsequently follows this adjacency without querying VTK neighbor lists.
  std::vector<Tetra> faceNeighbors(numberOfTetrahedra);
  vtkSMPTools::For(0, numberOfTetrahedra,
    [&](vtkIdType begin, vtkIdType end)
    {
      for (vtkIdType cell = begin; cell < end; ++cell)
      {
        const auto& tetra = tetrahedra[cell];
        for (int opposite = 0; opposite < 4; ++opposite)
        {
          std::array<vtkIdType, 3> face;
          int                      count = 0;
          for (int i = 0; i < 4; ++i)
          {
            if (i != opposite)
            {
              face[count++] = tetra[i];
            }
          }
          const auto leastUsed = *std::min_element(face.begin(), face.end(),
            [&](vtkIdType a, vtkIdType b)
            {
              return pointOffsets[a + 1] - pointOffsets[a] < pointOffsets[b + 1] - pointOffsets[b];
            });
          vtkIdType  neighbor  = -1;
          for (vtkIdType i = pointOffsets[leastUsed]; i < pointOffsets[leastUsed + 1]; ++i)
          {
            const vtkIdType candidate = pointTetrahedra[i];
            const auto&     other     = tetrahedra[candidate];
            if (candidate != cell && Contains(other, face[0]) && Contains(other, face[1]) &&
              Contains(other, face[2]))
            {
              neighbor = candidate;
              break;
            }
          }
          faceNeighbors[cell][opposite] = neighbor;
        }
      }
    });

  // Preserve the original vertex / incident-cell / corner encounter order.
  std::vector<std::vector<vtkIdType>> upperNeighbors(numberOfPoints);
  vtkSMPTools::For(0, numberOfPoints,
    [&](vtkIdType begin, vtkIdType end)
    {
      std::unordered_set<vtkIdType> seen;
      for (vtkIdType point = begin; point < end; ++point)
      {
        seen.clear();
        for (vtkIdType i = pointOffsets[point]; i < pointOffsets[point + 1]; ++i)
        {
          for (vtkIdType neighbor : tetrahedra[pointTetrahedra[i]])
          {
            if (neighbor > point && seen.insert(neighbor).second)
            {
              upperNeighbors[point].push_back(neighbor);
            }
          }
        }
      }
    });
  std::vector<vtkIdType> edgeOffsets(numberOfPoints + 1, 0);
  for (vtkIdType point = 0; point < numberOfPoints; ++point)
  {
    edgeOffsets[point + 1] = edgeOffsets[point] + upperNeighbors[point].size();
  }
  std::vector<std::vector<vtkIdType>> polygons(edgeOffsets.back());
  vtkSMPTools::For(0, numberOfPoints,
    [&](vtkIdType begin, vtkIdType end)
    {
      for (vtkIdType point = begin; point < end; ++point)
      {
        vtkIdType edge = edgeOffsets[point];
        for (vtkIdType other : upperNeighbors[point])
        {
          auto&     polygon           = polygons[edge++];
          vtkIdType first             = -1;
          vtkIdType numberOfNeighbors = 0;
          for (vtkIdType i = pointOffsets[point]; i < pointOffsets[point + 1]; ++i)
          {
            const vtkIdType cell = pointTetrahedra[i];
            if (Contains(tetrahedra[cell], other))
            {
              if (first < 0)
              {
                first = cell;
              }
              ++numberOfNeighbors;
            }
          }
          vtkIdType current       = first;
          vtkIdType previousThird = -1;
          polygon.push_back(first);
          for (vtkIdType step = 0; step < numberOfNeighbors; ++step)
          {
            const auto& tetra    = tetrahedra[current];
            const auto  third    = *std::find_if(tetra.begin(), tetra.end(),
                  [&](vtkIdType id) { return id != point && id != other && id != previousThird; });
            const auto  opposite = std::find_if(tetra.begin(), tetra.end(), [&](vtkIdType id)
                                     { return id != point && id != other && id != third; }) -
              tetra.begin();
            current = faceNeighbors[current][opposite];
            if (current < 0)
            {
              polygon.clear();
              break;
            }
            if (std::find(polygon.begin(), polygon.end(), current) == polygon.end())
            {
              polygon.push_back(current);
            }
            previousThird = third;
          }
        }
      }
    });

  auto result = vtkSmartPointer<vtkCellArray>::New();
  // Serial insertion fixes polygon IDs independently of thread scheduling.
  for (const auto& polygon : polygons)
  {
    if (!polygon.empty())
    {
      result->InsertNextCell(static_cast<vtkIdType>(polygon.size()), polygon.data());
    }
  }
  return result;
}
} // namespace

std::shared_ptr<const SHYXVmtkVoronoiData> SHYXBuildVmtkVoronoi(vtkPolyData* surface,
  bool flipNormals, double tolerance, const char* radiusArrayName, bool useOctreeDelaunay,
  int delaunayBackend,
  SHYXVmtkTimingLog& timingLog)
{
  auto                       data        = std::make_shared<SHYXVmtkVoronoiData>();
  const auto                 normalStart = Clock::now();
  vtkNew<vtkPolyDataNormals> normals;
  normals->SetInputData(surface);
  normals->SplittingOff();
  normals->AutoOrientNormalsOn();
  normals->SetFlipNormals(flipNormals);
  normals->ComputePointNormalsOn();
  normals->ConsistencyOn();
  normals->Update();
  LogStage(timingLog, "Surface normals", normalStart);
  auto* normalArray = normals->GetOutput()->GetPointData()->GetNormals();
  if (!normalArray)
  {
    return {};
  }

  vtkNew<vtkDelaunay3D> delaunay;
  const auto delaunayStart = Clock::now();
  vtkSmartPointer<vtkUnstructuredGrid> grid;
  std::vector<vtkIdType> pointRepresentatives;
  timingLog.Write(std::string("[SHYX VMTK Opening Centerlines] Starting Delaunay backend=") +
    (delaunayBackend == 1 ? "CGAL parallel\n" : (useOctreeDelaunay ? "VTK octree\n" : "VTK uniform\n")));
  if (delaunayBackend == 1)
  {
    try
    {
      grid = SHYXBuildCGALParallelDelaunay(normals->GetOutput(), pointRepresentatives, timingLog);
    }
    catch (const std::exception& error)
    {
      vtkGenericWarningMacro(<< error.what());
      timingLog.Write(std::string("CGAL Delaunay failed: ") + error.what() + '\n');
      return {};
    }
  }
  else
  {
    delaunay->CreateDefaultLocator();
    if (useOctreeDelaunay)
    {
      vtkNew<vtkIncrementalOctreePointLocator> locator;
      locator->SetTolerance(delaunay->GetLocator()->GetTolerance());
      delaunay->SetLocator(locator);
    }
    delaunay->SetInputConnection(normals->GetOutputPort());
    delaunay->SetTolerance(tolerance);
    delaunay->Update();
    grid = delaunay->GetOutput();
  }
  const vtkIdType numberOfTetrahedra = grid->GetNumberOfCells();
  const vtkIdType numberOfPoints     = grid->GetNumberOfPoints();
  data->DelaunayTetrahedra           = numberOfTetrahedra;
  LogStage(timingLog, "Delaunay", delaunayStart,
    "  tetrahedra=" + std::to_string(numberOfTetrahedra) +
      "  backend=" + (delaunayBackend == 1 ? "CGAL_parallel" : "VTK") +
      "  locator=" + (delaunayBackend == 1 ? "CGAL" : (useOctreeDelaunay ? "octree" : "uniform")));

  const auto                         internalStart = Clock::now();
  std::vector<Tetra>                 tetrahedra(numberOfTetrahedra);
  std::vector<std::array<double, 4>> spheres(numberOfTetrahedra);
  std::vector<unsigned char>         keep(numberOfTetrahedra, 0);
  vtkSMPTools::For(0, numberOfTetrahedra,
    [&](vtkIdType begin, vtkIdType end)
    {
      vtkNew<vtkIdList> ids;
      for (vtkIdType cell = begin; cell < end; ++cell)
      {
        grid->GetCellPoints(cell, ids);
        auto& tetra = tetrahedra[cell];
        std::copy_n(ids->GetPointer(0), 4, tetra.begin());
        double points[4][3];
        for (int i = 0; i < 4; ++i)
        {
          grid->GetPoint(tetra[i], points[i]);
        }
        auto& sphere = spheres[cell];
        sphere[3]    = std::sqrt(
          vtkTetra::Circumsphere(points[0], points[1], points[2], points[3], sphere.data()));
        bool inside = true;
        for (int i = 0; i < 4; ++i)
        {
          double normal[3], direction[3];
          normalArray->GetTuple(tetra[i], normal);
          vtkMath::Subtract(points[i], sphere.data(), direction);
          inside = inside && vtkMath::Dot(direction, normal) > VTK_VMTK_DOUBLE_TOL;
        }
        keep[cell] = inside;
      }
    });

  vtkNew<vtkPoints>      voronoiPoints;
  vtkNew<vtkDoubleArray> radius;
  radius->SetName(radiusArrayName);
  const vtkIdType internalCount = std::count(keep.begin(), keep.end(), 1);
  if (internalCount == 0)
  {
    vtkGenericWarningMacro("Delaunay produced no internal tetrahedra; check surface normals and closure.");
    return {};
  }
  data->InternalTetrahedra      = internalCount;
  voronoiPoints->SetNumberOfPoints(internalCount);
  radius->SetNumberOfValues(internalCount);
  data->Points.resize(internalCount);
  std::vector<Tetra> internalTetrahedra;
  internalTetrahedra.reserve(internalCount);
  vtkIdType target = 0;
  for (vtkIdType cell = 0; cell < numberOfTetrahedra; ++cell)
  {
    if (keep[cell])
    {
      const auto& sphere = spheres[cell];
      internalTetrahedra.push_back(tetrahedra[cell]);
      voronoiPoints->SetPoint(target, sphere.data());
      radius->SetValue(target, sphere[3]);
      // VMTK's Voronoi vtkPoints use float storage by default.
      voronoiPoints->GetPoint(target, data->Points[target].data());
      ++target;
    }
  }
  LogStage(timingLog, "Internal tetrahedra", internalStart,
    "  internal_tetrahedra=" + std::to_string(internalCount));
  // Release the full tessellation before constructing polygon adjacency.
  delaunay->SetInputData(nullptr);
  grid->Initialize();
  tetrahedra.clear();
  tetrahedra.shrink_to_fit();
  spheres.clear();
  spheres.shrink_to_fit();

  const auto             voronoiStart = Clock::now();
  std::vector<vtkIdType> pointOffsets, pointTetrahedra;
  auto polygons = BuildPolygons(internalTetrahedra, numberOfPoints, pointOffsets, pointTetrahedra);
  data->Diagram = vtkSmartPointer<vtkPolyData>::New();
  data->Diagram->SetPoints(voronoiPoints);
  data->Diagram->SetPolys(polygons);
  data->Diagram->GetPointData()->AddArray(radius);
  data->PoleIds = vtkSmartPointer<vtkIdList>::New();
  data->PoleIds->SetNumberOfIds(numberOfPoints);
  vtkSMPTools::For(0, numberOfPoints,
    [&](vtkIdType begin, vtkIdType end)
    {
      for (vtkIdType point = begin; point < end; ++point)
      {
        double    maxRadius = 0.0;
        vtkIdType pole      = -1;
        for (vtkIdType i = pointOffsets[point]; i < pointOffsets[point + 1]; ++i)
        {
          const vtkIdType cell = pointTetrahedra[i];
          if (radius->GetValue(cell) - maxRadius > VTK_VMTK_DOUBLE_TOL)
          {
            pole      = cell;
            maxRadius = radius->GetValue(cell);
          }
        }
        data->PoleIds->SetId(point, pole);
      }
    });
  // VMTK carries forward the previous pole for unused / zero-radius vertices.
  vtkIdType previousPole = -1;
  for (vtkIdType point = 0; point < numberOfPoints; ++point)
  {
    if (!pointRepresentatives.empty() && pointRepresentatives[point] != point)
      data->PoleIds->SetId(point, data->PoleIds->GetId(pointRepresentatives[point]));
    if (data->PoleIds->GetId(point) >= 0)
    {
      previousPole = data->PoleIds->GetId(point);
    }
    else
    {
      data->PoleIds->SetId(point, previousPole);
    }
  }
  LogStage(timingLog, "Voronoi construction", voronoiStart,
    "  voronoi_points=" + std::to_string(internalCount) +
      "  voronoi_polys=" + std::to_string(polygons->GetNumberOfCells()));

  std::vector<Tetra>().swap(internalTetrahedra);
  std::vector<vtkIdType>().swap(pointOffsets);
  std::vector<vtkIdType>().swap(pointTetrahedra);

  const auto adjacencyStart = Clock::now();
  // Use native id-width connectivity so concurrent readers need no conversion buffer.
  if (sizeof(vtkIdType) == 8)
  {
    polygons->ConvertTo64BitStorage();
  }
  else
  {
    polygons->ConvertTo32BitStorage();
  }
  data->CellOffsets = static_cast<const vtkIdType*>(polygons->GetOffsetsArray()->GetVoidPointer(0));
  data->Cells = static_cast<const vtkIdType*>(polygons->GetConnectivityArray()->GetVoidPointer(0));
  BuildPointCells(
    internalCount, polygons->GetNumberOfCells(),
    [&](vtkIdType cell)
    {
      return std::make_pair(
        data->Cells + data->CellOffsets[cell], data->Cells + data->CellOffsets[cell + 1]);
    },
    data->PointCellOffsets, data->PointCells);
  std::vector<std::vector<vtkIdType>> neighbors(internalCount);
  vtkSMPTools::For(0, internalCount,
    [&](vtkIdType begin, vtkIdType end)
    {
      std::unordered_set<vtkIdType> seen;
      for (vtkIdType point = begin; point < end; ++point)
      {
        seen.clear();
        auto& list = neighbors[point];
        for (vtkIdType i = data->PointCellOffsets[point]; i < data->PointCellOffsets[point + 1];
          ++i)
        {
          const vtkIdType cell = data->PointCells[i];
          for (vtkIdType j = data->CellOffsets[cell]; j < data->CellOffsets[cell + 1]; ++j)
          {
            const vtkIdType other = data->Cells[j];
            if (other != point && seen.insert(other).second)
            {
              list.push_back(other);
            }
          }
        }
      }
    });
  data->NeighborOffsets.resize(internalCount + 1, 0);
  for (vtkIdType point = 0; point < internalCount; ++point)
  {
    data->NeighborOffsets[point + 1] = data->NeighborOffsets[point] + neighbors[point].size();
  }
  data->Neighbors.reserve(data->NeighborOffsets.back());
  for (const auto& list : neighbors)
  {
    data->Neighbors.insert(data->Neighbors.end(), list.begin(), list.end());
  }
  vtkNew<vtkArrayCalculator> cost;
  cost->SetInputData(data->Diagram);
  cost->SetAttributeTypeToPointData();
  cost->AddScalarVariable("R", radiusArrayName, 0);
  cost->SetFunction("1/R");
  cost->SetResultArrayName("CostFunctionArray");
  cost->Update();
  data->Diagram->ShallowCopy(cost->GetOutput());
  data->Cost.resize(internalCount);
  auto* costArray = data->Diagram->GetPointData()->GetArray("CostFunctionArray");
  for (vtkIdType point = 0; point < internalCount; ++point)
  {
    data->Cost[point] = costArray->GetTuple1(point);
  }
  data->Diagram->BuildCells();
  data->Diagram->BuildLinks();
  LogStage(timingLog, "Voronoi adjacency and cost", adjacencyStart);
  return data;
}
