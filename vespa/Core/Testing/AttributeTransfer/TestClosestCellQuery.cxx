#include "vtkVESPAClosestCellQuery.h"
#include "vtkVESPAAttributeTransfer.h"

#include <vtkCellArray.h>
#include <vtkCellData.h>
#include <vtkCleanPolyData.h>
#include <vtkGeometryFilter.h>
#include <vtkIdTypeArray.h>
#include <vtkNew.h>
#include <vtkPoints.h>
#include <vtkPolyDataConnectivityFilter.h>
#include <vtkSMPThreadLocal.h>
#include <vtkSMPThreadLocalObject.h>
#include <vtkSphereSource.h>
#include <vtkThreshold.h>
#include <vtkTriangleFilter.h>
#include <vtkXMLPolyDataReader.h>

#include <atomic>
#include <chrono>
#include <fstream>
#include <iostream>
#include <random>
#include <stdexcept>
#include <string>

namespace
{
void Check(bool condition, const char* message)
{
  if (!condition) throw std::runtime_error(message);
}
double Milliseconds(std::chrono::steady_clock::time_point start)
{
  return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
}
void Centroid(vtkPolyData* mesh, vtkIdType id, vtkGenericCell* cell, double x[3])
{
  mesh->GetCell(id, cell);
  x[0] = x[1] = x[2] = 0;
  for (vtkIdType j = 0; j < cell->GetNumberOfPoints(); ++j)
  {
    double point[3];
    mesh->GetPoint(cell->GetPointId(j), point);
    for (int c = 0; c < 3; ++c) x[c] += point[c];
  }
  const double inverse = cell->GetNumberOfPoints() ? 1.0 / cell->GetNumberOfPoints() : 0;
  for (int c = 0; c < 3; ++c) x[c] *= inverse;
}
struct Measurement { double ReferenceMs, OptimizedMs; vtkIdType Mismatches; };
vtkSmartPointer<vtkPolyData> EndpointWall(vtkPolyData* input)
{
  // Matches ExtractWallPatch with the frozen profile settings: cell EndpointIndex,
  // cull ON, AllScalars OFF, largest region ON, no point merging.
  Check(input->GetCellData()->GetArray("EndpointIndex") != nullptr, "missing endpoint markers");
  vtkNew<vtkThreshold> threshold;
  threshold->SetInputData(input);
  threshold->SetInputArrayToProcess(0, 0, 0, vtkDataObject::FIELD_ASSOCIATION_CELLS, "EndpointIndex");
  threshold->SetThresholdFunction(vtkThreshold::THRESHOLD_BETWEEN);
  threshold->SetLowerThreshold(-1e200);
  threshold->SetUpperThreshold(-1e-9);
  threshold->SetSelectedComponent(0);
  threshold->SetComponentModeToUseSelected();
  threshold->SetAllScalars(0);
  vtkNew<vtkGeometryFilter> geometry;
  geometry->SetInputConnection(threshold->GetOutputPort());
  vtkNew<vtkTriangleFilter> triangle;
  triangle->SetInputConnection(geometry->GetOutputPort());
  vtkNew<vtkPolyDataConnectivityFilter> largest;
  largest->SetInputConnection(triangle->GetOutputPort());
  largest->SetExtractionModeToLargestRegion();
  vtkNew<vtkCleanPolyData> clean;
  clean->SetInputConnection(largest->GetOutputPort());
  clean->PointMergingOff();
  clean->SetTolerance(0);
  clean->SetToleranceIsAbsolute(true);
  clean->ConvertPolysToLinesOff();
  clean->ConvertLinesToPointsOff();
  clean->ConvertStripsToPolysOff();
  clean->Update();
  auto output = vtkSmartPointer<vtkPolyData>::New();
  output->DeepCopy(clean->GetOutput());
  Check(output->GetNumberOfCells() > 0, "wall extraction produced no cells");
  std::cout << "WALL cells=" << output->GetNumberOfCells() << std::endl;
  return output;
}
Measurement Compare(vtkPolyData* input, vtkPolyData* query, bool checkAttributes,
  vtkIdType maxQueries = 0)
{
  input->BuildCells();
  query->BuildCells();
  vtkNew<vtkStaticCellLocator> reference;
  reference->SetDataSet(input);
  reference->BuildLocator();
  const vespa::ClosestCellQuery optimized(reference);
  const auto total = query->GetNumberOfCells();
  const auto count = maxQueries > 0 ? std::min(total, maxQueries) : total;
  std::vector<vtkIdType> expected(static_cast<std::size_t>(count), -1);
  vtkSMPThreadLocalObject<vtkGenericCell> cells;
  auto start = std::chrono::steady_clock::now();
  vtkSMPTools::For(0, count, [&](vtkIdType begin, vtkIdType end) {
    auto* cell = cells.Local();
    for (vtkIdType i = begin; i < end; ++i)
    {
      double x[3], closest[3], distance;
      int subId;
      Centroid(query, i * total / count, cell, x);
      reference->FindClosestPoint(x, closest, cell, expected[i], subId, distance);
    }
  });
  const auto referenceMs = Milliseconds(start);
  vtkSMPThreadLocal<vespa::ClosestCellQuery::Workspace> workspaces;
  std::atomic<vtkIdType> mismatches{ 0 };
  start = std::chrono::steady_clock::now();
  vtkSMPTools::For(0, count, [&](vtkIdType begin, vtkIdType end) {
    auto* cell = cells.Local();
    auto& work = workspaces.Local();
    for (vtkIdType i = begin; i < end; ++i)
    {
      double x[3], closest[3], distance;
      int subId;
      vtkIdType id = -1;
      Centroid(query, i * total / count, cell, x);
      optimized.FindClosestPoint(x, closest, cell, id, subId, distance, work);
      if (id != expected[i]) ++mismatches;
    }
  });
  const auto optimizedMs = Milliseconds(start);
  if (checkAttributes)
  {
    vtkNew<vtkIdTypeArray> ids;
    ids->SetName("SourceCellId");
    ids->SetNumberOfValues(input->GetNumberOfCells());
    for (vtkIdType i = 0; i < input->GetNumberOfCells(); ++i) ids->SetValue(i, i);
    input->GetCellData()->AddArray(ids);
    vtkNew<vtkPolyData> mapped;
    mapped->CopyStructure(query);
    Check(vtkVESPAAttributeTransfer::Interpolate(input, mapped), "attribute transfer failed");
    auto* actual = vtkIdTypeArray::SafeDownCast(mapped->GetCellData()->GetArray("SourceCellId"));
    Check(actual && actual->GetNumberOfValues() == count, "mapped array is missing");
    for (vtkIdType i = 0; i < count; ++i)
      Check(actual->GetValue(i) == expected[i], "copied attributes differ from stock VTK mapping");
  }
  std::cout << "cells=" << count << " reference_ms=" << referenceMs
            << " optimized_ms=" << optimizedMs << " mismatches=" << mismatches.load() << std::endl;
  return { referenceMs, optimizedMs, mismatches.load() };
}

void Regression()
{
  vtkNew<vtkSphereSource> sphere;
  sphere->SetThetaResolution(64);
  sphere->SetPhiResolution(32);
  sphere->SetOutputPointsPrecision(vtkAlgorithm::DOUBLE_PRECISION);
  sphere->Update();
  auto* input = sphere->GetOutput();
  vtkNew<vtkPoints> points;
  points->SetDataTypeToDouble();
  vtkNew<vtkCellArray> vertices;
  auto addQuery = [&](double x, double y, double z) {
    const auto id = points->InsertNextPoint(x, y, z);
    vertices->InsertNextCell(1, &id);
  };
  std::mt19937 random(42);
  std::uniform_real_distribution<double> coordinate(-2, 2);
  for (int i = 0; i < 10000; ++i)
    addQuery(coordinate(random), coordinate(random), coordinate(random));
  for (vtkIdType i = 0; i < input->GetNumberOfPoints(); ++i)
  {
    double p[3]; input->GetPoint(i, p);
    addQuery(p[0], p[1], p[2]); // exact edge/vertex ties
  }
  vtkNew<vtkPolyData> query;
  query->SetPoints(points);
  query->SetVerts(vertices);
  Check(Compare(input, query, true).Mismatches == 0, "sphere mapping changed");

  // Mixed cells, duplicates/equidistant sheets, very long triangles, and degeneracy.
  vtkNew<vtkPolyData> mixed;
  vtkNew<vtkPoints> sourcePoints;
  sourcePoints->SetDataTypeToDouble();
  vtkNew<vtkCellArray> polygons;
  for (int i = 0; i < 80; ++i)
  {
    const double z = i % 2 ? -0.25 : 0.25;
    const vtkIdType ids[3] = { sourcePoints->InsertNextPoint(-10, -10, z),
      sourcePoints->InsertNextPoint(10, -10, z), sourcePoints->InsertNextPoint(0, 10, z) };
    polygons->InsertNextCell(3, ids);
  }
  const vtkIdType quad[4] = { sourcePoints->InsertNextPoint(-1, -1, 1),
    sourcePoints->InsertNextPoint(1, -1, 1), sourcePoints->InsertNextPoint(1, 1, 1),
    sourcePoints->InsertNextPoint(-1, 1, 1) };
  polygons->InsertNextCell(4, quad);
  const vtkIdType degenerate[3] = { quad[0], quad[0], quad[0] };
  polygons->InsertNextCell(3, degenerate);
  mixed->SetPoints(sourcePoints);
  mixed->SetPolys(polygons);
  addQuery(0, 0, 0);
  addQuery(0, 0, 0.25);
  addQuery(-1, -1, 1);
  vertices->Modified();
  points->Modified();
  query->DeleteCells();
  Check(Compare(mixed, query, true).Mismatches == 0, "mixed/tied mapping changed");
}
}

