#include "vtkSHYXDataSetToPartitionedCollection.h"

#include <vtkAbstractArray.h>
#include <vtkAppendPolyData.h>
#include <vtkCellArray.h>
#include <vtkCellType.h>
#include <vtkCellTypes.h>
#include <vtkCellData.h>
#include <vtkCompositeDataSet.h>
#include <vtkDataAssembly.h>
#include <vtkDataArray.h>
#include <vtkDataObject.h>
#include <vtkDataSet.h>
#include <vtkDataSetSurfaceFilter.h>
#include <vtkDoubleArray.h>
#include <vtkExtractCells.h>
#include <vtkFieldData.h>
#include <vtkGenericCell.h>
#include <vtkGeometryFilter.h>
#include <vtkIdList.h>
#include <vtkIdTypeArray.h>
#include <vtkInformation.h>
#include <vtkInformationVector.h>
#include <vtkIntArray.h>
#include <vtkIOSSReader.h>
#include <vtkMath.h>
#include <vtkNew.h>
#include <vtkObjectFactory.h>
#include <vtkPartitionedDataSet.h>
#include <vtkPartitionedDataSetCollection.h>
#include <vtkPointData.h>
#include <vtkPoints.h>
#include <vtkPolyData.h>
#include <vtkPolyDataConnectivityFilter.h>
#include <vtkPolyDataNormals.h>
#include <vtkPolygon.h>
#include <vtkSmartPointer.h>
#include <vtkThreshold.h>
#include <vtkUnstructuredGrid.h>
#include <vtk_ioss.h>
#include VTK_IOSS(Ioss_ElementTopology.h)
#include VTK_IOSS(Ioss_Initializer.h)

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdlib>
#include <limits>
#include <map>
#include <numeric>
#include <set>
#include <sstream>
#include <string>
#include <vector>

#ifdef VTKSHYXDATASETTOPARTITIONEDCOLLECTION_HAVE_TBB
#include <tbb/blocked_range.h>
#include <tbb/parallel_for.h>
#endif

VTK_ABI_NAMESPACE_BEGIN

vtkStandardNewMacro(vtkSHYXDataSetToPartitionedCollection);

