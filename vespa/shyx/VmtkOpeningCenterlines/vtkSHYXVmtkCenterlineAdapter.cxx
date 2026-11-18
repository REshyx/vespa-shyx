#include "vtkSHYXVmtkCenterlineAdapter.h"

#include "vtkvmtkInternalTetrahedraExtractor.h"
#include "vtkvmtkNonManifoldFastMarching.h"
#include "vtkvmtkSteepestDescentLineTracer.h"
#include "vtkvmtkVoronoiDiagram3D.h"

#include <vtkArrayCalculator.h>
#include <vtkDelaunay3D.h>
#include <vtkIdList.h>
#include <vtkNew.h>
#include <vtkObjectFactory.h>
#include <vtkOutputWindow.h>
#include <vtkPointData.h>
#include <vtkPoints.h>
#include <vtkPolyData.h>
#include <vtkPolyDataNormals.h>

#include <chrono>
#include <iomanip>
#include <sstream>
#include <string>

vtkStandardNewMacro(vtkSHYXVmtkCenterlineAdapter);

namespace
{
using Clock = std::chrono::steady_clock;

void LogStage(const char* stage, Clock::time_point start, const std::string& counts = {})
{
  const std::chrono::duration<double> elapsed = Clock::now() - start;
  std::ostringstream message;
  message << "[SHYX VMTK Opening Centerlines] " << stage << " = " << std::fixed
          << std::setprecision(3) << elapsed.count() << " s" << counts << '\n';
  vtkOutputWindowDisplayText(message.str().c_str());
}

// The existing local tracer includes surface IDs in warnings. Upstream VMTK
// also builds this adapter and emits its usual warnings.
template <typename Tracer>
auto SetTraceSurfaceSeeds(Tracer* tracer, vtkIdList* targets, int)
  -> decltype(tracer->SetSeedSurfacePointIds(targets), void())
{
  tracer->SetSeedSurfacePointIds(targets);
}

void SetTraceSurfaceSeeds(vtkvmtkSteepestDescentLineTracer*, vtkIdList*, long) {}
} // namespace

bool vtkSHYXVmtkCenterlineAdapter::BuildInternalTetrahedra(vtkPolyDataNormals* surfaceNormals)
{
  auto* normals = surfaceNormals->GetOutput()->GetPointData()->GetNormals();
  if (!normals || !normals->GetName())
  {
    vtkErrorMacro("Centerline extraction failed to compute surface normals.");
    return false;
  }

  vtkNew<vtkDelaunay3D> delaunay;
  delaunay->CreateDefaultLocator();
  delaunay->SetInputConnection(surfaceNormals->GetOutputPort());
  delaunay->SetTolerance(this->GetDelaunayTolerance());
  const auto delaunayStart = Clock::now();
  delaunay->Update();
  LogStage("Delaunay", delaunayStart,
    "  tetrahedra=" + std::to_string(delaunay->GetOutput()->GetNumberOfCells()));
  delaunay->GetOutput()->GetPointData()->AddArray(normals);

  vtkNew<vtkvmtkInternalTetrahedraExtractor> internal;
  internal->SetInputConnection(delaunay->GetOutputPort());
  internal->SetOutwardNormalsArrayName(normals->GetName());
  const auto internalStart = Clock::now();
  internal->Update();
  LogStage("Internal tetrahedra", internalStart,
    "  internal_tetrahedra=" + std::to_string(internal->GetOutput()->GetNumberOfCells()));
  this->SetDelaunayTessellation(internal->GetOutput());
  return true;
}

void vtkSHYXVmtkCenterlineAdapter::BuildVoronoi()
{
  vtkNew<vtkvmtkVoronoiDiagram3D> voronoi;
  voronoi->SetInputData(this->GetDelaunayTessellation());
  voronoi->SetRadiusArrayName(this->GetRadiusArrayName());
  const auto voronoiStart = Clock::now();
  voronoi->Update();
  auto* diagram = voronoi->GetOutput();
  LogStage("Voronoi construction", voronoiStart,
    "  voronoi_points=" + std::to_string(diagram->GetNumberOfPoints()) +
      "  voronoi_polys=" + std::to_string(diagram->GetNumberOfPolys()));

  vtkNew<vtkPolyData> diagramCopy;
  diagramCopy->DeepCopy(diagram);
  this->SetVoronoiDiagram(diagramCopy);
  vtkNew<vtkIdList> poleIds;
  poleIds->DeepCopy(voronoi->GetPoleIds());
  this->SetPoleIds(poleIds);
}

