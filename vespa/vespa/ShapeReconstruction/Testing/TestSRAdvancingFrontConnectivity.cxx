#include "vtkCGALAdvancingFrontSurfaceReconstruction.h"

#include <vtkCellArray.h>
#include <vtkCellData.h>
#include <vtkDoubleArray.h>
#include <vtkNew.h>
#include <vtkPointData.h>
#include <vtkPoints.h>
#include <vtkPolyData.h>

#include <cmath>
#include <cstdlib>
#include <iostream>

int TestSRAdvancingFrontConnectivity(int, char*[])
{
  vtkNew<vtkPoints> points;
  points->SetDataTypeToDouble();
  points->InsertNextPoint(0.0, 0.0, 0.0);
  points->InsertNextPoint(1.0, 0.0, 0.0);
  points->InsertNextPoint(0.0, 1.0, 0.0);
  points->InsertNextPoint(0.0, 0.0, 1.0);
  vtkNew<vtkPolyData> input;
  input->SetPoints(points);
  vtkNew<vtkDoubleArray> labels;
  labels->SetName("point_label");
  for (vtkIdType id = 0; id < 4; ++id)
    labels->InsertNextValue(10.0 + id);
  input->GetPointData()->AddArray(labels);

  vtkNew<vtkCGALAdvancingFrontSurfaceReconstruction> reconstruct;
  reconstruct->SetInputData(input);
  reconstruct->Update();
  if (reconstruct->GetOutput()->GetNumberOfPoints() != 4 ||
    reconstruct->GetOutput()->GetNumberOfPolys() != 4)
  {
    std::cerr << "Four noncoplanar points should reconstruct exactly four triangles.\n";
    return EXIT_FAILURE;
  }

  // Existing topology is only incidental input metadata for a point-set reconstruction.
  // It must not become an extra face in the reconstructed surface.
  vtkNew<vtkCellArray> oldFaces;
  const vtkIdType oldFace[3] = { 0, 1, 2 };
  oldFaces->InsertNextCell(3, oldFace);
  input->SetPolys(oldFaces);
  vtkNew<vtkDoubleArray> oldCellLabel;
  oldCellLabel->SetName("old_cell_label");
  oldCellLabel->InsertNextValue(99.0);
  input->GetCellData()->AddArray(oldCellLabel);
  reconstruct->Update();
  vtkPolyData* output = reconstruct->GetOutput();
  if (output->GetNumberOfPoints() != 4 || output->GetNumberOfPolys() != 4)
  {
    std::cerr << "Existing input faces leaked into the reconstruction: expected 4, got "
              << output->GetNumberOfPolys() << ".\n";
    return EXIT_FAILURE;
  }
  double bounds[6];
  output->GetBounds(bounds);
  for (double value : bounds)
    if (!std::isfinite(value))
      return EXIT_FAILURE;
  auto* copied = output->GetPointData()->GetArray("point_label");
  if (!copied || copied->GetNumberOfTuples() != 4 || copied->GetTuple1(3) != 13.0)
    return EXIT_FAILURE;
  if (output->GetCellData()->GetArray("old_cell_label"))
  {
    std::cerr << "Old cell attributes cannot be copied onto unrelated reconstructed facets.\n";
    return EXIT_FAILURE;
  }
  reconstruct->SetUpdateAttributes(false);
  reconstruct->Update();
  if (reconstruct->GetOutput()->GetPointData()->GetNumberOfArrays() != 0)
    return EXIT_FAILURE;
  return EXIT_SUCCESS;
}
