#include "ExodusTestSupport.h"

#include <vtkCell.h>
#include <vtkCompositeDataSet.h>
#include <vtkDataArraySelection.h>
#include <vtkDummyController.h>
#include <vtkIOSSReader.h>
#include <vtkIOSSWriter.h>
#include <vtkIntArray.h>
#include <vtkMultiProcessController.h>

#include <algorithm>
#include <filesystem>
#include <iostream>
#include <map>
#include <set>
#include <sstream>

namespace
{
using Coordinate   = std::array<long long, 3>;
using PointMap     = std::map<vtkIdType, Coordinate>;
using Geometry     = std::multiset<std::vector<Coordinate>>;
using SideGeometry = std::map<std::string, Geometry>;

Coordinate Key(vtkDataSet* data, vtkIdType point)
{
  double x[3];
  data->GetPoint(point, x);
  // Existing patch extraction stores some coordinates in float; compare geometry
  // at 1e-5 input units, far below any separation between distinct fixture faces.
  return { std::llround(x[0] * 1e5), std::llround(x[1] * 1e5), std::llround(x[2] * 1e5) };
}

std::vector<Coordinate> CellKey(vtkDataSet* data, vtkIdType cellId)
{
  vtkNew<vtkIdList> ids;
  data->GetCellPoints(cellId, ids);
  std::vector<Coordinate> key;
  for (vtkIdType i = 0; i < ids->GetNumberOfIds(); ++i)
    key.push_back(Key(data, ids->GetId(i)));
  std::sort(key.begin(), key.end());
  return key;
}

SideGeometry GetSideGeometry(vtkPartitionedDataSetCollection* pdc)
{
  SideGeometry result;
  for (auto index : Indices(pdc, "side_sets"))
  {
    const std::string name  = pdc->GetMetaData(index)->Get(vtkCompositeDataSet::NAME());
    auto*             block = pdc->GetPartitionedDataSet(index);
    for (unsigned int p = 0; p < block->GetNumberOfPartitions(); ++p)
    {
      auto* data = vtkDataSet::SafeDownCast(block->GetPartition(p));
      if (!data)
        continue;
      for (vtkIdType c = 0; c < data->GetNumberOfCells(); ++c)
        result[name].insert(CellKey(data, c));
    }
  }
  return result;
}

Geometry GetVolumeGeometry(vtkPartitionedDataSetCollection* pdc,
  std::map<vtkIdType, std::vector<Coordinate>>*             byGlobalId = nullptr)
{
  Geometry result;
  for (auto index : Indices(pdc, "element_blocks"))
  {
    auto* block = pdc->GetPartitionedDataSet(index);
    for (unsigned int p = 0; p < block->GetNumberOfPartitions(); ++p)
    {
      auto* data = vtkDataSet::SafeDownCast(block->GetPartition(p));
      if (!data)
        continue;
      auto* gids = data->GetCellData()->GetGlobalIds();
      Require(gids != nullptr, "Missing volume cell GlobalIds");
      for (vtkIdType c = 0; c < data->GetNumberOfCells(); ++c)
      {
        const auto key = CellKey(data, c);
        result.insert(key);
        if (byGlobalId)
          Require(byGlobalId->emplace(static_cast<vtkIdType>(gids->GetComponent(c, 0)), key).second,
            "Duplicate volume cell GlobalId");
      }
    }
  }
  return result;
}

PointMap GetVolumePoints(vtkPartitionedDataSetCollection* pdc)
{
  PointMap result;
  for (auto index : Indices(pdc, "element_blocks"))
  {
    auto* block = pdc->GetPartitionedDataSet(index);
    for (unsigned int p = 0; p < block->GetNumberOfPartitions(); ++p)
    {
      auto* data = vtkDataSet::SafeDownCast(block->GetPartition(p));
      if (!data)
        continue;
      auto* gids = data->GetPointData()->GetGlobalIds();
      Require(gids != nullptr, "Missing volume point GlobalIds");
      for (vtkIdType i = 0; i < data->GetNumberOfPoints(); ++i)
      {
        const auto gid = static_cast<vtkIdType>(gids->GetComponent(i, 0));
        Require(gid > 0, "Non-positive point GlobalId");
        const auto found = result.find(gid);
        Require(
          found == result.end() || found->second == Key(data, i), "GlobalId changes coordinates");
        result[gid] = Key(data, i);
      }
    }
  }
  return result;
}

void CheckSetGlobalIds(vtkPartitionedDataSetCollection* pdc, const PointMap& points)
{
  for (const std::string group : { "side_sets", "node_sets" })
    for (auto index : Indices(pdc, group))
    {
      auto* block = pdc->GetPartitionedDataSet(index);
      for (unsigned int p = 0; p < block->GetNumberOfPartitions(); ++p)
      {
        auto* data = vtkDataSet::SafeDownCast(block->GetPartition(p));
        if (!data || data->GetNumberOfPoints() == 0)
          continue;
        auto* gids = data->GetPointData()->GetGlobalIds();
        Require(gids != nullptr, "Missing " + group + " point GlobalIds");
        for (vtkIdType i = 0; i < data->GetNumberOfPoints(); ++i)
        {
          auto found = points.find(static_cast<vtkIdType>(gids->GetComponent(i, 0)));
          Require(found != points.end() && found->second == Key(data, i),
            "Set GlobalId does not resolve to its true volume coordinate");
        }
      }
    }
}

vtkSmartPointer<vtkPartitionedDataSetCollection> RoundTrip(
  vtkPartitionedDataSetCollection* input, const std::filesystem::path& path)
{
  vtkNew<vtkIOSSWriter> writer;
  ErrorObserver         errors;
  errors.Observe(writer);
  writer->SetFileName(path.string().c_str());
  writer->SetInputData(input);
  writer->SetAssemblyName("Assembly");
  writer->AddElementBlockSelector("/IOSS/element_blocks");
  writer->AddSideSetSelector("/IOSS/side_sets");
  writer->AddNodeSetSelector("/IOSS/node_sets");
  Require(writer->Write() != 0 && errors.Errors == 0, "Exodus write failed: " + errors.LastError);
  Require(std::filesystem::exists(path), "No Exodus file created");

  vtkNew<vtkIOSSReader> reader;
  errors.Observe(reader);
  reader->SetFileName(path.string().c_str());
  reader->UpdateInformation();
  reader->GetElementBlockSelection()->EnableAllArrays();
  reader->GetSideSetSelection()->EnableAllArrays();
  reader->GetNodeSetSelection()->EnableAllArrays();
  reader->GetElementBlockFieldSelection()->EnableAllArrays();
  reader->GetSideSetFieldSelection()->EnableAllArrays();
  reader->GetNodeSetFieldSelection()->EnableAllArrays();
  reader->Update();
  Require(errors.Errors == 0, "Exodus read failed: " + errors.LastError);
  auto result = vtkSmartPointer<vtkPartitionedDataSetCollection>::New();
  result->ShallowCopy(reader->GetOutputDataObject(0));
  return result;
}

void CheckCase(const std::string& name, vtkUnstructuredGrid* grid,
  const std::filesystem::path& output, const char* customNames = nullptr, bool strict = true)
{
  auto  collection = Convert(grid, strict, customNames);
  Require(collection->GetFieldData()->GetArray("SHYXExodusCompatible")->GetComponent(0, 0) == 1,
    "Supported cells must remain Exodus-compatible even when the requirement is disabled");
  auto* volume =
    vtkUnstructuredGrid::SafeDownCast(collection->GetPartitionedDataSet(0)->GetPartition(0));
  Require(volume && volume->GetNumberOfCells() == grid->GetNumberOfCells(), "Volume cells lost");
  Require(volume->GetPointData()->GetArray("OriginalPointValue") != nullptr, "Point data dropped");
  Require(volume->GetCellData()->GetArray("OriginalCellValue") != nullptr, "Cell data dropped");
  for (vtkIdType c = 0; c < grid->GetNumberOfCells(); ++c)
  {
    Require(CellKey(volume, c) == CellKey(grid, c), "Normalized cell geometry changed");
    const int expectedType =
      grid->GetCellType(c) == VTK_VOXEL ? VTK_HEXAHEDRON : grid->GetCellType(c);
    Require(volume->GetCellType(c) == expectedType, "Unexpected volume topology");
    Require(volume->GetCellData()->GetArray("OriginalCellValue")->GetComponent(c, 0) == c + 0.75,
      "Cell value changed during voxel normalization");
  }
  for (vtkIdType p = 0; p < volume->GetNumberOfPoints(); ++p)
    Require(volume->GetPointData()->GetArray("OriginalPointValue")->GetComponent(p, 0) == p + 0.25,
      "Point value changed during voxel normalization");

  const std::string volumeName   = collection->GetMetaData(0u)->Get(vtkCompositeDataSet::NAME());
  auto*             assembly     = collection->GetDataAssembly();
  const auto        elementGroup = assembly->SelectNodes({ "/IOSS/element_blocks" });
  Require(elementGroup.size() == 1, "Missing element group");
  const int   leaf  = assembly->GetChild(elementGroup[0], 0);
  const char* label = nullptr;
  Require(assembly->GetAttribute(leaf, "label", label) && volumeName == label,
    "Assembly volume label and metadata differ");
  Require(
    volumeName == assembly->GetNodeName(leaf), "Assembly volume selector differs from metadata");

  const auto before    = GetSideGeometry(collection);
  size_t     faceCount = 0;
  Geometry   allBoundaryFaces;
  for (const auto& entry : before)
  {
    faceCount += entry.second.size();
    allBoundaryFaces.insert(entry.second.begin(), entry.second.end());
  }
  Require(faceCount > 0, "No side faces created");
  if (name == "connected_hex_voxel")
    Require(faceCount == 10, "Shared internal quad was exported as an exterior side");
  if (grid->GetNumberOfCells() == 1)
  {
    auto* cell = grid->GetCell(0);
    Require(faceCount == static_cast<size_t>(cell->GetNumberOfFaces()),
      "Not every source face is covered");
    for (int f = 0; f < cell->GetNumberOfFaces(); ++f)
    {
      auto*                   face = cell->GetFace(f);
      std::vector<Coordinate> geometry;
      for (vtkIdType i = 0; i < face->GetNumberOfPoints(); ++i)
        geometry.push_back(Key(grid, face->GetPointId(i)));
      std::sort(geometry.begin(), geometry.end());
      Require(allBoundaryFaces.count(geometry) == 1, "Original face missing or duplicated");
    }
  }
  const auto points = GetVolumePoints(collection);
  CheckSetGlobalIds(collection, points);
  std::map<vtkIdType, std::vector<Coordinate>> cellIdsBefore;
  const auto volumeBefore = GetVolumeGeometry(collection, &cellIdsBefore);
  auto       restored     = RoundTrip(collection, output / (name + ".exo"));
  Require(GetSideGeometry(restored) == before,
    "Side-set geometry changed after Exodus write/read: " + name);
  Require(GetVolumePoints(restored) == points, "Volume point GlobalIds changed after write/read");
  std::map<vtkIdType, std::vector<Coordinate>> cellIdsAfter;
  Require(GetVolumeGeometry(restored, &cellIdsAfter) == volumeBefore,
    "Volume geometry changed after write/read");
  Require(cellIdsBefore == cellIdsAfter, "Cell GlobalIds no longer identify original geometry");
  CheckSetGlobalIds(restored, points);
  std::cout << "PASS " << name << ": " << volume->GetNumberOfCells() << " volume cells, "
            << faceCount << " side faces; real Exodus geometry and GlobalIds preserved\n";
}

void CheckUnsupported(int type)
{
  auto                                          grid = Fixture({ type });
  vtkNew<vtkSHYXDataSetToPartitionedCollection> strict;
  ErrorObserver observer;
  observer.Observe(strict);
  strict->SetInputDataObject(Fixture({ VTK_TETRA }));
  strict->Update();
  Require(observer.Errors == 0, "Initial supported input failed");
  strict->SetInputDataObject(grid);
  strict->Update();
  Require(observer.Errors > 0, "Unsupported cell type did not produce an explicit error");
  auto* failed = vtkPartitionedDataSetCollection::SafeDownCast(strict->GetOutputDataObject(0));
  Require(failed && failed->GetNumberOfPartitionedDataSets() == 0, "Failure retained stale output");
  auto  permissive = Convert(grid, false);
  auto* volume =
    vtkUnstructuredGrid::SafeDownCast(permissive->GetPartitionedDataSet(0)->GetPartition(0));
  Require(volume->GetCellType(0) == type, "Non-Exodus topology was not retained");
  Require(permissive->GetFieldData()->GetArray("SHYXExodusCompatible")->GetComponent(0, 0) == 0,
    "Non-Exodus collection missing incompatibility marker");
  for (auto index : Indices(permissive, "side_sets"))
    Require(!vtkDataSet::SafeDownCast(permissive->GetPartitionedDataSet(index)->GetPartition(0))
              ->GetCellData()
              ->GetArray("element_side"),
      "Fabricated element_side on unsupported topology");
  std::cout << "PASS unsupported type " << type
            << ": strict rejects, OpenFOAM mode retains without fake sides\n";
}

vtkSmartPointer<vtkUnstructuredGrid> ConnectedHexVoxel()
{
  auto              grid = vtkSmartPointer<vtkUnstructuredGrid>::New();
  vtkNew<vtkPoints> points;
  points->SetDataTypeToDouble();
  const double p[12][3] = { { 0, 0, 0 }, { 1, 0, 0 }, { 1, 1, 0 }, { 0, 1, 0 }, { 0, 0, 1 },
    { 1, 0, 1 }, { 1, 1, 1 }, { 0, 1, 1 }, { 2, 0, 0 }, { 2, 1, 0 }, { 2, 0, 1 }, { 2, 1, 1 } };
  for (const auto& x : p)
    points->InsertNextPoint(x);
  grid->SetPoints(points);
  const vtkIdType hex[8]   = { 0, 1, 2, 3, 4, 5, 6, 7 };
  const vtkIdType voxel[8] = { 1, 8, 2, 9, 5, 10, 6, 11 };
  grid->InsertNextCell(VTK_HEXAHEDRON, 8, hex);
  grid->InsertNextCell(VTK_VOXEL, 8, voxel);
  vtkNew<vtkDoubleArray> values;
  values->SetName("OriginalPointValue");
  for (vtkIdType i = 0; i < 12; ++i)
    values->InsertNextValue(i + 0.25);
  grid->GetPointData()->AddArray(values);
  vtkNew<vtkDoubleArray> cells;
  cells->SetName("OriginalCellValue");
  cells->InsertNextValue(0.75);
  cells->InsertNextValue(1.75);
  grid->GetCellData()->AddArray(cells);
  return grid;
}
}

