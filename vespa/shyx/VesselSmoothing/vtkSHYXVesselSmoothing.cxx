#include "vtkSHYXVesselSmoothing.h"

#include <vtkCellArray.h>
#include <vtkCellData.h>
#include <vtkCleanPolyData.h>
#include <vtkDataArray.h>
#include <vtkDoubleArray.h>
#include <vtkGenericCell.h>
#include <vtkIdList.h>
#include <vtkInformation.h>
#include <vtkInformationVector.h>
#include <vtkIntArray.h>
#include <vtkNew.h>
#include <vtkObjectFactory.h>
#include <vtkPointData.h>
#include <vtkPoints.h>
#include <vtkPolyData.h>
#include <vtkSMPTools.h>
#include <vtkSmartPointer.h>
#include <vtkStaticCellLocator.h>
#include <vtkTriangleFilter.h>

#include <Eigen/Dense>
#include <Eigen/Geometry>
#include <Eigen/SparseCholesky>

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <map>
#include <queue>
#include <set>
#include <stdexcept>
#include <unordered_map>
#include <unordered_set>
#include <vector>

VTK_ABI_NAMESPACE_BEGIN
vtkStandardNewMacro(vtkSHYXVesselSmoothing);

namespace
{
using Vec           = Eigen::Vector3d;
using Vec2          = Eigen::Vector2d;
using Edge          = std::pair<vtkIdType, vtkIdType>;
constexpr double Pi = 3.14159265358979323846;

struct EdgeHash
{
  std::size_t operator()(const Edge& edge) const
  {
    return std::hash<vtkIdType>{}(edge.first) ^
      (std::hash<vtkIdType>{}(edge.second) + 0x9e3779b9 +
        (std::hash<vtkIdType>{}(edge.first) << 6));
  }
};

Edge Key(vtkIdType a, vtkIdType b)
{
  return std::minmax(a, b);
}

Vec Point(vtkPoints* points, vtkIdType id)
{
  Vec point;
  points->GetPoint(id, point.data());
  return point;
}

double SmoothStep(double value)
{
  value = std::clamp(value, 0.0, 1.0);
  return value * value * (3.0 - 2.0 * value);
}

double Cross(const Vec2& a, const Vec2& b)
{
  return a.x() * b.y() - a.y() * b.x();
}

struct Frame
{
  Vec Center   = Vec::Zero();
  Vec Tangent  = Vec::UnitZ();
  Vec Normal   = Vec::UnitX();
  Vec Binormal = Vec::UnitY();
};

struct Branch
{
  std::vector<Vec>                       Points;
  std::vector<double>                    Arc;
  std::vector<std::pair<double, double>> Blanked;
  std::vector<int>                       Sections;
  bool                                   JunctionBegin       = false;
  bool                                   JunctionEnd         = false;
  bool                                   Closed              = false;
  double                                 RadiusEstimate      = 0.0;
  double                                 MeshSpacing         = 0.0;
  double                                 JunctionBeginRadius = 0.0;
  double                                 JunctionEndRadius   = 0.0;
};

struct Section
{
  Frame               Basis;
  int                 BranchId  = -1;
  int                 BranchRow = 0;
  double              S         = 0.0;
  double              Radius    = 0.0;
  double              Area      = 0.0;
  Vec2                Centroid  = Vec2::Zero();
  double              Weight    = 0.0;
  bool                Valid     = false;
  std::vector<double> OriginalQ;
  std::vector<double> FilteredQ;
};

struct CutPoint
{
  Vec2      Position;
  vtkIdType A;
  vtkIdType B;
  double    Fraction;
};

struct Contour
{
  std::vector<CutPoint> Points;
  double                Area     = 0.0;
  Vec2                  Centroid = Vec2::Zero();
};

struct VertexMapping
{
  int    BranchId  = -1;
  int    Lower     = -1;
  int    Upper     = -1;
  double Fraction  = 0.0;
  double Angle     = 0.0;
  double Radius    = 0.0;
  double Weight    = 0.0;
  Vec    Direction = Vec::Zero();
};

// Exact duplicate points/edges occur on overlapping VMTK source-to-target paths.
std::vector<Branch> BuildBranches(vtkPolyData* centerline, vtkStaticCellLocator* surfaceLocator)
{
  vtkNew<vtkCleanPolyData> clean;
  clean->SetInputData(centerline);
  clean->SetTolerance(0.0);
  clean->ConvertLinesToPointsOff();
  clean->Update();
  auto*                                    lines = clean->GetOutput();
  const vtkIdType                          count = lines->GetNumberOfPoints();
  std::vector<std::vector<vtkIdType>>      neighbors(static_cast<std::size_t>(count));
  std::unordered_map<Edge, bool, EdgeHash> edges;
  auto*                                    blanking = lines->GetCellData()->GetArray("Blanking");
  vtkIdType                                n, cell = lines->GetNumberOfVerts();
  const vtkIdType*                         ids;
  auto*                                    cells = lines->GetLines();
  for (cells->InitTraversal(); cells->GetNextCell(n, ids); ++cell)
  {
    const bool blanked =
      blanking && cell < blanking->GetNumberOfTuples() && blanking->GetComponent(cell, 0) != 0.0;
    for (vtkIdType i = 1; i < n; ++i)
    {
      if (ids[i - 1] == ids[i])
      {
        continue;
      }
      const auto edge        = Key(ids[i - 1], ids[i]);
      auto       inserted    = edges.emplace(edge, blanked);
      inserted.first->second = inserted.first->second || blanked;
      if (inserted.second)
      {
        neighbors[edge.first].push_back(edge.second);
        neighbors[edge.second].push_back(edge.first);
      }
    }
  }
  std::vector<Branch>                branches;
  std::unordered_set<Edge, EdgeHash> visited;
  auto* radiusArray = lines->GetPointData()->GetArray("MaximumInscribedSphereRadius");
  if (radiusArray &&
    (radiusArray->GetNumberOfTuples() != count || radiusArray->GetNumberOfComponents() < 1))
  {
    radiusArray = nullptr;
  }
  const auto trace = [&](vtkIdType start, vtkIdType next)
  {
    Branch                 branch;
    std::vector<vtkIdType> path{ start };
    vtkIdType              previous = start;
    vtkIdType              current  = next;
    visited.insert(Key(previous, current));
    while (true)
    {
      path.push_back(current);
      if (current == start || neighbors[current].size() != 2)
      {
        break;
      }
      const auto&     adjacent  = neighbors[current];
      const vtkIdType following = adjacent[0] == previous ? adjacent[1] : adjacent[0];
      if (!visited.insert(Key(current, following)).second)
      {
        break;
      }
      previous = current;
      current  = following;
    }
    branch.Closed        = path.back() == start;
    branch.JunctionBegin = neighbors[start].size() > 2;
    branch.JunctionEnd   = neighbors[path.back()].size() > 2;
    std::vector<double>    radii;
    vtkNew<vtkGenericCell> genericCell;
    for (std::size_t i = 0; i < path.size(); ++i)
    {
      const Vec point = Point(lines->GetPoints(), path[i]);
      double    arc   = i == 0 ? 0.0 : branch.Arc.back() + (point - branch.Points.back()).norm();
      if (i > 0 && edges.at(Key(path[i - 1], path[i])))
      {
        branch.Blanked.emplace_back(branch.Arc.back(), arc);
      }
      branch.Points.push_back(point);
      branch.Arc.push_back(arc);
      double radius = radiusArray ? radiusArray->GetComponent(path[i], 0) : 0.0;
      if (!std::isfinite(radius) || radius <= 0.0)
      {
        Vec       closest;
        vtkIdType cellId;
        int       subId;
        double    distance2;
        surfaceLocator->FindClosestPoint(
          point.data(), closest.data(), genericCell, cellId, subId, distance2);
        radius = std::sqrt(distance2);
      }
      if (std::isfinite(radius) && radius > 0.0)
      {
        radii.push_back(radius);
      }
    }
    if (branch.Arc.back() > 0.0 && !radii.empty())
    {
      std::sort(radii.begin(), radii.end());
      branch.RadiusEstimate = radii[radii.size() / 2];
      // Oversampling a coarse axial mesh also constrains the area oscillations
      // inside its flat triangles, which can force wall noise back into the result.
      std::vector<double> axialEdges;
      for (std::size_t j = 0; j < branch.Points.size(); ++j)
      {
        const std::size_t before  = j > 0 ? j - 1 : j;
        const std::size_t after   = std::min(j + 1, branch.Points.size() - 1);
        const Vec         tangent = (branch.Points[after] - branch.Points[before]).normalized();
        Vec               closest;
        vtkIdType         cellId;
        int               subId;
        double            distance2;
        surfaceLocator->FindClosestPoint(
          branch.Points[j].data(), closest.data(), genericCell, cellId, subId, distance2);
        if (cellId < 0)
        {
          continue;
        }
        auto* cellPoints = genericCell->GetPoints();
        for (vtkIdType k = 0; k < cellPoints->GetNumberOfPoints(); ++k)
        {
          const Vec edge =
            Point(cellPoints, (k + 1) % cellPoints->GetNumberOfPoints()) - Point(cellPoints, k);
          const double projection = std::abs(edge.dot(tangent));
          if (projection > 0.5 * edge.norm())
          {
            axialEdges.push_back(projection);
          }
        }
      }
      if (!axialEdges.empty())
      {
        const auto middle = axialEdges.begin() + axialEdges.size() / 2;
        std::nth_element(axialEdges.begin(), middle, axialEdges.end());
        branch.MeshSpacing = 1.25 * *middle;
      }
      branches.push_back(std::move(branch));
    }
  };
  for (vtkIdType id = 0; id < count; ++id)
  {
    if (neighbors[id].size() == 2)
    {
      continue;
    }
    for (vtkIdType other : neighbors[id])
    {
      if (!visited.count(Key(id, other)))
      {
        trace(id, other);
      }
    }
  }
  // Components consisting entirely of degree-two vertices form closed loops.
  for (vtkIdType id = 0; id < count; ++id)
  {
    for (vtkIdType other : neighbors[id])
    {
      if (!visited.count(Key(id, other)))
      {
        trace(id, other);
      }
    }
  }
  std::map<std::array<double, 3>, double> junctionRadii;
  for (const auto& branch : branches)
  {
    for (const Vec& point : { branch.Points.front(), branch.Points.back() })
    {
      auto& radius = junctionRadii[{ point.x(), point.y(), point.z() }];
      radius       = std::max(radius, branch.RadiusEstimate);
    }
  }
  for (auto& branch : branches)
  {
    const Vec& a = branch.Points.front();
    const Vec& b = branch.Points.back();
    branch.JunctionBeginRadius =
      branch.JunctionBegin ? junctionRadii.at({ a.x(), a.y(), a.z() }) : 0.0;
    branch.JunctionEndRadius = branch.JunctionEnd ? junctionRadii.at({ b.x(), b.y(), b.z() }) : 0.0;
  }
  return branches;
}

Frame BranchFrame(const Branch& branch, double arc)
{
  const auto        upper = std::upper_bound(branch.Arc.begin(), branch.Arc.end(), arc);
  const std::size_t i     = std::min<std::size_t>(
    std::max<std::size_t>(1, upper - branch.Arc.begin()) - 1, branch.Points.size() - 2);
  const double alpha     = (arc - branch.Arc[i]) / (branch.Arc[i + 1] - branch.Arc[i]);
  const auto   tangentAt = [&](std::size_t j) -> Vec
  {
    if (branch.Closed && (j == 0 || j + 1 == branch.Points.size()))
    {
      return (branch.Points[1] - branch.Points[branch.Points.size() - 2]).normalized();
    }
    const std::size_t before = j > 0 ? j - 1 : j;
    const std::size_t after  = std::min(j + 1, branch.Points.size() - 1);
    return (branch.Points[after] - branch.Points[before]).normalized();
  };
  Frame frame;
  frame.Center  = (1.0 - alpha) * branch.Points[i] + alpha * branch.Points[i + 1];
  frame.Tangent = ((1.0 - alpha) * tangentAt(i) + alpha * tangentAt(i + 1)).normalized();
  return frame;
}

std::vector<Section> MakeSections(std::vector<Branch>& branches, double spacing)
{
  std::vector<Section> sections;
  for (std::size_t b = 0; b < branches.size(); ++b)
  {
    auto&        branch    = branches[b];
    const double length    = branch.Arc.back();
    const double step      = std::max(spacing * branch.RadiusEstimate, branch.MeshSpacing);
    const int    intervals = std::max(3, static_cast<int>(std::ceil(length / step)));
    const int    count     = branch.Closed ? intervals : intervals + 1;
    for (int j = 0; j < count; ++j)
    {
      Section section;
      section.BranchId  = static_cast<int>(b);
      section.BranchRow = j;
      section.S         = length * j / intervals;
      section.Basis     = BranchFrame(branch, section.S);
      if (j == 0)
      {
        section.Basis.Normal = section.Basis.Tangent.unitOrthogonal();
      }
      else
      {
        const auto& previous = sections.back().Basis;
        section.Basis.Normal =
          Eigen::Quaterniond::FromTwoVectors(previous.Tangent, section.Basis.Tangent) *
          previous.Normal;
      }
      section.Basis.Normal -=
        section.Basis.Tangent * section.Basis.Normal.dot(section.Basis.Tangent);
      section.Basis.Normal.normalize();
      section.Basis.Binormal = section.Basis.Tangent.cross(section.Basis.Normal);
      branch.Sections.push_back(static_cast<int>(sections.size()));
      sections.push_back(std::move(section));
    }
    if (branch.Closed)
    {
      const auto& first = sections[branch.Sections.front()].Basis;
      const auto& last  = sections[branch.Sections.back()].Basis;
      const Vec   normalAtSeam =
        Eigen::Quaterniond::FromTwoVectors(last.Tangent, first.Tangent) * last.Normal;
      const double twist = std::atan2(
        first.Tangent.dot(normalAtSeam.cross(first.Normal)), normalAtSeam.dot(first.Normal));
      for (int index : branch.Sections)
      {
        auto& section = sections[index];
        section.Basis.Normal =
          Eigen::AngleAxisd(twist * section.S / length, section.Basis.Tangent) *
          section.Basis.Normal;
        section.Basis.Binormal = section.Basis.Tangent.cross(section.Basis.Normal);
      }
    }
  }
  return sections;
}

void Measure(Contour& contour)
{
  double twiceArea = 0.0;
  Vec2   moment    = Vec2::Zero();
  for (std::size_t i = 0; i < contour.Points.size(); ++i)
  {
    const Vec2&  a     = contour.Points[i].Position;
    const Vec2&  b     = contour.Points[(i + 1) % contour.Points.size()].Position;
    const double cross = Cross(a, b);
    twiceArea += cross;
    moment += (a + b) * cross;
  }
  contour.Area = 0.5 * twiceArea;
  if (twiceArea != 0.0)
  {
    contour.Centroid = moment / (3.0 * twiceArea);
  }
}

bool ContainsOrigin(const Contour& contour)
{
  bool inside = false;
  for (std::size_t i = 0; i < contour.Points.size(); ++i)
  {
    const Vec2& a = contour.Points[i].Position;
    const Vec2& b = contour.Points[(i + 1) % contour.Points.size()].Position;
    if ((a.y() > 0.0) != (b.y() > 0.0) &&
      a.x() + (b.x() - a.x()) * (-a.y()) / (b.y() - a.y()) > 0.0)
    {
      inside = !inside;
    }
  }
  return inside;
}

// Cut-point endpoint stencils are retained for constraints on the actual mesh.
Contour CutSection(
  vtkPolyData* mesh, vtkStaticCellLocator* locator, const Frame& frame, double tolerance)
{
  vtkNew<vtkIdList> candidates;
  locator->FindCellsAlongPlane(frame.Center.data(), frame.Tangent.data(), tolerance, candidates);
  // A plane on the outermost locator bin can be missed by bounds rounding.
  // Shift only the broad-phase query. Intersections use the original plane.
  if (candidates->GetNumberOfIds() == 0)
  {
    const Vec plus = frame.Center + 10.0 * tolerance * frame.Tangent;
    locator->FindCellsAlongPlane(plus.data(), frame.Tangent.data(), tolerance, candidates);
    if (candidates->GetNumberOfIds() == 0)
    {
      const Vec minus = frame.Center - 10.0 * tolerance * frame.Tangent;
      locator->FindCellsAlongPlane(minus.data(), frame.Tangent.data(), tolerance, candidates);
    }
  }
  std::vector<CutPoint>                   points;
  std::vector<std::vector<int>>           neighbors;
  std::unordered_map<Edge, int, EdgeHash> intersectionIds;
  std::set<std::pair<int, int>>           cutEdges;
  const auto intersection = [&](vtkIdType a, vtkIdType b, double da, double db)
  {
    double fraction = a == b ? 0.0 : da / (da - db);
    if (std::abs(da) <= tolerance)
    {
      b        = a;
      fraction = 0.0;
    }
    else if (std::abs(db) <= tolerance)
    {
      a        = b;
      fraction = 0.0;
    }
    const Edge key   = Key(a, b);
    auto       found = intersectionIds.find(key);
    if (found != intersectionIds.end())
    {
      return found->second;
    }
    const Vec position = (1.0 - fraction) * Point(mesh->GetPoints(), a) +
      fraction * Point(mesh->GetPoints(), b) - frame.Center;
    const int index = static_cast<int>(points.size());
    points.push_back(
      { Vec2(position.dot(frame.Normal), position.dot(frame.Binormal)), a, b, fraction });
    neighbors.emplace_back();
    intersectionIds.emplace(key, index);
    return index;
  };
  for (vtkIdType j = 0; j < candidates->GetNumberOfIds(); ++j)
  {
    vtkIdType        count;
    const vtkIdType* ids;
    mesh->GetCellPoints(candidates->GetId(j), count, ids);
    if (count != 3)
    {
      continue;
    }
    double distance[3];
    for (int k = 0; k < 3; ++k)
    {
      distance[k] = frame.Tangent.dot(Point(mesh->GetPoints(), ids[k]) - frame.Center);
      if (std::abs(distance[k]) <= tolerance)
      {
        distance[k] = 0.0;
      }
    }
    if (distance[0] == 0.0 && distance[1] == 0.0 && distance[2] == 0.0)
    {
      continue;
    }
    std::set<int> triangleCut;
    for (int k = 0; k < 3; ++k)
    {
      const int l = (k + 1) % 3;
      if (distance[k] == 0.0)
      {
        triangleCut.insert(intersection(ids[k], ids[k], 0.0, 0.0));
      }
      if (distance[k] * distance[l] < 0.0)
      {
        triangleCut.insert(intersection(ids[k], ids[l], distance[k], distance[l]));
      }
    }
    if (triangleCut.size() == 2)
    {
      const int a = *triangleCut.begin();
      const int b = *triangleCut.rbegin();
      if (cutEdges.emplace(std::minmax(a, b)).second)
      {
        neighbors[a].push_back(b);
        neighbors[b].push_back(a);
      }
    }
  }
  Contour           chosen;
  std::vector<char> visited(points.size(), 0);
  for (std::size_t start = 0; start < points.size(); ++start)
  {
    if (visited[start] || neighbors[start].size() != 2)
    {
      continue;
    }
    Contour contour;
    int     previous = -1;
    int     current  = static_cast<int>(start);
    while (!visited[current] && neighbors[current].size() == 2)
    {
      visited[current] = 1;
      contour.Points.push_back(points[current]);
      const auto& adjacent = neighbors[current];
      const int   next     = adjacent[0] == previous ? adjacent[1] : adjacent[0];
      previous             = current;
      current              = next;
    }
    if (current != static_cast<int>(start) || contour.Points.size() < 3 || !ContainsOrigin(contour))
    {
      continue;
    }
    Measure(contour);
    if (contour.Area < 0.0)
    {
      std::reverse(contour.Points.begin(), contour.Points.end());
      Measure(contour);
    }
    if (contour.Area > tolerance * tolerance &&
      (chosen.Points.empty() || contour.Area < chosen.Area))
    {
      chosen = std::move(contour);
    }
  }
  return chosen;
}

bool SampleRadii(const Contour& contour, int count, double tolerance, std::vector<double>& q)
{
  q.assign(static_cast<std::size_t>(count), 0.0);
  for (int j = 0; j < count; ++j)
  {
    const double        angle = 2.0 * Pi * j / count;
    const Vec2          direction(std::cos(angle), std::sin(angle));
    std::vector<double> hits;
    for (std::size_t i = 0; i < contour.Points.size(); ++i)
    {
      const Vec2&  a           = contour.Points[i].Position;
      const Vec2   edge        = contour.Points[(i + 1) % contour.Points.size()].Position - a;
      const double denominator = Cross(direction, edge);
      if (std::abs(denominator) <= tolerance)
      {
        continue;
      }
      const double distance = Cross(a, edge) / denominator;
      const double fraction = Cross(a, direction) / denominator;
      if (distance > tolerance && fraction >= -1e-10 && fraction <= 1.0 + 1e-10)
      {
        hits.push_back(distance);
      }
    }
    std::sort(hits.begin(), hits.end());
    hits.erase(std::unique(hits.begin(), hits.end(),
                 [tolerance](double a, double b) { return std::abs(a - b) <= 10.0 * tolerance; }),
      hits.end());
    if (hits.size() != 1)
    {
      return false;
    }
    q[j] = hits[0] * hits[0];
  }
  return true;
}

void PrepareSections(std::vector<Section>& sections, const std::vector<Branch>& branches,
  vtkPolyData* mesh, vtkStaticCellLocator* locator, int angularSamples, double protection,
  double transition, double tolerance)
{
  vtkSMPTools::For(0, static_cast<vtkIdType>(sections.size()),
    [&](vtkIdType begin, vtkIdType end)
    {
      for (vtkIdType i = begin; i < end; ++i)
      {
        auto&         section = sections[i];
        const Contour contour = CutSection(mesh, locator, section.Basis, tolerance);
        if (contour.Points.empty() ||
          !SampleRadii(contour, angularSamples, tolerance, section.OriginalQ))
        {
          continue;
        }
        section.Valid            = true;
        section.Area             = contour.Area;
        section.Centroid         = contour.Centroid;
        section.Radius           = std::sqrt(contour.Area / Pi);
        const auto& branch       = branches[section.BranchId];
        double      freeDistance = std::numeric_limits<double>::infinity();
        if (!branch.Closed || branch.JunctionBegin || branch.JunctionEnd)
        {
          freeDistance = std::min(section.S - protection * branch.JunctionBeginRadius,
            branch.Arc.back() - section.S - protection * branch.JunctionEndRadius);
        }
        for (const auto& interval : branch.Blanked)
        {
          freeDistance = std::min(
            freeDistance, std::max(interval.first - section.S, section.S - interval.second));
        }
        section.Weight = SmoothStep(freeDistance / (transition * section.Radius));
      }
    });
  // Taper before invalid cross sections and never filter through their gaps.
  for (const auto& branch : branches)
  {
    std::vector<double> invalidPositions;
    for (int index : branch.Sections)
    {
      if (!sections[index].Valid)
      {
        invalidPositions.push_back(sections[index].S);
      }
    }
    for (int index : branch.Sections)
    {
      auto& section = sections[index];
      if (!section.Valid)
      {
        continue;
      }
      double     nearestInvalid = std::numeric_limits<double>::infinity();
      const auto next =
        std::lower_bound(invalidPositions.begin(), invalidPositions.end(), section.S);
      if (next != invalidPositions.end())
      {
        nearestInvalid = *next - section.S;
      }
      if (next != invalidPositions.begin())
      {
        nearestInvalid = std::min(nearestInvalid, section.S - *std::prev(next));
      }
      if (branch.Closed && !invalidPositions.empty())
      {
        nearestInvalid = std::min(nearestInvalid,
          std::min(section.S + branch.Arc.back() - invalidPositions.back(),
            invalidPositions.front() + branch.Arc.back() - section.S));
      }
      section.Weight *= SmoothStep(nearestInvalid / (transition * section.Radius));
    }
  }
}

void Convolve(std::vector<Section>& sections, const std::vector<Branch>& branches,
  int angularSamples, double axialSigma, double circumferentialSigma, bool relative)
{
  std::vector<std::vector<double>> circumferential(sections.size());
  vtkSMPTools::For(0, static_cast<vtkIdType>(sections.size()),
    [&](vtkIdType begin, vtkIdType end)
    {
      for (vtkIdType i = begin; i < end; ++i)
      {
        const auto& section = sections[i];
        if (!section.Valid)
        {
          continue;
        }
        auto& filtered = circumferential[i];
        filtered.resize(angularSamples);
        const double sigma =
          relative ? circumferentialSigma : circumferentialSigma / section.Radius;
        for (int j = 0; j < angularSamples; ++j)
        {
          double sum   = 0.0;
          double total = 0.0;
          for (int k = 0; k < angularSamples; ++k)
          {
            const int    difference = std::abs(j - k);
            const double distance =
              2.0 * Pi * std::min(difference, angularSamples - difference) / angularSamples;
            if (distance > 3.0 * sigma && j != k)
            {
              continue;
            }
            const double weight =
              j == k ? 1.0 : std::exp(-0.5 * distance * distance / (sigma * sigma));
            sum += weight * section.OriginalQ[k];
            total += weight;
          }
          filtered[j] = sum / total;
        }
      }
    });
  vtkSMPTools::For(0, static_cast<vtkIdType>(sections.size()),
    [&](vtkIdType begin, vtkIdType end)
    {
      for (vtkIdType id = begin; id < end; ++id)
      {
        const auto& branch  = branches[sections[id].BranchId];
        const int   count   = static_cast<int>(branch.Sections.size());
        const int   row     = sections[id].BranchRow;
        auto&       section = sections[id];
        if (!section.Valid)
        {
          continue;
        }
        section.FilteredQ  = circumferential[id];
        const double sigma = axialSigma * (relative ? section.Radius : 1.0);
        if (sigma == 0.0)
        {
          continue;
        }
        std::fill(section.FilteredQ.begin(), section.FilteredQ.end(), 0.0);
        double total = 0.0;
        // Expand along each direction until the Gaussian support or a protected gap.
        for (int direction : { -1, 1 })
        {
          const int maximum = branch.Closed ? count / 2 : count;
          for (int offset = direction == -1 ? 0 : 1; offset <= maximum; ++offset)
          {
            if (branch.Closed && count % 2 == 0 && direction == 1 && offset == count / 2)
            {
              break;
            }
            int neighbor = row + direction * offset;
            if (!branch.Closed && (neighbor < 0 || neighbor >= count))
            {
              break;
            }
            neighbor           = (neighbor + count) % count;
            const int other    = branch.Sections[neighbor];
            double    distance = std::abs(section.S - sections[other].S);
            if (branch.Closed)
            {
              distance = std::min(distance, branch.Arc.back() - distance);
            }
            if (!sections[other].Valid || (sections[other].Weight == 0.0 && offset > 0) ||
              distance > 3.0 * sigma)
            {
              break;
            }
            const double weight = std::exp(-0.5 * distance * distance / (sigma * sigma));
            total += weight;
            for (int j = 0; j < angularSamples; ++j)
            {
              section.FilteredQ[j] += weight * circumferential[other][j];
            }
          }
        }
        for (double& value : section.FilteredQ)
        {
          value /= total;
        }
      }
    });
}

std::vector<double> BoundaryDistances(vtkPolyData* triangles)
{
  const auto count = static_cast<std::size_t>(triangles->GetNumberOfPoints());
  std::vector<std::vector<std::pair<vtkIdType, double>>> neighbors(count);
  std::unordered_map<Edge, int, EdgeHash>                edgeCounts;
  vtkIdType                                              n;
  const vtkIdType*                                       ids;
  auto*                                                  cells = triangles->GetPolys();
  for (cells->InitTraversal(); cells->GetNextCell(n, ids);)
  {
    for (vtkIdType j = 0; j < n; ++j)
    {
      const Edge edge = Key(ids[j], ids[(j + 1) % n]);
      if (++edgeCounts[edge] == 1)
      {
        const double length =
          (Point(triangles->GetPoints(), edge.first) - Point(triangles->GetPoints(), edge.second))
            .norm();
        neighbors[edge.first].emplace_back(edge.second, length);
        neighbors[edge.second].emplace_back(edge.first, length);
      }
    }
  }
  std::vector<double> distance(count, std::numeric_limits<double>::infinity());
  using Entry = std::pair<double, vtkIdType>;
  std::priority_queue<Entry, std::vector<Entry>, std::greater<Entry>> queue;
  for (const auto& edge : edgeCounts)
  {
    if (edge.second != 2)
    {
      for (vtkIdType id : { edge.first.first, edge.first.second })
      {
        distance[id] = 0.0;
        queue.emplace(0.0, id);
      }
    }
  }
  for (std::size_t id = 0; id < count; ++id)
  {
    if (neighbors[id].empty())
    {
      distance[id] = 0.0;
    }
  }
  while (!queue.empty())
  {
    const auto entry = queue.top();
    queue.pop();
    if (entry.first > distance[entry.second])
    {
      continue;
    }
    for (const auto& adjacent : neighbors[entry.second])
    {
      const double candidate = entry.first + adjacent.second;
      if (candidate < distance[adjacent.first])
      {
        distance[adjacent.first] = candidate;
        queue.emplace(candidate, adjacent.first);
      }
    }
  }
  return distance;
}

std::vector<VertexMapping> MapVertices(vtkPoints* points, const std::vector<Branch>& branches,
  const std::vector<Section>& sections, const std::vector<double>& boundaryDistance,
  double protection, double transition)
{
  vtkNew<vtkPolyData> segments;
  vtkNew<vtkPoints>   segmentPoints;
  segmentPoints->SetDataTypeToDouble();
  vtkNew<vtkCellArray>             segmentCells;
  std::vector<std::pair<int, int>> segmentBranch;
  for (std::size_t b = 0; b < branches.size(); ++b)
  {
    const auto& branch = branches[b];
    for (std::size_t j = 1; j < branch.Points.size(); ++j)
    {
      vtkIdType ids[2] = { segmentPoints->InsertNextPoint(branch.Points[j - 1].data()),
        segmentPoints->InsertNextPoint(branch.Points[j].data()) };
      segmentCells->InsertNextCell(2, ids);
      segmentBranch.emplace_back(static_cast<int>(b), static_cast<int>(j - 1));
    }
  }
  segments->SetPoints(segmentPoints);
  segments->SetLines(segmentCells);
  segments->BuildCells();
  vtkNew<vtkStaticCellLocator> locator;
  locator->SetDataSet(segments);
  locator->BuildLocator();
  std::vector<VertexMapping> mappings(static_cast<std::size_t>(points->GetNumberOfPoints()));
  vtkSMPTools::For(0, points->GetNumberOfPoints(),
    [&](vtkIdType begin, vtkIdType end)
    {
      vtkNew<vtkGenericCell> cell;
      for (vtkIdType id = begin; id < end; ++id)
      {
        const Vec point = Point(points, id);
        Vec       closest;
        vtkIdType cellId;
        int       subId;
        double    distance2;
        locator->FindClosestPoint(point.data(), closest.data(), cell, cellId, subId, distance2);
        if (cellId < 0)
        {
          continue;
        }
        auto& mapping          = mappings[id];
        mapping.BranchId       = segmentBranch[cellId].first;
        const int    segmentId = segmentBranch[cellId].second;
        const auto&  branch    = branches[mapping.BranchId];
        const double arc = branch.Arc[segmentId] + (closest - branch.Points[segmentId]).norm();
        const double step =
          branch.Arc.back() / (branch.Closed ? branch.Sections.size() : branch.Sections.size() - 1);
        const int lower =
          std::min(static_cast<int>(arc / step), static_cast<int>(branch.Sections.size()) - 2);
        mapping.Fraction = (arc - lower * step) / step;
        mapping.Lower    = branch.Sections[lower];
        mapping.Upper    = branch.Sections[lower + 1];
        if (branch.Closed && arc >= (branch.Sections.size() - 1) * step)
        {
          mapping.Lower    = branch.Sections.back();
          mapping.Upper    = branch.Sections.front();
          mapping.Fraction = (arc - (branch.Sections.size() - 1) * step) / step;
        }
        const auto& a     = sections[mapping.Lower];
        const auto& b     = sections[mapping.Upper];
        Frame       frame = BranchFrame(branch, arc);
        frame.Normal =
          (1.0 - mapping.Fraction) * a.Basis.Normal + mapping.Fraction * b.Basis.Normal;
        frame.Normal -= frame.Tangent * frame.Normal.dot(frame.Tangent);
        frame.Normal.normalize();
        frame.Binormal = frame.Tangent.cross(frame.Normal);
        Vec radial     = point - closest;
        radial -= frame.Tangent * radial.dot(frame.Tangent);
        mapping.Radius = radial.norm();
        if (mapping.Radius <= 0.0 || !a.Valid || !b.Valid)
        {
          continue;
        }
        mapping.Direction = radial / mapping.Radius;
        mapping.Angle     = std::atan2(radial.dot(frame.Binormal), radial.dot(frame.Normal));
        if (mapping.Angle < 0.0)
        {
          mapping.Angle += 2.0 * Pi;
        }
        const double radius = (1.0 - mapping.Fraction) * a.Radius + mapping.Fraction * b.Radius;
        mapping.Weight      = ((1.0 - mapping.Fraction) * a.Weight + mapping.Fraction * b.Weight) *
          SmoothStep(boundaryDistance[id] / (transition * radius));
        double freeDistance = std::numeric_limits<double>::infinity();
        if (!branch.Closed || branch.JunctionBegin || branch.JunctionEnd)
        {
          freeDistance = std::min(arc - protection * branch.JunctionBeginRadius,
            branch.Arc.back() - arc - protection * branch.JunctionEndRadius);
        }
        for (const auto& interval : branch.Blanked)
        {
          freeDistance =
            std::min(freeDistance, std::max(interval.first - arc, arc - interval.second));
        }
        mapping.Weight = std::min(mapping.Weight, SmoothStep(freeDistance / (transition * radius)));
      }
    });
  return mappings;
}

double InterpolateQ(
  const std::vector<Section>& sections, const VertexMapping& mapping, bool filtered)
{
  const auto sample = [&](int index)
  {
    const auto&  q          = filtered ? sections[index].FilteredQ : sections[index].OriginalQ;
    const double coordinate = mapping.Angle * q.size() / (2.0 * Pi);
    const int    lower      = static_cast<int>(coordinate) % static_cast<int>(q.size());
    const double alpha      = coordinate - std::floor(coordinate);
    return (1.0 - alpha) * q[lower] + alpha * q[(lower + 1) % q.size()];
  };
  return (1.0 - mapping.Fraction) * sample(mapping.Lower) +
    mapping.Fraction * sample(mapping.Upper);
}

struct Constraint
{
  std::vector<std::pair<vtkIdType, Vec>> Gradients;
  Vec                                    Error         = Vec::Zero();
  double                                 AreaError     = 0.0;
  double                                 CentroidError = 0.0;
  bool                                   Valid         = false;
};

Constraint SectionConstraint(const Section& section, vtkPolyData* mesh,
  vtkStaticCellLocator* locator, const std::vector<VertexMapping>& mappings, double tolerance)
{
  Constraint    constraint;
  const Contour contour = CutSection(mesh, locator, section.Basis, tolerance);
  if (contour.Points.empty())
  {
    return constraint;
  }
  constraint.Valid         = true;
  constraint.AreaError     = std::abs(contour.Area / section.Area - 1.0);
  constraint.CentroidError = (contour.Centroid - section.Centroid).norm() / section.Radius;
  constraint.Error[0]      = (section.Area - contour.Area) / section.Area;
  constraint.Error.tail<2>() =
    contour.Area * (section.Centroid - contour.Centroid) / (section.Area * section.Radius);
  std::map<vtkIdType, Vec> gradients;
  for (std::size_t j = 0; j < contour.Points.size(); ++j)
  {
    const auto& point   = contour.Points[j];
    const Vec2& current = point.Position;
    const Vec2& previous =
      contour.Points[(j + contour.Points.size() - 1) % contour.Points.size()].Position;
    const Vec2&  next = contour.Points[(j + 1) % contour.Points.size()].Position;
    const Vec2   areaGradient(0.5 * (next.y() - previous.y()), 0.5 * (previous.x() - next.x()));
    const double crosses = Cross(previous, current) + Cross(current, next);
    const Vec2   xMomentGradient((crosses + (current.x() + next.x()) * next.y() -
                                 (previous.x() + current.x()) * previous.y()) /
          6.0,
        ((previous.x() + current.x()) * previous.x() - (current.x() + next.x()) * next.x()) / 6.0);
    const Vec2   yMomentGradient(
      ((current.y() + next.y()) * next.y() - (previous.y() + current.y()) * previous.y()) / 6.0,
      (crosses + (previous.y() + current.y()) * previous.x() -
        (current.y() + next.y()) * next.x()) /
        6.0);
    for (int endpoint = 0; endpoint < (point.A == point.B ? 1 : 2); ++endpoint)
    {
      const vtkIdType id      = endpoint == 0 ? point.A : point.B;
      const auto&     mapping = mappings[id];
      if (mapping.Weight == 0.0)
      {
        continue;
      }
      Vec derivative = mapping.Direction;
      if (point.A != point.B)
      {
        const Vec    edge = Point(mesh->GetPoints(), point.B) - Point(mesh->GetPoints(), point.A);
        const double denominator = section.Basis.Tangent.dot(edge);
        if (std::abs(denominator) <= tolerance)
        {
          continue;
        }
        derivative -= edge * (section.Basis.Tangent.dot(derivative) / denominator);
        derivative *= endpoint == 0 ? 1.0 - point.Fraction : point.Fraction;
      }
      const Vec2 planar(
        derivative.dot(section.Basis.Normal), derivative.dot(section.Basis.Binormal));
      Vec gradient;
      gradient[0] = areaGradient.dot(planar) / section.Area;
      gradient[1] = (xMomentGradient - section.Centroid.x() * areaGradient).dot(planar) /
        (section.Area * section.Radius);
      gradient[2] = (yMomentGradient - section.Centroid.y() * areaGradient).dot(planar) /
        (section.Area * section.Radius);
      auto inserted = gradients.emplace(id, Vec::Zero());
      inserted.first->second += mapping.Weight * gradient;
    }
  }
  for (const auto& entry : gradients)
  {
    constraint.Gradients.push_back(entry);
  }
  return constraint;
}

bool ApplyDisplacements(vtkPolyData* original, vtkPoints* current,
  const std::vector<VertexMapping>& mappings, const std::vector<double>& displacement)
{
  std::vector<Vec> trial(mappings.size());
  double           scale = 1.0;
  for (int attempt = 0; attempt < 16; ++attempt)
  {
    vtkSMPTools::For(0, current->GetNumberOfPoints(),
      [&](vtkIdType begin, vtkIdType end)
      {
        for (vtkIdType id = begin; id < end; ++id)
        {
          trial[id] = Point(current, id) + scale * displacement[id] * mappings[id].Direction;
        }
      });
    bool             valid = true;
    vtkIdType        n;
    const vtkIdType* ids;
    auto*            cells = original->GetPolys();
    for (cells->InitTraversal(); valid && cells->GetNextCell(n, ids);)
    {
      const Vec a = Point(original->GetPoints(), ids[0]);
      const Vec reference =
        (Point(original->GetPoints(), ids[1]) - a).cross(Point(original->GetPoints(), ids[2]) - a);
      const Vec normal = (trial[ids[1]] - trial[ids[0]]).cross(trial[ids[2]] - trial[ids[0]]);
      valid            = normal.allFinite() &&
        (reference.squaredNorm() == 0.0 || normal.dot(reference) > 1e-8 * reference.squaredNorm());
    }
    if (valid)
    {
      for (vtkIdType id = 0; id < current->GetNumberOfPoints(); ++id)
      {
        current->SetPoint(id, trial[id].data());
      }
      current->Modified();
      return true;
    }
    scale *= 0.5;
  }
  return false;
}

double ProjectConstraints(const std::vector<Section>& sections, vtkPolyData* original,
  vtkPolyData* working, const std::vector<VertexMapping>& mappings, double geometricTolerance,
  double constraintTolerance, vtkAlgorithm* algorithm)
{
  vtkNew<vtkStaticCellLocator> locator;
  locator->SetDataSet(working);
  double maximumError = 0.0;
  for (int iteration = 0; iteration < 40; ++iteration)
  {
    if (algorithm->CheckAbort())
    {
      break;
    }
    working->Modified();
    locator->BuildLocator();
    std::vector<Constraint> constraints(sections.size());
    vtkSMPTools::For(0, static_cast<vtkIdType>(sections.size()),
      [&](vtkIdType begin, vtkIdType end)
      {
        for (vtkIdType j = begin; j < end; ++j)
        {
          if (sections[j].Valid)
          {
            constraints[j] =
              SectionConstraint(sections[j], working, locator, mappings, geometricTolerance);
          }
        }
      });
    maximumError = 0.0;
    for (std::size_t j = 0; j < sections.size(); ++j)
    {
      if (sections[j].Valid)
      {
        maximumError = std::max(maximumError,
          constraints[j].Valid ? std::max(constraints[j].AreaError, constraints[j].CentroidError)
                               : 1.0);
      }
    }
    if (maximumError <= constraintTolerance || iteration == 39)
    {
      break;
    }
    // Adjacent sections share vertices, especially on coarse meshes. Solve their
    // linearized constraints together and take the least-norm radial step.
    // Smoothing itself is produced by the explicit Gaussian convolution passes.
    const Eigen::Index                  rows = static_cast<Eigen::Index>(3 * constraints.size());
    Eigen::VectorXd                     residual = Eigen::VectorXd::Zero(rows);
    std::vector<Eigen::Triplet<double>> entries;
    for (std::size_t j = 0; j < constraints.size(); ++j)
    {
      const auto& constraint = constraints[j];
      if (!constraint.Valid)
      {
        continue;
      }
      residual.segment<3>(3 * j) = constraint.Error;
      for (const auto& entry : constraint.Gradients)
      {
        for (int component = 0; component < 3; ++component)
        {
          entries.emplace_back(static_cast<int>(3 * j + component), static_cast<int>(entry.first),
            entry.second[component]);
        }
      }
    }
    Eigen::SparseMatrix<double> jacobian(rows, static_cast<Eigen::Index>(mappings.size()));
    jacobian.setFromTriplets(entries.begin(), entries.end());
    Eigen::SparseMatrix<double> normal = jacobian * jacobian.transpose();
    for (Eigen::Index row = 0; row < rows; ++row)
    {
      const double diagonal = normal.coeff(row, row);
      normal.coeffRef(row, row) += diagonal > 0.0 ? diagonal * 1e-10 : 1.0;
    }
    normal.makeCompressed();
    Eigen::SimplicialLDLT<Eigen::SparseMatrix<double>> solver;
    solver.compute(normal);
    if (solver.info() != Eigen::Success)
    {
      break;
    }
    const Eigen::VectorXd correctionVector = jacobian.transpose() * solver.solve(residual);
    if (solver.info() != Eigen::Success || !correctionVector.allFinite())
    {
      break;
    }
    std::vector<double> correction(
      correctionVector.data(), correctionVector.data() + correctionVector.size());
    double scale = 1.0;
    for (std::size_t id = 0; id < mappings.size(); ++id)
    {
      correction[id] *= mappings[id].Weight;
      if (std::abs(correction[id]) > 0.2 * mappings[id].Radius)
      {
        scale = std::min(scale, 0.2 * mappings[id].Radius / std::abs(correction[id]));
      }
    }
    for (double& value : correction)
    {
      value *= scale;
    }
    if (!ApplyDisplacements(original, working->GetPoints(), mappings, correction))
    {
      break;
    }
  }
  return maximumError;
}

vtkDoubleArray* AddDoubleArray(
  vtkPointData* data, const char* name, vtkIdType count, int components = 1)
{
  vtkNew<vtkDoubleArray> array;
  array->SetName(name);
  array->SetNumberOfComponents(components);
  array->SetNumberOfTuples(count);
  data->AddArray(array);
  return array;
}

void WriteDiagnostics(const std::vector<Section>& sections, vtkPolyData* working,
  vtkPolyData* diagnostic, double geometricTolerance, double constraintTolerance)
{
  const vtkIdType   count = static_cast<vtkIdType>(sections.size());
  vtkNew<vtkPoints> points;
  points->SetDataTypeToDouble();
  vtkNew<vtkCellArray> vertices;
  diagnostic->Initialize();
  auto* data             = diagnostic->GetPointData();
  auto* branch           = AddDoubleArray(data, "BranchId", count);
  auto* arc              = AddDoubleArray(data, "Abscissa", count);
  auto* weight           = AddDoubleArray(data, "SmoothingWeight", count);
  auto* sourceArea       = AddDoubleArray(data, "OriginalArea", count);
  auto* outputArea       = AddDoubleArray(data, "SmoothedArea", count);
  auto* areaError        = AddDoubleArray(data, "AreaRelativeChange", count);
  auto* centroidError    = AddDoubleArray(data, "CentroidShiftOverRadius", count);
  auto* originalCentroid = AddDoubleArray(data, "OriginalCentroid", count, 3);
  auto* outputCentroid   = AddDoubleArray(data, "SmoothedCentroid", count, 3);
  auto* valid            = AddDoubleArray(data, "SectionValid", count);
  auto* satisfied        = AddDoubleArray(data, "ConstraintSatisfied", count);
  vtkNew<vtkStaticCellLocator> locator;
  locator->SetDataSet(working);
  locator->BuildLocator();
  for (vtkIdType id = 0; id < count; ++id)
  {
    const auto& section = sections[id];
    points->InsertNextPoint(section.Basis.Center.data());
    vertices->InsertNextCell(1, &id);
    branch->SetValue(id, section.BranchId);
    arc->SetValue(id, section.S);
    weight->SetValue(id, section.Weight);
    sourceArea->SetValue(id, section.Area);
    valid->SetValue(id, section.Valid);
    const Contour contour =
      section.Valid ? CutSection(working, locator, section.Basis, geometricTolerance) : Contour{};
    const double areaChange = contour.Points.empty() ? std::numeric_limits<double>::quiet_NaN()
                                                     : contour.Area / section.Area - 1.0;
    const double shift      = contour.Points.empty()
           ? std::numeric_limits<double>::quiet_NaN()
           : (contour.Centroid - section.Centroid).norm() / section.Radius;
    outputArea->SetValue(id, contour.Area);
    areaError->SetValue(id, areaChange);
    centroidError->SetValue(id, shift);
    satisfied->SetValue(id,
      section.Valid && std::isfinite(areaChange) && std::isfinite(shift) &&
        std::abs(areaChange) <= constraintTolerance && shift <= constraintTolerance);
    const Vec originalPosition = section.Basis.Center +
      section.Centroid.x() * section.Basis.Normal + section.Centroid.y() * section.Basis.Binormal;
    const Vec outputPosition = section.Basis.Center + contour.Centroid.x() * section.Basis.Normal +
      contour.Centroid.y() * section.Basis.Binormal;
    originalCentroid->SetTuple(id, originalPosition.data());
    outputCentroid->SetTuple(id, outputPosition.data());
  }
  diagnostic->SetPoints(points);
  diagnostic->SetVerts(vertices);
}

} // namespace

