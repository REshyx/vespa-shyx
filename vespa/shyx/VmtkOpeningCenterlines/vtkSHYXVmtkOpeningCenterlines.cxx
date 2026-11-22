#include "vtkSHYXVmtkOpeningCenterlines.h"

#include "vtkSHYXVmtkCenterlineAdapter.h"
#include "vtkSHYXVmtkTimingLog.h"
#include "vtkSHYXVmtkCGALDelaunay.h"
#include "vtkSHYXVmtkExtraScheduling.h"
#include "vtkSHYXVmtkInnerSeedPaths.h"
#include "vtkvmtkCenterlineAttributesFilter.h"
#include "vtkvmtkCenterlineBranchExtractor.h"
#include "vtkvmtkCenterlineGeometry.h"
#include "vtkvmtkPolyDataNetworkExtraction.h"

#include <vtkAppendPolyData.h>
#include <vtkCell.h>
#include <vtkCellData.h>
#include <vtkCleanPolyData.h>
#include <vtkDataArray.h>
#include <vtkDataArraySelection.h>
#include <vtkDoubleArray.h>
#include <vtkIdTypeArray.h>
#include <vtkDataObject.h>
#include <vtkInformation.h>
#include <vtkInformationVector.h>
#include <vtkIntArray.h>
#include <vtkMath.h>
#include <vtkNew.h>
#include <vtkObjectFactory.h>
#include <vtkOutputWindow.h>
#include <vtkPointData.h>
#include <vtkPoints.h>
#include <vtkPolyData.h>
#include <vtkPolyDataConnectivityFilter.h>
#include <vtkSMPTools.h>
#include <vtkTriangle.h>
#include <vtkIdList.h>
#include <vtksys/SystemInformation.hxx>
#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <iomanip>
#include <limits>
#include <locale>
#include <set>
#include <sstream>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

VTK_ABI_NAMESPACE_BEGIN

vtkStandardNewMacro(vtkSHYXVmtkOpeningCenterlines);

namespace
{
constexpr const char kRadiusArrayName[] = "MaximumInscribedSphereRadius";

std::optional<std::uint64_t> AvailableMemoryBytes()
{
  vtksys::SystemInformation information;
  // These methods report KiB; "GetHostMemoryAvailable" is the total allowance,
  // not currently free RAM. Subtract actual host usage instead.
  const auto total = information.GetHostMemoryTotal();
  const auto used = information.GetHostMemoryUsed();
  if (total <= 0 || used < 0 || used > total)
    return std::nullopt;
  auto available = total - used;
  const auto processLimit = information.GetProcMemoryAvailable();
  const auto processUsed = information.GetProcMemoryUsed();
  if (processLimit > 0 && processUsed >= 0)
    available = (std::min)(available, (std::max)(0LL, processLimit - processUsed));
  return static_cast<std::uint64_t>(available) * 1024;
}

bool CopyIfNonEmpty(vtkPolyData* dst, vtkPolyData* src)
{
  if (!dst || !src || src->GetNumberOfCells() == 0)
  {
    return false;
  }
  dst->ShallowCopy(src);
  return true;
}

} // namespace

void vtkSHYXVmtkOpeningCenterlines::ClearAllArrays(vtkDataArraySelection* sel)
{
  if (!sel)
  {
    return;
  }
  for (int j = sel->GetNumberOfArrays() - 1; j >= 0; --j)
  {
    const char* nm = sel->GetArrayName(j);
    if (nm)
    {
      sel->RemoveArrayByName(nm);
    }
  }
}

void vtkSHYXVmtkOpeningCenterlines::InvalidateInletSelectionIfOpeningThresholdChanged()
{
  vtkInformation* ai = this->GetInputArrayInformation(0);
  std::string arrayTag = "|";
  if (ai && ai->Has(vtkDataObject::FIELD_NAME()))
  {
    const char* nm = ai->Get(vtkDataObject::FIELD_NAME());
    arrayTag += nm ? nm : "";
  }
  arrayTag += "|";
  if (ai && ai->Has(vtkDataObject::FIELD_ASSOCIATION()))
  {
    arrayTag += std::to_string(ai->Get(vtkDataObject::FIELD_ASSOCIATION()));
  }
  const std::string fp = arrayTag;
  // First RequestData after construction (including pvsm restore): cache the
  // array fingerprint only. Clearing here would wipe InletStatus / ExcludedStatus
  // that Server Manager already pushed from the state file.
  if (this->CachedOpeningThresholdFingerprint.empty())
  {
    this->CachedOpeningThresholdFingerprint = fp;
    return;
  }
  if (fp != this->CachedOpeningThresholdFingerprint)
  {
    ClearAllArrays(this->InletSelection);
    ClearAllArrays(this->ExcludedOpeningSelection);
    this->ExtraRoles.clear();
    this->CachedOpeningThresholdFingerprint = fp;
    this->InletSelection->Modified();
    this->ExcludedOpeningSelection->Modified();
    this->Modified();
  }
}