int main(int argc, char** argv)
{
  try
  {
    Require(argc >= 2, "Expected artifact output directory");
    const std::filesystem::path output(argv[1]);
    std::filesystem::create_directories(output);
    vtkNew<vtkDummyController> controller;
    vtkMultiProcessController::SetGlobalController(controller);
    for (const auto& entry :
      std::vector<std::pair<std::string, int>>{ { "tet", VTK_TETRA }, { "hex", VTK_HEXAHEDRON },
        { "voxel", VTK_VOXEL }, { "wedge", VTK_WEDGE }, { "pyramid", VTK_PYRAMID } })
      CheckCase(entry.first, Fixture({ entry.second }), output);
    CheckCase(
      "mixed", Fixture({ VTK_TETRA, VTK_HEXAHEDRON, VTK_WEDGE, VTK_PYRAMID, VTK_VOXEL }), output);
    CheckCase("connected_hex_voxel", ConnectedHexVoxel(), output);
    CheckCase("custom_name", Fixture({ VTK_HEXAHEDRON }), output, "fluid_region");
    CheckCase("permissive_supported", Fixture({ VTK_HEXAHEDRON }), output, nullptr, false);
    auto                stale = Fixture({ VTK_HEXAHEDRON });
    vtkNew<vtkIntArray> oldSide;
    oldSide->SetName("element_side");
    oldSide->SetNumberOfComponents(2);
    oldSide->InsertNextTuple2(999, 999);
    stale->GetCellData()->AddArray(oldSide);
    CheckCase("stale_side_array", stale, output);
    for (int type : { VTK_POLYHEDRON, VTK_PENTAGONAL_PRISM, VTK_HEXAGONAL_PRISM, VTK_QUADRATIC_TETRA })
      CheckUnsupported(type);
    // Exercise voxel normalization while a polyhedron's explicit face stream is retained.
    auto  mixed = Convert(Fixture({ VTK_VOXEL, VTK_POLYHEDRON }), false);
    auto* mixedVolume =
      vtkUnstructuredGrid::SafeDownCast(mixed->GetPartitionedDataSet(0)->GetPartition(0));
    Require(mixedVolume->GetCellType(0) == VTK_HEXAHEDRON &&
        mixedVolume->GetCellType(1) == VTK_POLYHEDRON &&
        mixedVolume->GetCell(1)->GetNumberOfFaces() == 6,
      "Normalization lost mixed polyhedron faces");
    vtkMultiProcessController::SetGlobalController(nullptr);
    return EXIT_SUCCESS;
  }
  catch (const std::exception& e)
  {
    std::cerr << "FAIL: " << e.what() << '\n';
    return EXIT_FAILURE;
  }
}
