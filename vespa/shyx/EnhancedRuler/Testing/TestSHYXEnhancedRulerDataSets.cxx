#include "vtkSHYXEnhancedRuler.h"

#include <vtkCellType.h>
#include <vtkDoubleArray.h>
#include <vtkImageData.h>
#include <vtkNew.h>
#include <vtkPoints.h>
#include <vtkPolyData.h>
#include <vtkRectilinearGrid.h>
#include <vtkUnstructuredGrid.h>

#include <cmath>
#include <cstdlib>
#include <iostream>

namespace
{
bool CheckPath(vtkDataSet* input, vtkIdType a, vtkIdType b, double expected)
{
  vtkNew<vtkSHYXEnhancedRuler> ruler;
  ruler->SetInputDataObject(input);
  ruler->SetPoint1VertexId(a);
  ruler->SetPoint2VertexId(b);
  ruler->Update();
  auto* path = vtkPolyData::SafeDownCast(ruler->GetOutputDataObject(0));
  if (!path || path->GetNumberOfLines() != 1 ||
    std::abs(ruler->GetGeodesicDistance() - expected) > 1e-10 ||
    ruler->GetPoint1VertexId() != a || ruler->GetPoint2VertexId() != b)
  {
    std::cerr << input->GetClassName() << ": expected a path of length " << expected
              << ", got " << ruler->GetGeodesicDistance() << '\n';
    return false;
  }
  double pa[3], pb[3], first[3], last[3];
  input->GetPoint(a, pa);
  input->GetPoint(b, pb);
  path->GetPoint(0, first);
  path->GetPoint(path->GetNumberOfPoints() - 1, last);
  const auto same = [](const double x[3], const double y[3]) {
    return std::abs(x[0] - y[0]) + std::abs(x[1] - y[1]) + std::abs(x[2] - y[2]) < 1e-10;
  };
  return (same(first, pa) && same(last, pb)) || (same(first, pb) && same(last, pa));
}
}

int TestSHYXEnhancedRulerDataSets(int, char*[])
{
  vtkNew<vtkPoints> points;
  points->SetDataTypeToDouble();
  points->InsertNextPoint(100.0, 100.0, 100.0); // Not referenced: GeometryFilter removes it.
  points->InsertNextPoint(0.0, 0.0, 0.0);
  points->InsertNextPoint(2.0, 0.0, 0.0);
  points->InsertNextPoint(0.0, 3.0, 0.0);
  points->InsertNextPoint(0.0, 0.0, 4.0);
  vtkNew<vtkUnstructuredGrid> tetrahedron;
  tetrahedron->SetPoints(points);
  const vtkIdType ids[4] = { 1, 2, 3, 4 };
  tetrahedron->InsertNextCell(VTK_TETRA, 4, ids);
  if (!CheckPath(tetrahedron, 1, 4, 4.0))
    return EXIT_FAILURE;

  vtkNew<vtkImageData> image;
  image->SetDimensions(2, 2, 2);
  image->SetOrigin(7.0, -3.0, 11.0);
  image->SetSpacing(2.0, 3.0, 4.0);
  if (!CheckPath(image, 0, 1, 2.0))
    return EXIT_FAILURE;

  vtkNew<vtkRectilinearGrid> rectilinear;
  rectilinear->SetDimensions(2, 2, 2);
  vtkNew<vtkDoubleArray> x;
  vtkNew<vtkDoubleArray> y;
  vtkNew<vtkDoubleArray> z;
  x->InsertNextValue(7.0); x->InsertNextValue(9.0);
  y->InsertNextValue(-3.0); y->InsertNextValue(0.0);
  z->InsertNextValue(11.0); z->InsertNextValue(15.0);
  rectilinear->SetXCoordinates(x);
  rectilinear->SetYCoordinates(y);
  rectilinear->SetZCoordinates(z);
  if (!CheckPath(rectilinear, 0, 1, 2.0))
    return EXIT_FAILURE;

  vtkNew<vtkSHYXEnhancedRuler> absent;
  absent->SetInputDataObject(tetrahedron);
  absent->SetPoint1VertexId(0); // No surface point corresponds to this unused original point.
  absent->SetPoint2VertexId(4);
  absent->Update();
  if (absent->GetGeodesicDistance() != -1.0)
  {
    std::cerr << "An original point absent from the surface must not be mapped to another point.\n";
    return EXIT_FAILURE;
  }
  return EXIT_SUCCESS;
}