namespace
{
/** vtkThreshold BETWEEN upper bound for merged non-positive patch (values <= this, inclusive). */
constexpr double kPartitionLeZeroInclusive = 0.0;
/** vtkThreshold BETWEEN lower bound for high-side patches split by connectivity (values >= this,
 * inclusive). */
constexpr double kPartitionGeOneInclusive = 1.0;
constexpr const char* kBoundaryRadialValueArrayName = "BoundaryRadialValue";
constexpr const char* kBoundaryRadialNormalArrayName = "BoundaryRadialValueNormal";
constexpr const char* kBoundaryVariableArrayPrefix = "BoundaryVariable";
constexpr const char* kNodeSetNamePrefix = "node_";

struct VolumeBoundaryDuplicateWrites
{
  vtkIdType normal = 0;
  vtkIdType variables = 0;
};

std::string JoinArrayNames(const std::vector<std::string>& names)
{
  std::ostringstream joined;
  for (size_t i = 0; i < names.size(); ++i)
  {
    if (i > 0)
    {
      joined << ", ";
    }
    joined << names[i];
  }
  return joined.str();
}

/** vtkIOSSWriter expects contiguous global ids (1..N) per volume block. */
void SetContiguousGlobalIds(vtkUnstructuredGrid* ug)
{
  if (!ug)
  {
    return;
  }
  vtkNew<vtkIdTypeArray> pg;
  pg->SetName("GlobalIds");
  const vtkIdType np = ug->GetNumberOfPoints();
  pg->SetNumberOfTuples(np);
  for (vtkIdType i = 0; i < np; ++i)
  {
    pg->SetValue(i, i + 1);
  }
  ug->GetPointData()->SetGlobalIds(pg);

  vtkNew<vtkIdTypeArray> cg;
  cg->SetName("GlobalIds");
  const vtkIdType nc = ug->GetNumberOfCells();
  cg->SetNumberOfTuples(nc);
  for (vtkIdType i = 0; i < nc; ++i)
  {
    cg->SetValue(i, i + 1);
  }
  ug->GetCellData()->SetGlobalIds(cg);
}

/** Side sets still need contiguous cell GlobalIds; point GlobalIds must stay volume-unique for
 * IOSS. */
void SetContiguousCellGlobalIdsPolyData(vtkPolyData* pd)
{
  if (!pd)
  {
    return;
  }
  vtkNew<vtkIdTypeArray> cg;
  cg->SetName("GlobalIds");
  const vtkIdType nc = pd->GetNumberOfCells();
  cg->SetNumberOfTuples(nc);
  for (vtkIdType i = 0; i < nc; ++i)
  {
    cg->SetValue(i, i + 1);
  }
  pd->GetCellData()->SetGlobalIds(cg);
}

void RestoreSurfacePointGlobalIdsFromVolume(vtkPolyData* surf, vtkUnstructuredGrid* tetVol)
{
  if (!surf || !tetVol)
  {
    return;
  }
  auto* origPt =
    vtkIdTypeArray::SafeDownCast(surf->GetPointData()->GetArray("vtkOriginalPointIds"));
  auto* volPtG = vtkIdTypeArray::SafeDownCast(tetVol->GetPointData()->GetGlobalIds());
  if (!origPt || !volPtG)
  {
    return;
  }
  const vtkIdType np = surf->GetNumberOfPoints();
  vtkNew<vtkIdTypeArray> pg;
  pg->SetName("GlobalIds");
  pg->SetNumberOfTuples(np);
  for (vtkIdType p = 0; p < np; ++p)
  {
    pg->SetValue(p, volPtG->GetValue(origPt->GetValue(p)));
  }
  surf->GetPointData()->SetGlobalIds(pg);
}

void AssignStandalonePatchPointGlobalIds(vtkPolyData* pd, vtkIdType& nextGid)
{
  const vtkIdType npt = pd->GetNumberOfPoints();
  vtkNew<vtkIdTypeArray> pg;
  pg->SetName("GlobalIds");
  pg->SetNumberOfTuples(npt);
  for (vtkIdType p = 0; p < npt; ++p)
  {
    pg->SetValue(p, nextGid + p);
  }
  nextGid += npt;
  pd->GetPointData()->SetGlobalIds(pg);
}

bool IsVolumeCellType(int t)
{
  // Do not silently discard an unlisted 3-D cell in a mixed grid: the explicit
  // compatibility check below must either reject it or retain it for another exporter.
  return vtkCellTypes::GetDimension(static_cast<unsigned char>(t)) == 3;
}

const Ioss::ElementTopology* ExodusTopology(int cellType)
{
  // Match vtkIOSSWriter's supported first-order element topologies. A voxel is
  // normalized to a hexahedron before this function is used.
  static const Ioss::Initializer initializeIoss;
  const char*                    name = nullptr;
  switch (cellType)
  {
    case VTK_TETRA:
      name = "tet4";
      break;
    case VTK_HEXAHEDRON:
      name = "hex8";
      break;
    case VTK_WEDGE:
      name = "wedge6";
      break;
    case VTK_PYRAMID:
      name = "pyramid5";
      break;
    default:
      return nullptr;
  }
  return Ioss::ElementTopology::factory(name);
}

/** vtkIOSSWriter reorders linear wedge nodes to 3,4,5,0,1,2; other first-order cells are unchanged.
 */
int IossNodeToVtkNode(int cellType, int iossNode)
{
  return cellType == VTK_WEDGE ? (iossNode + 3) % 6 : iossNode;
}

/** Preserve cells/arrays while converting voxel connectivity to the writer's hex8 topology. */
vtkSmartPointer<vtkUnstructuredGrid> NormalizeVoxels(vtkUnstructuredGrid* input)
{
  bool hasVoxels = false;
  for (vtkIdType i = 0; i < input->GetNumberOfCells(); ++i)
  {
    hasVoxels |= input->GetCellType(i) == VTK_VOXEL;
  }
  vtkSmartPointer<vtkUnstructuredGrid> result = vtkSmartPointer<vtkUnstructuredGrid>::New();
  if (!hasVoxels)
  {
    result->DeepCopy(input);
    return result;
  }
  result->SetPoints(input->GetPoints());
  result->Allocate(input->GetNumberOfCells());
  vtkNew<vtkGenericCell> cell;
  for (vtkIdType i = 0; i < input->GetNumberOfCells(); ++i)
  {
    input->GetCell(i, cell);
    if (cell->GetCellType() == VTK_VOXEL)
    {
      constexpr int order[8] = { 0, 1, 3, 2, 4, 5, 7, 6 };
      vtkIdType     ids[8];
      for (int j = 0; j < 8; ++j)
      {
        ids[j] = cell->GetPointId(order[j]);
      }
      result->InsertNextCell(VTK_HEXAHEDRON, 8, ids);
    }
    else if (cell->GetCellType() == VTK_POLYHEDRON)
    {
      // Keep the full face stream in the explicitly non-Exodus path.
      vtkNew<vtkIdList> faces;
      input->GetFaceStream(i, faces);
      result->InsertNextCell(VTK_POLYHEDRON, faces);
    }
    else
    {
      result->InsertNextCell(cell->GetCellType(), cell->GetPointIds());
    }
  }
  result->GetPointData()->DeepCopy(input->GetPointData());
  result->GetCellData()->DeepCopy(input->GetCellData());
  result->GetFieldData()->DeepCopy(input->GetFieldData());
  return result;
}

/** Side-set cell array element_side: (volume cell GlobalId, Exodus face 1..N). PassThrough ids. */
bool PrepareVolumeBoundarySurfaceForIoss(
  vtkUnstructuredGrid* vol, vtkPolyData* surf, std::string& error)
{
  if (!vol || !surf || surf->GetNumberOfCells() == 0)
  {
    return true;
  }

  auto* origCell =
    vtkIdTypeArray::SafeDownCast(surf->GetCellData()->GetArray("vtkOriginalCellIds"));
  auto* origPt =
    vtkIdTypeArray::SafeDownCast(surf->GetPointData()->GetArray("vtkOriginalPointIds"));
  auto* volCellG = vtkIdTypeArray::SafeDownCast(vol->GetCellData()->GetGlobalIds());
  auto* volPtG = vtkIdTypeArray::SafeDownCast(vol->GetPointData()->GetGlobalIds());
  if (!origCell || !origPt || !volCellG || !volPtG)
  {
    error = "Surface extraction did not preserve the volume cell/point mappings or GlobalIds.";
    return false;
  }

  const vtkIdType nf = surf->GetNumberOfCells();
  vtkNew<vtkIntArray> es;
  es->SetName("element_side");
  es->SetNumberOfComponents(2);
  es->SetNumberOfTuples(nf);

  vtkNew<vtkIdList> cpts;
  vtkNew<vtkIdList> volumePoints;
  for (vtkIdType fi = 0; fi < nf; ++fi)
  {
    const vtkIdType ocid = origCell->GetValue(fi);
    const vtkIdType globalElem = volCellG->GetValue(ocid);
    surf->GetCellPoints(fi, cpts);
    std::vector<vtkIdType> surfaceIds;
    for (vtkIdType j = 0; j < cpts->GetNumberOfIds(); ++j)
    {
      surfaceIds.push_back(origPt->GetValue(cpts->GetId(j)));
    }
    std::sort(surfaceIds.begin(), surfaceIds.end());
    const int   cellType = vol->GetCellType(ocid);
    const auto* topology = ExodusTopology(cellType);
    vol->GetCellPoints(ocid, volumePoints);
    int exodusFace = 0;
    if (topology && volumePoints->GetNumberOfIds() == topology->number_nodes())
    {
      for (int side = 1; side <= topology->number_faces(); ++side)
      {
        std::vector<vtkIdType> faceIds;
        for (int node : topology->face_connectivity(side))
        {
          faceIds.push_back(volumePoints->GetId(IossNodeToVtkNode(cellType, node)));
        }
        std::sort(faceIds.begin(), faceIds.end());
        if (faceIds == surfaceIds)
        {
          exodusFace = side;
          break;
        }
      }
    }
    if (exodusFace == 0 || globalElem > std::numeric_limits<int>::max())
    {
      error = "Cannot map boundary face " + std::to_string(fi) + " of volume cell " +
        std::to_string(ocid) + " to an Exodus side; no element_side array was generated.";
      return false;
    }
    es->SetTuple2(fi, static_cast<int>(globalElem), exodusFace);
  }
  surf->GetCellData()->AddArray(es);
  return true;
}

vtkSmartPointer<vtkPolyData> BuildNodeSetPolyData(vtkPolyData* sideSurface)
{
  vtkSmartPointer<vtkPolyData> out = vtkSmartPointer<vtkPolyData>::New();
  vtkNew<vtkPoints> pts;
  pts->DeepCopy(sideSurface->GetPoints());
  out->SetPoints(pts);
  vtkNew<vtkCellArray> verts;
  const vtkIdType n = pts->GetNumberOfPoints();
  for (vtkIdType p = 0; p < n; ++p)
  {
    verts->InsertNextCell(1, &p);
  }
  out->SetVerts(verts);
  out->GetPointData()->DeepCopy(sideSurface->GetPointData());
  out->GetCellData()->Initialize();
  SetContiguousCellGlobalIdsPolyData(out);
  return out;
}

/**
 * vtkPolyDataConnectivityFilter often keeps the full input point list; only some points are
 * referenced by extracted cells. Drop unreferenced points and remap connectivity so each side{i} /
 * node{i} contains only vertices used by that patch's cells.
 */
void StripUnreferencedPoints(vtkPolyData* pd)
{
  if (!pd || pd->GetNumberOfPoints() == 0 || pd->GetNumberOfCells() == 0)
  {
    return;
  }

  pd->BuildCells();
  const vtkIdType np = pd->GetNumberOfPoints();
  std::vector<unsigned char> used(static_cast<size_t>(np), 0);
  vtkNew<vtkIdList> cpts;

  for (vtkIdType cid = 0; cid < pd->GetNumberOfCells(); ++cid)
  {
    pd->GetCellPoints(cid, cpts);
    for (vtkIdType i = 0; i < cpts->GetNumberOfIds(); ++i)
    {
      const vtkIdType pid = cpts->GetId(i);
      if (pid >= 0 && pid < np)
      {
        used[static_cast<size_t>(pid)] = 1;
      }
    }
  }

  vtkIdType nUsed = 0;
  for (vtkIdType p = 0; p < np; ++p)
  {
    if (used[static_cast<size_t>(p)])
    {
      ++nUsed;
    }
  }

  if (nUsed == np)
  {
    return;
  }

  std::vector<vtkIdType> oldToNew(static_cast<size_t>(np), -1);
  vtkIdType newIx = 0;
  for (vtkIdType p = 0; p < np; ++p)
  {
    if (used[static_cast<size_t>(p)])
    {
      oldToNew[static_cast<size_t>(p)] = newIx++;
    }
  }

  vtkNew<vtkPoints> newPts;
  newPts->SetNumberOfPoints(nUsed);
  for (vtkIdType p = 0; p < np; ++p)
  {
    if (!used[static_cast<size_t>(p)])
    {
      continue;
    }
    double x[3];
    pd->GetPoint(p, x);
    newPts->SetPoint(oldToNew[static_cast<size_t>(p)], x);
  }

  vtkPointData* ipd = pd->GetPointData();
  vtkNew<vtkPointData> opd;
  for (int ai = 0; ai < ipd->GetNumberOfArrays(); ++ai)
  {
    vtkAbstractArray* arr = ipd->GetAbstractArray(ai);
    if (!arr || static_cast<vtkIdType>(arr->GetNumberOfTuples()) != np)
    {
      continue;
    }
    vtkAbstractArray* na = arr->NewInstance();
    na->SetName(arr->GetName());
    na->SetNumberOfComponents(arr->GetNumberOfComponents());
    na->SetNumberOfTuples(nUsed);
    for (vtkIdType p = 0; p < np; ++p)
    {
      if (used[static_cast<size_t>(p)])
      {
        na->SetTuple(oldToNew[static_cast<size_t>(p)], p, arr);
      }
    }
    opd->AddArray(na);
    na->Delete();
  }

  vtkNew<vtkCellArray> newVerts;
  vtkNew<vtkCellArray> newLines;
  vtkNew<vtkCellArray> newPolys;
  vtkNew<vtkCellArray> newStrips;

  for (vtkIdType cid = 0; cid < pd->GetNumberOfCells(); ++cid)
  {
    const int ct = pd->GetCellType(cid);
    pd->GetCellPoints(cid, cpts);
    const int ncp = cpts->GetNumberOfIds();
    std::vector<vtkIdType> mapped(static_cast<size_t>(ncp));
    for (vtkIdType i = 0; i < ncp; ++i)
    {
      mapped[static_cast<size_t>(i)] = oldToNew[static_cast<size_t>(cpts->GetId(i))];
    }

    switch (ct)
    {
      case VTK_VERTEX:
      case VTK_POLY_VERTEX:
        newVerts->InsertNextCell(ncp, mapped.data());
        break;
      case VTK_LINE:
      case VTK_POLY_LINE:
        newLines->InsertNextCell(ncp, mapped.data());
        break;
      case VTK_TRIANGLE:
      case VTK_QUAD:
      case VTK_POLYGON:
      case VTK_PIXEL:
        newPolys->InsertNextCell(ncp, mapped.data());
        break;
      case VTK_TRIANGLE_STRIP:
        newStrips->InsertNextCell(ncp, mapped.data());
        break;
      default:
        if (ncp == 1)
        {
          newVerts->InsertNextCell(1, mapped.data());
        }
        else if (ncp == 2)
        {
          newLines->InsertNextCell(2, mapped.data());
        }
        else if (ncp >= 3)
        {
          newPolys->InsertNextCell(ncp, mapped.data());
        }
        break;
    }
  }

  pd->SetPoints(newPts);
  pd->SetVerts(newVerts);
  pd->SetLines(newLines);
  pd->SetPolys(newPolys);
  pd->SetStrips(newStrips);
  vtkPointData* outp = pd->GetPointData();
  outp->ShallowCopy(opd);
  if (vtkIdTypeArray* g = vtkIdTypeArray::SafeDownCast(outp->GetAbstractArray("GlobalIds")))
  {
    outp->SetGlobalIds(g);
  }
  if (vtkDataArray* nrm = outp->GetArray("Normals"))
  {
    outp->SetNormals(nrm);
  }
  pd->Modified();
}

double TriangleArea(const double a[3], const double b[3], const double c[3])
{
  double ab[3] = { b[0] - a[0], b[1] - a[1], b[2] - a[2] };
  double ac[3] = { c[0] - a[0], c[1] - a[1], c[2] - a[2] };
  double cp[3];
  vtkMath::Cross(ab, ac, cp);
  return 0.5 * vtkMath::Norm(cp);
}

/** Sum of per-cell areas (triangles via cross product; larger polygons via
 * vtkPolygon::ComputeArea). */
double ComputePolyDataSurfaceArea(vtkPolyData* pd)
{
  if (!pd || pd->GetNumberOfCells() == 0)
  {
    return 0.0;
  }
  double sum = 0.0;
  vtkPoints* pts = pd->GetPoints();
  vtkNew<vtkIdList> ids;
  for (vtkIdType cid = 0; cid < pd->GetNumberOfCells(); ++cid)
  {
    pd->GetCellPoints(cid, ids);
    const int n = ids->GetNumberOfIds();
    if (n < 3 || !pts)
    {
      continue;
    }
    if (n == 3)
    {
      double p0[3], p1[3], p2[3];
      pts->GetPoint(ids->GetId(0), p0);
      pts->GetPoint(ids->GetId(1), p1);
      pts->GetPoint(ids->GetId(2), p2);
      sum += TriangleArea(p0, p1, p2);
    }
    else
    {
      double polyN[3];
      sum += vtkPolygon::ComputeArea(pts, static_cast<vtkIdType>(n), ids->GetPointer(0), polyN);
    }
  }
  return sum;
}

void SortSidePiecesByAreaDescending(std::vector<vtkSmartPointer<vtkPolyData>>* pieces)
{
  if (!pieces || pieces->size() <= 1)
  {
    return;
  }
  const size_t n = pieces->size();
  std::vector<double> areas;
  areas.reserve(n);
  for (const auto& p : *pieces)
  {
    areas.push_back(ComputePolyDataSurfaceArea(p.GetPointer()));
  }
  std::vector<size_t> order(n);
  std::iota(order.begin(), order.end(), size_t{ 0 });
  std::stable_sort(
    order.begin(), order.end(), [&areas](size_t a, size_t b) { return areas[a] > areas[b]; });
  std::vector<vtkSmartPointer<vtkPolyData>> sorted;
  sorted.reserve(n);
  for (size_t idx : order)
  {
    sorted.push_back((*pieces)[idx]);
  }
  *pieces = std::move(sorted);
}

double Cross2D(const double a[2], const double b[2])
{
  return a[0] * b[1] - a[1] * b[0];
}

void AddCountedEdge(
  std::map<std::pair<vtkIdType, vtkIdType>, int>& edgeCounts, vtkIdType a, vtkIdType b)
{
  if (a == b)
  {
    return;
  }
  if (b < a)
  {
    std::swap(a, b);
  }
  ++edgeCounts[std::make_pair(a, b)];
}

bool ComputeAverageCellNormal(vtkPolyData* pd, double normal[3])
{
  normal[0] = normal[1] = normal[2] = 0.0;
  if (!pd || !pd->GetPoints())
  {
    return false;
  }

  vtkNew<vtkIdList> cpts;
  double p0[3], p1[3], p2[3], e1[3], e2[3], n[3];
  for (vtkIdType cid = 0; cid < pd->GetNumberOfCells(); ++cid)
  {
    pd->GetCellPoints(cid, cpts);
    if (cpts->GetNumberOfIds() < 3)
    {
      continue;
    }
    pd->GetPoint(cpts->GetId(0), p0);
    for (vtkIdType k = 1; k + 1 < cpts->GetNumberOfIds(); ++k)
    {
      pd->GetPoint(cpts->GetId(k), p1);
      pd->GetPoint(cpts->GetId(k + 1), p2);
      vtkMath::Subtract(p1, p0, e1);
      vtkMath::Subtract(p2, p0, e2);
      vtkMath::Cross(e1, e2, n);
      normal[0] += n[0];
      normal[1] += n[1];
      normal[2] += n[2];
    }
  }

  const double len = vtkMath::Norm(normal);
  if (len <= 1e-30 || !vtkMath::IsFinite(len))
  {
    return false;
  }
  normal[0] /= len;
  normal[1] /= len;
  normal[2] /= len;
  return true;
}

/**
 * For one side-set block, add point scalars 1 - x^exponent in the fitted local plane,
 * where x is the normalized radial coordinate. Boundary points are explicitly 0; the center is 1.
 * Cell values are the
 * average of their point values so vtkIOSSWriter can expose the array under Side Set Arrays. No
 * locator fallback is used: points whose ray does not intersect a boundary segment receive NaN.
 */
void AddBoundaryRadialValueArray(vtkPolyData* pd, const char* arrayName, double exponent)
{
  if (!pd || !arrayName || arrayName[0] == '\0')
  {
    return;
  }

  const vtkIdType nPts = pd->GetNumberOfPoints();
  const vtkIdType nCells = pd->GetNumberOfCells();
  vtkNew<vtkDoubleArray> values;
  values->SetName(arrayName);
  values->SetNumberOfComponents(1);
  values->SetNumberOfTuples(nPts);
  const double nanv = std::numeric_limits<double>::quiet_NaN();
  values->Fill(nanv);

  vtkNew<vtkDoubleArray> cellValues;
  cellValues->SetName(arrayName);
  cellValues->SetNumberOfComponents(1);
  cellValues->SetNumberOfTuples(nCells);
  cellValues->Fill(nanv);

  if (nPts == 0 || nCells == 0 || !pd->GetPoints())
  {
    pd->GetPointData()->RemoveArray(arrayName);
    pd->GetPointData()->AddArray(values);
    pd->GetCellData()->RemoveArray(arrayName);
    pd->GetCellData()->AddArray(cellValues);
    return;
  }

  std::map<std::pair<vtkIdType, vtkIdType>, int> edgeCounts;
  vtkNew<vtkIdList> cpts;
  for (vtkIdType cid = 0; cid < pd->GetNumberOfCells(); ++cid)
  {
    pd->GetCellPoints(cid, cpts);
    const vtkIdType ncp = cpts->GetNumberOfIds();
    if (ncp == 2)
    {
      AddCountedEdge(edgeCounts, cpts->GetId(0), cpts->GetId(1));
      continue;
    }
    if (ncp < 3)
    {
      continue;
    }
    for (vtkIdType k = 0; k < ncp; ++k)
    {
      AddCountedEdge(edgeCounts, cpts->GetId(k), cpts->GetId((k + 1) % ncp));
    }
  }

  std::vector<std::pair<vtkIdType, vtkIdType>> boundaryEdges;
  std::vector<unsigned char> isBoundaryPoint(static_cast<size_t>(nPts), 0);
  for (const auto& item : edgeCounts)
  {
    if (item.second != 1)
    {
      continue;
    }
    const vtkIdType a = item.first.first;
    const vtkIdType b = item.first.second;
    if (a < 0 || a >= nPts || b < 0 || b >= nPts)
    {
      continue;
    }
    boundaryEdges.push_back(item.first);
    isBoundaryPoint[static_cast<size_t>(a)] = 1;
    isBoundaryPoint[static_cast<size_t>(b)] = 1;
  }

  if (boundaryEdges.empty())
  {
    pd->GetPointData()->RemoveArray(arrayName);
    pd->GetPointData()->AddArray(values);
    pd->GetCellData()->RemoveArray(arrayName);
    pd->GetCellData()->AddArray(cellValues);
    return;
  }

  double center[3] = { 0.0, 0.0, 0.0 };
  vtkIdType nBoundaryPts = 0;
  double x[3];
  for (vtkIdType p = 0; p < nPts; ++p)
  {
    if (!isBoundaryPoint[static_cast<size_t>(p)])
    {
      continue;
    }
    pd->GetPoint(p, x);
    center[0] += x[0];
    center[1] += x[1];
    center[2] += x[2];
    ++nBoundaryPts;
  }
  if (nBoundaryPts == 0)
  {
    pd->GetPointData()->RemoveArray(arrayName);
    pd->GetPointData()->AddArray(values);
    pd->GetCellData()->RemoveArray(arrayName);
    pd->GetCellData()->AddArray(cellValues);
    return;
  }
  center[0] /= static_cast<double>(nBoundaryPts);
  center[1] /= static_cast<double>(nBoundaryPts);
  center[2] /= static_cast<double>(nBoundaryPts);

  double normal[3];
  if (!ComputeAverageCellNormal(pd, normal))
  {
    pd->GetPointData()->RemoveArray(arrayName);
    pd->GetPointData()->AddArray(values);
    pd->GetCellData()->RemoveArray(arrayName);
    pd->GetCellData()->AddArray(cellValues);
    return;
  }

  double axisU[3], axisV[3];
  vtkMath::Perpendiculars(normal, axisU, axisV, 0.0);

  std::vector<std::array<double, 2>> uv(static_cast<size_t>(nPts));
  double scale = 0.0;
  for (vtkIdType p = 0; p < nPts; ++p)
  {
    pd->GetPoint(p, x);
    const double rel[3] = { x[0] - center[0], x[1] - center[1], x[2] - center[2] };
    uv[static_cast<size_t>(p)] = { vtkMath::Dot(rel, axisU), vtkMath::Dot(rel, axisV) };
    scale = std::max(scale, std::abs(uv[static_cast<size_t>(p)][0]));
    scale = std::max(scale, std::abs(uv[static_cast<size_t>(p)][1]));
  }

  const double geomTol = 1e-12 * std::max(1.0, scale);
  const double rayTol = 1e-9;
  double* radialValues = values->GetPointer(0);
  auto assignRadialValue = [&](vtkIdType p) {
    if (isBoundaryPoint[static_cast<size_t>(p)])
    {
      radialValues[p] = 0.0;
      return;
    }

    const double q[2] = { uv[static_cast<size_t>(p)][0], uv[static_cast<size_t>(p)][1] };
    const double qNorm = std::sqrt(q[0] * q[0] + q[1] * q[1]);
    if (qNorm <= geomTol)
    {
      radialValues[p] = 1.0;
      return;
    }

    double bestS = std::numeric_limits<double>::infinity();
    for (const auto& edge : boundaryEdges)
    {
      const double a[2] = { uv[static_cast<size_t>(edge.first)][0],
        uv[static_cast<size_t>(edge.first)][1] };
      const double b[2] = { uv[static_cast<size_t>(edge.second)][0],
        uv[static_cast<size_t>(edge.second)][1] };
      const double e[2] = { b[0] - a[0], b[1] - a[1] };
      const double denom = Cross2D(q, e);
      if (std::abs(denom) <= geomTol * qNorm)
      {
        continue;
      }
      const double s = Cross2D(a, e) / denom;
      const double u = Cross2D(a, q) / denom;
      if (s >= 1.0 - rayTol && u >= -rayTol && u <= 1.0 + rayTol && s < bestS)
      {
        bestS = s;
      }
    }

    if (vtkMath::IsFinite(bestS) && bestS > 0.0)
    {
      double raw = 1.0 / bestS;
      raw = std::max(0.0, std::min(1.0, raw));
      radialValues[p] = 1.0 - std::pow(raw, exponent);
    }
  };

#ifdef VTKSHYXDATASETTOPARTITIONEDCOLLECTION_HAVE_TBB
  tbb::parallel_for(
    tbb::blocked_range<vtkIdType>(0, nPts, 64), [&](const tbb::blocked_range<vtkIdType>& range) {
      for (vtkIdType p = range.begin(); p != range.end(); ++p)
      {
        assignRadialValue(p);
      }
    });
#else
  for (vtkIdType p = 0; p < nPts; ++p)
  {
    assignRadialValue(p);
  }
#endif

  for (vtkIdType cid = 0; cid < nCells; ++cid)
  {
    pd->GetCellPoints(cid, cpts);
    double sum = 0.0;
    vtkIdType count = 0;
    for (vtkIdType k = 0; k < cpts->GetNumberOfIds(); ++k)
    {
      const vtkIdType pid = cpts->GetId(k);
      if (pid < 0 || pid >= nPts)
      {
        continue;
      }
      const double v = values->GetValue(pid);
      if (!vtkMath::IsFinite(v))
      {
        continue;
      }
      sum += v;
      ++count;
    }
    if (count > 0)
    {
      cellValues->SetValue(cid, sum / static_cast<double>(count));
    }
  }

  pd->GetPointData()->RemoveArray(arrayName);
  pd->GetPointData()->AddArray(values);
  pd->GetCellData()->RemoveArray(arrayName);
  pd->GetCellData()->AddArray(cellValues);
}

void InitializeVolumeBoundaryRadialNormalArray(vtkUnstructuredGrid* volume, const char* arrayName)
{
  if (!volume || !arrayName || arrayName[0] == '\0')
  {
    return;
  }

  vtkNew<vtkDoubleArray> values;
  values->SetName(arrayName);
  values->SetNumberOfComponents(3);
  values->SetNumberOfTuples(volume->GetNumberOfPoints());
  values->Fill(std::numeric_limits<double>::quiet_NaN());

  volume->GetPointData()->RemoveArray(arrayName);
  volume->GetPointData()->AddArray(values);
}

std::vector<std::string> BoundaryVariableArrayNames(size_t nVariables)
{
  std::vector<std::string> names;
  names.reserve(nVariables);
  for (size_t i = 0; i < nVariables; ++i)
  {
    names.push_back(std::string(kBoundaryVariableArrayPrefix) + std::to_string(i + 1));
  }
  return names;
}

void InitializeVolumeBoundaryVariableArrays(
  vtkUnstructuredGrid* volume, const std::vector<std::string>& arrayNames)
{
  if (!volume)
  {
    return;
  }

  for (const std::string& arrayName : arrayNames)
  {
    if (arrayName.empty())
    {
      continue;
    }

    vtkNew<vtkDoubleArray> values;
    values->SetName(arrayName.c_str());
    values->SetNumberOfComponents(1);
    values->SetNumberOfTuples(volume->GetNumberOfPoints());
    values->Fill(std::numeric_limits<double>::quiet_NaN());

    volume->GetPointData()->RemoveArray(arrayName.c_str());
    volume->GetPointData()->AddArray(values);
  }
}

VolumeBoundaryDuplicateWrites AccumulateBoundaryRadialNormalToVolume(vtkPolyData* side,
  vtkUnstructuredGrid* volume, const char* radialArrayName, const char* vectorArrayName,
  const std::vector<std::string>& variableArrayNames, const std::vector<double>& variables,
  bool writeNormal, bool writeVariables, bool useRadialValueForNormal,
  std::vector<unsigned int>& volumeNormalWriteCounts,
  std::vector<std::vector<unsigned int>>& volumeVariableWriteCounts)
{
  VolumeBoundaryDuplicateWrites duplicates;
  if (!side || !volume || (!writeNormal && !writeVariables))
  {
    return duplicates;
  }
  if (writeNormal && (!vectorArrayName || vectorArrayName[0] == '\0'))
  {
    return duplicates;
  }
  if (writeVariables && (variableArrayNames.empty() || variables.empty()))
  {
    return duplicates;
  }

  double normal[3] = { 0.0, 0.0, 0.0 };
  if (writeNormal && !ComputeAverageCellNormal(side, normal))
  {
    return duplicates;
  }

  vtkDataArray* sideValues = (writeNormal && useRadialValueForNormal)
    ? vtkDataArray::SafeDownCast(side->GetPointData()->GetArray(radialArrayName))
    : nullptr;
  vtkDataArray* sideGids = vtkDataArray::SafeDownCast(side->GetPointData()->GetGlobalIds());
  vtkDoubleArray* volumeVectors = writeNormal
    ? vtkDoubleArray::SafeDownCast(volume->GetPointData()->GetArray(vectorArrayName))
    : nullptr;
  if (!sideGids || sideGids->GetNumberOfTuples() != side->GetNumberOfPoints())
  {
    return duplicates;
  }
  if (writeNormal &&
    (!volumeVectors || volumeVectors->GetNumberOfComponents() != 3 ||
      volumeVectors->GetNumberOfTuples() != volume->GetNumberOfPoints()))
  {
    return duplicates;
  }
  if (writeNormal && useRadialValueForNormal &&
    (!sideValues || sideValues->GetNumberOfComponents() < 1 ||
      sideValues->GetNumberOfTuples() != side->GetNumberOfPoints()))
  {
    return duplicates;
  }

  std::vector<vtkDoubleArray*> volumeVariables;
  if (writeVariables)
  {
    volumeVariables.reserve(variableArrayNames.size());
    for (const std::string& arrayName : variableArrayNames)
    {
      vtkDoubleArray* arr =
        vtkDoubleArray::SafeDownCast(volume->GetPointData()->GetArray(arrayName.c_str()));
      if (!arr || arr->GetNumberOfComponents() != 1 ||
        arr->GetNumberOfTuples() != volume->GetNumberOfPoints())
      {
        return duplicates;
      }
      volumeVariables.push_back(arr);
    }
  }

  const vtkIdType nVolumePts = volume->GetNumberOfPoints();
  if (static_cast<vtkIdType>(volumeNormalWriteCounts.size()) != nVolumePts)
  {
    volumeNormalWriteCounts.assign(static_cast<size_t>(nVolumePts), 0);
  }
  if (writeVariables)
  {
    if (volumeVariableWriteCounts.size() != volumeVariables.size())
    {
      volumeVariableWriteCounts.assign(volumeVariables.size(), {});
    }
    for (std::vector<unsigned int>& counts : volumeVariableWriteCounts)
    {
      if (static_cast<vtkIdType>(counts.size()) != nVolumePts)
      {
        counts.assign(static_cast<size_t>(nVolumePts), 0);
      }
    }
  }

  vtkIdType duplicateNormalWrites = 0;
  vtkIdType duplicateVariableWrites = 0;
  for (vtkIdType p = 0; p < side->GetNumberOfPoints(); ++p)
  {
    const vtkIdType volumePointId = static_cast<vtkIdType>(sideGids->GetComponent(p, 0)) - 1;
    if (volumePointId < 0 || volumePointId >= nVolumePts)
    {
      continue;
    }

    if (writeNormal)
    {
      const double v = useRadialValueForNormal ? sideValues->GetComponent(p, 0) : 1.0;
      if (!vtkMath::IsFinite(v))
      {
        continue;
      }

      if (volumeNormalWriteCounts[static_cast<size_t>(volumePointId)] > 0)
      {
        ++duplicateNormalWrites;
      }

      const double normalWeight = useRadialValueForNormal ? v : 1.0;
      const double contribution[3] = { normalWeight * normal[0], normalWeight * normal[1],
        normalWeight * normal[2] };
      unsigned int& writeCount = volumeNormalWriteCounts[static_cast<size_t>(volumePointId)];
      if (writeCount == 0)
      {
        volumeVectors->SetTuple(volumePointId, contribution);
      }
      else
      {
        double out[3];
        volumeVectors->GetTuple(volumePointId, out);
        out[0] += contribution[0];
        out[1] += contribution[1];
        out[2] += contribution[2];
        volumeVectors->SetTuple(volumePointId, out);
      }
      ++writeCount;
    }

    if (writeVariables)
    {
      bool wroteAnyVariable = false;
      bool duplicateThisPoint = false;
      for (size_t i = 0; i < volumeVariables.size(); ++i)
      {
        if (i >= variables.size() || !vtkMath::IsFinite(variables[i]))
        {
          continue;
        }

        unsigned int& writeCount = volumeVariableWriteCounts[i][static_cast<size_t>(volumePointId)];
        if (writeCount > 0)
        {
          duplicateThisPoint = true;
        }

        const double value = variables[i];
        const double current = volumeVariables[i]->GetValue(volumePointId);
        if (!vtkMath::IsFinite(current) || writeCount == 0)
        {
          volumeVariables[i]->SetValue(volumePointId, value);
        }
        else
        {
          volumeVariables[i]->SetValue(volumePointId, current + value);
        }
        ++writeCount;
        wroteAnyVariable = true;
      }
      if (wroteAnyVariable && duplicateThisPoint)
      {
        ++duplicateVariableWrites;
      }
    }
  }
  duplicates.normal = duplicateNormalWrites;
  duplicates.variables = duplicateVariableWrites;
  return duplicates;
}

void AverageRepeatedBoundaryRadialNormalWrites(vtkUnstructuredGrid* volume,
  const char* vectorArrayName, const std::vector<std::string>& variableArrayNames,
  const std::vector<unsigned int>& normalWriteCounts,
  const std::vector<std::vector<unsigned int>>& variableWriteCounts)
{
  if (!volume || !vectorArrayName || vectorArrayName[0] == '\0')
  {
    return;
  }

  vtkDoubleArray* volumeVectors =
    vtkDoubleArray::SafeDownCast(volume->GetPointData()->GetArray(vectorArrayName));
  if (!volumeVectors || volumeVectors->GetNumberOfComponents() != 3 ||
    volumeVectors->GetNumberOfTuples() != volume->GetNumberOfPoints() ||
    static_cast<vtkIdType>(normalWriteCounts.size()) != volume->GetNumberOfPoints())
  {
    return;
  }

  std::vector<vtkDoubleArray*> volumeVariables;
  volumeVariables.reserve(variableArrayNames.size());
  for (const std::string& arrayName : variableArrayNames)
  {
    vtkDoubleArray* arr =
      vtkDoubleArray::SafeDownCast(volume->GetPointData()->GetArray(arrayName.c_str()));
    if (arr && arr->GetNumberOfComponents() == 1 &&
      arr->GetNumberOfTuples() == volume->GetNumberOfPoints())
    {
      volumeVariables.push_back(arr);
    }
  }

  for (vtkIdType p = 0; p < volume->GetNumberOfPoints(); ++p)
  {
    const unsigned int normalCount = normalWriteCounts[static_cast<size_t>(p)];
    if (normalCount > 1)
    {
      double out[3];
      volumeVectors->GetTuple(p, out);
      out[0] /= static_cast<double>(normalCount);
      out[1] /= static_cast<double>(normalCount);
      out[2] /= static_cast<double>(normalCount);
      volumeVectors->SetTuple(p, out);
    }

    for (size_t i = 0; i < volumeVariables.size(); ++i)
    {
      if (i >= variableWriteCounts.size() ||
        static_cast<vtkIdType>(variableWriteCounts[i].size()) != volume->GetNumberOfPoints())
      {
        continue;
      }
      const unsigned int variableCount = variableWriteCounts[i][static_cast<size_t>(p)];
      if (variableCount <= 1)
      {
        continue;
      }
      volumeVariables[i]->SetValue(
        p, volumeVariables[i]->GetValue(p) / static_cast<double>(variableCount));
    }
  }
}

void AddBoundaryVolumeFieldArraysToSide(vtkPolyData* side, const char* radialArrayName,
  const char* vectorArrayName, const std::vector<std::string>& variableArrayNames,
  const std::vector<double>& variables, bool useRadialValueForNormal)
{
  if (!side || !vectorArrayName || vectorArrayName[0] == '\0')
  {
    return;
  }

  vtkDataArray* radial = useRadialValueForNormal
    ? vtkDataArray::SafeDownCast(side->GetPointData()->GetArray(radialArrayName))
    : nullptr;
  if (useRadialValueForNormal &&
    (!radial || radial->GetNumberOfComponents() < 1 ||
      radial->GetNumberOfTuples() != side->GetNumberOfPoints()))
  {
    return;
  }

  double normal[3];
  if (!ComputeAverageCellNormal(side, normal))
  {
    normal[0] = normal[1] = normal[2] = 0.0;
  }

  vtkNew<vtkDoubleArray> normalArray;
  normalArray->SetName(vectorArrayName);
  normalArray->SetNumberOfComponents(3);
  normalArray->SetNumberOfTuples(side->GetNumberOfPoints());
  for (vtkIdType p = 0; p < side->GetNumberOfPoints(); ++p)
  {
    const double v = useRadialValueForNormal ? radial->GetComponent(p, 0) : 1.0;
    const double weight = useRadialValueForNormal && vtkMath::IsFinite(v) ? v : 1.0;
    const double tuple[3] = { weight * normal[0], weight * normal[1], weight * normal[2] };
    normalArray->SetTuple(p, tuple);
  }
  side->GetPointData()->RemoveArray(vectorArrayName);
  side->GetPointData()->AddArray(normalArray);

  for (size_t i = 0; i < variableArrayNames.size(); ++i)
  {
    vtkNew<vtkDoubleArray> arr;
    arr->SetName(variableArrayNames[i].c_str());
    arr->SetNumberOfComponents(1);
    arr->SetNumberOfTuples(side->GetNumberOfPoints());
    const double value = i < variables.size() && vtkMath::IsFinite(variables[i])
      ? variables[i]
      : std::numeric_limits<double>::quiet_NaN();
    arr->Fill(value);
    side->GetPointData()->RemoveArray(variableArrayNames[i].c_str());
    side->GetPointData()->AddArray(arr);
  }
}

/** Sub-mesh containing only the listed cell ids (e.g. one EndpointIndex bucket). */
void BuildPolyDataWithCellIds(
  vtkPolyData* inMesh, const std::vector<vtkIdType>& keepCells, vtkPolyData* out)
{
  out->Initialize();
  if (!inMesh || keepCells.empty())
  {
    return;
  }

  const vtkIdType nPts = inMesh->GetNumberOfPoints();
  const vtkIdType nCells = inMesh->GetNumberOfCells();
  if (nCells == 0)
  {
    return;
  }

  std::set<vtkIdType> keepSet(keepCells.begin(), keepCells.end());
  std::vector<char> usedPt(static_cast<size_t>(nPts), 0);
  vtkIdType npts;
  const vtkIdType* pids;
  for (vtkIdType cid : keepSet)
  {
    if (cid < 0 || cid >= nCells)
    {
      continue;
    }
    inMesh->GetCellPoints(cid, npts, pids);
    for (vtkIdType k = 0; k < npts; ++k)
    {
      if (pids[k] >= 0 && pids[k] < nPts)
      {
        usedPt[static_cast<size_t>(pids[k])] = 1;
      }
    }
  }

  vtkPoints* inPts = inMesh->GetPoints();
  vtkNew<vtkPoints> newPts;
  std::vector<vtkIdType> old2new(static_cast<size_t>(nPts), -1);
  if (inPts)
  {
    double x[3];
    for (vtkIdType i = 0; i < nPts; ++i)
    {
      if (!usedPt[static_cast<size_t>(i)])
      {
        continue;
      }
      inPts->GetPoint(i, x);
      old2new[static_cast<size_t>(i)] = newPts->InsertNextPoint(x);
    }
  }

  vtkNew<vtkCellArray> newVerts;
  vtkNew<vtkCellArray> newLines;
  vtkNew<vtkCellArray> newPolys;
  vtkNew<vtkCellArray> newStrips;
  vtkNew<vtkIdList> remapped;
  std::vector<vtkIdType> keptOrig;

  for (vtkIdType cid : keepSet)
  {
    if (cid < 0 || cid >= nCells)
    {
      continue;
    }
    const int ctype = inMesh->GetCellType(cid);
    inMesh->GetCellPoints(cid, npts, pids);
    remapped->SetNumberOfIds(npts);
    bool ok = true;
    for (vtkIdType k = 0; k < npts; ++k)
    {
      const vtkIdType m = old2new[static_cast<size_t>(pids[k])];
      if (m < 0)
      {
        ok = false;
        break;
      }
      remapped->SetId(k, m);
    }
    if (!ok)
    {
      continue;
    }

    vtkCellArray* target = nullptr;
    switch (ctype)
    {
      case VTK_VERTEX:
      case VTK_POLY_VERTEX:
        target = newVerts;
        break;
      case VTK_LINE:
      case VTK_POLY_LINE:
        target = newLines;
        break;
      case VTK_TRIANGLE:
      case VTK_QUAD:
      case VTK_POLYGON:
      case VTK_PIXEL:
        target = newPolys;
        break;
      case VTK_TRIANGLE_STRIP:
        target = newStrips;
        break;
      default:
        target = newPolys;
        break;
    }
    if (target)
    {
      target->InsertNextCell(remapped);
      keptOrig.push_back(cid);
    }
  }

  out->SetPoints(newPts);
  out->SetVerts(newVerts);
  out->SetLines(newLines);
  out->SetPolys(newPolys);
  out->SetStrips(newStrips);

  const vtkIdType nOutCells = static_cast<vtkIdType>(keptOrig.size());
  out->GetCellData()->CopyAllocate(inMesh->GetCellData(), nOutCells);
  for (vtkIdType j = 0; j < nOutCells; ++j)
  {
    out->GetCellData()->CopyData(inMesh->GetCellData(), keptOrig[static_cast<size_t>(j)], j);
  }

  const vtkIdType nOutPts = newPts->GetNumberOfPoints();
  out->GetPointData()->CopyAllocate(inMesh->GetPointData(), nOutPts);
  for (vtkIdType oldIdx = 0; oldIdx < nPts; ++oldIdx)
  {
    const vtkIdType newIdx = old2new[static_cast<size_t>(oldIdx)];
    if (newIdx >= 0)
    {
      out->GetPointData()->CopyData(inMesh->GetPointData(), oldIdx, newIdx);
    }
  }

  out->GetFieldData()->PassData(inMesh->GetFieldData());
  out->Squeeze();
}

/**
 * vtkThreshold on point \p arrayName first component in [\p lowerThr, \p upperThr] (vtkThreshold
 * THRESHOLD_BETWEEN; interval endpoints are inclusive in VTK), then vtkGeometryFilter +
 * vtkPolyDataConnectivityFilter. All Scalars is always off (any corner may qualify a cell). When
 * \p mergeAllRegions is false, each connected region is its own piece. When true, all regions are
 * vtkAppendPolyData-merged into one surface.
 */
void CollectSurfacePiecesByThresholdRangeConnectivity(vtkPolyData* surface, const char* arrayName,
  double lowerThr, double upperThr, bool mergeAllRegions,
  std::vector<vtkSmartPointer<vtkPolyData>>* outPieces)
{
  outPieces->clear();
  if (!surface || surface->GetNumberOfCells() == 0 || !arrayName || !arrayName[0])
  {
    return;
  }

  vtkDataArray* arr =
    vtkDataArray::SafeDownCast(surface->GetPointData()->GetAbstractArray(arrayName));
  if (!arr || arr->GetNumberOfTuples() != surface->GetNumberOfPoints() ||
    arr->GetNumberOfComponents() < 1)
  {
    return;
  }

  vtkNew<vtkThreshold> th;
  th->SetInputData(surface);
  th->SetInputArrayToProcess(0, 0, 0, vtkDataObject::FIELD_ASSOCIATION_POINTS, arrayName);
  th->SetThresholdFunction(vtkThreshold::THRESHOLD_BETWEEN);
  th->SetLowerThreshold(lowerThr);
  th->SetUpperThreshold(upperThr);
  th->SetSelectedComponent(0);
  th->SetComponentModeToUseSelected();
  th->SetAllScalars(0);
  th->Update();

  vtkDataSet* thOut = vtkDataSet::SafeDownCast(th->GetOutputDataObject(0));
  if (!thOut || thOut->GetNumberOfCells() == 0)
  {
    return;
  }

  vtkNew<vtkGeometryFilter> geom;
  geom->SetInputData(thOut);
  geom->Update();
  vtkPolyData* poly = vtkPolyData::SafeDownCast(geom->GetOutput());
  if (!poly || poly->GetNumberOfCells() == 0)
  {
    return;
  }

  vtkNew<vtkPolyDataConnectivityFilter> probe;
  probe->SetInputData(poly);
  probe->SetExtractionModeToAllRegions();
  probe->ColorRegionsOn();
  probe->Update();

  const int nRegions = static_cast<int>(probe->GetNumberOfExtractedRegions());
  if (nRegions <= 0)
  {
    return;
  }

  vtkNew<vtkPolyDataConnectivityFilter> conn;
  conn->SetInputData(poly);
  conn->SetExtractionModeToSpecifiedRegions();
  conn->ColorRegionsOff();

  if (!mergeAllRegions)
  {
    for (int r = 0; r < nRegions; ++r)
    {
      conn->InitializeSpecifiedRegionList();
      conn->AddSpecifiedRegion(r);
      conn->Update();
      vtkPolyData* out = conn->GetOutput();
      if (!out || out->GetNumberOfCells() == 0)
      {
        continue;
      }
      vtkSmartPointer<vtkPolyData> copy = vtkSmartPointer<vtkPolyData>::New();
      copy->DeepCopy(out);
      StripUnreferencedPoints(copy);
      outPieces->push_back(copy);
    }
  }
  else
  {
    vtkNew<vtkAppendPolyData> append;
    int nAppended = 0;
    for (int r = 0; r < nRegions; ++r)
    {
      conn->InitializeSpecifiedRegionList();
      conn->AddSpecifiedRegion(r);
      conn->Update();
      vtkPolyData* out = conn->GetOutput();
      if (!out || out->GetNumberOfCells() == 0)
      {
        continue;
      }
      append->AddInputData(out);
      ++nAppended;
    }
    if (nAppended == 0)
    {
      return;
    }
    append->Update();
    vtkPolyData* mergedOut = append->GetOutput();
    if (!mergedOut || mergedOut->GetNumberOfCells() == 0)
    {
      return;
    }
    vtkSmartPointer<vtkPolyData> merged = vtkSmartPointer<vtkPolyData>::New();
    merged->DeepCopy(mergedOut);
    StripUnreferencedPoints(merged);
    outPieces->push_back(merged);
  }
}

/** Build side patches: one merged region for first component <= 0 (any corner; vtkThreshold
 * BETWEEN), then one patch per connected region where the first component >= 1 (any corner). */
void BuildSidePiecesSignThreshold(vtkPolyData* surface, const char* arrayName,
  std::vector<vtkSmartPointer<vtkPolyData>>* sidePieces)
{
  sidePieces->clear();

  std::vector<vtkSmartPointer<vtkPolyData>> leZero;
  CollectSurfacePiecesByThresholdRangeConnectivity(surface, arrayName,
    std::numeric_limits<double>::lowest(), kPartitionLeZeroInclusive, true, &leZero);

  std::vector<vtkSmartPointer<vtkPolyData>> geOne;
  CollectSurfacePiecesByThresholdRangeConnectivity(surface, arrayName, kPartitionGeOneInclusive,
    std::numeric_limits<double>::max(), false, &geOne);

  if (!leZero.empty() && leZero[0] && leZero[0]->GetNumberOfCells() > 0)
  {
    sidePieces->push_back(leZero[0]);
  }
  for (auto& p : geOne)
  {
    if (p && p->GetNumberOfCells() > 0)
    {
      sidePieces->push_back(p);
    }
  }
}

void CollectCuspConnectedSurfacePieces(
  vtkPolyData* surface, double featureAngle, std::vector<vtkSmartPointer<vtkPolyData>>* outPieces)
{
  outPieces->clear();
  if (!surface || surface->GetNumberOfCells() == 0)
  {
    return;
  }

  vtkNew<vtkPolyDataNormals> nrm;
  nrm->SetInputData(surface);
  nrm->SplittingOn();
  nrm->SetFeatureAngle(featureAngle);
  nrm->ConsistencyOn();
  nrm->AutoOrientNormalsOn();
  nrm->Update();

  vtkPolyData* split = nrm->GetOutput();

  vtkNew<vtkPolyDataConnectivityFilter> probe;
  probe->SetInputData(split);
  probe->SetExtractionModeToAllRegions();
  probe->ColorRegionsOn();
  probe->Update();

  const int nRegions = static_cast<int>(probe->GetNumberOfExtractedRegions());
  if (nRegions <= 0)
  {
    return;
  }

  vtkNew<vtkPolyDataConnectivityFilter> conn;
  conn->SetInputData(split);
  conn->SetExtractionModeToSpecifiedRegions();
  conn->ColorRegionsOff();

  for (int r = 0; r < nRegions; ++r)
  {
    conn->InitializeSpecifiedRegionList();
    conn->AddSpecifiedRegion(r);
    conn->Update();
    vtkPolyData* out = conn->GetOutput();
    if (!out || out->GetNumberOfCells() == 0)
    {
      continue;
    }
    vtkSmartPointer<vtkPolyData> copy = vtkSmartPointer<vtkPolyData>::New();
    copy->DeepCopy(out);
    StripUnreferencedPoints(copy);
    outPieces->push_back(copy);
  }
}

/** IOSS-style names + Exodus-style entity id. vtkIOSSReader::ENTITY_TYPE() is protected in PV 6, so
 *  entity kind is conveyed by vtkDataAssembly (element_blocks / side_sets / node_sets). */
void SetIossBlockMeta(
  vtkPartitionedDataSetCollection* coll, unsigned int pdsIdx, const char* name, int entityId)
{
  vtkInformation* meta = coll->GetMetaData(pdsIdx);
  if (!meta)
  {
    return;
  }
  meta->Set(vtkCompositeDataSet::NAME(), name);
  meta->Set(vtkIOSSReader::ENTITY_ID(), entityId);
}

void AppendPdcBlock(vtkPartitionedDataSetCollection* coll, unsigned int& blockIndex, vtkDataSet* ds,
  const char* iossName, int entityId)
{
  vtkNew<vtkPartitionedDataSet> pds;
  pds->SetPartition(0, ds);
  coll->SetPartitionedDataSet(blockIndex, pds);
  SetIossBlockMeta(coll, blockIndex, iossName, entityId);
  ++blockIndex;
}

std::vector<std::string> ParseBlockNames(const char* names)
{
  std::vector<std::string> result;
  if (!names || names[0] == '\0')
  {
    return result;
  }

  std::stringstream stream(names);
  std::string line;
  while (std::getline(stream, line))
  {
    if (!line.empty() && line.back() == '\r')
    {
      line.pop_back();
    }
    result.push_back(line);
  }
  return result;
}

std::vector<std::vector<double>> ParseLineDoubleMatrix(const char* values)
{
  const double nanv = std::numeric_limits<double>::quiet_NaN();
  std::vector<std::vector<double>> result;
  if (!values || values[0] == '\0')
  {
    return result;
  }

  std::stringstream stream(values);
  std::string line;
  while (std::getline(stream, line))
  {
    if (!line.empty() && line.back() == '\r')
    {
      line.pop_back();
    }
    std::vector<double> row;
    size_t start = 0;
    while (start <= line.size())
    {
      const size_t tab = line.find('\t', start);
      std::string token =
        tab == std::string::npos ? line.substr(start) : line.substr(start, tab - start);
      while (!token.empty() && (token.front() == ' ' || token.front() == '\t'))
      {
        token.erase(token.begin());
      }
      while (!token.empty() && (token.back() == ' ' || token.back() == '\t'))
      {
        token.pop_back();
      }

      if (token.empty())
      {
        row.push_back(nanv);
      }
      else
      {
        char* end = nullptr;
        const double value = std::strtod(token.c_str(), &end);
        if (end != token.c_str() && end && *end == '\0' && vtkMath::IsFinite(value))
        {
          row.push_back(value);
        }
        else
        {
          row.push_back(nanv);
        }
      }

      if (tab == std::string::npos)
      {
        break;
      }
      start = tab + 1;
    }
    if (row.empty())
    {
      row.push_back(nanv);
    }
    result.push_back(row);
  }
  return result;
}

std::vector<double> ResolveLineDoubles(
  const std::vector<std::vector<double>>& values, unsigned int blockIndex, size_t nVariables)
{
  std::vector<double> result(nVariables, std::numeric_limits<double>::quiet_NaN());
  if (blockIndex >= values.size())
  {
    return result;
  }
  for (size_t i = 0; i < nVariables && i < values[blockIndex].size(); ++i)
  {
    result[i] = values[blockIndex][i];
  }
  return result;
}

size_t CountBoundaryVariables(const std::vector<std::vector<double>>& values)
{
  size_t nVariables = 1;
  for (const auto& row : values)
  {
    nVariables = std::max(nVariables, row.size());
  }
  return nVariables;
}

bool HasFiniteBoundaryVariableRow(const std::vector<double>& values)
{
  for (double value : values)
  {
    if (vtkMath::IsFinite(value))
    {
      return true;
    }
  }
  return false;
}

std::vector<int> ParseLineIntFlags(const char* values)
{
  std::vector<int> result;
  if (!values || values[0] == '\0')
  {
    return result;
  }

  std::stringstream stream(values);
  std::string line;
  while (std::getline(stream, line))
  {
    if (!line.empty() && line.back() == '\r')
    {
      line.pop_back();
    }
    std::stringstream lineStream(line);
    int flag = 0;
    lineStream >> flag;
    result.push_back(flag != 0 ? 1 : 0);
  }
  return result;
}

bool ResolveWriteNormal(const std::vector<int>& flags, unsigned int blockIndex)
{
  return blockIndex < flags.size() && flags[blockIndex] != 0;
}

std::string ResolveBlockName(
  const std::vector<std::string>& customNames, unsigned int blockIndex, const std::string& fallback)
{
  if (blockIndex < customNames.size() && !customNames[blockIndex].empty())
  {
    return customNames[blockIndex];
  }
  return fallback;
}

std::string ResolveNodeSetBlockName(const std::vector<std::string>& customNames,
  unsigned int customSideOffset, unsigned int nSideNodePairs, unsigned int pairIndex,
  const std::string& sideName)
{
  const unsigned int nodeNameIndex = customSideOffset + nSideNodePairs + pairIndex;
  const std::string fallback = std::string(kNodeSetNamePrefix) + sideName;
  return ResolveBlockName(customNames, nodeNameIndex, fallback);
}

void BuildIossAssembly(vtkPartitionedDataSetCollection* coll, bool hasVolume,
  unsigned int nSideNodePairs, const std::vector<std::string>& blockNames)
{
  vtkNew<vtkDataAssembly> rootAsm;
  rootAsm->SetRootNodeName("IOSS");

  const int elemBlocksNode = rootAsm->AddNode("element_blocks");
  const int sideSetsNode = rootAsm->AddNode("side_sets");
  const int nodeSetsNode = rootAsm->AddNode("node_sets");

  unsigned int dsCursor = 0;
  const unsigned int customSideOffset = hasVolume ? 1u : 0u;

  if (hasVolume)
  {
    auto*             metadata = coll->GetMetaData(dsCursor);
    const std::string elemName = metadata->Get(vtkCompositeDataSet::NAME());
    const int         leaf     = rootAsm->AddNode(
      vtkDataAssembly::MakeValidNodeName(elemName.c_str()).c_str(), elemBlocksNode);
    rootAsm->SetAttribute(leaf, "label", elemName.c_str());
    rootAsm->AddDataSetIndex(leaf, dsCursor++);
  }

  for (unsigned int i = 0; i < nSideNodePairs; ++i)
  {
    const std::string sideName =
      ResolveBlockName(blockNames, customSideOffset + i, "side" + std::to_string(i));
    const std::string nodeName =
      ResolveNodeSetBlockName(blockNames, customSideOffset, nSideNodePairs, i, sideName);
    const int leafN =
      rootAsm->AddNode(vtkDataAssembly::MakeValidNodeName(nodeName.c_str()).c_str(), nodeSetsNode);
    rootAsm->SetAttribute(leafN, "label", nodeName.c_str());
    rootAsm->AddDataSetIndex(leafN, dsCursor++);
  }
  for (unsigned int i = 0; i < nSideNodePairs; ++i)
  {
    const std::string sideName =
      ResolveBlockName(blockNames, customSideOffset + i, "side" + std::to_string(i));
    const int leafS =
      rootAsm->AddNode(vtkDataAssembly::MakeValidNodeName(sideName.c_str()).c_str(), sideSetsNode);
    rootAsm->SetAttribute(leafS, "label", sideName.c_str());
    rootAsm->AddDataSetIndex(leafS, dsCursor++);
  }

  coll->SetDataAssembly(rootAsm);
}
} // namespace