namespace
{
double TupleMagnitude(vtkDataArray* arr, vtkIdType tupleIdx)
{
  if (!arr || tupleIdx < 0 || tupleIdx >= arr->GetNumberOfTuples())
  {
    return 0.0;
  }
  const int nc = arr->GetNumberOfComponents();
  if (nc <= 0)
  {
    return 0.0;
  }
  if (nc == 1)
  {
    return arr->GetTuple1(tupleIdx);
  }
  double sum = 0.0;
  for (int c = 0; c < nc; ++c)
  {
    const double v = arr->GetComponent(tupleIdx, c);
    sum += v * v;
  }
  return std::sqrt(sum);
}

/** vtkPolyDataConnectivityFilter output only keeps vertices used by extracted cells (unused points dropped). */
vtkIdType ReadTupleAsPointId(vtkDataArray* arr, vtkIdType i)
{
  if (!arr || i < 0 || i >= arr->GetNumberOfTuples())
  {
    return -1;
  }
  return static_cast<vtkIdType>(std::llround(arr->GetTuple1(i)));
}

vtkDataArray* GetOriginalPointIds(vtkPolyData* pd)
{
  if (!pd)
  {
    return nullptr;
  }
  vtkDataArray* a =
    vtkDataArray::SafeDownCast(pd->GetPointData()->GetAbstractArray("OriginalPointIds"));
  if (a && a->GetNumberOfTuples() == pd->GetNumberOfPoints() && a->GetNumberOfComponents() == 1)
  {
    return a;
  }
  return nullptr;
}

vtkDataArray* GetOriginalCellIds(vtkPolyData* pd)
{
  if (!pd)
  {
    return nullptr;
  }
  vtkDataArray* a =
    vtkDataArray::SafeDownCast(pd->GetCellData()->GetAbstractArray("OriginalCellIds"));
  if (a && a->GetNumberOfTuples() == pd->GetNumberOfCells() && a->GetNumberOfComponents() == 1)
  {
    return a;
  }
  return nullptr;
}

bool CollectCellsByScalarGreaterThan(vtkPolyData* pd, vtkDataArray* arrOnField, bool fieldIsPoints,
  double lowerExclusive, std::set<vtkIdType>& selected)
{
  selected.clear();
  if (!pd || !arrOnField)
  {
    return false;
  }

  const vtkIdType nCells = pd->GetNumberOfCells();
  const vtkIdType nPts = pd->GetNumberOfPoints();
  if (fieldIsPoints)
  {
    if (arrOnField->GetNumberOfTuples() != nPts)
    {
      return false;
    }
  }
  else if (arrOnField->GetNumberOfTuples() != nCells)
  {
    return false;
  }

  auto passesThreshold = [&](vtkIdType tupleIdx) -> bool {
    const double m = TupleMagnitude(arrOnField, tupleIdx);
    return m > lowerExclusive;
  };

  if (!fieldIsPoints)
  {
    for (vtkIdType cid = 0; cid < nCells; ++cid)
    {
      if (passesThreshold(cid))
      {
        selected.insert(cid);
      }
    }
    return true;
  }

  vtkIdType nptsCorner;
  const vtkIdType* pids;
  for (vtkIdType cid = 0; cid < nCells; ++cid)
  {
    pd->GetCellPoints(cid, nptsCorner, pids);
    bool anyPass = false;
    for (vtkIdType k = 0; k < nptsCorner; ++k)
    {
      anyPass = anyPass || passesThreshold(pids[k]);
    }
    if (anyPass)
    {
      selected.insert(cid);
    }
  }
  return true;
}

bool ExtractSelectedCells(vtkPolyData* input, const std::set<vtkIdType>& selectedCells,
  vtkPolyData* outMesh, vtkIdTypeArray* originalPointIds, vtkIdTypeArray* originalCellIds)
{
  outMesh->Initialize();
  originalPointIds->Initialize();
  originalPointIds->SetName("OriginalPointIds");
  originalPointIds->SetNumberOfComponents(1);
  originalCellIds->Initialize();
  originalCellIds->SetName("OriginalCellIds");
  originalCellIds->SetNumberOfComponents(1);

  if (!input || selectedCells.empty())
  {
    return false;
  }

  vtkPoints* inPts = input->GetPoints();
  if (!inPts)
  {
    return false;
  }

  std::unordered_map<vtkIdType, vtkIdType> oldToNew;
  vtkNew<vtkPoints> pts;
  vtkNew<vtkCellArray> polys;

  for (vtkIdType cid : selectedCells)
  {
    if (cid < 0 || cid >= input->GetNumberOfCells())
    {
      continue;
    }
    vtkIdType npts;
    const vtkIdType* pids;
    input->GetCellPoints(cid, npts, pids);
    vtkNew<vtkIdList> newIds;
    newIds->SetNumberOfIds(npts);
    for (vtkIdType k = 0; k < npts; ++k)
    {
      const vtkIdType oldPid = pids[k];
      vtkIdType newPid = -1;
      const auto it = oldToNew.find(oldPid);
      if (it != oldToNew.end())
      {
        newPid = it->second;
      }
      else
      {
        double x[3];
        inPts->GetPoint(oldPid, x);
        newPid = pts->InsertNextPoint(x);
        originalPointIds->InsertNextValue(oldPid);
        oldToNew.insert({ oldPid, newPid });
      }
      newIds->SetId(k, newPid);
    }
    polys->InsertNextCell(newIds);
    originalCellIds->InsertNextValue(cid);
  }

  outMesh->SetPoints(pts);
  outMesh->SetPolys(polys);
  outMesh->GetPointData()->AddArray(originalPointIds);
  outMesh->GetCellData()->AddArray(originalCellIds);
  return outMesh->GetNumberOfCells() > 0;
}

struct OpeningRegion
{
  vtkIdType Seed = -1;
  vtkIdType PointCount = 0;
  vtkIdType ScalarCount = 0;
  std::array<double, 3> Centroid = { 0.0, 0.0, 0.0 };
  std::array<double, 3> Normal = { 0.0, 0.0, 0.0 };
  double Radius = 0.0;
  double Area = 0.0;
  double ScalarSum = 0.0;
  double BestDistance = std::numeric_limits<double>::infinity();
};

std::vector<OpeningRegion> ComputeOpeningRegions(vtkPolyData* labeled, vtkDataArray* regionIds,
  vtkDataArray* originalPoints, vtkDataArray* originalCells, vtkDataArray* threshold,
  bool pointScalars, int numberOfRegions)
{
  std::vector<OpeningRegion> regions(numberOfRegions);
  const auto regionOf = [&](vtkIdType point) {
    return static_cast<int>(std::llround(regionIds->GetTuple1(point)));
  };
  // Each region receives values in the same encounter order as the old per-region scans.
  for (vtkIdType point = 0; point < labeled->GetNumberOfPoints(); ++point)
  {
    auto& region = regions[regionOf(point)];
    double coordinate[3];
    labeled->GetPoint(point, coordinate);
    for (int axis = 0; axis < 3; ++axis)
    {
      region.Centroid[axis] += coordinate[axis];
    }
    ++region.PointCount;
    if (pointScalars)
    {
      region.ScalarSum += TupleMagnitude(threshold, ReadTupleAsPointId(originalPoints, point));
      ++region.ScalarCount;
    }
  }
  if (!pointScalars)
  {
    for (vtkIdType cell = 0; cell < labeled->GetNumberOfCells(); ++cell)
    {
      vtkIdType numberOfPoints;
      const vtkIdType* points;
      labeled->GetCellPoints(cell, numberOfPoints, points);
      if (numberOfPoints == 0)
      {
        continue;
      }
      const auto regionId = regionOf(points[0]);
      bool sameRegion = true;
      for (vtkIdType i = 1; i < numberOfPoints; ++i)
      {
        sameRegion = sameRegion && regionOf(points[i]) == regionId;
      }
      if (sameRegion)
      {
        auto& region = regions[regionId];
        region.ScalarSum += TupleMagnitude(threshold, ReadTupleAsPointId(originalCells, cell));
        ++region.ScalarCount;
      }
    }
  }
  for (auto& region : regions)
  {
    if (region.PointCount > 0)
    {
      const double inverse = 1.0 / static_cast<double>(region.PointCount);
      for (double& coordinate : region.Centroid)
      {
        coordinate *= inverse;
      }
    }
  }
  for (vtkIdType point = 0; point < labeled->GetNumberOfPoints(); ++point)
  {
    auto& region = regions[regionOf(point)];
    double coordinate[3];
    labeled->GetPoint(point, coordinate);
    const double dx = coordinate[0] - region.Centroid[0];
    const double dy = coordinate[1] - region.Centroid[1];
    const double dz = coordinate[2] - region.Centroid[2];
    const double distance = dx * dx + dy * dy + dz * dz;
    region.Radius = std::max(region.Radius, std::sqrt(distance));
    if (region.Seed < 0)
    {
      region.Seed = ReadTupleAsPointId(originalPoints, point);
    }
    if (distance < region.BestDistance)
    {
      region.BestDistance = distance;
      region.Seed = ReadTupleAsPointId(originalPoints, point);
    }
  }
  // Sum oriented polygon area vectors. Subtract the centroid for numerical stability.
  vtkNew<vtkIdList> triangleIds;
  vtkNew<vtkPoints> trianglePoints;
  for (vtkIdType cell = 0; cell < labeled->GetNumberOfCells(); ++cell)
  {
    vtkIdType count;
    const vtkIdType* points;
    labeled->GetCellPoints(cell, count, points);
    if (count < 3)
    {
      continue;
    }
    auto& region = regions[regionOf(points[0])];
    if (count == 3)
    {
      double a[3], b[3], c[3];
      labeled->GetPoint(points[0], a);
      labeled->GetPoint(points[1], b);
      labeled->GetPoint(points[2], c);
      region.Area += vtkTriangle::TriangleArea(a, b, c);
    }
    else if (labeled->GetCell(cell)->Triangulate(0, triangleIds, trianglePoints))
    {
      for (vtkIdType i = 0; i + 2 < trianglePoints->GetNumberOfPoints(); i += 3)
      {
        double a[3], b[3], c[3];
        trianglePoints->GetPoint(i, a);
        trianglePoints->GetPoint(i + 1, b);
        trianglePoints->GetPoint(i + 2, c);
        region.Area += vtkTriangle::TriangleArea(a, b, c);
      }
    }
    for (vtkIdType i = 0; i < count; ++i)
    {
      double a[3], b[3], cross[3];
      labeled->GetPoint(points[i], a);
      labeled->GetPoint(points[(i + 1) % count], b);
      for (int axis = 0; axis < 3; ++axis)
      {
        a[axis] -= region.Centroid[axis];
        b[axis] -= region.Centroid[axis];
      }
      vtkMath::Cross(a, b, cross);
      for (int axis = 0; axis < 3; ++axis)
      {
        region.Normal[axis] += cross[axis];
      }
    }
  }
  for (auto& region : regions)
  {
    vtkMath::Normalize(region.Normal.data());
  }
  return regions;
}

std::string MakeSeedPointLabel(vtkIdType sid,
  std::unordered_map<std::string, int>& duplicateCounter)
{
  char buf[160];
  std::snprintf(buf, sizeof(buf), "SeedPoint: %lld", static_cast<long long>(sid));
  std::string base(buf);
  int n = ++duplicateCounter[base];
  if (n > 1)
  {
    return base + " #" + std::to_string(n);
  }
  return base;
}

void EnsurePointGlobalIds(vtkPolyData* pd)
{
  if (!pd)
  {
    return;
  }
  vtkPointData* ptd = pd->GetPointData();
  vtkDataArray* g = vtkDataArray::SafeDownCast(ptd->GetGlobalIds());
  if (g && g->GetNumberOfTuples() == pd->GetNumberOfPoints() && g->GetNumberOfComponents() == 1)
  {
    return;
  }
  vtkNew<vtkIdTypeArray> gg;
  gg->SetName("GlobalIds");
  const vtkIdType n = pd->GetNumberOfPoints();
  for (vtkIdType i = 0; i < n; ++i)
  {
    gg->InsertNextValue(static_cast<vtkTypeInt64>(i));
  }
  ptd->SetGlobalIds(gg);
}

/** Keep every cell whose id is not in punchCells (delete thresholded caps → boundary rings). */
bool PunchCells(vtkPolyData* input, const std::set<vtkIdType>& punchCells, vtkPolyData* outMesh)
{
  std::set<vtkIdType> keep;
  const vtkIdType nCells = input ? input->GetNumberOfCells() : 0;
  for (vtkIdType cid = 0; cid < nCells; ++cid)
  {
    if (punchCells.find(cid) == punchCells.end())
    {
      keep.insert(cid);
    }
  }
  vtkNew<vtkIdTypeArray> origPt;
  vtkNew<vtkIdTypeArray> origCell;
  return ExtractSelectedCells(input, keep, outMesh, origPt, origCell);
}

vtkIdType CountBoundaryEdges(vtkPolyData* pd)
{
  if (!pd || pd->GetNumberOfCells() == 0)
  {
    return 0;
  }
  pd->BuildLinks();
  vtkNew<vtkIdList> nbrs;
  vtkIdType nBoundary = 0;
  const vtkIdType nCells = pd->GetNumberOfCells();
  for (vtkIdType cid = 0; cid < nCells; ++cid)
  {
    vtkIdType npts = 0;
    const vtkIdType* pts = nullptr;
    pd->GetCellPoints(cid, npts, pts);
    if (npts < 2 || !pts)
    {
      continue;
    }
    for (vtkIdType k = 0; k < npts; ++k)
    {
      const vtkIdType a = pts[k];
      const vtkIdType b = pts[(k + 1) % npts];
      nbrs->Reset();
      pd->GetCellEdgeNeighbors(cid, a, b, nbrs);
      if (nbrs->GetNumberOfIds() == 0)
      {
        ++nBoundary;
      }
    }
  }
  return nBoundary;
}

} // namespace