vtkSHYXVesselSmoothing::vtkSHYXVesselSmoothing()
{
  this->SetNumberOfInputPorts(2);
  this->SetNumberOfOutputPorts(2);
}

void vtkSHYXVesselSmoothing::SetCenterlineConnection(vtkAlgorithmOutput* input)
{
  this->SetInputConnection(1, input);
}

int vtkSHYXVesselSmoothing::FillInputPortInformation(int, vtkInformation* info)
{
  info->Set(vtkAlgorithm::INPUT_REQUIRED_DATA_TYPE(), "vtkPolyData");
  return 1;
}

void vtkSHYXVesselSmoothing::PrintSelf(ostream& os, vtkIndent indent)
{
  this->Superclass::PrintSelf(os, indent);
  os << indent << "AxialSigma: " << this->AxialSigma << '\n';
  os << indent << "CircumferentialSigma: " << this->CircumferentialSigma << '\n';
  os << indent << "ScaleByLocalRadius: " << this->ScaleByLocalRadius << '\n';
  os << indent << "SectionSpacing: " << this->SectionSpacing << '\n';
  os << indent << "AngularSamples: " << this->AngularSamples << '\n';
  os << indent << "JunctionProtectionRadius: " << this->JunctionProtectionRadius << '\n';
  os << indent << "TransitionRadius: " << this->TransitionRadius << '\n';
  os << indent << "ConstraintTolerance: " << this->ConstraintTolerance << '\n';
}

