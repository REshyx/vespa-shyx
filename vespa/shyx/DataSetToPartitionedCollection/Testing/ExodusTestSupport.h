#pragma once

#include "vtkSHYXDataSetToPartitionedCollection.h"
#include <vtkCallbackCommand.h>
#include <vtkCellData.h>
#include <vtkCellType.h>
#include <vtkCommand.h>
#include <vtkDataAssembly.h>
#include <vtkDataSet.h>
#include <vtkDoubleArray.h>
#include <vtkFieldData.h>
#include <vtkIdTypeArray.h>
#include <vtkInformation.h>
#include <vtkNew.h>
#include <vtkPartitionedDataSet.h>
#include <vtkPartitionedDataSetCollection.h>
#include <vtkPointData.h>
#include <vtkPoints.h>
#include <vtkSmartPointer.h>
#include <vtkUnstructuredGrid.h>

#include <array>
#include <cmath>
#include <stdexcept>
#include <string>
#include <vector>

inline void Require(bool condition, const std::string& message)
{
  if (!condition)
  {
    throw std::runtime_error(message);
  }
}

struct ErrorObserver
{
  int                        Errors   = 0;
  int                        Warnings = 0;
  std::string                LastError;
  vtkNew<vtkCallbackCommand> Callback;
  ErrorObserver()
  {
    this->Callback->SetClientData(this);
    this->Callback->SetCallback(
      [](vtkObject*, unsigned long event, void* state, void* message)
      {
        auto* self = static_cast<ErrorObserver*>(state);
        if (event == vtkCommand::ErrorEvent)
        {
          ++self->Errors;
          self->LastError = message ? static_cast<char*>(message) : "";
        }
        else
        {
          ++self->Warnings;
        }
      });
  }
  void Observe(vtkObject* object)
  {
    object->AddObserver(vtkCommand::ErrorEvent, this->Callback);
    object->AddObserver(vtkCommand::WarningEvent, this->Callback);
  }
};

inline void AppendCell(vtkUnstructuredGrid* grid, int type, double offset = 0.0)
{
  std::vector<std::array<double, 3>> p;
  if (type == VTK_QUADRATIC_TETRA)
    p = { { 0, 0, 0 }, { 1.3, 0, 0 }, { 0.2, 1.1, 0 }, { 0.2, 0.3, 1.2 },
      { 0.65, 0, 0 }, { 0.75, 0.55, 0 }, { 0.1, 0.55, 0 }, { 0.1, 0.15, 0.6 },
      { 0.75, 0.15, 0.6 }, { 0.2, 0.7, 0.6 } };
  else if (type == VTK_TETRA)
    p = { { 0, 0, 0 }, { 1.3, 0, 0 }, { 0.2, 1.1, 0 }, { 0.2, 0.3, 1.2 } };
  else if (type == VTK_WEDGE)
    p = { { 0, 0, 0 }, { 1.3, 0, 0 }, { 0.2, 1.1, 0 }, { 0, 0, 1.2 }, { 1.3, 0, 1.2 },
      { 0.2, 1.1, 1.2 } };
  else if (type == VTK_PYRAMID)
    p = { { 0, 0, 0 }, { 1.3, 0, 0 }, { 1.3, 1.1, 0 }, { 0, 1.1, 0 }, { 0.4, 0.6, 1.2 } };
  else if (type == VTK_VOXEL)
    p = { { 0, 0, 0 }, { 1.3, 0, 0 }, { 0, 1.1, 0 }, { 1.3, 1.1, 0 }, { 0, 0, 1.2 },
      { 1.3, 0, 1.2 }, { 0, 1.1, 1.2 }, { 1.3, 1.1, 1.2 } };
  else if (type == VTK_HEXAHEDRON || type == VTK_POLYHEDRON)
    p = { { 0, 0, 0 }, { 1.3, 0, 0 }, { 1.3, 1.1, 0 }, { 0, 1.1, 0 }, { 0, 0, 1.2 },
      { 1.3, 0, 1.2 }, { 1.3, 1.1, 1.2 }, { 0, 1.1, 1.2 } };
  else
  {
    const int n = type == VTK_PENTAGONAL_PRISM ? 5 : 6;
    for (int z = 0; z < 2; ++z)
      for (int i = 0; i < n; ++i)
      {
        const double angle = 2.0 * 3.14159265358979323846 * i / n;
        p.push_back({ std::cos(angle), std::sin(angle), 1.2 * z });
      }
  }
  std::vector<vtkIdType> ids;
  for (const auto& x : p)
    ids.push_back(grid->GetPoints()->InsertNextPoint(x[0] + offset, x[1], x[2]));
  if (type == VTK_POLYHEDRON)
  {
    const vtkIdType f[] = { 4, ids[0], ids[3], ids[2], ids[1], 4, ids[4], ids[5], ids[6], ids[7], 4,
      ids[0], ids[1], ids[5], ids[4], 4, ids[1], ids[2], ids[6], ids[5], 4, ids[2], ids[3], ids[7],
      ids[6], 4, ids[3], ids[0], ids[4], ids[7] };
    grid->InsertNextCell(type, 8, ids.data(), 6, f);
  }
  else
    grid->InsertNextCell(type, static_cast<vtkIdType>(ids.size()), ids.data());
}

inline vtkSmartPointer<vtkUnstructuredGrid> Fixture(const std::vector<int>& types)
{
  auto              grid = vtkSmartPointer<vtkUnstructuredGrid>::New();
  vtkNew<vtkPoints> points;
  points->SetDataTypeToDouble();
  grid->SetPoints(points);
  for (size_t i = 0; i < types.size(); ++i)
    AppendCell(grid, types[i], 4.0 * i);
  vtkNew<vtkDoubleArray> pointValues;
  pointValues->SetName("OriginalPointValue");
  for (vtkIdType i = 0; i < grid->GetNumberOfPoints(); ++i)
    pointValues->InsertNextValue(i + 0.25);
  grid->GetPointData()->AddArray(pointValues);
  vtkNew<vtkDoubleArray> cellValues;
  cellValues->SetName("OriginalCellValue");
  for (vtkIdType i = 0; i < grid->GetNumberOfCells(); ++i)
    cellValues->InsertNextValue(i + 0.75);
  grid->GetCellData()->AddArray(cellValues);
  return grid;
}

inline vtkSmartPointer<vtkPartitionedDataSetCollection> Convert(
  vtkUnstructuredGrid* grid, bool strict = true, const char* names = nullptr)
{
  vtkNew<vtkSHYXDataSetToPartitionedCollection> filter;
  filter->SetInputDataObject(grid);
  filter->SetRequireExodusCompatibility(strict);
  filter->SetPartitionPointArrayName("");
  filter->SetFeatureAngle(0.0);
  filter->SetSortByArea(false);
  if (names)
    filter->SetBlockNames(names);
  ErrorObserver observer;
  observer.Observe(filter);
  filter->Update();
  Require(observer.Errors == 0, "Conversion failed: " + observer.LastError);
  auto result = vtkSmartPointer<vtkPartitionedDataSetCollection>::New();
  result->ShallowCopy(filter->GetOutputDataObject(0));
  return result;
}

inline std::vector<unsigned int> Indices(
  vtkPartitionedDataSetCollection* collection, const std::string& group)
{
  auto* assembly = collection->GetDataAssembly();
  Require(assembly != nullptr, "Missing collection assembly");
  const std::string path = std::string("/") + assembly->GetRootNodeName() + "/" + group;
  return assembly->GetDataSetIndices(assembly->SelectNodes({ path }));
}
