#include "vtkCGALSignedDistanceFunction.h"

// VESPA related includes
#include "vtkCGALHelper.h"

// VTK related includes
#include <vtkDataSet.h>
#include <vtkFloatArray.h>
#include <vtkImageData.h>
#include <vtkInformation.h>
#include <vtkInformationVector.h>
#include <vtkObjectFactory.h>
#include <vtkPointData.h>
#include <vtkPolyData.h>
#include <vtkSMPTools.h>

// CGAL related includes
#include <CGAL/AABB_face_graph_triangle_primitive.h>
#include <CGAL/AABB_traits_3.h>
#include <CGAL/AABB_tree.h>
#include <CGAL/boost/graph/helpers.h>
#include <CGAL/Side_of_triangle_mesh.h>

#include <algorithm>
#include <cmath>
#include <limits>

using Point                 = CGAL_Kernel::Point_3;
using Side_of_triangle_mesh = CGAL::Side_of_triangle_mesh<CGAL_Surface, CGAL_Kernel>;
using Primitive             = CGAL::AABB_face_graph_triangle_primitive<CGAL_Surface>;
using Traits                = CGAL::AABB_traits_3<CGAL_Kernel, Primitive>;
using Tree                  = CGAL::AABB_tree<Traits>;

vtkStandardNewMacro(vtkCGALSignedDistanceFunction);

//------------------------------------------------------------------------------
void vtkCGALSignedDistanceFunction::PrintSelf(ostream& os, vtkIndent indent)
{
  this->Superclass::PrintSelf(os, indent);
  os << indent << "Padding: " << this->Padding << std::endl;
  os << indent << "Base Resolution: " << this->BaseResolution << std::endl;
}

//------------------------------------------------------------------------------
int vtkCGALSignedDistanceFunction::FillInputPortInformation(
  int vtkNotUsed(port), vtkInformation* info)
{
  info->Set(vtkAlgorithm::INPUT_REQUIRED_DATA_TYPE(), "vtkPolyData");
  return 1;
}

//------------------------------------------------------------------------------
int vtkCGALSignedDistanceFunction::FillOutputPortInformation(
  int vtkNotUsed(port), vtkInformation* info)
{
  info->Set(vtkDataObject::DATA_TYPE_NAME(), "vtkImageData");
  return 1;
}

