#include "vtkSHYXCameraLandmarks.h"

#include "vtkAppendPolyData.h"
#include "vtkCellData.h"
#include "vtkDataArray.h"
#include "vtkDataSetAttributes.h"
#include "vtkFieldData.h"
#include "vtkIntArray.h"
#include "vtkNew.h"
#include "vtkObjectFactory.h"
#include "vtkPointData.h"
#include "vtkPolyData.h"
#include "vtkSphereSource.h"
#include "vtkStringArray.h"

#include <algorithm>
#include <cmath>
#include <sstream>
#include <string>
#include <vector>

VTK_ABI_NAMESPACE_BEGIN
vtkStandardNewMacro(vtkSHYXCameraLandmarks);

vtkSHYXCameraLandmarks::~vtkSHYXCameraLandmarks()
{
  this->SetCameraVisibilities(nullptr);
}

void vtkSHYXCameraLandmarks::PrintSelf(ostream& os, vtkIndent indent)
{
  this->Superclass::PrintSelf(os, indent);
  os << indent << "CameraVisibilities: "
     << (this->CameraVisibilities ? this->CameraVisibilities : "(all visible)") << "\n";
  os << indent << "MarkerRadius: " << this->MarkerRadius << "\n";
}

int vtkSHYXCameraLandmarks::RequestData(
  vtkInformation* info, vtkInformationVector** inputs, vtkInformationVector* outputs)
{
  if (!this->Superclass::RequestData(info, inputs, outputs))
  {
    return 0;
  }
  auto* output = vtkPolyData::GetData(outputs);
  vtkNew<vtkPolyData> presets;
  presets->ShallowCopy(output);
  auto* positions = presets->GetFieldData()->GetArray("CameraPositions");
  auto* focals = presets->GetFieldData()->GetArray("CameraFocalPoints");
  auto* names = vtkStringArray::SafeDownCast(presets->GetPointData()->GetAbstractArray("CameraName"));

  std::vector<bool> visible;
  std::istringstream stream(this->CameraVisibilities ? this->CameraVisibilities : "");
  std::string line;
  while (std::getline(stream, line))
  {
    // Missing/empty/invalid values keep the marker visible.
    std::istringstream value(line);
    int flag = 1;
    if (!(value >> flag))
    {
      flag = 1;
    }
    visible.push_back(flag != 0);
  }

  vtkNew<vtkAppendPolyData> append;
  vtkNew<vtkIntArray> visibility;
  visibility->SetName("CameraVisibilities");
  const vtkIdType count = focals ? focals->GetNumberOfTuples() : 0;
  int spheres = 0;
  for (vtkIdType row = 0; row < count; ++row)
  {
    const bool shown = static_cast<size_t>(row) >= visible.size() || visible[row];
    visibility->InsertNextValue(shown ? 1 : 0);
    if (!shown)
    {
      continue;
    }
    double focal[3], position[3];
    focals->GetTuple(row, focal);
    positions->GetTuple(row, position);
    double distance = 0.0;
    bool finite = true;
    for (int axis = 0; axis < 3; ++axis)
    {
      finite = finite && std::isfinite(focal[axis]) && std::isfinite(position[axis]);
      distance = std::hypot(distance, position[axis] - focal[axis]);
    }
    if (!finite || !std::isfinite(distance))
    {
      continue;
    }
    const double radius = this->MarkerRadius > 0.0 ? this->MarkerRadius
      : (distance > 0.0 ? distance * 0.01 : 0.01);
    vtkNew<vtkSphereSource> sphere;
    sphere->SetOutputPointsPrecision(vtkAlgorithm::DOUBLE_PRECISION);
    sphere->SetCenter(focal);
    sphere->SetRadius(radius);
    sphere->SetThetaResolution(24);
    sphere->SetPhiResolution(16);
    sphere->Update();
    vtkPolyData* mesh = sphere->GetOutput();
    // Keep original row indices even when intermediate markers are hidden.
    vtkDataSetAttributes* attributes[] = { mesh->GetPointData(), mesh->GetCellData() };
    const vtkIdType sizes[] = { mesh->GetNumberOfPoints(), mesh->GetNumberOfCells() };
    for (int association = 0; association < 2; ++association)
    {
      vtkNew<vtkIntArray> ids;
      vtkNew<vtkStringArray> labels;
      ids->SetName("CameraIndex");
      labels->SetName("CameraName");
      for (vtkIdType i = 0; i < sizes[association]; ++i)
      {
        ids->InsertNextValue(static_cast<int>(row));
        labels->InsertNextValue(names->GetValue(row));
      }
      attributes[association]->AddArray(ids);
      attributes[association]->AddArray(labels);
    }
    append->AddInputData(mesh);
    ++spheres;
  }
  output->Initialize();
  if (spheres > 0)
  {
    append->Update();
    output->ShallowCopy(append->GetOutput());
  }
  // Preserve complete preset metadata, including hidden rows and the empty-output case.
  output->GetFieldData()->ShallowCopy(presets->GetFieldData());
  output->GetFieldData()->AddArray(names);
  output->GetFieldData()->AddArray(visibility);
  return 1;
}
VTK_ABI_NAMESPACE_END
