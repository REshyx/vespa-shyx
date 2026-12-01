#include "vtkSHYXStableSurface.h"

#include "vtkCellArray.h"
#include "vtkCellData.h"
#include "vtkDataArray.h"
#include "vtkDataObject.h"
#include "vtkDataSet.h"
#include "vtkGeometryFilter.h"
#include "vtkIdTypeArray.h"
#include "vtkInformation.h"
#include "vtkInformationVector.h"
#include "vtkNew.h"
#include "vtkObjectFactory.h"
#include "vtkPointData.h"
#include "vtkPolyData.h"
#include "vtkSMPTools.h"
#include "vtkStreamingDemandDrivenPipeline.h"

#include <algorithm>
#include <cstring>
#include <numeric>
#include <vector>

VTK_ABI_NAMESPACE_BEGIN

vtkStandardNewMacro(vtkSHYXStableSurface);

namespace
{
struct CellKey
{
  std::vector<vtkIdType> Points;
  vtkIdType OriginalCellId = -1;
};

bool operator<(const CellKey& a, const CellKey& b)
{
  if (a.Points.size() != b.Points.size())
  {
    return a.Points.size() < b.Points.size();
  }
  for (size_t i = 0; i < a.Points.size(); ++i)
  {
    if (a.Points[i] != b.Points[i])
    {
      return a.Points[i] < b.Points[i];
    }
  }
  return a.OriginalCellId < b.OriginalCellId;
}

/** Parallel key build, then a sequential sort. Order does not use the extraction index. */
void SortCellArray(vtkCellArray* src, vtkIdType cellOffset, vtkIdTypeArray* originalCellIds,
  vtkCellArray* dst, std::vector<vtkIdType>& order)
{
  const vtkIdType n = src ? src->GetNumberOfCells() : 0;
  order.resize(static_cast<size_t>(n));
  if (n == 0)
  {
    dst->Reset();
    return;
  }

  std::vector<CellKey> keys(static_cast<size_t>(n));
  vtkSMPTools::For(0, n, [&](vtkIdType begin, vtkIdType end) {
    for (vtkIdType i = begin; i < end; ++i)
    {
      CellKey& key = keys[static_cast<size_t>(i)];
      const vtkIdType np = src->GetCellSize(i);
      key.Points.resize(static_cast<size_t>(np));
      for (vtkIdType k = 0; k < np; ++k)
      {
        key.Points[static_cast<size_t>(k)] = src->GetCellPointAtId(i, k);
      }
      key.OriginalCellId =
        originalCellIds ? originalCellIds->GetValue(cellOffset + i) : static_cast<vtkIdType>(-1);
    }
  });

  std::iota(order.begin(), order.end(), 0);
  std::sort(order.begin(), order.end(), [&](vtkIdType a, vtkIdType b) {
    return keys[static_cast<size_t>(a)] < keys[static_cast<size_t>(b)];
  });

  dst->AllocateExact(n, src->GetNumberOfConnectivityIds());
  for (vtkIdType local : order)
  {
    const std::vector<vtkIdType>& pts = keys[static_cast<size_t>(local)].Points;
    dst->InsertNextCell(static_cast<vtkIdType>(pts.size()), pts.data());
  }
}
} // namespace

vtkSHYXStableSurface::vtkSHYXStableSurface()
{
  this->SetNumberOfInputPorts(1);
  this->SetNumberOfOutputPorts(1);
}

void vtkSHYXStableSurface::PrintSelf(ostream& os, vtkIndent indent)
{
  this->Superclass::PrintSelf(os, indent);
  os << indent << "PieceInvariant: " << this->PieceInvariant << "\n";
  os << indent << "NonlinearSubdivisionLevel: " << this->NonlinearSubdivisionLevel << "\n";
  os << indent << "FastMode: " << this->FastMode << "\n";
  os << indent << "RemoveGhostInterfaces: " << this->RemoveGhostInterfaces << "\n";
  os << indent << "MatchBoundariesIgnoringCellOrder: " << this->MatchBoundariesIgnoringCellOrder
     << "\n";
}

int vtkSHYXStableSurface::FillInputPortInformation(int port, vtkInformation* info)
{
  if (port == 0)
  {
    info->Set(vtkAlgorithm::INPUT_REQUIRED_DATA_TYPE(), "vtkDataSet");
    return 1;
  }
  return 0;
}

