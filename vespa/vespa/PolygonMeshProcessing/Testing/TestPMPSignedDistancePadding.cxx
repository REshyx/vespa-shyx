#include "vtkCGALSignedDistanceFunction.h"

#include <vtkCellArray.h>
#include <vtkDataArray.h>
#include <vtkImageData.h>
#include <vtkNew.h>
#include <vtkPointData.h>
#include <vtkPoints.h>
#include <vtkPolyData.h>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <iostream>

int TestPMPSignedDistancePadding(int, char*[])
{
  // Axis-aligned box [2,4] x [-1,1] x [5,7], with shared vertices and outward triangles.
  vtkNew<vtkPoints> points;
  points->SetDataTypeToDouble();
  for (int z = 0; z < 2; ++z)
    for (int y = 0; y < 2; ++y)
      for (int x = 0; x < 2; ++x)
        points->InsertNextPoint(2.0 + 2.0 * x, -1.0 + 2.0 * y, 5.0 + 2.0 * z);
  const vtkIdType triangles[12][3] = {
    { 0, 2, 3 }, { 0, 3, 1 }, { 4, 5, 7 }, { 4, 7, 6 },
    { 0, 1, 5 }, { 0, 5, 4 }, { 2, 6, 7 }, { 2, 7, 3 },
    { 0, 4, 6 }, { 0, 6, 2 }, { 1, 3, 7 }, { 1, 7, 5 }
  };
  vtkNew<vtkCellArray> faces;
  for (const auto& triangle : triangles)
    faces->InsertNextCell(3, triangle);
  vtkNew<vtkPolyData> box;
  box->SetPoints(points);
  box->SetPolys(faces);
  vtkNew<vtkCGALSignedDistanceFunction> sdf;
  if (!vtkDataObjectAlgorithm::SafeDownCast(sdf))
  {
    std::cerr << "SDF must retain its vtkDataObjectAlgorithm type hierarchy.\n";
    return EXIT_FAILURE;
  }
  sdf->SetInputDataObject(box);
  sdf->SetBaseResolution(5);

  for (int padding : { 0, 2, -1 })
  {
    sdf->SetPadding(padding);
    sdf->Update();
    auto* image = vtkImageData::SafeDownCast(sdf->GetOutputDataObject(0));
    auto* values = image ? image->GetPointData()->GetScalars() : nullptr;
    if (!values || values->GetNumberOfTuples() != image->GetNumberOfPoints())
      return EXIT_FAILURE;
    int dimensions[3];
    image->GetDimensions(dimensions);
    for (int dimension : dimensions)
      if (dimension != 5 + 2 * padding)
        return EXIT_FAILURE;

    for (vtkIdType id = 0; id < image->GetNumberOfPoints(); ++id)
    {
      double p[3];
      image->GetPoint(id, p);
      const double d[3] = { std::abs(p[0] - 3.0) - 1.0,
        std::abs(p[1]) - 1.0, std::abs(p[2] - 6.0) - 1.0 };
      const double expected = std::sqrt(std::pow(std::max(d[0], 0.0), 2) +
        std::pow(std::max(d[1], 0.0), 2) + std::pow(std::max(d[2], 0.0), 2)) +
        std::min(std::max({ d[0], d[1], d[2] }), 0.0);
      if (std::abs(values->GetTuple1(id) - expected) > 1e-6)
      {
        std::cerr << "Padding " << padding << ", point " << id << " at ("
                  << p[0] << ',' << p[1] << ',' << p[2] << "): SDF="
                  << values->GetTuple1(id) << ", expected " << expected << '\n';
        return EXIT_FAILURE;
      }
    }
  }
  return EXIT_SUCCESS;
}