vtkSHYXVmtkOpeningCenterlines::vtkSHYXVmtkOpeningCenterlines()
{
  this->DelaunayBackend = SHYXHasCGALParallelDelaunay() ? 1 : 0;
  this->SetNumberOfInputPorts(1);
  this->SetNumberOfOutputPorts(2);
  this->SetInputArrayToProcess(
    0, 0, 0, vtkDataObject::FIELD_ASSOCIATION_CELLS, "EndpointIndex");
  this->InletSelection = vtkSmartPointer<vtkDataArraySelection>::New();
  this->ExcludedOpeningSelection = vtkSmartPointer<vtkDataArraySelection>::New();
}

void vtkSHYXVmtkOpeningCenterlines::SetInputArrayToProcess(
  int idx, int port, int connection, int fieldAssociation, const char* name)
{
  this->Superclass::SetInputArrayToProcess(idx, port, connection, fieldAssociation, name);
  // Clear old-array roles before the UI pushes its newly chosen roles. Initial
  // construction/state restore leaves the fingerprint unset until RequestData.
  if (idx == 0 && !this->CachedOpeningThresholdFingerprint.empty())
  {
    this->InvalidateInletSelectionIfOpeningThresholdChanged();
  }
}

vtkSHYXVmtkOpeningCenterlines::~vtkSHYXVmtkOpeningCenterlines() = default;

vtkDataArraySelection* vtkSHYXVmtkOpeningCenterlines::GetInletSelection()
{
  return this->InletSelection;
}

vtkDataArraySelection* vtkSHYXVmtkOpeningCenterlines::GetExcludedOpeningSelection()
{
  return this->ExcludedOpeningSelection;
}

void vtkSHYXVmtkOpeningCenterlines::SetExtraColumnCount(int count)
{
  if (count < 0)
  {
    count = 0;
  }
  if (count > 16)
  {
    count = 16;
  }
  if (this->ExtraColumnCount == count)
  {
    return;
  }
  this->ExtraColumnCount = count;
  this->ExtraRoles.erase(std::remove_if(this->ExtraRoles.begin(), this->ExtraRoles.end(),
                           [count](const ExtraRoleEntry& e) { return e.Column >= count; }),
    this->ExtraRoles.end());
  this->Modified();
}

void vtkSHYXVmtkOpeningCenterlines::RemoveAllExtraRoles()
{
  if (this->ExtraRoles.empty())
  {
    return;
  }
  this->ExtraRoles.clear();
  this->Modified();
}

void vtkSHYXVmtkOpeningCenterlines::SetExtraRole(
  const char* columnIndex, const char* openingName, const char* role)
{
  if (!columnIndex || !openingName || !role)
  {
    return;
  }
  char* end = nullptr;
  const long col = std::strtol(columnIndex, &end, 10);
  if (end == columnIndex || col < 0 || col > 15)
  {
    return;
  }
  const std::string name = openingName;
  const std::string r = role;
  if (name.empty() || (r != "in" && r != "out"))
  {
    return;
  }
  ExtraRoleEntry e;
  e.Column = static_cast<int>(col);
  e.Name = name;
  e.Role = r;
  this->ExtraRoles.push_back(std::move(e));
  this->Modified();
}

void vtkSHYXVmtkOpeningCenterlines::ClearVoronoiCache()
{
  this->ClearTreeCache();
  this->CachedVoronoiData.reset();
  this->CachedSurfaceNPoints = -1;
  this->CachedSurfaceNCells = -1;
  this->CachedPointsMTime = 0;
  this->CachedTopologyMTime = 0;
  this->CachedFlipNormals = -1;
  this->CachedUseOctreeDelaunay = -1;
  this->CachedDelaunayBackend = -1;
}

void vtkSHYXVmtkOpeningCenterlines::RemoveAllInnerSeedPaths()
{
  if (!this->InnerSeedPaths.empty())
  {
    this->InnerSeedPaths.clear();
    this->Modified();
  }
}

void vtkSHYXVmtkOpeningCenterlines::AddInnerSeedPath(double ax, double ay, double az,
  double px, double py, double pz, double bx, double by, double bz)
{
  this->InnerSeedPaths.push_back({ ax, ay, az, px, py, pz, bx, by, bz });
  this->Modified();
}

vtkPolyData* vtkSHYXVmtkOpeningCenterlines::GetInnerSeedAnchorCenterlines()
{
  return this->InnerSeedAnchorCenterlines;
}

vtkPolyData* vtkSHYXVmtkOpeningCenterlines::GetInnerSeedPreviewCenterlines()
{
  return this->InnerSeedPreviewCenterlines;
}

void vtkSHYXVmtkOpeningCenterlines::ClearTreeCache()
{
  this->InnerSeedCache.reset();
  this->CachedTreeOutput = nullptr;
  this->CachedTreeSources.clear();
  this->CachedTreeTargets.clear();
  this->CachedTreeAppendEndPoints = -1;
  this->CachedTreeStopFastMarching = -1;
}

bool vtkSHYXVmtkOpeningCenterlines::TreeCacheMatches(vtkIdList* sources, vtkIdList* targets) const
{
  if (!this->CachedVoronoiData || !this->CachedTreeOutput ||
    this->CachedTreeAppendEndPoints != this->AppendEndPointsToCenterlines ||
    this->CachedTreeStopFastMarching != this->StopFastMarchingOnReachingTarget)
    return false;
  const auto matches = [](const std::vector<vtkIdType>& ids, vtkIdList* requested)
  {
    if (ids.size() != static_cast<std::size_t>(requested->GetNumberOfIds())) return false;
    for (std::size_t i = 0; i < ids.size(); ++i)
      if (ids[i] != requested->GetId(static_cast<vtkIdType>(i))) return false;
    return true;
  };
  return matches(this->CachedTreeSources, sources) && matches(this->CachedTreeTargets, targets);
}

