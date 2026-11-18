#include "vtkSHYXVesselSmoothing.h"

#include <vtkAppendPolyData.h>
#include <vtkCellArray.h>
#include <vtkCellData.h>
#include <vtkCleanPolyData.h>
#include <vtkClipPolyData.h>
#include <vtkCutter.h>
#include <vtkDoubleArray.h>
#include <vtkFlyingEdges3D.h>
#include <vtkImageData.h>
#include <vtkNew.h>
#include <vtkPlane.h>
#include <vtkPointData.h>
#include <vtkPoints.h>
#include <vtkPolyData.h>
#include <vtkSMPTools.h>
#include <vtkSmartPointer.h>
#include <vtkStripper.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <string>
#include <vector>

namespace
{
constexpr double Pi = 3.14159265358979323846;
using Vec           = std::array<double, 3>;

void Require(bool condition, const char* message)
{
  if (!condition)
  {
    throw std::runtime_error(message);
  }
}

Vec Point(vtkPolyData* mesh, vtkIdType id)
{
  Vec value;
  mesh->GetPoint(id, value.data());
  return value;
}

double Distance(const Vec& a, const Vec& b)
{
  return std::sqrt(
    (a[0] - b[0]) * (a[0] - b[0]) + (a[1] - b[1]) * (a[1] - b[1]) + (a[2] - b[2]) * (a[2] - b[2]));
}

struct Tube
{
  vtkSmartPointer<vtkPolyData> Surface;
  vtkSmartPointer<vtkPolyData> Centerline;
  double                       Radius;
  double                       BendRadius;
  double                       Length;
  int                          Rings  = 81;
  int                          Angles = 64;
  Vec                          Offset = { 123.456, -234.567, 345.678 };

