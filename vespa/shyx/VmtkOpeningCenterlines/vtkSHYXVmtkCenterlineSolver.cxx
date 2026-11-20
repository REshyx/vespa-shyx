#include "vtkSHYXVmtkCenterlineSolver.h"
#include "vtkSHYXVmtkVoronoiData.h"

#include "vtkvmtkNonManifoldFastMarching.h"
#include "vtkvmtkSteepestDescentLineTracer.h"

#include <vtkCellArray.h>
#include <vtkCharArray.h>
#include <vtkDoubleArray.h>
#include <vtkIdList.h>
#include <vtkIntArray.h>
#include <vtkMath.h>
#include <vtkNew.h>
#include <vtkObjectFactory.h>
#include <vtkPointData.h>
#include <vtkPoints.h>
#include <vtkPolyData.h>
#include <vtkSMPTools.h>

#include <algorithm>
#include <cmath>
#include <vector>

namespace
{
// Reuse VMTK's numerical update and heap tie rules, with immutable cached
// adjacency instead of allocating vtkIdList objects for every visited neighbor.
class vtkSHYXVmtkFastMarching final : public vtkvmtkNonManifoldFastMarching
{
public:
  static vtkSHYXVmtkFastMarching* New();
  vtkTypeMacro(vtkSHYXVmtkFastMarching, vtkvmtkNonManifoldFastMarching);

  vtkDoubleArray* Solve(const SHYXVmtkVoronoiData& data, vtkIdList* sources, vtkIdList* stopTargets)
  {
    this->Data = &data;
    this->SetCostFunctionArrayName("CostFunctionArray");
    this->NumericalSurface = vtkSmartPointer<vtkPolyData>::New();
    this->NumericalSurface->ShallowCopy(data.Diagram);
    vtkNew<vtkDoubleArray> cost;
    cost->ShallowCopy(data.Diagram->GetPointData()->GetArray("CostFunctionArray"));
    this->NumericalSurface->GetPointData()->AddArray(cost);
    const auto numberOfPoints = static_cast<vtkIdType>(data.Points.size());
    this->TScalars->SetNumberOfValues(numberOfPoints);
    this->TScalars->FillValue(VTK_VMTK_LARGE_DOUBLE);
    this->StatusScalars->SetNumberOfValues(numberOfPoints);
    this->StatusScalars->FillValue(VTK_VMTK_FAR_STATUS);
    this->ConsideredMinHeap->SetMinHeapScalars(this->TScalars);
    this->ConsideredMinHeap->Initialize();

    std::vector<vtkIdType> boundary;
    for (vtkIdType i = 0; i < sources->GetNumberOfIds(); ++i)
    {
      const auto source = sources->GetId(i);
      if (this->StatusScalars->GetValue(source) != VTK_VMTK_ACCEPTED_STATUS)
      {
        boundary.push_back(source);
        this->StatusScalars->SetValue(source, VTK_VMTK_ACCEPTED_STATUS);
        this->TScalars->SetValue(source, 0.0);
      }
    }
    this->NumberOfAcceptedPoints = static_cast<vtkIdType>(boundary.size());
    for (int pass = 0; pass < 3; ++pass)
    {
      for (vtkIdType source : boundary)
      {
        this->UpdateNeighborhood(source);
      }
    }
    while (this->ConsideredMinHeap->GetSize() > 0)
    {
      const auto point = this->ConsideredMinHeap->RemoveMin();
      this->StatusScalars->SetValue(point, VTK_VMTK_ACCEPTED_STATUS);
      ++this->NumberOfAcceptedPoints;
      this->UpdateNeighborhood(point);
      if (stopTargets && point == stopTargets->GetId(0))
      {
        break;
      }
      if (this->NumberOfAcceptedPoints >= this->StopNumberOfPoints ||
        this->TScalars->GetValue(point) - this->StopTravelTime > VTK_VMTK_DOUBLE_TOL)
      {
        break;
      }
    }
    for (vtkIdType point = 0; point < numberOfPoints; ++point)
    {
      if (this->TScalars->GetValue(point) >= VTK_VMTK_LARGE_DOUBLE)
      {
        this->TScalars->SetValue(point, 0.0);
      }
    }
    this->TScalars->SetName("EikonalSolutionArray");
    return this->TScalars;
  }

private:
  const SHYXVmtkVoronoiData*   Data = nullptr;
  vtkSmartPointer<vtkPolyData> NumericalSurface;