void vtkSHYXVmtkOpeningCenterlines::StoreTreeCache(
  vtkPolyData* tree, vtkIdList* sources, vtkIdList* targets)
{
  this->CachedTreeOutput = vtkSmartPointer<vtkPolyData>::New();
  this->CachedTreeOutput->DeepCopy(tree);
  this->CachedTreeSources.resize(sources->GetNumberOfIds());
  this->CachedTreeTargets.resize(targets->GetNumberOfIds());
  for (vtkIdType i = 0; i < sources->GetNumberOfIds(); ++i)
    this->CachedTreeSources[i] = sources->GetId(i);
  for (vtkIdType i = 0; i < targets->GetNumberOfIds(); ++i)
    this->CachedTreeTargets[i] = targets->GetId(i);
  this->CachedTreeAppendEndPoints = this->AppendEndPointsToCenterlines;
  this->CachedTreeStopFastMarching = this->StopFastMarchingOnReachingTarget;
}

int vtkSHYXVmtkOpeningCenterlines::GetCGALParallelDelaunayAvailable()
{
  return SHYXHasCGALParallelDelaunay() ? 1 : 0;
}

bool vtkSHYXVmtkOpeningCenterlines::VoronoiCacheMatches(vtkPolyData* surface) const
{
  if (!surface || !this->CachedVoronoiData)
  {
    return false;
  }
  if (surface->GetNumberOfPoints() != this->CachedSurfaceNPoints ||
    surface->GetNumberOfCells() != this->CachedSurfaceNCells ||
    this->FlipNormals != this->CachedFlipNormals ||
    this->DelaunayBackend != this->CachedDelaunayBackend ||
    (this->DelaunayBackend == 0 && this->UseOctreeDelaunay != this->CachedUseOctreeDelaunay))
  {
    return false;
  }
  vtkPoints* pts = surface->GetPoints();
  const vtkMTimeType ptsMTime = pts ? pts->GetMTime() : 0;
  const auto topologyMTime = std::max({ surface->GetPolys()->GetMTime(), surface->GetStrips()->GetMTime(),
    surface->GetLines()->GetMTime(), surface->GetVerts()->GetMTime() });
  return ptsMTime == this->CachedPointsMTime && topologyMTime == this->CachedTopologyMTime;
}

void vtkSHYXVmtkOpeningCenterlines::StoreVoronoiCache(
  vtkSHYXVmtkCenterlineAdapter* centerlines, vtkPolyData* surface)
{
  if (!centerlines || !surface || !centerlines->GetVoronoiData())
  {
    this->ClearVoronoiCache();
    return;
  }
  this->CachedVoronoiData = centerlines->GetVoronoiData();
  this->CachedSurfaceNPoints = surface->GetNumberOfPoints();
  this->CachedSurfaceNCells = surface->GetNumberOfCells();
  vtkPoints* pts = surface->GetPoints();
  this->CachedPointsMTime = pts ? pts->GetMTime() : 0;
  this->CachedTopologyMTime = std::max({ surface->GetPolys()->GetMTime(), surface->GetStrips()->GetMTime(),
    surface->GetLines()->GetMTime(), surface->GetVerts()->GetMTime() });
  this->CachedFlipNormals = this->FlipNormals;
  this->CachedUseOctreeDelaunay = this->UseOctreeDelaunay;
  this->CachedDelaunayBackend = this->DelaunayBackend;
}

int vtkSHYXVmtkOpeningCenterlines::RunVoronoiCenterlines(
  vtkPolyData* surface, vtkIdList* sources, vtkIdList* targets, vtkPolyData* out,
  const std::shared_ptr<SHYXVmtkTimingLog>& timingLog)
{
  if (!surface || !sources || !targets || !out)
  {
    return 0;
  }
  if (sources->GetNumberOfIds() < 1 || targets->GetNumberOfIds() < 1)
  {
    return 0;
  }

  if (this->DelaunayBackend == 1 && !this->GetCGALParallelDelaunayAvailable())
  {
    vtkErrorMacro("CGAL parallel Delaunay is unavailable in this build. "
                  "Build with VESPA_USE_CGAL=ON and CGAL::TBB_support, or select VTK.");
    return 0;
  }

  const bool reuse = this->VoronoiCacheMatches(surface);
  using Clock = std::chrono::steady_clock;
  const auto logTime = [&](const char* stage, Clock::time_point start) {
    timingLog->Timing(stage, std::chrono::duration<double, std::milli>(
      Clock::now() - start).count());
  };
  std::ostringstream runInfo;
  runInfo << "[SHYX VMTK Opening Centerlines] cache=" << (reuse ? "hit" : "miss")
          << "  surface_points=" << surface->GetNumberOfPoints()
          << "  surface_cells=" << surface->GetNumberOfCells()
          << "  inlets=" << sources->GetNumberOfIds() << "  outlets=" << targets->GetNumberOfIds()
          << '\n';
  timingLog->Write(runInfo.str());

  vtkNew<vtkSHYXVmtkCenterlineAdapter> centerlines;
  centerlines->SetDiskLog(timingLog);
  centerlines->SetInputData(surface);
  centerlines->SetSourceSeedIds(sources);
  centerlines->SetTargetSeedIds(targets);
  centerlines->SetRadiusArrayName(kRadiusArrayName);
  centerlines->SetFlipNormals(this->FlipNormals);
  centerlines->SetUseOctreeDelaunay(this->UseOctreeDelaunay != 0);
  centerlines->SetDelaunayBackend(this->DelaunayBackend);
  centerlines->SetDelaunayTolerance(1e-3);
  centerlines->SetAppendEndPointsToCenterlines(this->AppendEndPointsToCenterlines);
  const int stopFM =
    (this->StopFastMarchingOnReachingTarget != 0 && targets->GetNumberOfIds() == 1) ? 1 : 0;
  centerlines->SetStopFastMarchingOnReachingTarget(stopFM);

  if (reuse)
  {
    this->SetProgressText("VMTK Fast Marching (cached Voronoi)");
    const auto copyStart = Clock::now();
    centerlines->SetVoronoiData(this->CachedVoronoiData);
    logTime("Cache copy (read)", copyStart);
    std::ostringstream cacheInfo;
    cacheInfo << "[SHYX VMTK Opening Centerlines] Reused Delaunay and Voronoi"
              << "  internal_tetrahedra=" << this->CachedVoronoiData->InternalTetrahedra
              << "  voronoi_points=" << this->CachedVoronoiData->Points.size()
              << "  voronoi_polys=" << this->CachedVoronoiData->Diagram->GetNumberOfPolys() << '\n';
    timingLog->Write(cacheInfo.str());
  }
  else
  {
    this->SetProgressText(this->DelaunayBackend == 1 ?
      "CGAL parallel Delaunay / Voronoi" : "VMTK Delaunay / Voronoi");
    this->ClearVoronoiCache();
  }

  const auto updateStart = Clock::now();
  centerlines->Update();
  logTime("VMTK update total", updateStart);
  if (!centerlines->GetVoronoiData())
  {
    return 0;
  }
  if (!reuse)
  {
    const auto copyStart = Clock::now();
    this->StoreVoronoiCache(centerlines, surface);
    if (this->CachedVoronoiData)
    {
      logTime("Cache copy (write)", copyStart);
    }
  }
  out->ShallowCopy(centerlines->GetOutput());
  return out->GetNumberOfCells() > 0;
}

vtkMTimeType vtkSHYXVmtkOpeningCenterlines::GetMTime()
{
  vtkMTimeType t = this->Superclass::GetMTime();
  if (this->InletSelection)
  {
    t = std::max(t, this->InletSelection->GetMTime());
  }
  if (this->ExcludedOpeningSelection)
  {
    t = std::max(t, this->ExcludedOpeningSelection->GetMTime());
  }
  return t;
}

