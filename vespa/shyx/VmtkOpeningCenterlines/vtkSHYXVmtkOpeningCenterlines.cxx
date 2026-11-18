#include "vtkSHYXVmtkOpeningCenterlines.h"

#include "vtkSHYXVmtkCenterlineAdapter.h"
#include "vtkvmtkCenterlineAttributesFilter.h"
#include "vtkvmtkCenterlineBranchExtractor.h"
#include "vtkvmtkCenterlineGeometry.h"
#include "vtkvmtkPolyDataNetworkExtraction.h"

#include <vtkAppendPolyData.h>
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
#include <vtkNew.h>
#include <vtkObjectFactory.h>
#include <vtkOutputWindow.h>
#include <vtkPointData.h>
#include <vtkPoints.h>
#include <vtkPolyData.h>
#include <vtkPolyDataConnectivityFilter.h>
#include <vtkIdList.h>
#include <vtkUnstructuredGrid.h>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <iomanip>
#include <limits>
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

bool CopyIfNonEmpty(vtkPolyData* dst, vtkPolyData* src)
{
  if (!dst || !src || src->GetNumberOfCells() == 0)
  {
    return false;
  }
  dst->ShallowCopy(src);
  return true;
}

void AppendCenterlines(vtkPolyData* dst, vtkPolyData* add)
{
  if (!dst || !add || add->GetNumberOfCells() == 0)
  {
    return;
  }
  if (dst->GetNumberOfCells() == 0)
  {
    dst->DeepCopy(add);
    return;
  }
  vtkNew<vtkPolyData> left;
  left->ShallowCopy(dst);
  vtkNew<vtkAppendPolyData> app;
  app->AddInputData(left);
  app->AddInputData(add);
  app->Update();
  dst->ShallowCopy(app->GetOutput());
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

double ComputeRegionRepresentativeScalar(vtkPolyData* labeled, int regionIndex, vtkDataArray* rid,
  vtkDataArray* thrArr, bool thrPointMode, vtkDataArray* origPt, vtkDataArray* origCell)
{
  std::vector<double> samples;
  if (thrPointMode)
  {
    if (!origPt || origPt->GetNumberOfTuples() != labeled->GetNumberOfPoints())
    {
      return std::numeric_limits<double>::quiet_NaN();
    }
    for (vtkIdType i = 0; i < labeled->GetNumberOfPoints(); ++i)
    {
      if (static_cast<int>(std::llround(rid->GetTuple1(i))) != regionIndex)
      {
        continue;
      }
      samples.push_back(TupleMagnitude(thrArr, ReadTupleAsPointId(origPt, i)));
    }
  }
  else
  {
    if (!origCell || origCell->GetNumberOfTuples() != labeled->GetNumberOfCells())
    {
      return std::numeric_limits<double>::quiet_NaN();
    }
    for (vtkIdType cid = 0; cid < labeled->GetNumberOfCells(); ++cid)
    {
      vtkIdType npts;
      const vtkIdType* pts;
      labeled->GetCellPoints(cid, npts, pts);
      bool cellInRegion = true;
      for (vtkIdType k = 0; k < npts; ++k)
      {
        if (static_cast<int>(std::llround(rid->GetTuple1(pts[k]))) != regionIndex)
        {
          cellInRegion = false;
          break;
        }
      }
      if (!cellInRegion)
      {
        continue;
      }
      samples.push_back(TupleMagnitude(thrArr, ReadTupleAsPointId(origCell, cid)));
    }
  }
  if (samples.empty())
  {
    return 0.0;
  }
  double sum = 0.0;
  for (double v : samples)
  {
    sum += v;
  }
  return sum / static_cast<double>(samples.size());
}

vtkIdType SeedVertexForOpeningRegion(vtkPolyData* labeled, vtkDataArray* rid, vtkDataArray* origPt,
  int regionIndex)
{
  if (!labeled || !rid || !origPt || rid->GetNumberOfTuples() != labeled->GetNumberOfPoints() ||
    origPt->GetNumberOfTuples() != labeled->GetNumberOfPoints())
  {
    return -1;
  }

  std::vector<vtkIdType> indices;
  indices.reserve(static_cast<size_t>(labeled->GetNumberOfPoints()));
  for (vtkIdType i = 0; i < labeled->GetNumberOfPoints(); ++i)
  {
    if (static_cast<int>(std::llround(rid->GetTuple1(i))) == regionIndex)
    {
      indices.push_back(i);
    }
  }
  if (indices.empty())
  {
    return -1;
  }

  double cx = 0.0;
  double cy = 0.0;
  double cz = 0.0;
  for (vtkIdType ii : indices)
  {
    double p[3];
    labeled->GetPoint(ii, p);
    cx += p[0];
    cy += p[1];
    cz += p[2];
  }
  const double inv = 1.0 / static_cast<double>(indices.size());
  cx *= inv;
  cy *= inv;
  cz *= inv;

  vtkIdType bestIdx = indices[0];
  double bestD2 = std::numeric_limits<double>::infinity();
  for (vtkIdType ii : indices)
  {
    double p[3];
    labeled->GetPoint(ii, p);
    const double dx = p[0] - cx;
    const double dy = p[1] - cy;
    const double dz = p[2] - cz;
    const double d2 = dx * dx + dy * dy + dz * dz;
    if (d2 < bestD2)
    {
      bestD2 = d2;
      bestIdx = ii;
    }
  }
  return ReadTupleAsPointId(origPt, bestIdx);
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
  this->SetNumberOfInputPorts(1);
  this->SetNumberOfOutputPorts(2);
  this->SetInputArrayToProcess(
    0, 0, 0, vtkDataObject::FIELD_ASSOCIATION_CELLS, "EndpointIndex");
  this->InletSelection = vtkSmartPointer<vtkDataArraySelection>::New();
  this->ExcludedOpeningSelection = vtkSmartPointer<vtkDataArraySelection>::New();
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
  this->CachedDelaunay = nullptr;
  this->CachedVoronoi = nullptr;
  this->CachedPoleIds = nullptr;
  this->CachedSurfaceNPoints = -1;
  this->CachedSurfaceNCells = -1;
  this->CachedPointsMTime = 0;
  this->CachedFlipNormals = -1;
}

bool vtkSHYXVmtkOpeningCenterlines::VoronoiCacheMatches(vtkPolyData* surface) const
{
  if (!surface || !this->CachedDelaunay || !this->CachedVoronoi || !this->CachedPoleIds)
  {
    return false;
  }
  if (surface->GetNumberOfPoints() != this->CachedSurfaceNPoints ||
    surface->GetNumberOfCells() != this->CachedSurfaceNCells ||
    this->FlipNormals != this->CachedFlipNormals)
  {
    return false;
  }
  vtkPoints* pts = surface->GetPoints();
  const vtkMTimeType ptsMTime = pts ? pts->GetMTime() : 0;
  return ptsMTime == this->CachedPointsMTime;
}

void vtkSHYXVmtkOpeningCenterlines::StoreVoronoiCache(
  vtkvmtkPolyDataCenterlines* centerlines, vtkPolyData* surface)
{
  if (!centerlines || !surface || !centerlines->GetDelaunayTessellation() ||
    !centerlines->GetVoronoiDiagram() || !centerlines->GetPoleIds())
  {
    this->ClearVoronoiCache();
    return;
  }
  this->CachedDelaunay = vtkSmartPointer<vtkUnstructuredGrid>::New();
  this->CachedDelaunay->DeepCopy(centerlines->GetDelaunayTessellation());
  this->CachedVoronoi = vtkSmartPointer<vtkPolyData>::New();
  this->CachedVoronoi->DeepCopy(centerlines->GetVoronoiDiagram());
  this->CachedPoleIds = vtkSmartPointer<vtkIdList>::New();
  this->CachedPoleIds->DeepCopy(centerlines->GetPoleIds());
  this->CachedSurfaceNPoints = surface->GetNumberOfPoints();
  this->CachedSurfaceNCells = surface->GetNumberOfCells();
  vtkPoints* pts = surface->GetPoints();
  this->CachedPointsMTime = pts ? pts->GetMTime() : 0;
  this->CachedFlipNormals = this->FlipNormals;
}

int vtkSHYXVmtkOpeningCenterlines::RunVoronoiCenterlines(
  vtkPolyData* surface, vtkIdList* sources, vtkIdList* targets, vtkPolyData* out)
{
  if (!surface || !sources || !targets || !out)
  {
    return 0;
  }
  if (sources->GetNumberOfIds() < 1 || targets->GetNumberOfIds() < 1)
  {
    return 0;
  }

  const bool reuse = this->VoronoiCacheMatches(surface);
  using Clock = std::chrono::steady_clock;
  const auto logTime = [](const char* stage, Clock::time_point start) {
    const std::chrono::duration<double> elapsed = Clock::now() - start;
    std::ostringstream message;
    message << "[SHYX VMTK Opening Centerlines] " << stage << " = " << std::fixed
            << std::setprecision(3) << elapsed.count() << " s\n";
    vtkOutputWindowDisplayText(message.str().c_str());
  };
  std::ostringstream runInfo;
  runInfo << "[SHYX VMTK Opening Centerlines] cache=" << (reuse ? "hit" : "miss")
          << "  surface_points=" << surface->GetNumberOfPoints()
          << "  surface_cells=" << surface->GetNumberOfCells()
          << "  inlets=" << sources->GetNumberOfIds() << "  outlets=" << targets->GetNumberOfIds()
          << '\n';
  vtkOutputWindowDisplayText(runInfo.str().c_str());

  vtkNew<vtkSHYXVmtkCenterlineAdapter> centerlines;
  centerlines->SetInputData(surface);
  centerlines->SetSourceSeedIds(sources);
  centerlines->SetTargetSeedIds(targets);
  centerlines->SetRadiusArrayName(kRadiusArrayName);
  centerlines->SetFlipNormals(this->FlipNormals);
  centerlines->SetDelaunayTolerance(1e-3);
  centerlines->SetAppendEndPointsToCenterlines(this->AppendEndPointsToCenterlines);
  const int stopFM =
    (this->StopFastMarchingOnReachingTarget != 0 && targets->GetNumberOfIds() == 1) ? 1 : 0;
  centerlines->SetStopFastMarchingOnReachingTarget(stopFM);

  vtkNew<vtkUnstructuredGrid> delaunayWork;
  vtkNew<vtkPolyData> voronoiWork;
  vtkNew<vtkIdList> poleWork;
  if (reuse)
  {
    this->SetProgressText("VMTK Fast Marching (cached Voronoi)");
    const auto copyStart = Clock::now();
    delaunayWork->ShallowCopy(this->CachedDelaunay);
    voronoiWork->DeepCopy(this->CachedVoronoi);
    poleWork->DeepCopy(this->CachedPoleIds);
    logTime("Cache copy (read)", copyStart);
    std::ostringstream cacheInfo;
    cacheInfo << "[SHYX VMTK Opening Centerlines] Reused Delaunay and Voronoi"
              << "  internal_tetrahedra=" << delaunayWork->GetNumberOfCells()
              << "  voronoi_points=" << voronoiWork->GetNumberOfPoints()
              << "  voronoi_polys=" << voronoiWork->GetNumberOfPolys() << '\n';
    vtkOutputWindowDisplayText(cacheInfo.str().c_str());
    centerlines->SetDelaunayTessellation(delaunayWork);
    centerlines->SetVoronoiDiagram(voronoiWork);
    centerlines->SetPoleIds(poleWork);
  }
  else
  {
    this->SetProgressText("VMTK Delaunay / Voronoi");
    this->ClearVoronoiCache();
  }

  const auto updateStart = Clock::now();
  centerlines->Update();
  logTime("VMTK update total", updateStart);
  if (!reuse)
  {
    const auto copyStart = Clock::now();
    this->StoreVoronoiCache(centerlines, surface);
    if (this->CachedDelaunay)
    {
      logTime("Cache copy (write)", copyStart);
    }
  }
  out->ShallowCopy(centerlines->GetOutput());
  return 1;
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
  os << indent << "StopFastMarchingOnReachingTarget: " << this->StopFastMarchingOnReachingTarget
     << "\n";
  os << indent << "AppendEndPointsToCenterlines: " << this->AppendEndPointsToCenterlines << "\n";
  os << indent << "AdvancementRatio: " << this->AdvancementRatio << "\n";
  os << indent << "ComputeCenterlineAttributes: " << this->ComputeCenterlineAttributes << "\n";
  os << indent << "ExtractCenterlineBranches: " << this->ExtractCenterlineBranches << "\n";
  os << indent << "ComputeCenterlineGeometry: " << this->ComputeCenterlineGeometry << "\n";
  os << indent << "ExtraColumnCount: " << this->ExtraColumnCount << "\n";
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
    double scalar = 0.0;
    std::string name;
  };
  std::vector<OpeningInfo> openings;
  openings.reserve(static_cast<size_t>(nReg));

  for (int r = 0; r < nReg; ++r)
  {
    const vtkIdType sid =
      SeedVertexForOpeningRegion(regionLabeled, rid, origPtOnLabeled, r);
    if (sid < 0)
    {
      vtkErrorMacro(<< "Failed to compute seed point for opening region " << r << ".");
      return 0;
    }

    OpeningInfo info;
    info.sid = sid;
    info.scalar = ComputeRegionRepresentativeScalar(regionLabeled, r, rid, thrArr, thrPointMode,
      origPtOnLabeled, origCellOnLabeled);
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
  for (auto& info : openings)
  {
    info.name = MakeSeedPointLabel(info.sid, duplicateLabelCounter);
    names.push_back(info.name);
    surfacePidPerRegion.push_back(info.sid);
    openingScalars.push_back(info.scalar);
  }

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

  vtkNew<vtkPolyData> vmtkSurface;
  vmtkSurface->ShallowCopy(input);
  EnsurePointGlobalIds(vmtkSurface);

  if (!this->VoronoiCacheMatches(vmtkSurface))
  {
    this->ClearVoronoiCache();
  }

  if (haveTree)
  {
    vtkNew<vtkPolyData> treeOut;
    if (!this->RunVoronoiCenterlines(vmtkSurface, sourceIds, targetIds, treeOut))
    {
      vtkErrorMacro("Voronoi tree centerlines failed.");
      this->Modified();
      return 0;
    }
    AppendCenterlines(outCenterlines, treeOut);
  }

  size_t extraWork = 0;
  size_t extraTotal = 0;
  for (const ExtraGroup& g : extraGroups)
  {
    extraTotal += g.SourceNames.size();
  }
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
        ++extraWork;
        continue;
      }
      if (extraTotal > 0)
      {
        this->UpdateProgress(
          0.55 + 0.35 * static_cast<double>(extraWork) / static_cast<double>(extraTotal));
      }
      ++extraWork;
      vtkNew<vtkPolyData> extraOut;
      if (!this->RunVoronoiCenterlines(vmtkSurface, extraSources, extraTargets, extraOut))
      {
        vtkWarningMacro(<< "Extra_" << (gi + 1) << " traces from '" << g.SourceNames[si]
                        << "' failed.");
        continue;
      }
      if (extraOut->GetNumberOfCells() == 0)
      {
        vtkWarningMacro(<< "Extra_" << (gi + 1) << " traces from '" << g.SourceNames[si]
                        << "' produced no paths.");
        continue;
      }
      AppendCenterlines(outCenterlines, extraOut);
    }
  }

  this->ApplyCenterlinePostProcess(outCenterlines);

  this->Modified();
  return 1;
}

VTK_ABI_NAMESPACE_END
