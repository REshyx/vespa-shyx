#ifndef SkeletonTestMeshes_h
#define SkeletonTestMeshes_h

#include <vtkCellArray.h>
#include <vtkContourFilter.h>
#include <vtkDoubleArray.h>
#include <vtkImageData.h>
#include <vtkNew.h>
#include <vtkPointData.h>
#include <vtkPoints.h>
#include <vtkPolyData.h>
#include <vtkSmartPointer.h>

#include <algorithm>
#include <cmath>

inline vtkSmartPointer<vtkPolyData> SkeletonTube(int radial, int rows, bool bent)
{
  vtkNew<vtkPoints> points;
  points->SetDataTypeToDouble();
  vtkNew<vtkCellArray> faces;
  const auto center = [bent](double z, double& x, double& y) {
    x = bent ? 0.8 * std::sin(z / 2.0) : 0.0;
    y = bent ? 0.4 * std::cos(z) : 0.0;
  };
  for (int j = 0; j <= rows; ++j)
  {
    const double z = 8.0 * j / rows - 4.0;
    const double r = 0.8 + 0.12 * std::cos(1.5 * z);
    double x, y;
    center(z, x, y);
    for (int i = 0; i < radial; ++i)
    {
      const double a = 6.283185307179586 * i / radial;
      points->InsertNextPoint(x + r * std::cos(a), y + r * std::sin(a), z);
    }
  }
  for (int j = 0; j < rows; ++j)
    for (int i = 0; i < radial; ++i)
    {
      const vtkIdType a = j * radial + i, b = j * radial + (i + 1) % radial;
      const vtkIdType c = a + radial, d = b + radial;
      const vtkIdType t0[] = { a, b, c }, t1[] = { b, d, c };
      faces->InsertNextCell(3, t0);
      faces->InsertNextCell(3, t1);
    }
  for (int end = 0; end < 2; ++end)
  {
    const double z = end ? 4.0 : -4.0;
    double x, y;
    center(z, x, y);
    const vtkIdType cap = points->InsertNextPoint(x, y, z);
    for (int i = 0; i < radial; ++i)
    {
      const vtkIdType a = end * rows * radial + i;
      const vtkIdType b = end * rows * radial + (i + 1) % radial;
      const vtkIdType tri[] = { cap, end ? a : b, end ? b : a };
      faces->InsertNextCell(3, tri);
    }
  }
  auto result = vtkSmartPointer<vtkPolyData>::New();
  result->SetPoints(points);
  result->SetPolys(faces);
  return result;
}

inline vtkSmartPointer<vtkPolyData> SkeletonBranch(int resolution)
{
  vtkNew<vtkImageData> image;
  image->SetDimensions(resolution, resolution / 2, resolution);
  image->SetOrigin(-4.6, -2.3, -4.6);
  image->SetSpacing(9.2 / (resolution - 1), 4.6 / (resolution / 2 - 1),
    9.2 / (resolution - 1));
  vtkNew<vtkDoubleArray> field;
  field->SetNumberOfTuples(image->GetNumberOfPoints());
  const double ends[3][3] = { { 0, 0, -3.3 }, { 2.7, 0, 3.1 }, { -2.7, 0, 3.1 } };
  for (vtkIdType i = 0; i < image->GetNumberOfPoints(); ++i)
  {
    double p[3];
    image->GetPoint(i, p);
    double value = 100.0;
    for (const auto& end : ends)
    {
      const double t = std::clamp((p[0] * end[0] + p[1] * end[1] + p[2] * end[2]) /
          (end[0] * end[0] + end[1] * end[1] + end[2] * end[2]), 0.0, 1.0);
      double d2 = 0;
      for (int k = 0; k < 3; ++k)
        d2 += (p[k] - t * end[k]) * (p[k] - t * end[k]);
      value = std::min(value, std::sqrt(d2) - 0.72);
    }
    field->SetValue(i, value);
  }
  image->GetPointData()->SetScalars(field);
  vtkNew<vtkContourFilter> contour;
  contour->SetInputData(image);
  contour->SetValue(0, 0);
  contour->ComputeNormalsOff();
  contour->ComputeScalarsOff();
  contour->Update();
  auto result = vtkSmartPointer<vtkPolyData>::New();
  result->DeepCopy(contour->GetOutput());
  return result;
}
#endif