void vtkSHYXVmtkOpeningCenterlines::PrintSelf(ostream& os, vtkIndent indent)
{
  this->Superclass::PrintSelf(os, indent);
  os << indent << "Threshold rule: magnitude > 0 (fixed)\n";
  os << indent << "CalculateCenterline: " << this->CalculateCenterline << "\n";
  os << indent << "CenterlineMethod: " << this->CenterlineMethod << "\n";
  os << indent << "FlipNormals: " << this->FlipNormals << "\n";
  os << indent << "UseOctreeDelaunay: " << this->UseOctreeDelaunay << "\n";
  os << indent << "DelaunayBackend: " << this->DelaunayBackend << "\n";
  os << indent << "CGALParallelDelaunayAvailable: " << this->GetCGALParallelDelaunayAvailable() << "\n";
  os << indent << "StopFastMarchingOnReachingTarget: " << this->StopFastMarchingOnReachingTarget
     << "\n";
  os << indent << "AppendEndPointsToCenterlines: " << this->AppendEndPointsToCenterlines << "\n";
  os << indent << "AdvancementRatio: " << this->AdvancementRatio << "\n";
  os << indent << "ComputeCenterlineAttributes: " << this->ComputeCenterlineAttributes << "\n";
  os << indent << "ExtractCenterlineBranches: " << this->ExtractCenterlineBranches << "\n";
  os << indent << "ComputeCenterlineGeometry: " << this->ComputeCenterlineGeometry << "\n";
  os << indent << "ExtraColumnCount: " << this->ExtraColumnCount << "\n";
  os << indent << "AddExtraInnerSeedPoint: " << this->AddExtraInnerSeedPoint << "\n";
  os << indent << "InnerSeedPaths: " << this->InnerSeedPaths.size() << "\n";
}

void vtkSHYXVmtkOpeningCenterlines::ApplyCenterlinePostProcess(vtkPolyData* centerlines)
{
  if (!centerlines || centerlines->GetNumberOfCells() == 0)
  {
    return;
  }
  if (!this->ComputeCenterlineAttributes && !this->ExtractCenterlineBranches &&
    !this->ComputeCenterlineGeometry)
  {
    return;
  }

  vtkNew<vtkPolyData> current;
  current->ShallowCopy(centerlines);

  if (this->ComputeCenterlineAttributes)
  {
    vtkNew<vtkvmtkCenterlineAttributesFilter> attr;
    attr->SetInputData(current);
    attr->SetAbscissasArrayName("Abscissas");
    attr->SetParallelTransportNormalsArrayName("ParallelTransportNormals");
    attr->Update();
    if (!CopyIfNonEmpty(current, attr->GetOutput()))
    {
      vtkWarningMacro("Centerline attributes produced empty output; skipped.");
    }
  }

  if (this->ExtractCenterlineBranches)
  {
    vtkDataArray* radius = current->GetPointData()
      ? current->GetPointData()->GetArray(kRadiusArrayName)
      : nullptr;
    if (!radius || radius->GetNumberOfTuples() != current->GetNumberOfPoints())
    {
      vtkWarningMacro("Extract branches needs point array MaximumInscribedSphereRadius; skipped.");
    }
    else
    {
      vtkNew<vtkvmtkCenterlineBranchExtractor> branches;
      branches->SetInputData(current);
      branches->SetRadiusArrayName(kRadiusArrayName);
      branches->SetGroupIdsArrayName("GroupIds");
      branches->SetCenterlineIdsArrayName("CenterlineIds");
      branches->SetTractIdsArrayName("TractIds");
      branches->SetBlankingArrayName("Blanking");
      branches->Update();
      if (!CopyIfNonEmpty(current, branches->GetOutput()))
      {
        vtkWarningMacro("Branch extractor produced empty output; skipped.");
      }
    }
  }

  if (this->ComputeCenterlineGeometry)
  {
    vtkNew<vtkvmtkCenterlineGeometry> geom;
    geom->SetInputData(current);
    geom->SetLengthArrayName("Length");
    geom->SetCurvatureArrayName("Curvature");
    geom->SetTorsionArrayName("Torsion");
    geom->SetTortuosityArrayName("Tortuosity");
    geom->SetFrenetTangentArrayName("FrenetTangent");
    geom->SetFrenetNormalArrayName("FrenetNormal");
    geom->SetFrenetBinormalArrayName("FrenetBinormal");
    geom->SetLineSmoothing(0);
    geom->SetOutputSmoothedLines(0);
    geom->Update();
    if (!CopyIfNonEmpty(current, geom->GetOutput()))
    {
      vtkWarningMacro("Centerline geometry produced empty output; skipped.");
    }
  }

  centerlines->ShallowCopy(current);
}

int vtkSHYXVmtkOpeningCenterlines::FillInputPortInformation(int port, vtkInformation* info)
{
  if (port == 0)
  {
    info->Set(vtkAlgorithm::INPUT_REQUIRED_DATA_TYPE(), "vtkPolyData");
    return 1;
  }
  return 0;
}

int vtkSHYXVmtkOpeningCenterlines::FillOutputPortInformation(int port, vtkInformation* info)
{
  if (port >= 0 && port <= 1)
  {
    info->Set(vtkDataObject::DATA_TYPE_NAME(), "vtkPolyData");
    return 1;
  }
  return 0;
}

