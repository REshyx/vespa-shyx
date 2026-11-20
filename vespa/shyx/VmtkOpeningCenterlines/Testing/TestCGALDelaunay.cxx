#include "vtkSHYXVmtkCGALDelaunay.h"
#include "vtkSHYXVmtkTimingLog.h"

#include <vtkIdList.h>
#include <vtkMath.h>
#include <vtkNew.h>
#include <vtkPoints.h>
#include <vtkPolyData.h>
#include <vtkTetra.h>
#include <vtkUnstructuredGrid.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <iostream>
#include <limits>
#include <random>
#include <set>
#include <stdexcept>

namespace
{
void Require(bool condition, const char* message)
{
  if (!condition)
    throw std::runtime_error(message);
}

void RequireFailure(vtkPolyData* surface, SHYXVmtkTimingLog& log)
{
  std::vector<vtkIdType> representatives;
  bool failed = false;
  try { SHYXBuildCGALParallelDelaunay(surface, representatives, log); }
  catch (const std::exception&) { failed = true; }
  Require(failed, "Invalid/unavailable triangulation did not fail explicitly");
}
}

int main()
{
  try
  {
    Require(SHYXHasCGALParallelDelaunay() == (EXPECT_PARALLEL != 0), "Incorrect build capability");
    SHYXVmtkTimingLog log;
    vtkNew<vtkPolyData> surface;
    vtkNew<vtkPoints> points;
    points->SetDataTypeToDouble();
    surface->SetPoints(points);
    if (!EXPECT_PARALLEL)
    {
      RequireFailure(surface, log);
      std::cout << "Unavailable CGAL backend rejected explicitly\n";
      return 0;
    }

    std::mt19937 generator(397);
    std::uniform_real_distribution<double> random(-1.0, 1.0);
    constexpr vtkIdType count = 1024;
    for (vtkIdType i = 0; i < count; ++i)
      points->InsertNextPoint(random(generator), random(generator), random(generator));
    double duplicate[3];
    points->GetPoint(7, duplicate);
    points->InsertNextPoint(duplicate);
    std::vector<vtkIdType> representatives;
    const auto grid = SHYXBuildCGALParallelDelaunay(surface, representatives, log);
    Require(grid->GetNumberOfPoints() == count + 1, "Surface point count changed");
    Require(grid->GetPoints() == surface->GetPoints(), "Original point storage/IDs not retained");
    Require(representatives.size() == count + 1 && representatives[count] == 7,
      "Exact duplicate does not map to the first surface point");
    for (vtkIdType i = 0; i < count; ++i)
      Require(representatives[i] == i, "Unique surface point was remapped");
    Require(grid->GetNumberOfCells() > count, "Missing volume triangulation");
    vtkNew<vtkIdList> ids;
    std::set<std::array<vtkIdType, 4>> tetrahedra;
    for (vtkIdType cell = 0; cell < grid->GetNumberOfCells(); ++cell)
    {
      grid->GetCellPoints(cell, ids);
      Require(ids->GetNumberOfIds() == 4, "Output contains a non-tetrahedron");
      std::array<vtkIdType, 4> key;
      double p[4][3];
      for (int corner = 0; corner < 4; ++corner)
      {
        key[corner] = ids->GetId(corner);
        Require(key[corner] >= 0 && key[corner] < count, "Invalid/duplicate surface ID exported");
        points->GetPoint(key[corner], p[corner]);
      }
      std::sort(key.begin(), key.end());
      Require(tetrahedra.insert(key).second, "Duplicate tetrahedron");
      double a[3], b[3], c[3];
      vtkMath::Subtract(p[1], p[0], a);
      vtkMath::Subtract(p[2], p[0], b);
      vtkMath::Subtract(p[3], p[0], c);
      Require(vtkMath::Determinant3x3(a, b, c) > 0, "Non-positive tetrahedron orientation");
      // Check the empty circumsphere condition against all points for a sample
      // of cells, independently of CGAL's own validity assertions.
      if (cell % 83 == 0)
      {
        double center[3];
        const double radius2 = vtkTetra::Circumsphere(p[0], p[1], p[2], p[3], center);
        for (vtkIdType id = 0; id < count; ++id)
        {
          double point[3];
          points->GetPoint(id, point);
          Require(vtkMath::Distance2BetweenPoints(point, center) >= radius2 - 1e-9 * std::max(1.0, radius2),
            "Delaunay empty circumsphere condition violated");
        }
      }
    }
    std::cout << "Validated " << grid->GetNumberOfCells()
              << " tetrahedra, original IDs, orientation and exact duplicate mapping\n";

    vtkNew<vtkPoints> planar;
    planar->InsertNextPoint(0, 0, 0);
    planar->InsertNextPoint(1, 0, 0);
    planar->InsertNextPoint(0, 1, 0);
    planar->InsertNextPoint(1, 1, 0);
    surface->SetPoints(planar);
    RequireFailure(surface, log);
    planar->SetPoint(0, std::numeric_limits<double>::quiet_NaN(), 0, 0);
    RequireFailure(surface, log);
    return 0;
  }
  catch (const std::exception& error)
  {
    std::cerr << error.what() << '\n';
    return 1;
  }
}
