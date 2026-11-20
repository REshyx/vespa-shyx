#define CGAL_PMP_USE_CERES_SOLVER

#include "vtkCGALAdvancingFrontSurfaceReconstruction.h"

// VESPA related includes
#include "vtkCGALHelper.h"

// VTK related includes
#include <vtkCellArray.h>
#include <vtkFieldData.h>
#include <vtkInformation.h>
#include <vtkPointData.h>
#include <vtkInformationVector.h>
#include <vtkObjectFactory.h>

// CGAL related includes
#include <CGAL/Exact_predicates_inexact_constructions_kernel.h>
#include <CGAL/Advancing_front_surface_reconstruction.h>

#include <array>
#include <iterator>
#include <memory>
#include <vector>

typedef CGAL::Exact_predicates_inexact_constructions_kernel K;
typedef K::Point_3                                          Point_3;
typedef std::array<std::size_t, 3>                          Facet;

vtkStandardNewMacro(vtkCGALAdvancingFrontSurfaceReconstruction);

namespace pmp = CGAL::Polygon_mesh_processing;

//------------------------------------------------------------------------------
vtkCGALAdvancingFrontSurfaceReconstruction::vtkCGALAdvancingFrontSurfaceReconstruction()
  : Per(0.0)
  , RadiusRatioBound(5.0)
{
}

//------------------------------------------------------------------------------
void vtkCGALAdvancingFrontSurfaceReconstruction::PrintSelf(ostream& os, vtkIndent indent)
{
  this->Superclass::PrintSelf(os, indent);
}

//------------------------------------------------------------------------------
struct Perimeter
{
  double bound;
  Perimeter(double bound)
    : bound(bound)
  {
  }
  template <typename AdvancingFront, typename Cell_handle>
  double operator()(const AdvancingFront& adv, Cell_handle& c, const int& index) const
  {
    // bound == 0 is better than bound < infinity
    // as it avoids the distance computations
    if (bound == 0)
    {
      return adv.smallest_radius_delaunay_sphere(c, index);
    }
    // If perimeter > bound, return infinity so that facet is not used
    double d = 0;
    d        = sqrt(
      squared_distance(c->vertex((index + 1) % 4)->point(), c->vertex((index + 2) % 4)->point()));
    if (d > bound)
      return adv.infinity();
    d += sqrt(
      squared_distance(c->vertex((index + 2) % 4)->point(), c->vertex((index + 3) % 4)->point()));
    if (d > bound)
      return adv.infinity();
    d += sqrt(
      squared_distance(c->vertex((index + 1) % 4)->point(), c->vertex((index + 3) % 4)->point()));
    if (d > bound)
      return adv.infinity();
    // Otherwise, return usual priority value: smallest radius of
    // delaunay sphere
    return adv.smallest_radius_delaunay_sphere(c, index);
  }
};

//------------------------------------------------------------------------------
int vtkCGALAdvancingFrontSurfaceReconstruction::RequestData(
  vtkInformation*, vtkInformationVector** inputVector, vtkInformationVector* outputVector)
{
  // Get the input and output data objects
  vtkPolyData* input  = vtkPolyData::GetData(inputVector[0]);
  vtkPolyData* output = vtkPolyData::GetData(outputVector);

  if (!input || !output)
  {
    vtkErrorMacro("Missing input or output.");
    return 0;
  }

  if (input->GetNumberOfPoints() < 3)
  {
    output->Initialize();
    vtkWarningMacro("Surface reconstruction requires at least three points.");
    return 1;
  }

  // CGAL Processing
  // ---------------

  std::vector<Facet> facets;

  try
  {
    std::vector<Point_3> points;

    for (vtkIdType k = 0; k < input->GetNumberOfPoints(); k++)
    {
      auto pin = input->GetPoint(k);
      points.emplace_back(pin[0], pin[1], pin[2]);
    }

    Perimeter perimeter(this->Per);
    CGAL::advancing_front_surface_reconstruction(
      points.begin(), points.end(), std::back_inserter(facets), perimeter, this->RadiusRatioBound);
  }
  catch (std::exception& e)
  {
    vtkErrorMacro("CGAL Exception: " << e.what());
    return 0;
  }

  // VTK Output
  // ----------

  // Reconstruct from point positions, independent of any topology already on the input.
  // Facet indices address the original point order returned by the CGAL output iterator.
  vtkNew<vtkCellArray> triangles;
  triangles->AllocateEstimate(static_cast<vtkIdType>(facets.size()), 3);
  for (const auto& facet : facets)
  {
    const vtkIdType ids[3] = { static_cast<vtkIdType>(facet[0]),
      static_cast<vtkIdType>(facet[1]), static_cast<vtkIdType>(facet[2]) };
    triangles->InsertNextCell(3, ids);
  }
  output->Initialize();
  output->SetPoints(input->GetPoints());
  output->SetPolys(triangles);
  if (this->UpdateAttributes)
  {
    output->GetPointData()->ShallowCopy(input->GetPointData());
    output->GetFieldData()->PassData(input->GetFieldData());
    // Input cells do not correspond to the newly reconstructed facets.
  }
  return 1;
}