//------------------------------------------------------------------------------
vtkSHYXDataSetToPartitionedCollection::vtkSHYXDataSetToPartitionedCollection()
{
  this->SetNumberOfInputPorts(1);
  this->SetNumberOfOutputPorts(1);
  this->SetPartitionPointArrayName("EndpointIndex");
  this->SetBoundaryVariables("");
  this->SetBoundaryWriteNormals("");
}

//------------------------------------------------------------------------------
vtkSHYXDataSetToPartitionedCollection::~vtkSHYXDataSetToPartitionedCollection()
{
  this->SetPartitionPointArrayName(nullptr);
  this->SetBoundaryVariables(nullptr);
  this->SetBoundaryWriteNormals(nullptr);
  this->SetBlockNames(nullptr);
}

//------------------------------------------------------------------------------
void vtkSHYXDataSetToPartitionedCollection::PrintSelf(ostream& os, vtkIndent indent)
{
  this->Superclass::PrintSelf(os, indent);
  os << indent << "FeatureAngle: " << this->FeatureAngle << "\n";
  os << indent << "PartitionPointArrayName: "
     << (this->PartitionPointArrayName ? this->PartitionPointArrayName : "(null)") << "\n";
  os << indent << "SortByArea: " << this->SortByArea << "\n";
  os << indent << "RequireExodusCompatibility: " << this->RequireExodusCompatibility << "\n";
  os << indent << "ComputeBoundaryRadialValue: " << this->ComputeBoundaryRadialValue << "\n";
  os << indent << "BoundaryRadialNormalFalloffFactor: " << this->BoundaryRadialNormalFalloffFactor
     << "\n";
  os << indent
     << "BoundaryVariables: " << (this->BoundaryVariables ? this->BoundaryVariables : "(null)")
     << "\n";
  os << indent << "BoundaryWriteNormals: "
     << (this->BoundaryWriteNormals ? this->BoundaryWriteNormals : "(null)") << "\n";
  os << indent << "BlockNames: " << (this->BlockNames ? this->BlockNames : "(null)") << "\n";
}