int main(int argc, char** argv)
{
  try
  {
    if (argc == 2 && std::string(argv[1]) == "--serial") vtkSMPTools::SetBackend("Sequential");
    std::cout << "BACKEND " << vtkSMPTools::GetBackend() << std::endl;
    if (argc == 4 || argc == 5)
    {
      vtkNew<vtkXMLPolyDataReader> input, query;
      input->SetFileName(argv[1]); input->Update();
      query->SetFileName(argv[2]); query->Update();
      Check(input->GetOutput()->GetNumberOfCells() > 0 && query->GetOutput()->GetNumberOfCells() > 0,
        "missing validation geometry");
      const bool wall = argc == 5 && std::string(argv[4]) == "--endpoint-wall";
      vtkSmartPointer<vtkPolyData> source = wall ? EndpointWall(input->GetOutput()) : input->GetOutput();
      const vtkIdType maxQueries = argc == 5 && !wall ? std::stoll(argv[4]) : 0;
      const auto result = Compare(source, query->GetOutput(), false, maxQueries);
      std::ofstream report(argv[3]);
      report << "{\"query_cells\":" << query->GetOutput()->GetNumberOfCells()
             << ",\"source_cells\":" << source->GetNumberOfCells()
             << ",\"endpoint_wall\":" << (wall ? "true" : "false")
             << ",\"validated_queries\":" << (maxQueries > 0 ? std::min(maxQueries, query->GetOutput()->GetNumberOfCells()) : query->GetOutput()->GetNumberOfCells())
             << ",\"reference_ms\":" << result.ReferenceMs << ",\"optimized_ms\":" << result.OptimizedMs
             << ",\"mismatches\":" << result.Mismatches << "}\n";
      Check(result.Mismatches == 0, "real-model source cell IDs differ");
    }
    else Regression();
    std::cout << "PASS exact source-cell mapping and copied attributes" << std::endl;
    return 0;
  }
  catch (const std::exception& error) { std::cerr << error.what() << std::endl; return 1; }
}
