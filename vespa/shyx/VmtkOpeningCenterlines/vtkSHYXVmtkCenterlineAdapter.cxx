#include "vtkSHYXVmtkCenterlineAdapter.h"
#include "vtkSHYXVmtkCenterlineSolver.h"
#include "vtkSHYXVmtkTimingLog.h"

#include <vtkDoubleArray.h>
#include <vtkCellArray.h>
#include <vtkIdList.h>
#include <vtkNew.h>
#include <vtkObjectFactory.h>
#include <vtkPoints.h>
#include <vtkPointData.h>
#include <vtkPolyData.h>

#include <iomanip>
#include <sstream>
#include <utility>

vtkStandardNewMacro(vtkSHYXVmtkCenterlineAdapter);

void vtkSHYXVmtkCenterlineAdapter::SetVoronoiData(std::shared_ptr<const SHYXVmtkVoronoiData> data)
{
  this->Data = std::move(data);
  this->Modified();
}

void vtkSHYXVmtkCenterlineAdapter::LogStage(
  const char* stage, std::chrono::steady_clock::time_point start, const std::string& details)
{
  std::ostringstream message;
  message << "[SHYX VMTK Opening Centerlines] ";
  if (!this->LogContext.empty())
  {
    message << this->LogContext << ' ';
  }
  message << stage << " = " << std::fixed << std::setprecision(3)
          << std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count() << " ms"
          << details << '\n';
  this->TimingLog += message.str();
  this->DiskLog->Timing(stage, std::chrono::duration<double, std::milli>(
    std::chrono::steady_clock::now() - start).count(), details,
    !this->DeferredLogging, this->LogContext);
}

int vtkSHYXVmtkCenterlineAdapter::RequestData(
  vtkInformation*, vtkInformationVector** inputVector, vtkInformationVector* outputVector)
{
  using Clock = std::chrono::steady_clock;
  this->TimingLog.clear();
  if (!this->DiskLog)
  {
    this->DiskLog = std::make_shared<SHYXVmtkTimingLog>();
  }
  auto* surface = vtkPolyData::GetData(inputVector[0], 0);
  auto* output  = vtkPolyData::GetData(outputVector, 0);
  auto* sources = this->GetSourceSeedIds();
  auto* targets = this->GetTargetSeedIds();
  if (!surface || !sources || !targets || sources->GetNumberOfIds() == 0 ||
    targets->GetNumberOfIds() == 0)
  {
    vtkErrorMacro("Centerline extraction requires a surface and nonempty source/target lists.");
    return 0;
  }
  if (!this->Data)
  {
    this->Data =
      SHYXBuildVmtkVoronoi(surface, this->GetFlipNormals() != 0, this->GetDelaunayTolerance(),
        this->GetRadiusArrayName(), this->UseOctreeDelaunay, this->DelaunayBackend, *this->DiskLog);
  }
  if (!this->Data)
  {
    vtkErrorMacro("Centerline extraction failed to construct Voronoi geometry.");
    return 0;
  }
  const auto&       data = *this->Data;
  vtkNew<vtkIdList> sourcePoles;
  vtkNew<vtkIdList> targetPoles;
  const auto        resolvePoles = [&](vtkIdList* seeds, vtkIdList* poles)
  {
    for (vtkIdType i = 0; i < seeds->GetNumberOfIds(); ++i)
    {
      const vtkIdType seed = seeds->GetId(i);
      if (seed < 0 || seed >= data.PoleIds->GetNumberOfIds())
      {
        return false;
      }
      const vtkIdType pole = data.PoleIds->GetId(seed);
      if (pole < 0 || pole >= static_cast<vtkIdType>(data.Points.size()))
      {
        return false;
      }
      poles->InsertNextId(pole);
    }
    return true;
  };
  if (!resolvePoles(sources, sourcePoles) || !resolvePoles(targets, targetPoles))
  {
    vtkErrorMacro("A surface seed has no valid internal Voronoi pole.");
    return 0;
  }

  const auto fastMarchingStart = Clock::now();
  vtkIdList* stopTargets       = nullptr;
  if (this->GetStopFastMarchingOnReachingTarget())
  {
    stopTargets = targetPoles;
  }
  auto times = SHYXSolveVmtkFastMarching(data, sourcePoles, stopTargets);
  this->LogStage("Fast Marching", fastMarchingStart);
  const auto        backtracingStart = Clock::now();
  vtkNew<vtkIdList> hitTargets;
  SHYXTraceVmtkCenterlines(data, times, sourcePoles, targetPoles, targets,
    this->GetRadiusArrayName(), this->GetEdgeArrayName(), this->GetEdgePCoordArrayName(), output,
    hitTargets);
  this->LogStage(
    "Backtracing", backtracingStart, "  paths=" + std::to_string(output->GetNumberOfLines()));

  if (this->GetAppendEndPointsToCenterlines() &&
    hitTargets->GetNumberOfIds() == targets->GetNumberOfIds())
  {
    vtkNew<vtkPoints> endPointPairs;
    for (vtkIdType i = 0; i < targets->GetNumberOfIds(); ++i)
    {
      const vtkIdType sourceIndex = sourcePoles->IsId(hitTargets->GetId(i));
      endPointPairs->InsertNextPoint(surface->GetPoint(targets->GetId(i)));
      endPointPairs->InsertNextPoint(surface->GetPoint(sources->GetId(sourceIndex)));
    }
    // VMTK's endpoint extension only retains the radius array. Keep the edge
    // locations as well: an inner path must start at the picked centerline
    // sample, including samples between two Voronoi vertices.
    vtkNew<vtkPointData> tracedData;
    tracedData->ShallowCopy(output->GetPointData());
    const vtkIdType tracedPoints = output->GetNumberOfPoints();
    this->AppendEndPoints(endPointPairs);
    vtkNew<vtkPointData> extendedData;
    extendedData->CopyAllocate(tracedData, output->GetNumberOfPoints());
    for (vtkIdType point = 0; point < tracedPoints; ++point)
    {
      extendedData->CopyData(tracedData, point, point);
    }
    vtkNew<vtkIdList> line;
    auto* lines = output->GetLines();
    lines->InitTraversal();
    while (lines->GetNextCell(line))
    {
      const auto n = line->GetNumberOfIds();
      if (n >= 4)
      {
        extendedData->CopyData(tracedData, line->GetId(1), line->GetId(0));
        extendedData->CopyData(tracedData, line->GetId(n - 2), line->GetId(n - 1));
      }
    }
    output->GetPointData()->ShallowCopy(extendedData);
  }
  this->ReverseCenterlines();
  return 1;
}