  Vec Center(double s) const
  {
    if (this->BendRadius == 0.0)
    {
      return { this->Offset[0], this->Offset[1], this->Offset[2] + s };
    }
    return { this->Offset[0] + this->BendRadius * (1.0 - std::cos(s / this->BendRadius)),
      this->Offset[1], this->Offset[2] + this->BendRadius * std::sin(s / this->BendRadius) };
  }
};

Tube MakeTube(double radius, bool bent, bool capped = false, bool noise = true,
  bool duplicatePath = false, int rings = 81, int angles = 64)
{
  Tube tube;
  tube.Rings      = rings;
  tube.Angles     = angles;
  tube.Radius     = radius;
  tube.Length     = 20.0 * radius;
  tube.BendRadius = bent ? 7.0 * radius : 0.0;
  tube.Surface    = vtkSmartPointer<vtkPolyData>::New();
  tube.Centerline = vtkSmartPointer<vtkPolyData>::New();
  vtkNew<vtkPoints> points;
  vtkNew<vtkPoints> centerPoints;
  points->SetDataTypeToDouble();
  centerPoints->SetDataTypeToDouble();
  vtkNew<vtkCellArray>   triangles;
  vtkNew<vtkCellArray>   lines;
  vtkNew<vtkDoubleArray> marker;
  marker->SetName("OriginalPointMarker");
  std::vector<vtkIdType> path;
  for (int i = 0; i < tube.Rings; ++i)
  {
    const double s      = tube.Length * i / (tube.Rings - 1);
    const double phi    = bent ? s / tube.BendRadius : 0.0;
    const Vec    center = tube.Center(s);
    path.push_back(centerPoints->InsertNextPoint(center.data()));
    for (int j = 0; j < tube.Angles; ++j)
    {
      const double theta  = 2.0 * Pi * j / tube.Angles;
      const double ripple = noise ? 0.055 * std::sin(9.0 * theta + s / radius) +
          0.025 * std::cos(17.0 * theta - 1.7 * s / radius)
                                  : 0.0;
      // Asymmetry makes centroid preservation an independent condition.
      const double r =
        radius * (1.0 + 0.14 * std::cos(2.0 * theta) + 0.06 * std::cos(theta) + ripple);
      const Vec point{ center[0] + r * std::cos(theta) * std::cos(phi),
        center[1] + r * std::sin(theta), center[2] - r * std::cos(theta) * std::sin(phi) };
      points->InsertNextPoint(point.data());
      marker->InsertNextValue(i * tube.Angles + j + 0.123456789);
      if (i > 0)
      {
        const vtkIdType a = (i - 1) * tube.Angles + j;
        const vtkIdType b = (i - 1) * tube.Angles + (j + 1) % tube.Angles;
        const vtkIdType c = i * tube.Angles + j;
        const vtkIdType d = i * tube.Angles + (j + 1) % tube.Angles;
        const vtkIdType first[3]{ a, b, c };
        const vtkIdType second[3]{ b, d, c };
        triangles->InsertNextCell(3, first);
        triangles->InsertNextCell(3, second);
      }
    }
  }
  if (capped)
  {
    for (int end : { 0, tube.Rings - 1 })
    {
      const vtkIdType centerId =
        points->InsertNextPoint(tube.Center(tube.Length * end / (tube.Rings - 1)).data());
      marker->InsertNextValue(centerId + 0.123456789);
      for (int j = 0; j < tube.Angles; ++j)
      {
        vtkIdType cap[3]{ centerId, end * tube.Angles + j,
          end * tube.Angles + (j + 1) % tube.Angles };
        if (end == 0)
        {
          std::swap(cap[1], cap[2]);
        }
        triangles->InsertNextCell(3, cap);
      }
    }
  }
  lines->InsertNextCell(static_cast<vtkIdType>(path.size()), path.data());
  if (duplicatePath)
  {
    for (int i = 0; i < tube.Rings; ++i)
    {
      path[i] =
        centerPoints->InsertNextPoint(tube.Center(tube.Length * i / (tube.Rings - 1)).data());
    }
    lines->InsertNextCell(static_cast<vtkIdType>(path.size()), path.data());
  }
  tube.Surface->SetPoints(points);
  tube.Surface->SetPolys(triangles);
  tube.Surface->GetPointData()->AddArray(marker);
  vtkNew<vtkDoubleArray> cellMarker;
  cellMarker->SetName("OriginalCellMarker");
  for (vtkIdType id = 0; id < triangles->GetNumberOfCells(); ++id)
  {
    cellMarker->InsertNextValue(id + 0.987654321);
  }
  tube.Surface->GetCellData()->AddArray(cellMarker);
  tube.Centerline->SetPoints(centerPoints);
  tube.Centerline->SetLines(lines);
  return tube;
}

// Independent VTK cutting/stripping path checks planes between the filter's stations.
std::pair<double, Vec> Measure(vtkPolyData* mesh, const Tube& tube, double s)
{
  const Vec        center = tube.Center(s);
  const double     phi    = tube.BendRadius == 0.0 ? 0.0 : s / tube.BendRadius;
  const Vec        tangent{ std::sin(phi), 0.0, std::cos(phi) };
  vtkNew<vtkPlane> plane;
  plane->SetOrigin(center.data());
  plane->SetNormal(tangent.data());
  vtkNew<vtkCutter> cutter;
  cutter->SetInputData(mesh);
  cutter->SetCutFunction(plane);
  vtkNew<vtkCleanPolyData> clean;
  clean->SetInputConnection(cutter->GetOutputPort());
  clean->ToleranceIsAbsoluteOn();
  clean->SetAbsoluteTolerance(tube.Radius * 1e-8);
  vtkNew<vtkStripper> stripper;
  stripper->SetInputConnection(clean->GetOutputPort());
  stripper->JoinContiguousSegmentsOn();
  stripper->Update();
  auto*                  cut = stripper->GetOutput();
  vtkIdType              count;
  const vtkIdType*       ids;
  double                 nearest = std::numeric_limits<double>::infinity();
  std::pair<double, Vec> result{ 0.0, center };
  auto*                  cells = cut->GetLines();
  for (cells->InitTraversal(); cells->GetNextCell(count, ids);)
  {
    if (count < 4 || ids[0] != ids[count - 1])
    {
      continue;
    }
    double twiceArea = 0.0;
    double momentX   = 0.0;
    double momentY   = 0.0;
    for (vtkIdType j = 1; j < count; ++j)
    {
      const Vec    a     = Point(cut, ids[j - 1]);
      const Vec    b     = Point(cut, ids[j]);
      const double ax    = (a[0] - center[0]) * std::cos(phi) - (a[2] - center[2]) * std::sin(phi);
      const double ay    = a[1] - center[1];
      const double bx    = (b[0] - center[0]) * std::cos(phi) - (b[2] - center[2]) * std::sin(phi);
      const double by    = b[1] - center[1];
      const double cross = ax * by - ay * bx;
      twiceArea += cross;
      momentX += (ax + bx) * cross;
      momentY += (ay + by) * cross;
    }
    if (std::abs(twiceArea) <= 1e-12 * tube.Radius * tube.Radius)
    {
      continue;
    }
    const double x = momentX / (3.0 * twiceArea);
    const double y = momentY / (3.0 * twiceArea);
    const Vec    centroid{ center[0] + x * std::cos(phi), center[1] + y,
      center[2] - x * std::sin(phi) };
    if (Distance(centroid, center) < nearest)
    {
      nearest = Distance(centroid, center);
      result  = { 0.5 * std::abs(twiceArea), centroid };
    }
  }
  Require(result.first > 0.0, "Independent section cutter did not produce a closed loop");
  return result;
}

double HighFrequencyEnergy(vtkPolyData* mesh, const Tube& tube)
{
  double energy = 0.0;
  for (int i = 8; i + 8 < tube.Rings; ++i)
  {
    const Vec center = tube.Center(tube.Length * i / (tube.Rings - 1));
    for (int mode : { 9, 17 })
    {
      double real      = 0.0;
      double imaginary = 0.0;
      for (int j = 0; j < tube.Angles; ++j)
      {
        const double r     = Distance(Point(mesh, i * tube.Angles + j), center) / tube.Radius;
        const double theta = 2.0 * Pi * mode * j / tube.Angles;
        real += r * r * std::cos(theta) / tube.Angles;
        imaginary += r * r * std::sin(theta) / tube.Angles;
      }
      energy += real * real + imaginary * imaginary;
    }
  }
  return energy;
}

vtkSmartPointer<vtkPolyData> CheckTube(const char* name, const Tube& tube, bool absolute = false)
{
  const auto                     start = std::chrono::steady_clock::now();
  vtkNew<vtkSHYXVesselSmoothing> filter;
  filter->SetInputData(0, tube.Surface);
  filter->SetInputData(1, tube.Centerline);
  if (absolute)
  {
    filter->ScaleByLocalRadiusOff();
    filter->SetAxialSigma(0.5 * tube.Radius);
    filter->SetCircumferentialSigma(0.3 * tube.Radius);
  }
  filter->Update();
  auto* output = filter->GetOutput();
  Require(output->GetNumberOfPoints() == tube.Surface->GetNumberOfPoints(), "Point count changed");
  Require(output->GetPolys() == tube.Surface->GetPolys(), "Original connectivity was replaced");
  Require(output->GetPointData()->GetArray("OriginalPointMarker") ==
      tube.Surface->GetPointData()->GetArray("OriginalPointMarker"),
    "Point data lost");
  Require(output->GetCellData()->GetArray("OriginalCellMarker") ==
      tube.Surface->GetCellData()->GetArray("OriginalCellMarker"),
    "Cell data lost");
  double openingMotion = 0.0;
  for (int ring : { 0, tube.Rings - 1 })
  {
    for (int j = 0; j < tube.Angles; ++j)
    {
      const vtkIdType id = ring * tube.Angles + j;
      openingMotion = std::max(openingMotion, Distance(Point(tube.Surface, id), Point(output, id)));
    }
  }
  Require(openingMotion == 0.0, "An opening or end-cap rim moved");
  double maxArea  = 0.0;
  double maxShift = 0.0;
  // These planes are intentionally different from the internal sampling grid.
  for (int i = 0; i < 19; ++i)
  {
    const double s      = tube.Length * (0.08 + 0.84 * (i + 0.37) / 19.0);
    const auto   before = Measure(tube.Surface, tube, s);
    const auto   after  = Measure(output, tube, s);
    maxArea             = std::max(maxArea, std::abs(after.first / before.first - 1.0));
    maxShift            = std::max(maxShift, Distance(before.second, after.second) / tube.Radius);
  }
  auto*  diagnostic   = vtkPolyData::SafeDownCast(filter->GetOutputDataObject(1));
  auto*  valid        = diagnostic->GetPointData()->GetArray("SectionValid");
  auto*  area         = diagnostic->GetPointData()->GetArray("AreaRelativeChange");
  auto*  shift        = diagnostic->GetPointData()->GetArray("CentroidShiftOverRadius");
  double sampledError = 0.0;
  int    validCount   = 0;
  for (vtkIdType id = 0; id < diagnostic->GetNumberOfPoints(); ++id)
  {
    if (valid->GetTuple1(id) != 0.0)
    {
      if (!std::isfinite(area->GetTuple1(id)) || !std::isfinite(shift->GetTuple1(id)))
      {
        std::cerr << name << " invalid output section " << id
                  << " s=" << diagnostic->GetPointData()->GetArray("Abscissa")->GetTuple1(id)
                  << '\n';
      }
      Require(std::isfinite(area->GetTuple1(id)) && std::isfinite(shift->GetTuple1(id)),
        "A valid input section became invalid");
      sampledError =
        std::max(sampledError, std::max(std::abs(area->GetTuple1(id)), shift->GetTuple1(id)));
      ++validCount;
    }
  }
  const double energyRatio =
    HighFrequencyEnergy(output, tube) / HighFrequencyEnergy(tube.Surface, tube);
  const double seconds =
    std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
  std::cout << name << " backend=" << vtkSMPTools::GetBackend() << " sections=" << validCount
            << " sampledError=" << sampledError << " maxArea=" << maxArea
            << " maxShift/R=" << maxShift << " HFenergyRatio=" << energyRatio
            << " openingMotion=" << openingMotion << " seconds=" << seconds << '\n';
  Require(validCount > 10, "Too few valid sections");
  Require(sampledError <= 1.01 * filter->GetConstraintTolerance(),
    "Sampled section constraints did not converge");
  Require(maxArea < 0.002, "Intermediate sections changed area by more than 0.2 percent");
  Require(
    maxShift < 0.002, "Intermediate section centroid shifted by more than 0.2 percent of radius");
  Require(energyRatio < 0.25, "High-frequency wall noise was insufficiently reduced");
  auto result = vtkSmartPointer<vtkPolyData>::New();
  result->DeepCopy(output);
  return result;
}

void CheckZeroAndRepeat()
{
  const Tube                     tube = MakeTube(0.3, true);
  vtkNew<vtkSHYXVesselSmoothing> filter;
  filter->SetInputData(0, tube.Surface);
  filter->SetInputData(1, tube.Centerline);
  filter->SetAxialSigma(0.0);
  filter->SetCircumferentialSigma(0.0);
  filter->Update();
  for (vtkIdType id = 0; id < tube.Surface->GetNumberOfPoints(); ++id)
  {
    Require(Distance(Point(tube.Surface, id), Point(filter->GetOutput(), id)) == 0.0,
      "Zero sigma changed a vertex");
  }
  filter->SetAxialSigma(0.4);
  filter->Update();
  Require(filter->GetOutput()->GetNumberOfPoints() == tube.Surface->GetNumberOfPoints(),
    "Repeated execution failed");
  std::cout << "Zero sigmas and repeated execution passed\n";
}

void CheckJunction()
{
  const std::array<Vec, 3>    directions{ Vec{ 0.0, 0.0, -1.0 }, Vec{ 0.7, 0.0, 0.714142842854285 },
    Vec{ -0.7, 0.0, 0.714142842854285 } };
  const std::array<double, 3> radii{ 1.0, 0.45, 0.65 };
  vtkNew<vtkImageData>        image;
  image->SetDimensions(101, 33, 129);
  image->SetOrigin(-6.0, -2.0, -9.0);
  image->SetSpacing(0.12, 0.125, 0.125);
  image->AllocateScalars(VTK_DOUBLE, 1);
  for (vtkIdType id = 0; id < image->GetNumberOfPoints(); ++id)
  {
    double p[3];
    image->GetPoint(id, p);
    double distance = 100.0;
    for (int b = 0; b < 3; ++b)
    {
      const auto&  d = directions[b];
      const double s = std::clamp(p[0] * d[0] + p[1] * d[1] + p[2] * d[2], 0.0, 8.0);
      distance       = std::min(distance,
              Distance(Vec{ p[0], p[1], p[2] }, Vec{ s * d[0], s * d[1], s * d[2] }) - radii[b]);
    }
    image->GetPointData()->GetScalars()->SetTuple1(id, distance);
  }
  vtkNew<vtkFlyingEdges3D> contour;
  contour->SetInputData(image);
  contour->SetValue(0, 0.0);
  contour->Update();
  vtkSmartPointer<vtkPolyData> surface = contour->GetOutput();
  for (const auto& direction : directions)
  {
    vtkNew<vtkPlane> plane;
    plane->SetOrigin(6.5 * direction[0], 6.5 * direction[1], 6.5 * direction[2]);
    plane->SetNormal(direction.data());
    vtkNew<vtkClipPolyData> clip;
    clip->SetInputData(surface);
    clip->SetClipFunction(plane);
    clip->InsideOutOn();
    clip->Update();
    surface = clip->GetOutput();
  }
  vtkNew<vtkPolyData> centerline;
  vtkNew<vtkPoints>   points;
  points->SetDataTypeToDouble();
  points->InsertNextPoint(0.0, 0.0, 0.0);
  vtkNew<vtkCellArray> cells;
  for (const auto& direction : directions)
  {
    std::vector<vtkIdType> ids{ 0 };
    for (int j = 1; j <= 40; ++j)
    {
      ids.push_back(points->InsertNextPoint(
        j * 0.2 * direction[0], j * 0.2 * direction[1], j * 0.2 * direction[2]));
    }
    cells->InsertNextCell(static_cast<vtkIdType>(ids.size()), ids.data());
  }
  centerline->SetPoints(points);
  centerline->SetLines(cells);
  vtkNew<vtkSHYXVesselSmoothing> filter;
  filter->SetInputData(0, surface);
  filter->SetInputData(1, centerline);
  filter->Update();
  auto* output         = filter->GetOutput();
  auto* weight         = output->GetPointData()->GetArray("VesselSmoothingWeight");
  int   protectedCount = 0;
  int   movedCount     = 0;
  for (vtkIdType id = 0; id < surface->GetNumberOfPoints(); ++id)
  {
    const double motion = Distance(Point(surface, id), Point(output, id));
    if (weight->GetTuple1(id) == 0.0)
    {
      Require(motion == 0.0, "Protected junction or opening vertex moved");
      ++protectedCount;
    }
    movedCount += motion > 1e-6;
  }
  auto*  diagnostic    = vtkPolyData::SafeDownCast(filter->GetOutputDataObject(1));
  auto*  valid         = diagnostic->GetPointData()->GetArray("SectionValid");
  auto*  satisfied     = diagnostic->GetPointData()->GetArray("ConstraintSatisfied");
  double maximumBranch = 0.0;
  int    failures      = 0;
  for (vtkIdType id = 0; id < diagnostic->GetNumberOfPoints(); ++id)
  {
    maximumBranch =
      std::max(maximumBranch, diagnostic->GetPointData()->GetArray("BranchId")->GetTuple1(id));
    if (valid->GetTuple1(id) && !satisfied->GetTuple1(id))
    {
      if (failures++ < 12)
      {
        std::cerr << "Y constraint id=" << id
                  << " branch=" << diagnostic->GetPointData()->GetArray("BranchId")->GetTuple1(id)
                  << " s=" << diagnostic->GetPointData()->GetArray("Abscissa")->GetTuple1(id)
                  << " weight="
                  << diagnostic->GetPointData()->GetArray("SmoothingWeight")->GetTuple1(id)
                  << " area="
                  << diagnostic->GetPointData()->GetArray("AreaRelativeChange")->GetTuple1(id)
                  << " shift="
                  << diagnostic->GetPointData()->GetArray("CentroidShiftOverRadius")->GetTuple1(id)
                  << '\n';
      }
    }
  }
  Require(failures == 0, "Y-junction section constraints failed");
  Require(maximumBranch == 2.0, "Y centerline was not split into three branches");
  Require(protectedCount > 100 && movedCount > 100,
    "Junction protection or branch smoothing was ineffective");
  std::cout << "Y junction protected=" << protectedCount << " moved=" << movedCount
            << " branches=3\n";
}
}

