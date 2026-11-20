#include "vtkVESPAAttributeTransfer.h"
#include "vespaLog.h"
#include "vtkVESPAClosestCellQuery.h"

#include <vtkCellData.h>
#include <vtkGenericCell.h>
#include <vtkNew.h>
#include <vtkObjectFactory.h>
#include <vtkPointData.h>
#include <vtkPolyData.h>
#include <vtkProbeFilter.h>
#include <vtkSMPThreadLocalObject.h>
#include <vtkSMPThreadLocal.h>
#include <vtkSMPTools.h>
#include <vtkStaticCellLocator.h>

#include <vector>
#include <memory>

vtkStandardNewMacro(vtkVESPAAttributeTransfer);

namespace
{

std::unique_ptr<vespa::LogScope> AttributePhase(const char* stage)
{
  const auto* run = vespa::LogContext::Current(vespa::LogChannel::Remesh);
  if (run && run->Id())
    return std::make_unique<vespa::LogScope>(*run, stage);
  return {};
}

void ComputeCellCentroid(vtkPolyData* pd, vtkIdType cellId, vtkGenericCell* genCell, double* centroid)
{
  pd->GetCell(cellId, genCell);
  const int numPts = genCell->GetNumberOfPoints();
  centroid[0]      = 0.0;
  centroid[1]      = 0.0;
  centroid[2]      = 0.0;
  if (numPts <= 0)
  {
    return;
  }
  double x[3];
  for (int i = 0; i < numPts; ++i)
  {
    pd->GetPoint(genCell->GetPointId(i), x);
    centroid[0] += x[0];
    centroid[1] += x[1];
    centroid[2] += x[2];
  }
  const double inv = 1.0 / static_cast<double>(numPts);
  centroid[0] *= inv;
  centroid[1] *= inv;
  centroid[2] *= inv;
}

} // namespace

//------------------------------------------------------------------------------
bool vtkVESPAAttributeTransfer::Interpolate(vtkPolyData* input, vtkPolyData* output)
{
  if (!input || !output)
  {
    return false;
  }

  vtkPointData* const inPD = input->GetPointData();
  if (inPD && inPD->GetNumberOfArrays() > 0)
  {
    auto phase = AttributePhase("Attribute transfer / point probe setup");
    vtkNew<vtkPolyData> probeSource;
    probeSource->CopyStructure(input);
    probeSource->GetPointData()->ShallowCopy(inPD);
    probeSource->GetCellData()->Initialize();

    vtkNew<vtkProbeFilter> probe;
    probe->SetInputData(output);
    probe->SetSourceData(probeSource);
    probe->SpatialMatchOn();
    probe->PassCellArraysOff();
    phase.reset();
    phase = AttributePhase("Attribute transfer / point probe");
    probe->Update();

    phase.reset();
    phase = AttributePhase("Attribute transfer / point output copy");
    output->ShallowCopy(probe->GetOutput());
  }

  vtkCellData* inCD  = input->GetCellData();
  vtkCellData* outCD = output->GetCellData();
  const vtkIdType nCells = output->GetNumberOfCells();
  if (inCD->GetNumberOfArrays() > 0 && nCells > 0)
  {
    auto phase = AttributePhase("Attribute transfer / build cells");
    input->BuildCells();
    output->BuildCells();

    phase.reset();
    phase = AttributePhase("Attribute transfer / cell locator build");
    vtkNew<vtkStaticCellLocator> locator;
    locator->SetDataSet(input);
    locator->BuildLocator();
    const vespa::ClosestCellQuery closestCells(locator);

    phase.reset();
    phase = AttributePhase("Attribute transfer / cell array allocation");
    outCD->CopyAllocate(inCD, nCells);

    vtkPolyData* mesh            = output;

    std::vector<vtkIdType> srcCellIds(static_cast<size_t>(nCells), -1);
    vtkSMPThreadLocalObject<vtkGenericCell> cellTLS;
    vtkSMPThreadLocal<vespa::ClosestCellQuery::Workspace> queryTLS;
    phase.reset();
    phase = AttributePhase("Attribute transfer / centroid and nearest cell lookup");
    vtkSMPTools::For(0, nCells, [&](vtkIdType begin, vtkIdType end) {
      vtkGenericCell* genCell = cellTLS.Local();
      auto& workspace = queryTLS.Local();
      double          centroid[3];
      double          closestPt[3];
      for (vtkIdType outCellId = begin; outCellId < end; ++outCellId)
      {
        ComputeCellCentroid(mesh, outCellId, genCell, centroid);
        vtkIdType srcCellId = -1;
        int       subId     = -1;
        double    dist2     = 0.0;
        closestCells.FindClosestPoint(centroid, closestPt, genCell, srcCellId, subId, dist2, workspace);
        srcCellIds[static_cast<size_t>(outCellId)] = srcCellId;
      }
    });

    phase.reset();
    phase = AttributePhase("Attribute transfer / cell array copy");
    for (vtkIdType outCellId = 0; outCellId < nCells; ++outCellId)
    {
      const vtkIdType srcCellId = srcCellIds[static_cast<size_t>(outCellId)];
      if (srcCellId >= 0)
      {
        outCD->CopyData(inCD, srcCellId, outCellId);
      }
    }
    phase.reset();
    phase = AttributePhase("Attribute transfer / cell workspace cleanup");
  }
  return true;
}

//------------------------------------------------------------------------------
bool vtkVESPAAttributeTransfer::Copy(vtkPolyData* input, vtkPolyData* output)
{
  if (!input || !output)
  {
    return false;
  }
  output->GetPointData()->ShallowCopy(input->GetPointData());
  output->GetCellData()->ShallowCopy(input->GetCellData());
  return true;
}
