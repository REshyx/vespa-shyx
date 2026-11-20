#include "vtkSHYXConvexHullFilter.h"

#include <vtkCellArray.h>
#include <vtkNew.h>
#include <vtkPoints.h>
#include <vtkPolyData.h>

#include <cstdlib>
#include <iostream>

int TestSHYXConvexHullPointCloud(int, char*[])
{
  vtkNew<vtkPoints> points;
  points->SetDataTypeToDouble();
  points->InsertNextPoint(0.0, 0.0, 0.0);
  points->InsertNextPoint(0.2, 0.0, 0.0);
  points->InsertNextPoint(0.0, 0.2, 0.0);
  points->InsertNextPoint(0.0, 0.0, 0.2);
  vtkNew<vtkPolyData> cloud;
  cloud->SetPoints(points); // No vertex cells: this is a valid point-position input.

  vtkNew<vtkSHYXConvexHullFilter> hull;
  hull->SetInputData(cloud);
  hull->SetTolerance(0.0);
  hull->Update();
  if (hull->GetOutput()->GetNumberOfPoints() != 4 ||
    hull->GetOutput()->GetNumberOfPolys() != 4)
  {
    std::cerr << "Default cleaning must reconstruct the four-face tetrahedral hull of a pure cloud.\n";
    return EXIT_FAILURE;
  }

  // One input polygon references only three positions; the unused apex must still be used.
  vtkNew<vtkCellArray> originalFaces;
  const vtkIdType base[3] = { 0, 1, 2 };
  originalFaces->InsertNextCell(3, base);
  cloud->SetPolys(originalFaces);
  hull->Update();
  if (hull->GetOutput()->GetNumberOfPolys() != 4)
  {
    std::cerr << "Hull cleaning discarded a point not referenced by the input topology.\n";
    return EXIT_FAILURE;
  }

  hull->SetCleanInputToleranceIsAbsolute(1);
  hull->SetCleanInputTolerance(0.001);
  hull->Update();
  if (hull->GetOutput()->GetNumberOfPolys() != 4)
  {
    std::cerr << "A small explicit absolute tolerance must preserve the tetrahedron.\n";
    return EXIT_FAILURE;
  }
  hull->SetCleanInputTolerance(1.0);
  hull->Update();
  if (hull->GetOutput()->GetNumberOfCells() != 0)
  {
    std::cerr << "A large absolute tolerance should merge this cloud below four points.\n";
    return EXIT_FAILURE;
  }
  hull->SetCleanInputToleranceIsAbsolute(0);
  hull->SetCleanInputTolerance(0.001);
  hull->Update();
  if (hull->GetOutput()->GetNumberOfPolys() != 4)
  {
    std::cerr << "Switching back to relative tolerance must restore the hull.\n";
    return EXIT_FAILURE;
  }
  return EXIT_SUCCESS;
}