int vtkSHYXVesselSmoothing::RequestData(
  vtkInformation*, vtkInformationVector** inputVector, vtkInformationVector* outputVector)
{
  auto* input      = vtkPolyData::GetData(inputVector[0], 0);
  auto* centerline = vtkPolyData::GetData(inputVector[1], 0);
  auto* output     = vtkPolyData::GetData(outputVector, 0);
  auto* diagnostic = vtkPolyData::GetData(outputVector, 1);
  output->Initialize();
  diagnostic->Initialize();
  if (!input || !centerline || !input->GetPoints() ||
    input->GetNumberOfPolys() + input->GetNumberOfStrips() == 0 ||
    centerline->GetNumberOfLines() == 0)
  {
    vtkErrorMacro("A polygonal vessel surface and existing centerline polylines are required.");
    return 0;
  }
  for (double parameter : { this->AxialSigma, this->CircumferentialSigma, this->SectionSpacing,
         this->JunctionProtectionRadius, this->TransitionRadius, this->ConstraintTolerance })
  {
    if (!std::isfinite(parameter))
    {
      vtkErrorMacro("Smoothing parameters must be finite.");
      return 0;
    }
  }
  try
  {
    for (auto* mesh : { input, centerline })
    {
      for (vtkIdType id = 0; id < mesh->GetNumberOfPoints(); ++id)
      {
        if (!Point(mesh->GetPoints(), id).allFinite())
        {
          vtkErrorMacro("Surface and centerline coordinates must be finite.");
          return 0;
        }
      }
    }
    vtkNew<vtkTriangleFilter> triangulate;
    triangulate->SetInputData(input);
    triangulate->PassLinesOff();
    triangulate->PassVertsOff();
    triangulate->Update();
    auto* original = triangulate->GetOutput();
    original->BuildCells();
    vtkNew<vtkStaticCellLocator> locator;
    locator->SetDataSet(original);
    locator->BuildLocator();
    const double tolerance =
      std::max(input->GetLength() * 1e-10, std::numeric_limits<double>::epsilon());
    auto branches = BuildBranches(centerline, locator);
    if (branches.empty())
    {
      vtkErrorMacro("The supplied centerline contains no nonzero-length branches.");
      return 0;
    }
    auto sections = MakeSections(branches, this->SectionSpacing);
    PrepareSections(sections, branches, original, locator, this->AngularSamples,
      this->JunctionProtectionRadius, this->TransitionRadius, tolerance);
    this->UpdateProgress(0.25);
    if (this->CheckAbort())
    {
      return 0;
    }
    const auto validCount = std::count_if(sections.begin(), sections.end(),
      [](const Section& section) { return section.Valid && section.Weight > 0.0; });
    if (validCount == 0)
    {
      vtkWarningMacro("No movable star-shaped sections were found. Check the centerline coverage "
                      "and junction protection distance.");
    }
    Convolve(sections, branches, this->AngularSamples, this->AxialSigma, this->CircumferentialSigma,
      this->ScaleByLocalRadius);
    const auto        distances = BoundaryDistances(original);
    const auto        mappings  = MapVertices(input->GetPoints(), branches, sections, distances,
              this->JunctionProtectionRadius, this->TransitionRadius);
    vtkNew<vtkPoints> points;
    points->SetDataTypeToDouble();
    points->SetNumberOfPoints(input->GetNumberOfPoints());
    std::vector<double> displacement(mappings.size(), 0.0);
    for (vtkIdType id = 0; id < input->GetNumberOfPoints(); ++id)
    {
      points->SetPoint(id, Point(input->GetPoints(), id).data());
      if (mappings[id].Weight > 0.0)
      {
        displacement[id] = mappings[id].Weight *
          (std::sqrt(InterpolateQ(sections, mappings[id], true)) -
            std::sqrt(InterpolateQ(sections, mappings[id], false)));
      }
    }
    vtkNew<vtkPolyData> working;
    working->ShallowCopy(original);
    working->SetPoints(points);
    working->BuildCells();
    if (!ApplyDisplacements(original, points, mappings, displacement))
    {
      vtkWarningMacro(
        "No radial smoothing step could be applied while preserving triangle orientation.");
    }
    this->UpdateProgress(0.55);
    if (this->CheckAbort())
    {
      return 0;
    }
    const double error = ProjectConstraints(
      sections, original, working, mappings, tolerance, this->ConstraintTolerance, this);
    if (this->CheckAbort())
    {
      return 0;
    }
    if (error > this->ConstraintTolerance)
    {
      vtkWarningMacro("Section constraints reached residual "
        << error << ", requested " << this->ConstraintTolerance
        << ". Inspect Section diagnostics / ConstraintSatisfied.");
    }
    output->ShallowCopy(input);
    output->SetPoints(points);
    output->GetPointData()->SetNormals(nullptr);
    output->GetCellData()->SetNormals(nullptr);
    auto* weights =
      AddDoubleArray(output->GetPointData(), "VesselSmoothingWeight", points->GetNumberOfPoints());
    auto* moved = AddDoubleArray(
      output->GetPointData(), "VesselRadialDisplacement", points->GetNumberOfPoints());
    for (vtkIdType id = 0; id < points->GetNumberOfPoints(); ++id)
    {
      weights->SetValue(id, mappings[id].Weight);
      moved->SetValue(
        id, (Point(points, id) - Point(input->GetPoints(), id)).dot(mappings[id].Direction));
    }
    WriteDiagnostics(sections, working, diagnostic, tolerance, this->ConstraintTolerance);
    this->UpdateProgress(1.0);
    return 1;
  }
  catch (const std::exception& exception)
  {
    vtkErrorMacro("Vessel smoothing failed: " << exception.what());
    return 0;
  }
}
VTK_ABI_NAMESPACE_END