int vtkSHYXStableSurface::RequestUpdateExtent(
  vtkInformation* vtkNotUsed(request), vtkInformationVector** inputVector, vtkInformationVector* outputVector)
{
  vtkInformation* inInfo = inputVector[0]->GetInformationObject(0);
  vtkInformation* outInfo = outputVector->GetInformationObject(0);

  int piece = outInfo->Get(vtkStreamingDemandDrivenPipeline::UPDATE_PIECE_NUMBER());
  int numPieces = outInfo->Get(vtkStreamingDemandDrivenPipeline::UPDATE_NUMBER_OF_PIECES());
  int ghostLevels = outInfo->Get(vtkStreamingDemandDrivenPipeline::UPDATE_NUMBER_OF_GHOST_LEVELS());

  if (numPieces > 1 && this->PieceInvariant)
  {
    vtkDataObject* dobj = inInfo->Get(vtkDataObject::DATA_OBJECT());
    if (dobj && !strcmp(dobj->GetClassName(), "vtkUnstructuredGrid"))
    {
      ++ghostLevels;
    }
  }

  inInfo->Set(vtkStreamingDemandDrivenPipeline::UPDATE_PIECE_NUMBER(), piece);
  inInfo->Set(vtkStreamingDemandDrivenPipeline::UPDATE_NUMBER_OF_PIECES(), numPieces);
  inInfo->Set(vtkStreamingDemandDrivenPipeline::UPDATE_NUMBER_OF_GHOST_LEVELS(), ghostLevels);
  inInfo->Set(vtkStreamingDemandDrivenPipeline::EXACT_EXTENT(), 1);
  return 1;
}

int vtkSHYXStableSurface::RequestData(
  vtkInformation* vtkNotUsed(request), vtkInformationVector** inputVector, vtkInformationVector* outputVector)
{
  vtkDataSet* input = vtkDataSet::GetData(inputVector[0], 0);
  vtkPolyData* output = vtkPolyData::GetData(outputVector, 0);
  if (!input || !output)
  {
    vtkErrorMacro(<< "Null input or output.");
    return 0;
  }

  vtkNew<vtkGeometryFilter> geometry;
  geometry->SetInputData(input);
  geometry->SetMerging(true);
  geometry->SetPassThroughCellIds(true);
  geometry->SetDelegation(true);
  geometry->SetNonlinearSubdivisionLevel(this->NonlinearSubdivisionLevel);
  geometry->SetFastMode(this->FastMode != 0);
  geometry->SetRemoveGhostInterfaces(this->RemoveGhostInterfaces != 0);
  geometry->SetMatchBoundariesIgnoringCellOrder(this->MatchBoundariesIgnoringCellOrder);
  geometry->Update();
  if (geometry->GetErrorCode() != 0)
  {
    vtkErrorMacro(<< "vtkGeometryFilter failed, error code " << geometry->GetErrorCode() << ".");
    return 0;
  }

  vtkPolyData* surface = geometry->GetOutput();
  output->SetPoints(surface->GetPoints());
  output->GetPointData()->ShallowCopy(surface->GetPointData());
  output->GetFieldData()->ShallowCopy(surface->GetFieldData());

  vtkCellData* inCells = surface->GetCellData();
  vtkIdTypeArray* originalCellIds =
    vtkIdTypeArray::SafeDownCast(inCells->GetArray(geometry->GetOriginalCellIdsName()));

  const vtkIdType nCells = surface->GetNumberOfCells();
  vtkNew<vtkCellData> sortedCells;
  sortedCells->CopyAllocate(inCells, nCells);

  vtkCellArray* groups[4] = { surface->GetVerts(), surface->GetLines(), surface->GetPolys(),
    surface->GetStrips() };
  vtkNew<vtkCellArray> sortedGroups[4];

  vtkIdType srcBase = 0;
  vtkIdType dstId = 0;
  for (int group = 0; group < 4; ++group)
  {
    std::vector<vtkIdType> order;
    SortCellArray(groups[group], srcBase, originalCellIds, sortedGroups[group], order);
    for (vtkIdType local : order)
    {
      sortedCells->CopyData(inCells, srcBase + local, dstId);
      ++dstId;
    }
    srcBase += groups[group] ? groups[group]->GetNumberOfCells() : 0;
  }

  output->SetVerts(sortedGroups[0]);
  output->SetLines(sortedGroups[1]);
  output->SetPolys(sortedGroups[2]);
  output->SetStrips(sortedGroups[3]);
  output->GetCellData()->ShallowCopy(sortedCells);
  return 1;
}

VTK_ABI_NAMESPACE_END
