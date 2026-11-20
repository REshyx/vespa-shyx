#include "vtkSHYXAdaptiveIsotropicRemesher.h"
#include "vtkSHYXRemeshWithEndpoint.h"

#include <vtkCellData.h>
#include <vtkDoubleArray.h>
#include <vtkFeatureEdges.h>
#include <vtkIntArray.h>
#include <vtkMultiBlockDataSet.h>
#include <vtkNew.h>
#include <vtkPointData.h>
#include <vtkPolyData.h>
#include <vtkSMPTools.h>
#include <vtkSphereSource.h>
#include <vtkTriangleFilter.h>
#include <vtkCellArray.h>
#include <vtkPoints.h>
#include <vtkXMLPolyDataWriter.h>
#include <vtkXMLPolyDataReader.h>
#include <vtkMassProperties.h>
#include <vtkStaticCellLocator.h>
#include <vtkGenericCell.h>

#include <chrono>
#include <cmath>
#include <cstring>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>
#include <algorithm>
#include <array>
#include <fstream>
#include <iterator>
#include "vespaLog.h"
#include <CGAL/version.h>
#include <cstdlib>
#include <boost/bimap.hpp>
#include <boost/bimap/multiset_of.hpp>
#include <boost/bimap/set_of.hpp>
#include <memory_resource>
#include <boost/property_map/function_property_map.hpp>
#include "vtkSHYXRemeshGeometry.h"
#include <CGAL/Exact_predicates_inexact_constructions_kernel.h>
#include <CGAL/Surface_mesh.h>