  void UpdateNeighbor(vtkIdType point)
  {
    const auto& data       = *this->Data;
    double      minimum    = this->TScalars->GetValue(point);
    vtkIdType   triangle[] = { point, 0, 0 };
    for (vtkIdType i = data.PointCellOffsets[point]; i < data.PointCellOffsets[point + 1]; ++i)
    {
      const auto cell = data.PointCells[i];
      for (vtkIdType j = data.CellOffsets[cell]; j < data.CellOffsets[cell + 1]; ++j)
      {
        triangle[1] = data.Cells[j];
        if (triangle[1] == point)
        {
          continue;
        }
        for (vtkIdType k = j + 1; k < data.CellOffsets[cell + 1]; ++k)
        {
          triangle[2] = data.Cells[k];
          if (triangle[2] == point)
          {
            continue;
          }
          const bool firstAccepted =
            this->StatusScalars->GetValue(triangle[1]) == VTK_VMTK_ACCEPTED_STATUS;
          const bool secondAccepted =
            this->StatusScalars->GetValue(triangle[2]) == VTK_VMTK_ACCEPTED_STATUS;
          if (firstAccepted && secondAccepted)
          {
            const double value =
              this->ComputeUpdateFromCellNeighbor(this->NumericalSurface, point, triangle);
            minimum = this->Min(value, minimum);
          }
          else if (firstAccepted || secondAccepted)
          {
            const auto   accepted = firstAccepted ? triangle[1] : triangle[2];
            const double distance = std::sqrt(vtkMath::Distance2BetweenPoints(
              data.Points[point].data(), data.Points[accepted].data()));
            const double value =
              this->Min(this->TScalars->GetValue(accepted) + distance * data.Cost[point],
                this->TScalars->GetValue(point));
            minimum = this->Min(value, minimum);
          }
        }
      }
    }
    this->TScalars->SetValue(point, minimum);
  }

  void UpdateNeighborhood(vtkIdType point)
  {
    const auto& data = *this->Data;
    for (vtkIdType i = data.NeighborOffsets[point]; i < data.NeighborOffsets[point + 1]; ++i)
    {
      const auto neighbor = data.Neighbors[i];
      const auto status   = this->StatusScalars->GetValue(neighbor);
      if (status != VTK_VMTK_ACCEPTED_STATUS)
      {
        this->UpdateNeighbor(neighbor);
        if (status == VTK_VMTK_FAR_STATUS)
        {
          this->StatusScalars->SetValue(neighbor, VTK_VMTK_CONSIDERED_STATUS);
          this->ConsideredMinHeap->InsertNextId(neighbor);
        }
        else
        {
          this->ConsideredMinHeap->UpdateId(neighbor);
        }
      }
    }
  }
};
vtkStandardNewMacro(vtkSHYXVmtkFastMarching);

// VMTK's tracer uses GetPoint(id) in a few places. Provide stable read-only
// coordinate buffers instead of vtkDataArray's shared temporary tuple.
class vtkSHYXVmtkTraceSurface final : public vtkPolyData
{
public:
  static vtkSHYXVmtkTraceSurface* New();
  vtkTypeMacro(vtkSHYXVmtkTraceSurface, vtkPolyData);
  const SHYXVmtkVoronoiData* Data = nullptr;
  double*                    GetPoint(vtkIdType point) override
  {
    return const_cast<double*>(this->Data->Points[point].data());
  }
};
vtkStandardNewMacro(vtkSHYXVmtkTraceSurface);

class vtkSHYXVmtkTraceWorker final : public vtkvmtkSteepestDescentLineTracer
{
public:
  static vtkSHYXVmtkTraceWorker* New();
  vtkTypeMacro(vtkSHYXVmtkTraceWorker, vtkvmtkSteepestDescentLineTracer);