int vtkSHYXVmtkOpeningCenterlines::RequestData(vtkInformation* vtkNotUsed(request),
  vtkInformationVector** inputVector, vtkInformationVector* outputVector)
{
  vtkPolyData* input = vtkPolyData::GetData(inputVector[0], 0);
  vtkPolyData* outCenterlines = vtkPolyData::GetData(outputVector, 0);
  vtkPolyData* outSeeds = vtkPolyData::GetData(outputVector, 1);

  this->OpeningCameraFrames.clear();
  this->OpeningAreas.clear();
  this->InnerSeedPathResults.clear();
  this->InnerSeedAnchorCenterlines = nullptr;
  this->InnerSeedPreviewCenterlines = nullptr;

  if (!input || !outSeeds || !outCenterlines)
  {
    vtkErrorMacro("Missing input or output.");
    return 0;
  }

  outSeeds->Initialize();
  outCenterlines->Initialize();

  this->InvalidateInletSelectionIfOpeningThresholdChanged();

  vtkDataArray* thrArr = this->GetInputArrayToProcess(0, inputVector);
  if (!thrArr)
  {
    vtkWarningMacro(<< "No threshold array selected (choose Threshold array on the input surface).");
    ClearAllArrays(this->InletSelection);
    ClearAllArrays(this->ExcludedOpeningSelection);
    this->ExtraRoles.clear();
    this->InletSelection->Modified();
    this->ExcludedOpeningSelection->Modified();
    ++this->OpeningListRevision;
    this->Modified();
    return 1;
  }

  const int assoc = this->GetInputArrayAssociation(0, inputVector);
  const bool fieldIsPoints = (assoc == vtkDataObject::FIELD_ASSOCIATION_POINTS);

  std::set<vtkIdType> selectedCells;
  if (!CollectCellsByScalarGreaterThan(input, thrArr, fieldIsPoints, 0.0, selectedCells) ||
    selectedCells.empty())
  {
    vtkWarningMacro(
      << "No cells passed the scalar threshold (check Threshold array; rule is magnitude > 0).");
    ClearAllArrays(this->InletSelection);
    ClearAllArrays(this->ExcludedOpeningSelection);
    this->ExtraRoles.clear();
    this->InletSelection->Modified();
    this->ExcludedOpeningSelection->Modified();
    ++this->OpeningListRevision;
    this->Modified();
    return 1;
  }

  const bool thrPointMode = fieldIsPoints;

  vtkNew<vtkPolyData> masked;
  vtkNew<vtkIdTypeArray> origIds;
  vtkNew<vtkIdTypeArray> origCellIds;
  if (!ExtractSelectedCells(input, selectedCells, masked, origIds, origCellIds))
  {
    vtkErrorMacro("Failed to extract thresholded cells.");
    return 0;
  }

  vtkNew<vtkPolyDataConnectivityFilter> connAll;
  connAll->SetInputData(masked);
  connAll->SetExtractionModeToAllRegions();
  connAll->ColorRegionsOn();
  connAll->Update();

  vtkPolyData* regionLabeled = connAll->GetOutput();
  const int nReg = connAll->GetNumberOfExtractedRegions();

  vtkDataArray* rid =
    vtkDataArray::SafeDownCast(regionLabeled->GetPointData()->GetAbstractArray("RegionId"));
  vtkDataArray* origPtOnLabeled = GetOriginalPointIds(regionLabeled);
  vtkDataArray* origCellOnLabeled = GetOriginalCellIds(regionLabeled);
  if (!rid || !origPtOnLabeled)
  {
    vtkErrorMacro(
      << "Connectivity output missing RegionId or OriginalPointIds (needed for per-opening seeds).");
    return 0;
  }
  if (!thrPointMode && !origCellOnLabeled)
  {
    vtkErrorMacro(<< "Cell-centered threshold array requires OriginalCellIds on the extracted mesh.");
    return 0;
  }

  struct OpeningInfo
  {
    vtkIdType sid = -1;
    int region = -1;
    double scalar = 0.0;
    std::string name;
  };
  std::vector<OpeningInfo> openings;
  openings.reserve(static_cast<size_t>(nReg));

  const auto regions = ComputeOpeningRegions(regionLabeled, rid, origPtOnLabeled,
    origCellOnLabeled, thrArr, thrPointMode, nReg);
  for (int r = 0; r < nReg; ++r)
  {
    const vtkIdType sid = regions[r].Seed;
    if (sid < 0)
    {
      vtkErrorMacro(<< "Failed to compute seed point for opening region " << r << ".");
      return 0;
    }

    OpeningInfo info;
    info.sid = sid;
    info.region = r;
    info.scalar = regions[r].ScalarCount > 0
      ? regions[r].ScalarSum / static_cast<double>(regions[r].ScalarCount) : 0.0;
    openings.push_back(info);
  }

  std::stable_sort(openings.begin(), openings.end(),
    [](const OpeningInfo& a, const OpeningInfo& b) { return a.sid < b.sid; });

  std::unordered_map<std::string, int> duplicateLabelCounter;
  std::vector<std::string> names;
  std::vector<vtkIdType> surfacePidPerRegion;
  std::vector<double> openingScalars;
  names.reserve(openings.size());
  surfacePidPerRegion.reserve(openings.size());
  openingScalars.reserve(openings.size());
  std::ostringstream cameraFrames;
  cameraFrames.imbue(std::locale::classic());
  cameraFrames << std::setprecision(17);
  std::ostringstream areas;
  areas.imbue(std::locale::classic());
  areas << std::setprecision(17);
  for (auto& info : openings)
  {
    info.name = MakeSeedPointLabel(info.sid, duplicateLabelCounter);
    names.push_back(info.name);
    surfacePidPerRegion.push_back(info.sid);
    openingScalars.push_back(info.scalar);
    const auto& region = regions[info.region];
    areas << info.name << '\t' << region.Area << '\n';
    cameraFrames << info.name << '\t';
    for (double value : region.Centroid)
    {
      cameraFrames << value << ' ';
    }
    for (double value : region.Normal)
    {
      cameraFrames << value << ' ';
    }
    cameraFrames << region.Radius << '\n';
  }
  this->OpeningCameraFrames = cameraFrames.str();
  this->OpeningAreas = areas.str();

  // Rebuild vtkDataArraySelection in SurfacePointId order; keep prior check state by name.
  // Do not Modified() the filter here: that retriggers RequestData and races pvsm restore.
  {
    auto namesUnchanged = [](vtkDataArraySelection* sel, const std::vector<std::string>& want) {
      if (!sel || static_cast<size_t>(sel->GetNumberOfArrays()) != want.size())
      {
        return false;
      }
      for (size_t i = 0; i < want.size(); ++i)
      {
        const char* existing = sel->GetArrayName(static_cast<int>(i));
        if (!existing || want[i] != existing)
        {
          return false;
        }
      }
      return true;
    };

    auto syncOne = [&](vtkDataArraySelection* sel) {
      if (namesUnchanged(sel, names))
      {
        return;
      }
      std::unordered_map<std::string, bool> enabled;
      enabled.reserve(static_cast<size_t>(sel->GetNumberOfArrays()));
      for (int j = 0; j < sel->GetNumberOfArrays(); ++j)
      {
        const char* existing = sel->GetArrayName(j);
        if (existing)
        {
          enabled[existing] = sel->ArrayIsEnabled(existing) != 0;
        }
      }
      ClearAllArrays(sel);
      for (const auto& nm : names)
      {
        const auto it = enabled.find(nm);
        const bool wasEnabled = it != enabled.end() && it->second;
        sel->AddArray(nm.c_str(), wasEnabled);
      }
      sel->Modified();
    };
    const bool listChanged = !namesUnchanged(this->InletSelection, names) ||
      !namesUnchanged(this->ExcludedOpeningSelection, names);
    syncOne(this->InletSelection);
    syncOne(this->ExcludedOpeningSelection);
    {
      std::unordered_set<std::string> live(names.begin(), names.end());
      this->ExtraRoles.erase(std::remove_if(this->ExtraRoles.begin(), this->ExtraRoles.end(),
                               [&live](const ExtraRoleEntry& e) { return live.count(e.Name) == 0; }),
        this->ExtraRoles.end());
    }
    if (listChanged)
    {
      ++this->OpeningListRevision;
    }
  }

  std::vector<std::string> activeNames;
  std::vector<vtkIdType> activeSurfacePid;
  std::vector<double> activeScalars;
  activeNames.reserve(names.size());
  activeSurfacePid.reserve(names.size());
  activeScalars.reserve(names.size());
  for (size_t i = 0; i < names.size(); ++i)
  {
    if (this->ExcludedOpeningSelection->ArrayIsEnabled(names[i].c_str()))
    {
      continue;
    }
    activeNames.push_back(names[i]);
    activeSurfacePid.push_back(surfacePidPerRegion[i]);
    activeScalars.push_back(openingScalars[i]);
  }

  // Port 1: seed vertices (non-excluded openings only)
  if (!activeNames.empty())
  {
    vtkNew<vtkPoints> spts;
    vtkNew<vtkCellArray> verts;
    vtkNew<vtkDoubleArray> arrPos;
    arrPos->SetName("SeedPosition");
    arrPos->SetNumberOfComponents(3);
    vtkNew<vtkIntArray> arrIdx;
    arrIdx->SetName("OpeningIndex");
    arrIdx->SetNumberOfComponents(1);
    vtkNew<vtkDoubleArray> arrScalar;
    arrScalar->SetName("OpeningArrayValue");
    arrScalar->SetNumberOfComponents(1);
    vtkNew<vtkIdTypeArray> arrSurf;
    arrSurf->SetName("SurfacePointId");
    arrSurf->SetNumberOfComponents(1);

    for (size_t i = 0; i < activeNames.size(); ++i)
    {
      const vtkIdType sid = activeSurfacePid[i];
      double x[3];
      input->GetPoint(sid, x);
      const vtkIdType pid = spts->InsertNextPoint(x);
      verts->InsertNextCell(1);
      verts->InsertCellPoint(pid);
      arrPos->InsertNextTuple3(x[0], x[1], x[2]);
      arrIdx->InsertNextValue(static_cast<int>(i));
      arrScalar->InsertNextValue(activeScalars[i]);
      arrSurf->InsertNextValue(static_cast<vtkTypeInt64>(sid));
    }
    outSeeds->SetPoints(spts);
    outSeeds->SetVerts(verts);
    outSeeds->GetPointData()->AddArray(arrPos);
    outSeeds->GetPointData()->AddArray(arrIdx);
    outSeeds->GetPointData()->AddArray(arrScalar);
    outSeeds->GetPointData()->AddArray(arrSurf);
    vtkNew<vtkIntArray> arrInlet;
    arrInlet->SetName("IsInlet");
    arrInlet->SetNumberOfComponents(1);
    for (size_t i = 0; i < activeNames.size(); ++i)
    {
      const int v = this->InletSelection->ArrayIsEnabled(activeNames[i].c_str()) ? 1 : 0;
      arrInlet->InsertNextValue(v);
    }
    outSeeds->GetPointData()->AddArray(arrInlet);
    outSeeds->GetPointData()->SetActiveScalars("SurfacePointId");
  }

  if (!this->CalculateCenterline)
  {
    this->Modified();
    return 1;
  }

  if (this->CenterlineMethod == 1)
  {
    vtkNew<vtkPolyData> punched;
    if (!PunchCells(input, selectedCells, punched) || punched->GetNumberOfCells() == 0)
    {
      vtkErrorMacro("Network centerlines: punching Threshold cells left no wall triangles.");
      this->Modified();
      return 0;
    }

    vtkNew<vtkCleanPolyData> clean;
    clean->SetInputData(punched);
    clean->PointMergingOff();
    clean->ConvertLinesToPointsOff();
    clean->ConvertPolysToLinesOff();
    clean->ConvertStripsToPolysOff();
    clean->Update();
    vtkPolyData* openSurface = clean->GetOutput();
    if (!openSurface || openSurface->GetNumberOfCells() == 0)
    {
      vtkErrorMacro("Network centerlines: cleaned punched surface is empty.");
      this->Modified();
      return 0;
    }

    const vtkIdType nBoundary = CountBoundaryEdges(openSurface);
    if (nBoundary == 0)
    {
      vtkWarningMacro(
        << "Network centerlines: after deleting Threshold cells (array magnitude > 0) the "
           "surface still has no boundary edges. vtkvmtkPolyDataNetworkExtraction needs at least "
           "one geometric hole. Use a capped mesh with EndpointIndex on the caps, or clip ends "
           "without filling.");
      this->Modified();
      return 1;
    }

    vtkNew<vtkvmtkPolyDataNetworkExtraction> network;
    network->SetInputData(openSurface);
    network->SetAdvancementRatio(this->AdvancementRatio);
    network->SetRadiusArrayName(kRadiusArrayName);
    network->SetTopologyArrayName("Topology");
    network->Update();
    outCenterlines->ShallowCopy(network->GetOutput());
    this->ApplyCenterlinePostProcess(outCenterlines);
    this->Modified();
    return 1;
  }

  vtkNew<vtkIdList> sourceIds;
  vtkNew<vtkIdList> targetIds;
  for (size_t i = 0; i < activeNames.size(); ++i)
  {
    const vtkIdType pid = activeSurfacePid[i];
    if (this->InletSelection->ArrayIsEnabled(activeNames[i].c_str()))
    {
      sourceIds->InsertNextId(pid);
    }
    else
    {
      targetIds->InsertNextId(pid);
    }
  }

  const bool haveTree = sourceIds->GetNumberOfIds() >= 1 && targetIds->GetNumberOfIds() >= 1;

  std::unordered_map<std::string, vtkIdType> openingPid;
  openingPid.reserve(activeNames.size());
  for (size_t i = 0; i < activeNames.size(); ++i)
  {
    openingPid[activeNames[i]] = activeSurfacePid[i];
  }

  struct ExtraGroup
  {
    std::vector<std::string> SourceNames;
    std::vector<vtkIdType> SourcePids;
    std::vector<std::string> TargetNames;
    std::vector<vtkIdType> TargetPids;
  };
  const int nExtraCols = this->ExtraColumnCount > 0 ? this->ExtraColumnCount : 0;
  std::vector<ExtraGroup> extraGroups(static_cast<size_t>(nExtraCols));
  for (const ExtraRoleEntry& e : this->ExtraRoles)
  {
    if (e.Column < 0 || e.Column >= nExtraCols)
    {
      continue;
    }
    const auto it = openingPid.find(e.Name);
    if (it == openingPid.end())
    {
      continue;
    }
    ExtraGroup& g = extraGroups[static_cast<size_t>(e.Column)];
    if (e.Role == "in")
    {
      if (std::find(g.SourceNames.begin(), g.SourceNames.end(), e.Name) != g.SourceNames.end())
      {
        continue;
      }
      g.SourceNames.push_back(e.Name);
      g.SourcePids.push_back(it->second);
    }
    else if (e.Role == "out")
    {
      if (std::find(g.TargetNames.begin(), g.TargetNames.end(), e.Name) != g.TargetNames.end())
      {
        continue;
      }
      g.TargetNames.push_back(e.Name);
      g.TargetPids.push_back(it->second);
    }
  }
  bool haveExtra = false;
  for (const ExtraGroup& g : extraGroups)
  {
    if (!g.SourceNames.empty() && !g.TargetNames.empty())
    {
      haveExtra = true;
      break;
    }
  }
  if (!haveTree && !haveExtra)
  {
    vtkWarningMacro(<< "Voronoi centerlines need at least one checked inlet and one unchecked "
                       "outlet, or an Extra_n column with both in and out. Adjust the openings "
                       "table.");
    this->Modified();
    return 1;
  }

  const auto timingLog = std::make_shared<SHYXVmtkTimingLog>();
  vtkNew<vtkPolyData> vmtkSurface;
  vmtkSurface->ShallowCopy(input);
  EnsurePointGlobalIds(vmtkSurface);

  if (!this->VoronoiCacheMatches(vmtkSurface))
  {
    this->ClearVoronoiCache();
  }

  std::vector<vtkSmartPointer<vtkPolyData>> centerlineOutputs;
  if (haveTree)
  {
    vtkNew<vtkPolyData> treeOut;
    const bool reuseTree = this->TreeCacheMatches(sourceIds, targetIds);
    timingLog->Write("[SHYX VMTK Opening Centerlines] main_tree_cache=" +
      std::string(reuseTree ? "hit" : "miss") + "  geometry_cache=" +
      (this->CachedVoronoiData ? "hit" : "miss") +
      "  inlets=" + std::to_string(sourceIds->GetNumberOfIds()) +
      "  outlets=" + std::to_string(targetIds->GetNumberOfIds()) + "\n");
    if (reuseTree)
    {
      const auto start = std::chrono::steady_clock::now();
      treeOut->DeepCopy(this->CachedTreeOutput);
      timingLog->Timing("Main tree cache (read)", std::chrono::duration<double, std::milli>(
        std::chrono::steady_clock::now() - start).count());
    }
    else
    {
      this->ClearTreeCache();
      if (!this->RunVoronoiCenterlines(vmtkSurface, sourceIds, targetIds, treeOut, timingLog))
      {
        timingLog->Write("[SHYX VMTK Opening Centerlines] Voronoi tree centerlines failed.\n", false);
        vtkErrorMacro("Voronoi tree centerlines failed.");
        this->Modified();
        return 0;
      }
      const auto start = std::chrono::steady_clock::now();
      this->StoreTreeCache(treeOut, sourceIds, targetIds);
      timingLog->Timing("Main tree cache (write)", std::chrono::duration<double, std::milli>(
        std::chrono::steady_clock::now() - start).count());
    }
    centerlineOutputs.push_back(treeOut.GetPointer());
  }

  struct ExtraJob
  {
    vtkSmartPointer<vtkIdList> Sources;
    vtkSmartPointer<vtkIdList> Targets;
    vtkSmartPointer<vtkPolyData> Output;
    std::string Log;
    size_t Column = 0;
    std::string SourceName;
  };
  std::vector<ExtraJob> extraJobs;
  for (size_t gi = 0; gi < extraGroups.size(); ++gi)
  {
    const ExtraGroup& g = extraGroups[gi];
    if (g.SourceNames.empty() || g.TargetNames.empty())
    {
      if (!g.SourceNames.empty() || !g.TargetNames.empty())
      {
        vtkWarningMacro(<< "Extra_" << (gi + 1)
                        << " needs at least one in and one out; skipped.");
      }
      continue;
    }
    for (size_t si = 0; si < g.SourceNames.size(); ++si)
    {
      vtkNew<vtkIdList> extraSources;
      extraSources->InsertNextId(g.SourcePids[si]);
      vtkNew<vtkIdList> extraTargets;
      for (size_t ti = 0; ti < g.TargetNames.size(); ++ti)
      {
        if (g.TargetNames[ti] == g.SourceNames[si])
        {
          continue;
        }
        extraTargets->InsertNextId(g.TargetPids[ti]);
      }
      if (extraTargets->GetNumberOfIds() < 1)
      {
        vtkWarningMacro(<< "Extra_" << (gi + 1) << " in '" << g.SourceNames[si]
                        << "' has no out to connect to.");
        continue;
      }
      extraJobs.push_back({ extraSources.GetPointer(), extraTargets.GetPointer(),
        vtkSmartPointer<vtkPolyData>::New(), {}, gi + 1, g.SourceNames[si] });
    }
  }

  size_t firstParallelJob = 0;
  if (!extraJobs.empty() && !this->CachedVoronoiData)
  {
    // Build the immutable geometry once before concurrent solves start.
    auto& job = extraJobs.front();
    this->RunVoronoiCenterlines(vmtkSurface, job.Sources, job.Targets, job.Output, timingLog);
    firstParallelJob = 1;
  }
  if (this->CachedVoronoiData && firstParallelJob < extraJobs.size())
  {
    const auto data = this->CachedVoronoiData;
    const vtkIdType remaining = static_cast<vtkIdType>(extraJobs.size() - firstParallelJob);
    const auto available = AvailableMemoryBytes();
    const auto schedule = shyx::ScheduleVmtkExtras(data->Points.size(), remaining,
      std::max(1, vtkSMPTools::GetEstimatedNumberOfThreads()), available);
    const auto workers = static_cast<vtkIdType>(schedule.Workers);
    timingLog->Write("[SHYX VMTK Opening Centerlines] event=extra_batch_begin  jobs=" +
      std::to_string(remaining) + "  workers=" + std::to_string(workers) +
      "  available_memory_bytes=" + (available ? std::to_string(*available) : "unknown") +
      "  memory_budget_bytes=" + std::to_string(schedule.BudgetBytes) +
      "  estimated_bytes_per_solve=" + std::to_string(schedule.BytesPerSolve) + "\n");
    const auto extraStart = std::chrono::steady_clock::now();
    std::atomic<int> activeSolves{0}, peakSolves{0};
    this->SetProgressText("VMTK Extra Fast Marching / backtracing");
    vtkSMPTools::For(0, workers, 1, [&](vtkIdType begin, vtkIdType end) {
      for (vtkIdType worker = begin; worker < end; ++worker)
      {
        for (size_t index = firstParallelJob + worker; index < extraJobs.size(); index += workers)
        {
          auto& job = extraJobs[index];
          const int active = activeSolves.fetch_add(1) + 1;
          int peak = peakSolves.load();
          while (peak < active && !peakSolves.compare_exchange_weak(peak, active)) {}
          struct ActiveSolveGuard
          {
            std::atomic<int>& Count;
            ~ActiveSolveGuard() { --this->Count; }
          } activeGuard{activeSolves};
          vtkNew<vtkSHYXVmtkCenterlineAdapter> centerlines;
          std::ostringstream context;
          context << "Extra_" << job.Column << " inlet=" << job.SourceName;
          const std::string jobHeader = "[SHYX VMTK Opening Centerlines] " +
            context.str() + "  cache=hit  event=extra_job_begin  worker=" +
            std::to_string(worker) + "  active_solves=" + std::to_string(active) +
            "  outlets=" + std::to_string(job.Targets->GetNumberOfIds()) + "\n";
          timingLog->Write(jobHeader, false, context.str());
          centerlines->SetDiskLog(timingLog);
          centerlines->SetLogContext(context.str());
          centerlines->SetDeferredLogging(true);
          centerlines->SetInputData(vmtkSurface);
          centerlines->SetVoronoiData(data);
          centerlines->SetSourceSeedIds(job.Sources);
          centerlines->SetTargetSeedIds(job.Targets);
          centerlines->SetRadiusArrayName(kRadiusArrayName);
          centerlines->SetAppendEndPointsToCenterlines(this->AppendEndPointsToCenterlines);
          centerlines->SetStopFastMarchingOnReachingTarget(
            this->StopFastMarchingOnReachingTarget && job.Targets->GetNumberOfIds() == 1);
          const auto start = std::chrono::steady_clock::now();
          centerlines->Update();
          job.Output->ShallowCopy(centerlines->GetOutput());
          std::ostringstream message;
          message << "[SHYX VMTK Opening Centerlines] " << context.str()
                  << " VMTK update total = " << std::fixed
                  << std::setprecision(3)
                  << std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count()
                  << " ms\n";
          timingLog->Timing("VMTK update total", std::chrono::duration<double, std::milli>(
            std::chrono::steady_clock::now() - start).count(), {}, false, context.str());
          job.Log = jobHeader + centerlines->GetTimingLog() + message.str();
          timingLog->Write("[SHYX VMTK Opening Centerlines] event=extra_job_end\n", false, context.str());
        }
      }
    });
    timingLog->Timing("Extra batch", std::chrono::duration<double, std::milli>(
      std::chrono::steady_clock::now() - extraStart).count());
    timingLog->Write("[SHYX VMTK Opening Centerlines] event=extra_batch_end  workers=" +
      std::to_string(workers) + "  peak_active_solves=" + std::to_string(peakSolves.load()) + "\n");
  }
  for (const auto& job : extraJobs)
  {
    vtkOutputWindowDisplayText(job.Log.c_str());
    if (job.Output->GetNumberOfCells() > 0)
    {
      centerlineOutputs.push_back(job.Output);
    }
    else
    {
      timingLog->Write("[SHYX VMTK Opening Centerlines] Extra_" + std::to_string(job.Column) +
        " traces from '" + job.SourceName + "' failed.\n", false);
      vtkWarningMacro(<< "Extra_" << job.Column << " traces from '" << job.SourceName << "' failed.");
    }
  }
  if (centerlineOutputs.size() == 1)
  {
    outCenterlines->ShallowCopy(centerlineOutputs.front());
  }
  else if (!centerlineOutputs.empty())
  {
    vtkNew<vtkAppendPolyData> append;
    for (const auto& output : centerlineOutputs)
    {
      append->AddInputData(output);
    }
    append->Update();
    outCenterlines->ShallowCopy(append->GetOutput());
  }

  this->InnerSeedAnchorCenterlines = vtkSmartPointer<vtkPolyData>::New();
  this->InnerSeedAnchorCenterlines->ShallowCopy(outCenterlines);
  if (this->AddExtraInnerSeedPoint && this->CachedVoronoiData)
  {
    this->SetProgressText("VMTK extra inner seed paths");
    const auto start = std::chrono::steady_clock::now();
    vtkNew<vtkPolyData> withInnerPaths;
    std::vector<SHYXVmtkInnerSeedResult> results;
    if (!this->InnerSeedCache) this->InnerSeedCache = std::make_unique<SHYXVmtkInnerSeedCache>();
    SHYXVmtkInnerSeedStats metrics;
    SHYXAppendVmtkInnerSeedPaths(*this->CachedVoronoiData, this->InnerSeedAnchorCenterlines,
      this->InnerSeedPaths, withInnerPaths, results, this->InnerSeedCache.get(), &metrics);
    timingLog->Write("[SHYX VMTK Opening Centerlines] inner_prefix_cache=" +
      std::string(metrics.Recomputed == 0 ? "hit" : (metrics.Reused > 0 ? "partial" : "miss")) +
      "  requested=" + std::to_string(this->InnerSeedPaths.size()) +
      "  reused=" + std::to_string(metrics.Reused) +
      "  recomputed=" + std::to_string(metrics.Recomputed) +
      "  fast_marching_solves=" + std::to_string(metrics.FastMarchingSolves) + "\n");
    timingLog->Timing("Inner seed preparation", metrics.PreparationMs);
    timingLog->Timing("Inner seed Fast Marching", metrics.FastMarchingMs);
    timingLog->Timing("Inner seed backtracing", metrics.BacktracingMs);
    timingLog->Timing("Inner seed merge", metrics.MergeMs);
    outCenterlines->ShallowCopy(withInnerPaths);
    std::ostringstream info;
    info.imbue(std::locale::classic());
    info << std::setprecision(17);
    for (size_t i = 0; i < results.size(); ++i)
    {
      info << results[i].Status << ' ' << results[i].Pole;
      for (double value : this->InnerSeedPaths[i]) info << ' ' << value;
      for (double value : results[i].Resolved) info << ' ' << value;
      info << '\n';
      if (results[i].Status != "ok")
      {
        vtkWarningMacro(<< "Inner seed path " << (i + 1) << ": " << results[i].Status);
      }
    }
    this->InnerSeedPathResults = info.str();
    timingLog->Timing("Inner seed paths", std::chrono::duration<double, std::milli>(
      std::chrono::steady_clock::now() - start).count(),
      "  paths=" + std::to_string(this->InnerSeedPaths.size()));
  }
  this->InnerSeedPreviewCenterlines = vtkSmartPointer<vtkPolyData>::New();
  this->InnerSeedPreviewCenterlines->ShallowCopy(outCenterlines);
  this->ApplyCenterlinePostProcess(outCenterlines);

  this->Modified();
  return 1;
}

VTK_ABI_NAMESPACE_END