namespace
{
void Require(bool condition, const char* message)
{
  if (!condition)
    throw std::runtime_error(message);
}

vtkSmartPointer<vtkPolyData> Sphere(int resolution)
{
  vtkNew<vtkSphereSource> sphere;
  sphere->SetRadius(2.0);
  sphere->SetThetaResolution(resolution);
  sphere->SetPhiResolution(resolution / 2);
  sphere->SetOutputPointsPrecision(vtkAlgorithm::DOUBLE_PRECISION);
  sphere->Update();
  vtkSmartPointer<vtkPolyData> result = vtkSmartPointer<vtkPolyData>::New();
  result->DeepCopy(sphere->GetOutput());
  vtkNew<vtkDoubleArray> field;
  field->SetName("Height");
  field->SetNumberOfTuples(result->GetNumberOfPoints());
  for (vtkIdType i = 0; i < result->GetNumberOfPoints(); ++i)
  {
    double p[3];
    result->GetPoint(i, p);
    field->SetValue(i, p[2]);
  }
  result->GetPointData()->AddArray(field);
  return result;
}

vtkSmartPointer<vtkPolyData> Tube(int resolution, bool scalloped = false)
{
  vtkSmartPointer<vtkPolyData> result = vtkSmartPointer<vtkPolyData>::New();
  vtkNew<vtkPoints> points;
  points->SetDataTypeToDouble();
  vtkNew<vtkCellArray> faces;
  const int rows = resolution / 4;
  for (int j = 0; j <= rows; ++j)
    for (int i = 0; i < resolution; ++i)
    {
      const double angle = i * 6.283185307179586 / resolution;
      const double z = 6.0 * j / rows - 3.0;
      const double r = 1.0 + 0.12 * std::cos(z);
      points->InsertNextPoint(r * std::cos(angle), r * std::sin(angle), z);
    }
  for (int j = 0; j < rows; ++j)
    for (int i = 0; i < resolution; ++i)
    {
      const vtkIdType a = j * resolution + i;
      const vtkIdType b = j * resolution + (i + 1) % resolution;
      const vtkIdType c = b + resolution;
      const vtkIdType d = a + resolution;
      const vtkIdType t0[3] = { a, b, c };
      const vtkIdType t1[3] = { a, c, d };
      // A scalloped rim has wall triangles whose three vertices all lie on
      // the opening boundary. These are wall faces, not part of the cap.
      if (!scalloped || j != 0)
        faces->InsertNextCell(3, t0);
      faces->InsertNextCell(3, t1);
    }
  result->SetPoints(points);
  result->SetPolys(faces);
  vtkNew<vtkIntArray> endpoints;
  endpoints->SetName("EndpointIndex");
  endpoints->SetNumberOfTuples(result->GetNumberOfCells());
  endpoints->FillValue(-1);
  result->GetCellData()->AddArray(endpoints);
  return result;
}

template <typename Filter> void SizingSettings(Filter* filter)
{
  filter->SetMinEdgeLength(0.12);
  filter->SetMaxEdgeLength(0.65);
  filter->SetAdaptiveTolerance(0.02);
  filter->SetIccNeighborhoodRings(2);
  filter->SetNumberOfIterations(2);
  filter->SetNumberOfRelaxationSteps(2);
}

template <typename F> void Timed(const char* name, F&& operation)
{
  const auto start = std::chrono::steady_clock::now();
  operation();
  const double ms = std::chrono::duration<double, std::milli>(
    std::chrono::steady_clock::now() - start).count();
  std::cout << "TIMING " << name << " " << ms << " ms\n";
}

void Save(vtkPolyData* output, const std::string& path)
{
  vtkNew<vtkXMLPolyDataWriter> writer;
  writer->SetFileName(path.c_str());
  writer->SetInputData(output);
  Require(writer->Write() != 0, "could not write output");
}

bool Dense = false;
bool ColdApply = false;

using TriangleCoordinates = std::array<std::array<double, 3>, 3>;

std::vector<TriangleCoordinates> WallTriangles(vtkPolyData* mesh)
{
  std::vector<TriangleCoordinates> triangles;
  auto* tags = mesh->GetCellData()->GetArray("EndpointIndex");
  for (vtkIdType i = 0; i < mesh->GetNumberOfCells(); ++i)
  {
    if (tags && tags->GetComponent(i, 0) > 0)
      continue;
    vtkIdType count;
    const vtkIdType* ids;
    mesh->GetCellPoints(i, count, ids);
    Require(count == 3, "wall contains a non-triangle");
    TriangleCoordinates triangle;
    for (int j = 0; j < 3; ++j)
      mesh->GetPoint(ids[j], triangle[j].data());
    // Ignore point/cell reordering while checking exact coordinates, connectivity and winding.
    std::rotate(triangle.begin(), std::min_element(triangle.begin(), triangle.end()), triangle.end());
    triangles.push_back(triangle);
  }
  std::sort(triangles.begin(), triangles.end());
  return triangles;
}

void IndependentCapRegression()
{
  for (int inputMode : { 0, 1, 2 })
  {
    auto input = Tube(16, true);
    if (inputMode == 1)
    {
      // Build a tagged closed input, then exercise removing and rebuilding its old caps.
      vtkNew<vtkSHYXRemeshWithEndpoint> seed;
      SizingSettings(seed.GetPointer());
      seed->SetInputData(input);
      seed->EnableWallRemeshOff();
      seed->SetCapNumberOfIterations(1);
      seed->Update();
      Require(seed->GetOutput()->GetNumberOfCells() > input->GetNumberOfCells(), "seed caps missing");
      auto closed = vtkSmartPointer<vtkPolyData>::New();
      closed->DeepCopy(seed->GetOutput());
      input = closed;
    }
    else if (inputMode == 2)
    {
      // Two disconnected walls, four openings, with no endpoint array (raw surface fallback).
      const vtkIdType np = input->GetNumberOfPoints();
      const vtkIdType nc = input->GetNumberOfCells();
      for (vtkIdType i = 0; i < np; ++i)
      {
        double point[3];
        input->GetPoint(i, point);
        point[0] += 5.0;
        input->GetPoints()->InsertNextPoint(point);
      }
      for (vtkIdType i = 0; i < nc; ++i)
      {
        vtkIdType count;
        const vtkIdType* ids;
        input->GetCellPoints(i, count, ids);
        const vtkIdType shifted[3] = { ids[0] + np, ids[1] + np, ids[2] + np };
        input->GetPolys()->InsertNextCell(3, shifted);
      }
      input->DeleteCells();
      input->GetCellData()->RemoveArray("EndpointIndex");
    }
    const auto originalWall = WallTriangles(input);
    for (bool caps : { false, true })
    for (bool protect : { false, true })
    for (bool project : { false, true })
    {
      vtkNew<vtkSHYXRemeshWithEndpoint> filter;
      SizingSettings(filter.GetPointer());
      filter->SetInputData(input);
      filter->SetLargestConnectedRegionOnly(false);
      filter->EnableWallRemeshOff();
      // Wall-only settings must not constrain the independent cap path.
      filter->SetNumberOfIterations(0);
      filter->SetEnableCapRemesh(caps);
      filter->SetCapRemeshProtectConstraints(protect);
      filter->SetRemeshDoProject(project);
      filter->SetCapNumberOfIterations(2);
      filter->Update();
      auto* output = filter->GetOutput();
      Require(output->GetNumberOfCells() > 0, "independent cap path produced no output");
      Require(WallTriangles(output) == originalWall, "cap-only changed wall coordinates/connectivity/winding");
      Require(output->GetPointData()->GetArray("VespaSizeGlobal"), "independent path lost ICC diagnostics");
      auto* tags = output->GetCellData()->GetArray("EndpointIndex");
      const int expectedCaps = caps ? (inputMode == 2 ? 4 : 2) : 0;
      std::vector<vtkIdType> counts(expectedCaps + 1, 0);
      for (vtkIdType i = 0; i < output->GetNumberOfCells(); ++i)
      {
        const int tag = static_cast<int>(tags->GetComponent(i, 0));
        Require(tag == -1 || (tag > 0 && tag <= expectedCaps), "unexpected cap-only endpoint tag");
        if (tag > 0) ++counts[tag];
      }
      for (int tag = 1; tag <= expectedCaps; ++tag)
        Require(counts[tag] > 0, "cap-only skipped an opening");
      if (caps)
      {
        vtkNew<vtkFeatureEdges> edges;
        edges->SetInputData(output);
        edges->BoundaryEdgesOn();
        edges->NonManifoldEdgesOn();
        edges->FeatureEdgesOff();
        edges->ManifoldEdgesOff();
        edges->Update();
        Require(edges->GetOutput()->GetNumberOfCells() == 0, "cap-only seam is open or nonmanifold");
      }
      else
        Require(output->GetNumberOfCells() == static_cast<vtkIdType>(originalWall.size()),
          "both switches off unexpectedly filled holes");
    }
  }
  // Wall-only must still leave the boundary open.
  vtkNew<vtkSHYXRemeshWithEndpoint> wallOnly;
  SizingSettings(wallOnly.GetPointer());
  wallOnly->SetInputData(Tube(16));
  wallOnly->EnableCapRemeshOff();
  wallOnly->Update();
  Require(wallOnly->GetOutput()->GetNumberOfCells() > 0, "wall-only output missing");
  Require(wallOnly->GetOutput()->GetCellData()->GetArray("EndpointIndex")->GetRange()[1] == -1,
    "wall-only unexpectedly tagged caps");
  std::cout << "PASS independent wall/cap switches, all openings, exact fixed wall, tagged rebuild, projection and seam settings\n";
}

void ProtectedCapRegression()
{
  for (int resolution : { 12, 16, 24, 32 })
  for (int configuration = 0; configuration < 3; ++configuration)
  {
    std::cout << "CAP scalloped resolution=" << resolution
              << " configuration=" << configuration << std::endl;
    auto input = Tube(resolution, true);
    vtkNew<vtkSHYXRemeshWithEndpoint> endpoint;
    SizingSettings(endpoint.GetPointer());
    endpoint->SetInputData(input);
    endpoint->SetNumberOfIterations(1);
    endpoint->SetNumberOfRelaxationSteps(0);
    endpoint->SetRemeshProtectConstraints(true);
    endpoint->SetCapRemeshProtectConstraints(true);
    endpoint->SetCapNumberOfIterations(configuration == 0 ? 1 : 3);
    endpoint->SetRemeshDoProject(configuration != 2);
    endpoint->SetCapRefineSizingField(configuration != 2);
    endpoint->Update();
    auto* output = endpoint->GetOutput();
    Require(output->GetNumberOfCells() > 0, "scalloped protected cap remesh failed");
    auto* tags = output->GetCellData()->GetArray("EndpointIndex");
    Require(tags && tags->GetRange()[1] == 2, "scalloped tube lost a cap");
    vtkIdType tagCounts[3] = { 0, 0, 0 };
    for (vtkIdType i = 0; i < output->GetNumberOfCells(); ++i)
    {
      const int tag = static_cast<int>(tags->GetComponent(i, 0));
      Require(tag == -1 || tag == 1 || tag == 2, "unexpected wall/cap tag");
      ++tagCounts[tag < 0 ? 0 : tag];
    }
    Require(tagCounts[0] > 0 && tagCounts[1] > 0 && tagCounts[2] > 0,
      "scalloped tube lost its wall or a cap");
    vtkNew<vtkFeatureEdges> edges;
    edges->SetInputData(output);
    edges->BoundaryEdgesOn();
    edges->NonManifoldEdgesOn();
    edges->FeatureEdgesOff();
    edges->ManifoldEdgesOff();
    edges->Update();
    Require(edges->GetOutput()->GetNumberOfCells() == 0,
      "scalloped cap seam is open or nonmanifold");

    // Both lower rings form the scalloped boundary; the final ring forms
    // the other opening. Every protected seam vertex must be reused once,
    // including ear tips without any off-seam wall neighbours.
    const vtkIdType topStart = input->GetNumberOfPoints() - resolution;
    for (vtkIdType i = 0; i < input->GetNumberOfPoints(); ++i)
    {
      if (i >= 2 * resolution && i < topStart)
        continue;
      double p[3];
      input->GetPoint(i, p);
      int matches = 0;
      for (vtkIdType j = 0; j < output->GetNumberOfPoints(); ++j)
      {
        double q[3];
        output->GetPoint(j, q);
        // Surface export uses vtkPoints' default float precision.
        if (std::abs(p[0] - q[0]) < 1e-6 && std::abs(p[1] - q[1]) < 1e-6 &&
            std::abs(p[2] - q[2]) < 1e-6)
          ++matches;
      }
      Require(matches == 1, "protected seam vertex was moved, lost or duplicated");
    }
  }
  std::cout << "PASS scalloped protected caps, iterations, projection, sizing refinement, seam reuse\n";
}

void CompareOutputs(const std::string& first, const std::string& second)
{
  for (const char* suffix : { "_adaptive.vtp", "_endpoint.vtp" })
  {
    vtkNew<vtkXMLPolyDataReader> a, b;
    a->SetFileName((first + suffix).c_str());
    b->SetFileName((second + suffix).c_str());
    a->Update(); b->Update();
    Require(a->GetOutput()->GetNumberOfCells() > 0 && b->GetOutput()->GetNumberOfCells() > 0,
      "comparison input missing");
    if (std::strcmp(suffix, "_adaptive.vtp") == 0)
    {
      Require(a->GetOutput()->GetNumberOfPoints() == b->GetOutput()->GetNumberOfPoints() &&
        a->GetOutput()->GetNumberOfCells() == b->GetOutput()->GetNumberOfCells(),
        "adaptive output topology counts changed");
      for (vtkIdType i = 0; i < a->GetOutput()->GetNumberOfPoints(); ++i)
      {
        double p[3], q[3];
        a->GetOutput()->GetPoint(i, p); b->GetOutput()->GetPoint(i, q);
        for (int j = 0; j < 3; ++j)
          Require(std::abs(p[j] - q[j]) <= 1e-8, "adaptive output geometry changed");
      }
    }
    vtkNew<vtkMassProperties> ma, mb;
    ma->SetInputData(a->GetOutput()); mb->SetInputData(b->GetOutput());
    ma->Update(); mb->Update();
    const double areaError = std::abs(ma->GetSurfaceArea() - mb->GetSurfaceArea()) /
      ma->GetSurfaceArea();
    Require(areaError < 1e-4, "surface area changed beyond tolerance");
    double maximumDistance = 0.0;
    for (int direction = 0; direction < 2; ++direction)
    {
      auto* source = direction == 0 ? a->GetOutput() : b->GetOutput();
      auto* target = direction == 0 ? b->GetOutput() : a->GetOutput();
      vtkNew<vtkStaticCellLocator> locator;
      locator->SetDataSet(target);
      locator->BuildLocator();
      vtkNew<vtkGenericCell> cell;
      for (vtkIdType i = 0; i < source->GetNumberOfPoints(); ++i)
      {
        double p[3], closest[3], distance2;
        vtkIdType cellId;
        int subId;
        source->GetPoint(i, p);
        locator->FindClosestPoint(p, closest, cell, cellId, subId, distance2);
        maximumDistance = (std::max)(maximumDistance, std::sqrt(distance2));
      }
    }
    Require(maximumDistance < 1e-5, "surface distance changed beyond tolerance");
    std::cout << "COMPARE " << suffix << " area_relative=" << areaError
              << " max_vertex_surface_distance=" << maximumDistance << "\n";
  }
}

void Run(bool benchmark, const std::string& outputPrefix)
{
  auto sphere = Sphere(benchmark ? 256 : 48);
  auto adaptive = vtkSmartPointer<vtkSHYXAdaptiveIsotropicRemesher>::New();
  SizingSettings(adaptive.GetPointer());
  if (Dense)
  {
    adaptive->SetMinEdgeLength(0.03);
    adaptive->SetMaxEdgeLength(0.12);
    adaptive->SetAdaptiveTolerance(0.0003);
  }
  adaptive->SetInputData(sphere);
  adaptive->SetHistogramOnly(true);
  adaptive->EnableRemeshOff();
  adaptive->UpdateAttributesOff();
  Timed("adaptive_preview_first", [&] { adaptive->Update(); });
  Require(adaptive->GetHistogramSizes() &&
    adaptive->GetHistogramSizes()->GetNumberOfTuples() == sphere->GetNumberOfPoints(),
    "adaptive preview lost samples");
  Timed("adaptive_preview_5_edits", [&] {
    for (int i = 0; i < 5; ++i)
    {
      adaptive->SetAdaptiveTolerance(Dense ? 0.00031 + i * 0.00001 : 0.021 + i * 0.001);
      adaptive->Update();
    }
  });
  if (ColdApply)
  {
    auto fresh = vtkSmartPointer<vtkSHYXAdaptiveIsotropicRemesher>::New();
    SizingSettings(fresh.GetPointer());
    fresh->SetInputData(sphere);
    fresh->SetMinEdgeLength(adaptive->GetMinEdgeLength());
    fresh->SetMaxEdgeLength(adaptive->GetMaxEdgeLength());
    fresh->SetAdaptiveTolerance(adaptive->GetAdaptiveTolerance());
    fresh->UpdateAttributesOff();
    adaptive = fresh;
  }
  adaptive->SetHistogramOnly(false);
  adaptive->EnableRemeshOn();
  Timed("adaptive_apply", [&] { adaptive->Update(); });
  Require(adaptive->GetOutput()->GetNumberOfCells() > 0, "adaptive remesh failed");
  Require(adaptive->GetOutput()->GetPointData()->GetArray("Height") == nullptr,
    "UpdateAttributesOff was ignored");
  auto* diagnostics = vtkMultiBlockDataSet::SafeDownCast(adaptive->GetOutputDataObject(1));
  Require(diagnostics && diagnostics->GetNumberOfBlocks() == 3, "diagnostics missing");
  std::cout << "MESH adaptive " << adaptive->GetOutput()->GetNumberOfPoints() << " "
            << adaptive->GetOutput()->GetNumberOfCells() << "\n";
  if (!outputPrefix.empty())
    Save(adaptive->GetOutput(), outputPrefix + "_adaptive.vtp");

  auto tube = Tube(benchmark ? 128 : 32);
  auto endpoint = vtkSmartPointer<vtkSHYXRemeshWithEndpoint>::New();
  SizingSettings(endpoint.GetPointer());
  if (Dense)
  {
    endpoint->SetMinEdgeLength(0.03);
    endpoint->SetMaxEdgeLength(0.12);
    endpoint->SetAdaptiveTolerance(0.0003);
  }
  endpoint->SetInputData(tube);
  endpoint->EnableWallRemeshOff();
#ifdef VESPA_REMESH_OPTIMIZED
  endpoint->SetHistogramOnly(true);
#endif
  Timed("endpoint_preview_first", [&] { endpoint->Update(); });
  Timed("endpoint_preview_5_edits", [&] {
    for (int i = 0; i < 5; ++i)
    {
      endpoint->SetAdaptiveTolerance(Dense ? 0.00031 + i * 0.00001 : 0.021 + i * 0.001);
      endpoint->Update();
    }
  });
#ifdef VESPA_REMESH_OPTIMIZED
  Require(endpoint->GetHistogramSizes() && endpoint->GetOutput()->GetNumberOfCells() == 0,
    "endpoint histogram generated geometry");
  endpoint->SetHistogramOnly(false);
#endif
  if (ColdApply)
  {
    auto fresh = vtkSmartPointer<vtkSHYXRemeshWithEndpoint>::New();
    SizingSettings(fresh.GetPointer());
    fresh->SetInputData(tube);
    fresh->SetMinEdgeLength(endpoint->GetMinEdgeLength());
    fresh->SetMaxEdgeLength(endpoint->GetMaxEdgeLength());
    fresh->SetAdaptiveTolerance(endpoint->GetAdaptiveTolerance());
    endpoint = fresh;
  }
  endpoint->EnableWallRemeshOn();
  endpoint->SetCapNumberOfIterations(2);
  endpoint->SetCapNumberOfRelaxationSteps(2);
  Timed("endpoint_apply", [&] { endpoint->Update(); });
  auto* output = endpoint->GetOutput();
  Require(output->GetNumberOfCells() > 0, "endpoint remesh failed");
  auto* tags = output->GetCellData()->GetArray("EndpointIndex");
  Require(tags && tags->GetRange()[1] == 2.0, "expected two cap tags");
  vtkNew<vtkFeatureEdges> edges;
  edges->SetInputData(output);
  edges->BoundaryEdgesOn();
  edges->NonManifoldEdgesOn();
  edges->FeatureEdgesOff();
  edges->ManifoldEdgesOff();
  edges->Update();
  Require(edges->GetOutput()->GetNumberOfCells() == 0, "cap seam is open or nonmanifold");
  Require(output->GetPointData()->GetArray("VespaSizeGlobal") != nullptr,
    "sizing diagnostics missing");
  std::cout << "MESH endpoint " << output->GetNumberOfPoints() << " "
            << output->GetNumberOfCells() << "\n";
  if (!outputPrefix.empty())
    Save(output, outputPrefix + "_endpoint.vtp");
}

#ifdef VESPA_REMESH_OPTIMIZED
void EqualArrays(vtkDataArray* a, vtkDataArray* b)
{
  Require(a && b && a->GetNumberOfTuples() == b->GetNumberOfTuples(), "sample count differs");
  for (vtkIdType i = 0; i < a->GetNumberOfTuples(); ++i)
  {
    const double x = a->GetComponent(i, 0), y = b->GetComponent(i, 0);
    Require((std::isnan(x) && std::isnan(y)) ||
      std::abs(x - y) <= 1e-12 * (std::max)(1.0, std::abs(x)), "cached/parallel sizes differ");
  }
}

void CacheRegression()
{
  auto sphere = Sphere(80);
  vtkNew<vtkSHYXAdaptiveIsotropicRemesher> adaptive;
  SizingSettings(adaptive.GetPointer());
  adaptive->SetInputData(sphere);
  adaptive->SetHistogramOnly(true);
  adaptive->EnableRemeshOff();
  adaptive->Update();
  const auto initial = adaptive->GetSizingCurvatureBuildCount();
  adaptive->SetAdaptiveTolerance(0.017);
  adaptive->SetMinEdgeLength(0.08);
  adaptive->SetMaxEdgeLength(0.8);
  adaptive->SetSizingFieldScale(0.9);
  adaptive->SetScaleToRange(true);
  adaptive->Update();
  Require(adaptive->GetSizingCurvatureBuildCount() == initial, "size edit invalidated ICC");
  auto compareAdaptive = [&]() {
    vtkNew<vtkSHYXAdaptiveIsotropicRemesher> fresh;
    SizingSettings(fresh.GetPointer());
    fresh->SetInputData(sphere);
    fresh->SetHistogramOnly(true);
    fresh->EnableRemeshOff();
    fresh->SetAdaptiveTolerance(adaptive->GetAdaptiveTolerance());
    fresh->SetMinEdgeLength(adaptive->GetMinEdgeLength());
    fresh->SetMaxEdgeLength(adaptive->GetMaxEdgeLength());
    fresh->SetSizingFieldScale(adaptive->GetSizingFieldScale());
    fresh->SetScaleToRange(adaptive->GetScaleToRange());
    fresh->SetIccNeighborhoodMode(adaptive->GetIccNeighborhoodMode());
    fresh->SetIccNeighborhoodRings(adaptive->GetIccNeighborhoodRings());
    fresh->SetIccBallRadius(adaptive->GetIccBallRadius());
    fresh->SetFeatureMaskEnabled(adaptive->GetFeatureMaskEnabled());
    fresh->SetFeatureMaskArrayName(adaptive->GetFeatureMaskArrayName());
    fresh->SetFeatureMaskThreshold(adaptive->GetFeatureMaskThreshold());
    fresh->SetRemeshRegionMode(adaptive->GetRemeshRegionMode());
    fresh->SetRemeshRangeArrayName("Height");
    fresh->SetRemeshRangeMin(adaptive->GetRemeshRangeMin());
    fresh->SetRemeshRangeMax(adaptive->GetRemeshRangeMax());
    fresh->Update();
    EqualArrays(adaptive->GetHistogramSizes(), fresh->GetHistogramSizes());
  };
  compareAdaptive();
  const std::string backend = vtkSMPTools::GetBackend();
  vtkSMPTools::SetBackend("Sequential");
  compareAdaptive();
  vtkSMPTools::SetBackend(backend.c_str());
  adaptive->SetIccNeighborhoodRings(3);
  adaptive->Update();
  Require(adaptive->GetSizingCurvatureBuildCount() == initial + 1, "rings failed to invalidate ICC");
  compareAdaptive();
  adaptive->SetRemeshRegionMode(1);
  adaptive->SetRemeshRangeArrayName("Height");
  adaptive->SetRemeshRangeMin(0.4);
  adaptive->SetRemeshRangeMax(2.0);
  adaptive->SetFeatureMaskEnabled(true);
  adaptive->SetFeatureMaskArrayName("Height");
  adaptive->SetFeatureMaskThreshold(1.2);
  adaptive->Update();
  compareAdaptive();
  adaptive->SetAdaptiveTolerance(0.019);
  adaptive->Update();
  compareAdaptive();
  adaptive->SetIccNeighborhoodMode(1);
  adaptive->SetIccBallRadius(0.3);
  adaptive->Update();
  compareAdaptive();
  adaptive->SetIccBallRadius(0.0);
  adaptive->Update();
  compareAdaptive();
  const auto beforeGeometry = adaptive->GetSizingCurvatureBuildCount();
  double p[3];
  sphere->GetPoint(10, p);
  p[0] += 0.01;
  sphere->GetPoints()->SetPoint(10, p);
  sphere->GetPoints()->Modified();
  adaptive->Update();
  Require(adaptive->GetSizingCurvatureBuildCount() == beforeGeometry + 1, "geometry failed to invalidate ICC");
  compareAdaptive();
  const auto beforeMask = adaptive->GetSizingCurvatureBuildCount();
  auto* height = sphere->GetPointData()->GetArray("Height");
  for (vtkIdType i = 0; i < height->GetNumberOfTuples(); ++i)
    height->SetComponent(i, 0, height->GetComponent(i, 0) + 0.2);
  height->Modified();
  adaptive->Update();
  Require(adaptive->GetSizingCurvatureBuildCount() == beforeMask + 1, "array failed to invalidate ICC");
  compareAdaptive();

  auto tube = Tube(48);
  vtkNew<vtkSHYXRemeshWithEndpoint> endpoint;
  SizingSettings(endpoint.GetPointer());
  endpoint->SetInputData(tube);
  endpoint->EnableWallRemeshOff();
  endpoint->SetHistogramOnly(true);
  endpoint->Update();
  const auto endpointInitial = endpoint->GetSizingCurvatureBuildCount();
  endpoint->SetSizingFieldScale(0.85);
  endpoint->SetAdaptiveTolerance(0.013);
  endpoint->SetAnchorBoundarySize(true);
  endpoint->SetNumberOfOpeningBoundaryScales(2);
  endpoint->SetOpeningBoundaryScale(0, 1, 0, 0, -3, 1.2);
  endpoint->SetOpeningBoundaryScale(1, 2, 0, 0, 3, 0.8);
  endpoint->Update();
  Require(endpoint->GetSizingCurvatureBuildCount() == endpointInitial, "boundary scale invalidated ICC");
  vtkNew<vtkSHYXRemeshWithEndpoint> fresh;
  SizingSettings(fresh.GetPointer());
  fresh->SetInputData(tube);
  fresh->EnableWallRemeshOff();
  fresh->SetHistogramOnly(true);
  fresh->SetSizingFieldScale(0.85);
  fresh->SetAdaptiveTolerance(0.013);
  fresh->SetAnchorBoundarySize(true);
  fresh->SetNumberOfOpeningBoundaryScales(2);
  fresh->SetOpeningBoundaryScale(0, 1, 0, 0, -3, 1.2);
  fresh->SetOpeningBoundaryScale(1, 2, 0, 0, 3, 0.8);
  fresh->Update();
  EqualArrays(endpoint->GetHistogramSizes(), fresh->GetHistogramSizes());
  endpoint->SetEnableEndpointCull(false);
  endpoint->Update();
  Require(endpoint->GetSizingCurvatureBuildCount() == endpointInitial + 1, "cull edit failed to invalidate extraction");
  vtkNew<vtkSHYXAdaptiveIsotropicRemesher> noProjection;
  SizingSettings(noProjection.GetPointer());
  noProjection->SetInputData(Sphere(48));
  noProjection->SetRemeshDoProject(false);
  noProjection->SetRemeshRecomputeCurvatureEachIteration(false);
  noProjection->Update();
  Require(noProjection->GetOutput()->GetNumberOfCells() > 0, "no-projection remesh failed");
  vtkNew<vtkSHYXRemeshWithEndpoint> movableCaps;
  SizingSettings(movableCaps.GetPointer());
  movableCaps->SetInputData(tube);
  movableCaps->SetCapRemeshProtectConstraints(false);
  movableCaps->SetRemeshDoProject(false);
  movableCaps->SetRemeshRecomputeCurvatureEachIteration(false);
  movableCaps->SetCapNumberOfIterations(2);
  movableCaps->Update();
  Require(movableCaps->GetOutput()->GetNumberOfCells() > 0 &&
    movableCaps->GetOutput()->GetCellData()->GetArray("EndpointIndex")->GetRange()[1] == 2,
    "movable cap fallback failed");
  std::cout << "PASS cache invalidation, cached/fresh sizing, mask, local region, ball/rings, serial/SMP\n";
}
#endif

void MoveCheckRegression()
{
#if CGAL_VERSION_NR == 1060111000
  using Kernel = CGAL::Exact_predicates_inexact_constructions_kernel;
  using Mesh = CGAL::Surface_mesh<Kernel::Point_3>;
  using Vertex = Mesh::Vertex_index;
  using Edge = Mesh::Edge_index;
  for (int shape : { 0, 1, 2 })
  for (bool rejectAll : { false, true })
  {
    Mesh input;
    std::vector<Vertex> grid;
    for (int j = 0; j < 8; ++j)
      for (int i = 0; i < 9; ++i)
      {
        double x = i, y = j, z = 0.1 * std::sin(i + 2.0 * j);
        if (shape == 1 && i > 4) z += (i - 4) * 10000.0;
        if (shape == 2 && i == 4) { x = 3; z = 0.1 * std::sin(3 + 2.0 * j); }
        grid.push_back(input.add_vertex(Kernel::Point_3(x, y, z)));
      }
    for (int j = 0; j < 7; ++j)
      for (int i = 0; i < 8; ++i)
      {
        auto a = grid[j * 9 + i], b = grid[j * 9 + i + 1];
        auto c = grid[(j + 1) * 9 + i + 1], d = grid[(j + 1) * 9 + i];
        input.add_face(a, b, c);
        input.add_face(a, c, d);
      }
    input.add_vertex(Kernel::Point_3(100, 100, 100));
    std::vector<Kernel::Point_3> referencePoints, referenceAttempts;
    std::vector<unsigned int> referenceVertices;
    for (bool reference : { true, false })
    {
#ifdef _WIN32
      _putenv_s("VESPA_REMESH_REFERENCE_MOVES", reference ? "1" : "0");
#else
      setenv("VESPA_REMESH_REFERENCE_MOVES", reference ? "1" : "0", 1);
#endif
      Mesh mesh = input;
      std::vector<Kernel::Point_3> attempts;
      std::vector<unsigned int> movedVertices;
      auto constrained = mesh.add_property_map<Edge, bool>("e:move-test-constraint", false).first;
      for (auto e : edges(mesh)) put(constrained, e, e.idx() % 17 == 0);
      auto allow = [&](Vertex v, const Kernel::Point_3& initial, const Kernel::Point_3& proposed) {
        attempts.push_back(proposed);
        movedVertices.push_back(v.idx());
        return !rejectAll && CGAL::squared_distance(initial, proposed) <= 0.0001;
      };
      const auto np = CGAL::parameters::number_of_iterations(3).edge_is_constrained_map(constrained)
        .allow_move_functor(allow);
      CGAL::Polygon_mesh_processing::vespa_parallel_tangential_relaxation(
        vertices(mesh), mesh, np, "Move regression");
      std::vector<Kernel::Point_3> points;
      for (auto v : vertices(mesh)) points.push_back(mesh.point(v));
      Require(!attempts.empty(), "move regression did not exercise allow-move callback");
      if (reference)
      {
        referencePoints = points;
        referenceAttempts = attempts;
        referenceVertices = movedVertices;
      }
      else
      {
        Require(points == referencePoints, "move stencil changed final positions");
        Require(attempts == referenceAttempts && movedVertices == referenceVertices,
          "move stencil changed retry/cancellation callback order or positions");
      }
    }
  }
#ifdef _WIN32
  _putenv_s("VESPA_REMESH_REFERENCE_MOVES", "");
#else
  unsetenv("VESPA_REMESH_REFERENCE_MOVES");
#endif
  std::cout << "PASS move stencils: folds, degenerate faces, isolated vertices, retry and cancellation\n";
#endif
}

void TimingRegression()
{
  MoveCheckRegression();
  // Check equivalent-priority ordering with the exact container types used by
  // stock CGAL and the scoped-pool adapter, including erasure and reinsertion.
  using StandardQueue = boost::bimap<boost::bimaps::set_of<int>,
    boost::bimaps::multiset_of<double>>;
  using PooledQueue = boost::bimap<boost::bimaps::set_of<int>,
    boost::bimaps::multiset_of<double>, std::pmr::polymorphic_allocator<std::byte>>;
  std::pmr::unsynchronized_pool_resource pool;
  StandardQueue standard;
  PooledQueue pooled{ PooledQueue::allocator_type(&pool) };
  for (int i = 0; i < 4096; ++i)
  {
    standard.insert(StandardQueue::value_type(i, (i % 7) * 0.125));
    pooled.insert(PooledQueue::value_type(i, (i % 7) * 0.125));
  }
  for (int i = 0; i < 4096; i += 3)
  {
    standard.left.erase(i);
    pooled.left.erase(i);
    standard.insert(StandardQueue::value_type(i, (i % 5) * 0.125));
    pooled.insert(PooledQueue::value_type(i, (i % 5) * 0.125));
  }
  while (!standard.empty())
  {
    Require(standard.right.begin()->first == pooled.right.begin()->first &&
      standard.right.begin()->second == pooled.right.begin()->second,
      "pooled collapse queue changed equivalent-priority ordering");
    standard.right.erase(standard.right.begin());
    pooled.right.erase(pooled.right.begin());
  }
  const auto root = std::filesystem::temp_directory_path() / ("vespa-remesh-operation-timing-" +
    std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
  auto equal = [](vtkPolyData* a, vtkPolyData* b) {
    Require(a->GetNumberOfPoints() == b->GetNumberOfPoints() &&
      a->GetNumberOfCells() == b->GetNumberOfCells(), "timing changed mesh counts");
    for (vtkIdType i = 0; i < a->GetNumberOfPoints(); ++i)
      for (int c = 0; c < 3; ++c)
        Require(a->GetPoint(i)[c] == b->GetPoint(i)[c], "timing changed a vertex");
    for (vtkIdType i = 0; i < a->GetNumberOfCells(); ++i)
    {
      auto* ca = a->GetCell(i);
      auto* cb = b->GetCell(i);
      Require(ca->GetNumberOfPoints() == cb->GetNumberOfPoints(), "timing changed a cell");
      for (vtkIdType j = 0; j < ca->GetNumberOfPoints(); ++j)
        Require(ca->GetPointId(j) == cb->GetPointId(j), "timing changed connectivity");
    }
    for (int association = 0; association < 2; ++association)
    {
      vtkFieldData* da = association ? static_cast<vtkFieldData*>(a->GetCellData()) : a->GetPointData();
      vtkFieldData* db = association ? static_cast<vtkFieldData*>(b->GetCellData()) : b->GetPointData();
      Require(da->GetNumberOfArrays() == db->GetNumberOfArrays(), "timing changed array count");
      for (int i = 0; i < da->GetNumberOfArrays(); ++i)
      {
        auto* aa = da->GetArray(i);
        auto* ab = db->GetArray(aa->GetName());
        Require(ab && aa->GetNumberOfTuples() == ab->GetNumberOfTuples() &&
          aa->GetNumberOfComponents() == ab->GetNumberOfComponents(), "timing changed array shape");
        for (vtkIdType j = 0; j < aa->GetNumberOfTuples(); ++j)
          for (int c = 0; c < aa->GetNumberOfComponents(); ++c)
          {
            const double av = aa->GetComponent(j, c), bv = ab->GetComponent(j, c);
            if (!(av == bv || (std::isnan(av) && std::isnan(bv))))
            {
              std::cerr << "Attribute difference association=" << association << " array=" << aa->GetName()
                        << " tuple=" << j << " component=" << c << " reference=" << av << " optimized=" << bv << '\n';
              Require(false, "timing changed attribute values");
            }
          }
      }
    }
  };
  for (int meshCase : { 0, 1, 2 })
  for (bool project : { false, true })
  {
    const bool endpoint = meshCase != 0;
    auto input = endpoint ? Tube(72, meshCase == 2) : Sphere(72);
    // Keep this topology oracle independent of vtkProbeFilter's on-surface
    // validity choice, which can differ even for identical input/output points.
    // The full-model saved-output comparison still checks all point arrays.
    input->GetPointData()->Initialize();
    vtkNew<vtkIntArray> sourceIds;
    sourceIds->SetName("SourceCellId");
    sourceIds->SetNumberOfTuples(input->GetNumberOfCells());
    for (vtkIdType cell = 0; cell < input->GetNumberOfCells(); ++cell)
      sourceIds->SetValue(cell, static_cast<int>(cell));
    input->GetCellData()->AddArray(sourceIds);
    vtkSmartPointer<vtkPolyData> reference;
    for (bool enabled : { false, true })
    {
#ifdef _WIN32
      _putenv_s("VESPA_REMESH_REFERENCE", enabled ? "0" : "1");
#else
      setenv("VESPA_REMESH_REFERENCE", enabled ? "0" : "1", 1);
#endif
      vespa::Log::Configure({ enabled, root });
      vtkSmartPointer<vtkPolyData> output = vtkSmartPointer<vtkPolyData>::New();
      if (endpoint)
      {
        vtkNew<vtkSHYXRemeshWithEndpoint> filter;
        SizingSettings(filter.GetPointer());
        filter->SetMinEdgeLength(0.04);
        filter->SetMaxEdgeLength(0.15);
        filter->SetRemeshProtectConstraints(false);
        filter->SetInputData(input);
        filter->SetNumberOfIterations(2);
        filter->SetRemeshDoProject(project);
        filter->Update();
        output->DeepCopy(filter->GetOutput());
      }
      else
      {
        vtkNew<vtkSHYXAdaptiveIsotropicRemesher> filter;
        SizingSettings(filter.GetPointer());
        filter->SetMinEdgeLength(0.04);
        filter->SetMaxEdgeLength(0.15);
        filter->SetInputData(input);
        filter->SetNumberOfIterations(2);
        filter->SetRemeshDoProject(project);
        filter->Update();
        output->DeepCopy(filter->GetOutput());
      }
      Require(output->GetNumberOfCells() > 0, "timing regression produced no mesh");
      Require(!vespa::LogContext::Current(vespa::LogChannel::Remesh), "logging context leaked");
      if (enabled) equal(reference, output);
      else reference = output;
    }
  }
#ifdef _WIN32
  _putenv_s("VESPA_REMESH_REFERENCE", "");
#else
  unsetenv("VESPA_REMESH_REFERENCE");
#endif
  const auto path = vespa::Log::FilePath(vespa::LogChannel::Remesh);
  std::ifstream file(path);
  const std::string log{ std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>() };
  for (const char* stage : {
#if CGAL_VERSION_NR == 1060111000
    " / split", " / collapse", " / flip", " / relaxation", " / projection",
    " / construction", " / initialization", " / cleanup", " / garbage collection",
#endif
    "Attribute transfer / cell locator build",
    "Attribute transfer / centroid and nearest cell lookup", "Attribute transfer / cell array copy" })
    Require(log.find(stage) != std::string::npos, "operation timing missing");
  vespa::Log::ResetConfiguration();
  std::cout << "PASS reference/optimized geometry: identical vertices, connectivity and attributes, both filters and projection modes\n";
}

}

int TestRemeshPerformance(int argc, char** argv)
{
  bool benchmark = false;
  bool capsOnly = false;
  std::string outputPrefix;
  std::string compareFirst, compareSecond;
  for (int i = 1; i < argc; ++i)
  {
    if (std::strcmp(argv[i], "--serial") == 0)
      vtkSMPTools::SetBackend("Sequential");
    else if (std::strcmp(argv[i], "--benchmark") == 0)
      benchmark = true;
    else if (std::strcmp(argv[i], "--caps-only") == 0)
      capsOnly = true;
    else if (std::strcmp(argv[i], "--dense") == 0)
      Dense = true;
    else if (std::strcmp(argv[i], "--cold-apply") == 0)
      ColdApply = true;
    else if (std::strcmp(argv[i], "--output") == 0 && i + 1 < argc)
      outputPrefix = argv[++i];
    else if (std::strcmp(argv[i], "--compare") == 0 && i + 2 < argc)
    {
      compareFirst = argv[++i];
      compareSecond = argv[++i];
    }
  }
  try
  {
    std::cout << "BACKEND " << vtkSMPTools::GetBackend() << "\n";
    if (capsOnly)
    {
      IndependentCapRegression();
      ProtectedCapRegression();
      return 0;
    }
    if (!compareFirst.empty())
    {
      CompareOutputs(compareFirst, compareSecond);
      return 0;
    }
    Run(benchmark, outputPrefix);
    if (!benchmark)
    {
      IndependentCapRegression();
      ProtectedCapRegression();
    }
#ifdef VESPA_REMESH_OPTIMIZED
    if (!benchmark)
    {
      CacheRegression();
      TimingRegression();
    }
#endif
    return 0;
  }
  catch (const std::exception& error)
  {
    std::cerr << error.what() << "\n";
    return 1;
  }
}

#ifdef VESPA_REMESH_STANDALONE
int main(int argc, char** argv)
{
  return TestRemeshPerformance(argc, argv);
}
#endif