int TestVesselSmoothing(int argc, char* argv[])
{
  try
  {
    std::cout.setf(std::ios::unitbuf);
    vtkSMPTools::SetBackend("TBB");
    if (argc > 1 && std::string(argv[1]) == "junction")
    {
      CheckJunction();
      return EXIT_SUCCESS;
    }
    const Tube fine     = MakeTube(0.15, false);
    auto       parallel = CheckTube("thin-open", fine);
    CheckTube("wide-open", MakeTube(0.4, false));
    CheckTube("curved-open", MakeTube(1.0, true));
    CheckTube("curved-closed", MakeTube(0.35, true, true));
    CheckTube("coarse-mesh", MakeTube(0.6, false, false, true, false, 41, 48));
    Tube              floatInput = MakeTube(0.2, true);
    vtkNew<vtkPoints> floatPoints;
    floatPoints->SetDataTypeToFloat();
    floatPoints->SetNumberOfPoints(floatInput.Surface->GetNumberOfPoints());
    for (vtkIdType id = 0; id < floatPoints->GetNumberOfPoints(); ++id)
    {
      floatPoints->SetPoint(id, Point(floatInput.Surface, id).data());
    }
    floatInput.Surface->SetPoints(floatPoints);
    CheckTube("float-coordinates", floatInput);
    CheckTube("absolute-width", MakeTube(0.15, false), true);
    CheckTube("overlapping-centerlines", MakeTube(0.4, false, false, true, true));
    CheckZeroAndRepeat();
    CheckJunction();
    vtkSMPTools::SetBackend("Sequential");
    auto sequential = CheckTube("thin-sequential", fine);
    for (vtkIdType id = 0; id < parallel->GetNumberOfPoints(); ++id)
    {
      Require(Distance(Point(parallel, id), Point(sequential, id)) < 1e-12,
        "Parallel output differs from sequential output");
    }
    std::cout << "Parallel and sequential results agree\n";
  }
  catch (const std::exception& error)
  {
    std::cerr << error.what() << '\n';
    return EXIT_FAILURE;
  }
  return EXIT_SUCCESS;
}