  void Trace(vtkPolyData* surface, vtkDoubleArray* times, vtkIdList* sourcePoles, vtkIdType target,
    vtkIdType surfaceTarget, const char* radiusArrayName, const char* edgeArrayName,
    const char* edgePCoordArrayName)
  {
    this->SetTargets(sourcePoles);
    this->StopOnTargets = 1;
    // GetTuple1 uses an array-owned temporary tuple. Each worker gets its own
    // array wrapper while sharing the immutable numeric storage.
    vtkNew<vtkDoubleArray> localTimes;
    localTimes->ShallowCopy(times);
    vtkNew<vtkDoubleArray> localRadii;
    localRadii->ShallowCopy(surface->GetPointData()->GetArray(radiusArrayName));
    this->DescentArray  = localTimes;
    this->LineDataArray = localRadii;
    this->SetDataArrayName(radiusArrayName);
    vtkNew<vtkPoints>      points;
    vtkNew<vtkCellArray>   lines;
    vtkNew<vtkDoubleArray> radii;
    radii->SetName(radiusArrayName);
    vtkNew<vtkIntArray> edges;
    edges->SetName(edgeArrayName);
    edges->SetNumberOfComponents(2);
    vtkNew<vtkDoubleArray> edgeCoordinates;
    edgeCoordinates->SetName(edgePCoordArrayName);
    this->Edges         = edges;
    this->EdgeParCoords = edgeCoordinates;
    auto* output        = this->GetOutput();
    output->SetPoints(points);
    output->SetLines(lines);
    output->GetPointData()->AddArray(radii);
    BacktraceSeed(this, surface, target, surfaceTarget, 0);
    output->GetPointData()->AddArray(edges);
    output->GetPointData()->AddArray(edgeCoordinates);
  }

private:
  // The extra surface-point warning argument exists in the local VMTK build.
  template <typename Worker>
  static auto BacktraceSeed(Worker* worker, vtkPolyData* surface, vtkIdType seed,
    vtkIdType surfaceSeed, int) -> decltype(worker->Backtrace(surface, seed, surfaceSeed), void())
  {
    worker->Backtrace(surface, seed, surfaceSeed);
  }

  template <typename Worker>
  static void BacktraceSeed(Worker* worker, vtkPolyData* surface, vtkIdType seed, vtkIdType, long)
  {
    worker->Backtrace(surface, seed);
  }
};
vtkStandardNewMacro(vtkSHYXVmtkTraceWorker);
} // namespace

vtkSmartPointer<vtkDoubleArray> SHYXSolveVmtkFastMarching(
  const SHYXVmtkVoronoiData& data, vtkIdList* sources, vtkIdList* stopTargets)
{
  vtkNew<vtkSHYXVmtkFastMarching> fastMarching;
  return fastMarching->Solve(data, sources, stopTargets);
}

void SHYXTraceVmtkCenterlines(const SHYXVmtkVoronoiData& data, vtkDoubleArray* times,
  vtkIdList* sourcePoles, vtkIdList* targetPoles, vtkIdList* surfaceTargets,
  const char* radiusArrayName, const char* edgeArrayName, const char* edgePCoordArrayName,
  vtkPolyData* output, vtkIdList* hitTargets)
{
  vtkNew<vtkSHYXVmtkTraceSurface> surface;
  surface->ShallowCopy(data.Diagram);
  surface->Data = &data;
  // All lazy connectivity construction completes before starting worker threads.
  surface->BuildCells();
  surface->BuildLinks();
  const auto numberOfTargets = targetPoles->GetNumberOfIds();
  std::vector<vtkSmartPointer<vtkSHYXVmtkTraceWorker>> traces(numberOfTargets);
  vtkSMPTools::For(0, numberOfTargets, 1,
    [&](vtkIdType begin, vtkIdType end)
    {
      for (vtkIdType i = begin; i < end; ++i)
      {
        auto trace = vtkSmartPointer<vtkSHYXVmtkTraceWorker>::New();
        trace->Trace(surface, times, sourcePoles, targetPoles->GetId(i), surfaceTargets->GetId(i),
          radiusArrayName, edgeArrayName, edgePCoordArrayName);
        traces[i] = std::move(trace);
      }
    });

  vtkNew<vtkPoints>    points;
  vtkNew<vtkCellArray> lines;
  vtkIdType            pointOffset = 0;
  hitTargets->Reset();
  output->GetPointData()->CopyAllocate(traces.front()->GetOutput()->GetPointData());
  for (const auto& trace : traces)
  {
    auto*      path           = trace->GetOutput();
    const auto numberOfPoints = path->GetNumberOfPoints();
    for (vtkIdType point = 0; point < numberOfPoints; ++point)
    {
      double coordinate[3];
      path->GetPoint(point, coordinate);
      points->InsertNextPoint(coordinate);
      output->GetPointData()->CopyData(path->GetPointData(), point, point + pointOffset);
    }
    lines->InsertNextCell(numberOfPoints);
    for (vtkIdType point = 0; point < numberOfPoints; ++point)
    {
      lines->InsertCellPoint(point + pointOffset);
    }
    for (vtkIdType i = 0; i < trace->GetHitTargets()->GetNumberOfIds(); ++i)
    {
      hitTargets->InsertNextId(trace->GetHitTargets()->GetId(i));
    }
    pointOffset += numberOfPoints;
  }
  output->SetPoints(points);
  output->SetLines(lines);
}