//------------------------------------------------------------------------------
int vtkSHYXDataSetToPartitionedCollection::FillInputPortInformation(int port, vtkInformation* info)
{
  if (port == 0)
  {
    info->Set(vtkAlgorithm::INPUT_REQUIRED_DATA_TYPE(), "vtkDataSet");
    return 1;
  }
  return 0;
}

//------------------------------------------------------------------------------
int vtkSHYXDataSetToPartitionedCollection::FillOutputPortInformation(int port, vtkInformation* info)
{
  if (port == 0)
  {
    info->Set(vtkDataObject::DATA_TYPE_NAME(), "vtkPartitionedDataSetCollection");
    return 1;
  }
  return 0;
}

//------------------------------------------------------------------------------
int vtkSHYXDataSetToPartitionedCollection::RequestData(vtkInformation* vtkNotUsed(request),
  vtkInformationVector** inputVector, vtkInformationVector* outputVector)
{
  vtkDataSet* input = vtkDataSet::GetData(inputVector[0], 0);
  vtkPartitionedDataSetCollection* output =
    vtkPartitionedDataSetCollection::GetData(outputVector, 0);

  if (!input)
  {
    vtkErrorMacro(<< "Input is null.");
    return 0;
  }
  if (!output)
  {
    vtkErrorMacro(<< "Output PartitionedDataSetCollection is null.");
    return 0;
  }

  vtkNew<vtkPartitionedDataSetCollection> result;
  unsigned int blockIndex = 0;
  int nextEntityId = 1;
  vtkSmartPointer<vtkUnstructuredGrid> volumeGridForIoss;
  bool                                    exodusCompatible = true;
  const std::vector<std::string> customBlockNames = ParseBlockNames(this->BlockNames);
  const std::vector<std::vector<double>> boundaryVariables =
    ParseLineDoubleMatrix(this->BoundaryVariables);
  const std::vector<int> boundaryWriteNormals = ParseLineIntFlags(this->BoundaryWriteNormals);

  vtkUnstructuredGrid* ug = vtkUnstructuredGrid::SafeDownCast(input);
  vtkNew<vtkPolyData> surfaceWork;

  if (ug)
  {
    const vtkIdType nCells = ug->GetNumberOfCells();
    vtkNew<vtkIdList> volIds;
    volIds->Allocate(nCells);
    bool anyTet = false;
    bool anyHex = false;
    bool anyOtherVol = false;
    for (vtkIdType c = 0; c < nCells; ++c)
    {
      const int t = ug->GetCellType(c);
      if (!IsVolumeCellType(t))
      {
        continue;
      }
      volIds->InsertNextId(c);
      if (t == VTK_TETRA)
      {
        anyTet = true;
      }
      else if (t == VTK_HEXAHEDRON || t == VTK_VOXEL)
      {
        anyHex = true;
      }
      else
      {
        anyOtherVol = true;
      }
    }

    if (volIds->GetNumberOfIds() > 0)
    {
      vtkNew<vtkExtractCells> exVol;
      exVol->SetInputData(ug);
      exVol->SetCellList(volIds);
      exVol->Update();
      vtkUnstructuredGrid* volOut = exVol->GetOutput();
      if (volOut && volOut->GetNumberOfCells() > 0)
      {
        volumeGridForIoss = NormalizeVoxels(volOut);
        volumeGridForIoss->GetCellData()->RemoveArray("element_side");
        std::set<int> unsupportedTypes;
        for (vtkIdType i = 0; i < volumeGridForIoss->GetNumberOfCells(); ++i)
        {
          const int cellType = volumeGridForIoss->GetCellType(i);
          if (!ExodusTopology(cellType))
          {
            unsupportedTypes.insert(cellType);
          }
        }
        exodusCompatible = unsupportedTypes.empty();
        if (!exodusCompatible)
        {
          std::ostringstream types;
          for (int cellType : unsupportedTypes)
          {
            types << " " << vtkCellTypes::GetClassNameFromTypeId(cellType) << " (" << cellType
                  << ")";
          }
          const std::string message = "Volume cell types" + types.str() +
            " have no supported vtkIOSSWriter Exodus topology. Convert them to "
            "tet/hex/wedge/pyramid, "
            "or turn Require Exodus Compatibility off only for a downstream tool supporting these "
            "cells (such as the OpenFOAM exporter).";
          if (this->RequireExodusCompatibility)
          {
            output->Initialize();
            vtkErrorMacro(<< message);
            return 0;
          }
          vtkWarningMacro(
            << message
            << " Cells are retained, but element_side is omitted and "
               "SHYXExodusCompatible is 0; this collection must not be exported to Exodus.");
        }
        SetContiguousGlobalIds(volumeGridForIoss);

        vtkNew<vtkDataSetSurfaceFilter> surf;
        surf->SetInputData(volumeGridForIoss);
        surf->PassThroughCellIdsOn();
        surf->PassThroughPointIdsOn();
        surf->Update();
        surfaceWork->DeepCopy(surf->GetOutput());
        // Never propagate a stale side array from the volume or fabricate a fallback side 1.
        surfaceWork->GetCellData()->RemoveArray("element_side");
        if (exodusCompatible)
        {
          std::string error;
          if (!PrepareVolumeBoundarySurfaceForIoss(
                volumeGridForIoss, surfaceWork.GetPointer(), error))
          {
            output->Initialize();
            vtkErrorMacro(<< error);
            return 0;
          }
        }

        const char* defaultVolName = "volume";
        if (anyTet && !anyHex && !anyOtherVol)
        {
          defaultVolName = "tetrahedra";
        }
        else if (anyHex && !anyTet && !anyOtherVol)
        {
          defaultVolName = "hexahedra";
        }
        const std::string volumeName =
          ResolveBlockName(customBlockNames, blockIndex, defaultVolName);
        AppendPdcBlock(result, blockIndex, volumeGridForIoss, volumeName.c_str(), nextEntityId++);
      }
    }
  }
  else if (vtkPolyData* pd = vtkPolyData::SafeDownCast(input))
  {
    surfaceWork->DeepCopy(pd);
  }
  else
  {
    vtkNew<vtkDataSetSurfaceFilter> surf;
    surf->SetInputData(input);
    surf->Update();
    surfaceWork->DeepCopy(surf->GetOutput());
  }

  std::vector<vtkSmartPointer<vtkPolyData>> sidePieces;
  const char* partName = this->PartitionPointArrayName;
  vtkDataArray* partArr = nullptr;
  if (partName && partName[0] != '\0')
  {
    partArr = vtkDataArray::SafeDownCast(surfaceWork->GetPointData()->GetAbstractArray(partName));
    if (!partArr || partArr->GetNumberOfTuples() != surfaceWork->GetNumberOfPoints() ||
      partArr->GetNumberOfComponents() < 1)
    {
      vtkWarningMacro(<< "Point data array \"" << partName
                      << "\" is missing, not numeric, or has length "
                      << (partArr ? partArr->GetNumberOfTuples() : static_cast<vtkIdType>(-1))
                      << " != number of points " << surfaceWork->GetNumberOfPoints()
                      << ". Using feature-angle / connectivity split instead.");
      partArr = nullptr;
    }
  }
  if (partArr)
  {
    BuildSidePiecesSignThreshold(surfaceWork.GetPointer(), partName, &sidePieces);
    if (sidePieces.empty())
    {
      vtkWarningMacro(<< "Split threshold (<=" << kPartitionLeZeroInclusive
                      << " merged, >=" << kPartitionGeOneInclusive
                      << " connectivity) produced no patches; using "
                         "feature-angle / connectivity split instead.");
      CollectCuspConnectedSurfacePieces(surfaceWork.GetPointer(), this->FeatureAngle, &sidePieces);
    }
  }
  else
  {
    CollectCuspConnectedSurfacePieces(surfaceWork.GetPointer(), this->FeatureAngle, &sidePieces);
  }
  if (this->SortByArea)
  {
    SortSidePiecesByAreaDescending(&sidePieces);
  }

  const unsigned int nPairs = static_cast<unsigned int>(sidePieces.size());
  vtkIdType nextStandaloneSurfacePointGid = 1;
  const bool computeBoundaryRadialValue = this->ComputeBoundaryRadialValue != 0;
  const size_t nBoundaryVariables = CountBoundaryVariables(boundaryVariables);
  const std::vector<std::string> boundaryVariableArrayNames =
    BoundaryVariableArrayNames(nBoundaryVariables);
  const bool writeVolumeNormals = volumeGridForIoss != nullptr;
  if (writeVolumeNormals)
  {
    InitializeVolumeBoundaryRadialNormalArray(volumeGridForIoss, kBoundaryRadialNormalArrayName);
    InitializeVolumeBoundaryVariableArrays(volumeGridForIoss, boundaryVariableArrayNames);
  }
  std::vector<unsigned int> volumeNormalWriteCounts;
  std::vector<std::vector<unsigned int>> volumeVariableWriteCounts;
  if (writeVolumeNormals)
  {
    volumeNormalWriteCounts.assign(static_cast<size_t>(volumeGridForIoss->GetNumberOfPoints()), 0);
    volumeVariableWriteCounts.assign(nBoundaryVariables, {});
    for (std::vector<unsigned int>& counts : volumeVariableWriteCounts)
    {
      counts.assign(static_cast<size_t>(volumeGridForIoss->GetNumberOfPoints()), 0);
    }
  }

  std::vector<vtkSmartPointer<vtkPolyData>> preparedSides;
  std::vector<vtkSmartPointer<vtkPolyData>> preparedNodes;
  preparedSides.reserve(nPairs);
  preparedNodes.reserve(nPairs);

  for (unsigned int i = 0; i < nPairs; ++i)
  {
    vtkPolyData* sidePatch = sidePieces[i];

    vtkNew<vtkPolyData> sideCopy;
    sideCopy->DeepCopy(sidePatch);
    if (volumeGridForIoss)
    {
      RestoreSurfacePointGlobalIdsFromVolume(sideCopy, volumeGridForIoss);
    }
    else
    {
      AssignStandalonePatchPointGlobalIds(sideCopy, nextStandaloneSurfacePointGid);
    }
    if (computeBoundaryRadialValue)
    {
      AddBoundaryRadialValueArray(
        sideCopy, kBoundaryRadialValueArrayName, this->BoundaryRadialNormalFalloffFactor);
    }
    std::vector<double> variables(nBoundaryVariables, std::numeric_limits<double>::quiet_NaN());
    if (writeVolumeNormals)
    {
      const unsigned int sideBlockIndex = (volumeGridForIoss ? 1u : 0u) + i;
      variables = ResolveLineDoubles(boundaryVariables, sideBlockIndex, nBoundaryVariables);
      AddBoundaryVolumeFieldArraysToSide(sideCopy,
        computeBoundaryRadialValue ? kBoundaryRadialValueArrayName : nullptr,
        kBoundaryRadialNormalArrayName, boundaryVariableArrayNames, variables,
        computeBoundaryRadialValue);
      const bool writeNormal = ResolveWriteNormal(boundaryWriteNormals, sideBlockIndex);
      const bool writeVariables = HasFiniteBoundaryVariableRow(variables);
      if (writeNormal || writeVariables)
      {
        const VolumeBoundaryDuplicateWrites duplicateWrites =
          AccumulateBoundaryRadialNormalToVolume(sideCopy, volumeGridForIoss,
            computeBoundaryRadialValue ? kBoundaryRadialValueArrayName : nullptr,
            kBoundaryRadialNormalArrayName, boundaryVariableArrayNames, variables, writeNormal,
            writeVariables, this->ComputeBoundaryRadialValue != 0, volumeNormalWriteCounts,
            volumeVariableWriteCounts);
        if (duplicateWrites.normal > 0 || duplicateWrites.variables > 0)
        {
          std::ostringstream msg;
          msg << "Averaging repeated volume boundary point writes for side" << i << ":";
          if (duplicateWrites.normal > 0)
          {
            msg << " " << duplicateWrites.normal << " for " << kBoundaryRadialNormalArrayName;
          }
          if (duplicateWrites.variables > 0)
          {
            msg << (duplicateWrites.normal > 0 ? "; " : " ") << duplicateWrites.variables << " for "
                << JoinArrayNames(boundaryVariableArrayNames);
          }
          msg << ".";
          vtkWarningMacro(<< msg.str());
        }
      }
    }
    SetContiguousCellGlobalIdsPolyData(sideCopy);

    vtkSmartPointer<vtkPolyData> nodePd = BuildNodeSetPolyData(sideCopy);
    preparedSides.emplace_back(sideCopy.GetPointer());
    preparedNodes.emplace_back(nodePd);
  }

  if (writeVolumeNormals)
  {
    AverageRepeatedBoundaryRadialNormalWrites(volumeGridForIoss, kBoundaryRadialNormalArrayName,
      boundaryVariableArrayNames, volumeNormalWriteCounts, volumeVariableWriteCounts);
  }

  const unsigned int customSideOffset = volumeGridForIoss ? 1u : 0u;
  for (unsigned int i = 0; i < nPairs; ++i)
  {
    const std::string sideName =
      ResolveBlockName(customBlockNames, customSideOffset + i, "side" + std::to_string(i));
    const std::string nodeName =
      ResolveNodeSetBlockName(customBlockNames, customSideOffset, nPairs, i, sideName);
    AppendPdcBlock(result, blockIndex, preparedNodes[i], nodeName.c_str(), nextEntityId++);
  }
  for (unsigned int i = 0; i < nPairs; ++i)
  {
    const std::string sideName =
      ResolveBlockName(customBlockNames, customSideOffset + i, "side" + std::to_string(i));
    AppendPdcBlock(result, blockIndex, preparedSides[i], sideName.c_str(), nextEntityId++);
  }

  BuildIossAssembly(result, volumeGridForIoss != nullptr, nPairs, customBlockNames);

  vtkNew<vtkIntArray> compatible;
  compatible->SetName("SHYXExodusCompatible");
  compatible->InsertNextValue(exodusCompatible ? 1 : 0);
  result->GetFieldData()->AddArray(compatible);

  output->ShallowCopy(result);

  return 1;
}

VTK_ABI_NAMESPACE_END