//------------------------------------------------------------------------------
int vtkCGALSignedDistanceFunction::RequestData(
  vtkInformation*, vtkInformationVector** inputVector, vtkInformationVector* outputVector)
{
  // Get the input and output data objects.
  vtkPolyData*  input  = vtkPolyData::GetData(inputVector[0]);
  vtkImageData* output = vtkImageData::GetData(outputVector);

  if (!input || !output || input->GetNumberOfPoints() == 0 || input->GetNumberOfPolys() == 0)
  {
    vtkErrorMacro("A non-empty polygonal surface is required.");
    return 0;
  }
  output->Initialize();
  if (this->BaseResolution < 2)
  {
    vtkErrorMacro("BaseResolution must be at least 2.");
    return 0;
  }
  if (this->Padding <= -this->BaseResolution / 2)
  {
    vtkErrorMacro("Negative padding should be greater than negative half the base resolution.");
    return 0;
  }

  // Create the triangle mesh for CGAL
  // --------------------------------

  std::unique_ptr<vtkCGALHelper::Vespa_surface> cgalMesh =
    std::make_unique<vtkCGALHelper::Vespa_surface>();
  if (!vtkCGALHelper::toCGAL(input, cgalMesh.get()) || cgalMesh->surface.is_empty())
  {
    vtkErrorMacro("Could not build a valid CGAL surface.");
    return 0;
  }

  if (!CGAL::is_closed(cgalMesh->surface))
  {
    vtkErrorMacro("The input mesh should be closed.");
    return 0;
  }
  if (!CGAL::is_triangle_mesh(cgalMesh->surface))
  {
    vtkErrorMacro("The input mesh should be triangulated.");
    return 0;
  }

  // CGAL Processing
  // ---------------

  vtkNew<vtkFloatArray> sdf;
  sdf->SetName("SDF");
  sdf->SetNumberOfComponents(1);

  try
  {
    Tree tree(faces(cgalMesh->surface).first, faces(cgalMesh->surface).second, cgalMesh->surface);
    tree.accelerate_distance_queries();
    Side_of_triangle_mesh insideTest(tree, CGAL_Kernel());

    CGAL::Bbox_3 bb   = CGAL::Polygon_mesh_processing::bbox(cgalMesh->surface);
    double       xMin = bb.xmin(), xMax = bb.xmax();
    double       yMin = bb.ymin(), yMax = bb.ymax();
    double       zMin = bb.zmin(), zMax = bb.zmax();

    const double Lx = xMax - xMin;
    const double Ly = yMax - yMin;
    const double Lz = zMax - zMin;
    const double Lmin = std::min({ Lx, Ly, Lz });
    if (!(Lmin > 0.0) || !std::isfinite(Lmin))
    {
      vtkErrorMacro("The input bounds must have positive finite extent in every dimension.");
      return 0;
    }
    const double voxelSize = Lmin / (this->BaseResolution - 1);
    int dimensions[3];
    const double lengths[3] = { Lx, Ly, Lz };
    for (int axis = 0; axis < 3; ++axis)
    {
      const double count = std::round(lengths[axis] / voxelSize) + 1.0 + 2.0 * this->Padding;
      if (!std::isfinite(count) || count < 2.0 || count > std::numeric_limits<int>::max())
      {
        vtkErrorMacro("Resolution and padding must produce valid image dimensions.");
        return 0;
      }
      dimensions[axis] = static_cast<int>(count);
    }
    const int Nx = dimensions[0];
    const int Ny = dimensions[1];
    const int Nz = dimensions[2];
    const double dx = Lx / (Nx - 2.0 * this->Padding - 1.0);
    const double dy = Ly / (Ny - 2.0 * this->Padding - 1.0);
    const double dz = Lz / (Nz - 2.0 * this->Padding - 1.0);
    const double origin[3] = { xMin - this->Padding * dx,
      yMin - this->Padding * dy, zMin - this->Padding * dz };
    if (static_cast<vtkIdType>(Nx) > std::numeric_limits<vtkIdType>::max() / Ny / Nz)
    {
      vtkErrorMacro("Requested image has too many samples.");
      return 0;
    }
    sdf->SetNumberOfTuples(static_cast<vtkIdType>(Nx) * Ny * Nz);
    output->SetDimensions(Nx, Ny, Nz);
    output->SetSpacing(dx, dy, dz);
    output->SetOrigin(origin);

    auto idx = [=](int i, int j, int k) {
      return static_cast<vtkIdType>(i) + static_cast<vtkIdType>(Nx) *
        (static_cast<vtkIdType>(j) + static_cast<vtkIdType>(Ny) * k);
    };

    vtkSMPTools::For(0, Nz,
      [&](vtkIdType begin, vtkIdType end)
      {
        for (int k = begin; k < end; ++k)
        {
          const double z = origin[2] + k * dz;
          for (int j = 0; j < Ny; ++j)
          {
            const double y = origin[1] + j * dy;
            for (int i = 0; i < Nx; ++i)
            {
              const double x = origin[0] + i * dx;

              Point sampledPoint(x, y, z);
              float distance = std::sqrt(tree.squared_distance(sampledPoint));
              float signedDistance =
                (insideTest(sampledPoint) == CGAL::ON_BOUNDED_SIDE) ? -distance : distance;
              sdf->SetTuple1(idx(i, j, k), signedDistance);
            }
          }
        }
      });
  }
  catch (std::exception& e)
  {
    vtkErrorMacro("CGAL Exception: " << e.what());
    return 0;
  }

  // VTK Output
  // ----------
  output->GetPointData()->SetScalars(sdf);

  return 1;
}