int vtkSHYXVmtkCenterlineAdapter::RequestData(
  vtkInformation*, vtkInformationVector** inputVector, vtkInformationVector* outputVector)
{
  auto* surface = vtkPolyData::GetData(inputVector[0], 0);
  auto* output = vtkPolyData::GetData(outputVector, 0);
  auto* sources = this->GetSourceSeedIds();
  auto* targets = this->GetTargetSeedIds();

  vtkNew<vtkPolyDataNormals> normals;
  normals->SetInputData(surface);
  normals->SplittingOff();
  normals->AutoOrientNormalsOn();
  normals->SetFlipNormals(this->GetFlipNormals());
  normals->ComputePointNormalsOn();
  normals->ConsistencyOn();
  normals->Update();

  if (!this->GetVoronoiDiagram())
  {
    if (!this->BuildInternalTetrahedra(normals))
    {
      return 0;
    }
    this->BuildVoronoi();
  }

  auto* poles = this->GetPoleIds();
  auto* voronoi = this->GetVoronoiDiagram();
  vtkNew<vtkIdList> sourcePoles;
  vtkNew<vtkIdList> targetPoles;
  for (vtkIdType i = 0; i < sources->GetNumberOfIds(); ++i)
  {
    sourcePoles->InsertNextId(poles->GetId(sources->GetId(i)));
  }
  for (vtkIdType i = 0; i < targets->GetNumberOfIds(); ++i)
  {
    targetPoles->InsertNextId(poles->GetId(targets->GetId(i)));
  }

  vtkNew<vtkArrayCalculator> cost;
  cost->SetInputData(voronoi);
  cost->SetAttributeTypeToPointData();
  cost->AddScalarVariable("R", this->GetRadiusArrayName(), 0);
  cost->SetFunction(this->GetCostFunction());
  cost->SetResultArrayName(this->GetCostFunctionArrayName());
  cost->Update();

  vtkNew<vtkvmtkNonManifoldFastMarching> fastMarching;
  fastMarching->SetInputConnection(cost->GetOutputPort());
  fastMarching->SetCostFunctionArrayName(this->GetCostFunctionArrayName());
  fastMarching->SetSolutionArrayName(this->GetEikonalSolutionArrayName());
  fastMarching->SeedsBoundaryConditionsOn();
  fastMarching->SetSeeds(sourcePoles);
  if (this->GetStopFastMarchingOnReachingTarget())
  {
    fastMarching->SetStopSeedId(targetPoles);
  }
  const auto fastMarchingStart = Clock::now();
  fastMarching->Update();
  LogStage("Fast Marching", fastMarchingStart);
  voronoi->ShallowCopy(fastMarching->GetOutput());

  vtkNew<vtkvmtkSteepestDescentLineTracer> backtracing;
  backtracing->SetInputConnection(fastMarching->GetOutputPort());
  backtracing->SetDataArrayName(this->GetRadiusArrayName());
  backtracing->SetDescentArrayName(this->GetEikonalSolutionArrayName());
  backtracing->SetEdgeArrayName(this->GetEdgeArrayName());
  backtracing->SetEdgePCoordArrayName(this->GetEdgePCoordArrayName());
  backtracing->SetSeeds(targetPoles);
  SetTraceSurfaceSeeds(backtracing.GetPointer(), targets, 0);
  backtracing->MergePathsOff();
  backtracing->StopOnTargetsOn();
  backtracing->SetTargets(sourcePoles);
  const auto backtracingStart = Clock::now();
  backtracing->Update();
  auto* paths = backtracing->GetOutput();
  LogStage("Backtracing", backtracingStart,
    "  paths=" + std::to_string(paths->GetNumberOfLines()));

  output->ShallowCopy(paths);
  auto* hitTargets = backtracing->GetHitTargets();
  if (this->GetAppendEndPointsToCenterlines() &&
    hitTargets->GetNumberOfIds() == targets->GetNumberOfIds())
  {
    // The tracer runs from each outlet pole back to its reached inlet pole.
    vtkNew<vtkPoints> endPointPairs;
    for (vtkIdType i = 0; i < targets->GetNumberOfIds(); ++i)
    {
      const vtkIdType sourceIndex = sourcePoles->IsId(hitTargets->GetId(i));
      endPointPairs->InsertNextPoint(surface->GetPoint(targets->GetId(i)));
      endPointPairs->InsertNextPoint(surface->GetPoint(sources->GetId(sourceIndex)));
    }
    this->AppendEndPoints(endPointPairs);
  }
  this->ReverseCenterlines();
  return 1;
}
