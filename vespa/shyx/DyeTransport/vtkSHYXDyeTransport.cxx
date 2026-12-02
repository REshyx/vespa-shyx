#include "vtkSHYXDyeTransport.h"

#include "vespaLog.h"

#include "vtkCell.h"
#include "vtkCellArray.h"
#include "vtkCellData.h"
#include "vtkDataArray.h"
#include "vtkDoubleArray.h"
#include "vtkFieldData.h"
#include "vtkGenericCell.h"
#include "vtkInformation.h"
#include "vtkInformationVector.h"
#include "vtkNew.h"
#include "vtkObjectFactory.h"
#include "vtkPointData.h"
#include "vtkPoints.h"
#include "vtkSMPThreadLocal.h"
#include "vtkSMPThreadLocalObject.h"
#include "vtkSMPTools.h"
#include "vtkStreamingDemandDrivenPipeline.h"
#include "vtkUnstructuredGrid.h"
#include "vtkUnsignedCharArray.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <iomanip>
#include <limits>
#include <memory>
#include <numeric>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

VTK_ABI_NAMESPACE_BEGIN

vtkStandardNewMacro(vtkSHYXDyeTransport);

namespace
{
/// Two times are the same step when they differ by less than this relative slack.
double TimeTolerance(double a, double b)
{
  return 1e-9 * std::max(1.0, std::max(std::abs(a), std::abs(b)));
}

constexpr int MaxFacePoints = 16;

/// One interior or boundary face. The area vector points out of Cell[0]; when
/// Cell[1] is -1 the face belongs to the boundary of the fluid domain.
struct FaceRecord
{
  vtkIdType Cell[2]       = { -1, -1 };
  double    AreaVector[3] = { 0.0, 0.0, 0.0 };
  double    Center[3]     = { 0.0, 0.0, 0.0 };
};

/// Velocity of every cell at one physical time, in mesh length units per second.
struct VelocityFrame
{
  double              Time = 0.0;
  std::vector<double> CellVelocity;
};

/// Order independent hash of a sorted id list.
std::uint64_t HashIds(const vtkIdType* ids, int count)
{
  std::uint64_t hash = 1469598103934665603ull;
  for (int i = 0; i < count; ++i)
  {
    hash ^= static_cast<std::uint64_t>(ids[i]);
    hash *= 1099511628211ull;
  }
  return hash;
}

/// Locale independent number text for log records.
std::string Num(double value)
{
  std::ostringstream text;
  text.imbue(std::locale::classic());
  text << std::setprecision(6) << value;
  return text.str();
}

std::string Num(int value)
{
  return std::to_string(value);
}

std::string Num(std::size_t value)
{
  return std::to_string(value);
}

std::string Num(vtkIdType value)
{
  return std::to_string(value);
}

double MillisecondsSince(const std::chrono::steady_clock::time_point& start)
{
  return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start)
    .count();
}
}

//------------------------------------------------------------------------------
class vtkSHYXDyeTransport::Internals
{
public:
  // Diagnostic log run for the current RequestData call. Null when logging is
  // disabled, so every log site can test it cheaply.
  std::unique_ptr<vespa::LogRun> Run;

  // Face topology, rebuilt only when the input geometry changes.
  bool                    TopologyValid     = false;
  unsigned long           TopologySignature = 0;
  vtkIdType               NumCells          = 0;
  std::vector<double>     CellCenter; // 3 * NumCells, mesh units
  std::vector<double>     CellVolume; // NumCells, mesh units^3
  std::vector<FaceRecord> Faces;
  std::vector<vtkIdType>  CellFaceOffset; // NumCells + 1
  std::vector<int>        CellFaces;

  // Source region, rebuilt on reset.
  std::vector<int> SourceCells;
  double           SourceVolumePhysical = 0.0;

  // Temporal collection across CONTINUE_EXECUTING re-entries.
  bool                       Collecting      = false;
  bool                       HadUpdateTime   = false;
  double                     SavedUpdateTime = 0.0;
  std::vector<double>        RequestedTimes;
  std::vector<VelocityFrame> Frames;

  // Plan agreed between RequestUpdateExtent and RequestData.
  bool   PlanValid   = false;
  bool   PlanReset   = false;
  bool   PlanAdvance = false;
  double PlanFrom    = 0.0;
  double PlanTo      = 0.0;

  // Dye state carried between updates.
  bool                StateValid = false;
  double              StateTime  = 0.0;
  unsigned long       StateMTime = 0;
  std::vector<double> Concentration;

  // Scratch.
  std::vector<double> Flux;
  std::vector<double> OutFlux;
  std::vector<double> SumFlux;
  std::vector<double> SumAbsFlux;
  std::vector<double> Rhs;
  std::vector<double> Blended;

  void ClearCollection()
  {
    this->Collecting = false;
    this->RequestedTimes.clear();
    this->Frames.clear();
  }

  void ResetState(double startTime)
  {
    this->Concentration.assign(this->NumCells, 0.0);
    this->StateTime  = startTime;
    this->StateValid = true;
  }
};

//------------------------------------------------------------------------------
vtkSHYXDyeTransport::vtkSHYXDyeTransport()
  : Internal(new Internals)
{
  this->SetDyeArrayName("DyeConcentration");
}

//------------------------------------------------------------------------------
vtkSHYXDyeTransport::~vtkSHYXDyeTransport()
{
  this->SetVelocityArrayName(nullptr);
  this->SetDyeArrayName(nullptr);
  delete this->Internal;
}

//------------------------------------------------------------------------------
void vtkSHYXDyeTransport::PrintSelf(ostream& os, vtkIndent indent)
{
  this->Superclass::PrintSelf(os, indent);
  os << indent << "Time Mode: " << this->TimeMode << "\n";
  os << indent << "Frame Count: " << this->FrameCount << "\n";
  os << indent << "Time Step: " << this->TimeStep << "\n";
  os << indent << "Source Mode: " << this->SourceMode << "\n";
  os << indent << "Source Center: " << this->SourceCenter[0] << " " << this->SourceCenter[1] << " "
     << this->SourceCenter[2] << "\n";
  os << indent << "Source Radius: " << this->SourceRadius << "\n";
  os << indent << "Injection Rate: " << this->InjectionRate << "\n";
  os << indent << "Bolus Duration: " << this->BolusDuration << "\n";
  os << indent << "Max Courant: " << this->MaxCourant << "\n";
  os << indent << "Max Sub Steps: " << this->MaxSubSteps << "\n";
  os << indent << "Mesh Length Unit: " << this->MeshLengthUnit << "\n";
  os << indent << "Dye Array Name: " << (this->DyeArrayName ? this->DyeArrayName : "(none)")
     << "\n";
  os << indent
     << "Velocity Array Name: " << (this->VelocityArrayName ? this->VelocityArrayName : "(active)")
     << "\n";
}

//------------------------------------------------------------------------------
bool vtkSHYXDyeTransport::ValidateParameters()
{
  if (!std::isfinite(this->TimeStep) || this->TimeStep <= 0.0)
  {
    vtkErrorMacro("TimeStep must be finite and positive.");
    return false;
  }
  if (!std::isfinite(this->MaxCourant) || this->MaxCourant <= 0.0 || this->MaxCourant > 1.0)
  {
    vtkErrorMacro("MaxCourant must lie in (0, 1]; larger values are not stable for the upwind "
                  "scheme and are rejected.");
    return false;
  }
  if (!std::isfinite(this->MeshLengthUnit) || this->MeshLengthUnit <= 0.0)
  {
    vtkErrorMacro("MeshLengthUnit must be finite and positive (metres per mesh length unit).");
    return false;
  }
  if (!std::isfinite(this->SourceRadius) || this->SourceRadius <= 0.0)
  {
    vtkErrorMacro("SourceRadius must be finite and positive.");
    return false;
  }
  if (!std::isfinite(this->InjectionRate) || this->InjectionRate < 0.0)
  {
    vtkErrorMacro("InjectionRate must be finite and non-negative.");
    return false;
  }
  if (this->SourceMode == SOURCE_BOLUS &&
    (!std::isfinite(this->BolusDuration) || this->BolusDuration <= 0.0))
  {
    vtkErrorMacro("BolusDuration must be finite and positive for the bolus source.");
    return false;
  }
  if (!this->DyeArrayName || this->DyeArrayName[0] == '\0')
  {
    vtkErrorMacro("DyeArrayName must be a non-empty array name.");
    return false;
  }
  return true;
}

//------------------------------------------------------------------------------
bool vtkSHYXDyeTransport::ResolveTimeVarying(vtkInformation* inputInfo)
{
  const int stepCount =
    inputInfo ? inputInfo->Length(vtkStreamingDemandDrivenPipeline::TIME_STEPS()) : 0;
  const bool hasRange = inputInfo && inputInfo->Has(vtkStreamingDemandDrivenPipeline::TIME_RANGE());
  bool       continuousOnly = false;
  if (hasRange && stepCount == 0)
  {
    const double* range = inputInfo->Get(vtkStreamingDemandDrivenPipeline::TIME_RANGE());
    continuousOnly      = range[0] != range[1];
  }

  switch (this->TimeMode)
  {
    case TIME_MODE_STATIONARY:
      return false;
    case TIME_MODE_TIME_VARYING:
      if (stepCount <= 1)
      {
        // A static input cannot drive a time-varying advection; fall back to
        // synthesized steps instead of failing the pipeline.
        return false;
      }
      return true;
    default:
      break;
  }

  if (continuousOnly)
  {
    vtkErrorMacro("A continuous TIME_RANGE without discrete TIME_STEPS is not supported. Load a "
                  "dataset with explicit time steps.");
    return false;
  }
  return stepCount > 1;
}

//------------------------------------------------------------------------------
double vtkSHYXDyeTransport::OutputStartTime(vtkInformation* inputInfo)
{
  if (this->ResolveTimeVarying(inputInfo))
  {
    const int     count = inputInfo->Length(vtkStreamingDemandDrivenPipeline::TIME_STEPS());
    const double* steps = inputInfo->Get(vtkStreamingDemandDrivenPipeline::TIME_STEPS());
    double        start = steps[0];
    for (int i = 1; i < count; ++i)
    {
      start = std::min(start, steps[i]);
    }
    return start;
  }
  return 0.0;
}

//------------------------------------------------------------------------------
int vtkSHYXDyeTransport::FillInputPortInformation(int, vtkInformation* info)
{
  info->Set(vtkAlgorithm::INPUT_REQUIRED_DATA_TYPE(), "vtkUnstructuredGrid");
  return 1;
}

//------------------------------------------------------------------------------
int vtkSHYXDyeTransport::RequestInformation(
  vtkInformation*, vtkInformationVector** inputVector, vtkInformationVector* outputVector)
{
  vtkInformation* inputInfo  = inputVector[0]->GetInformationObject(0);
  vtkInformation* outputInfo = outputVector->GetInformationObject(0);
  if (!inputInfo || !outputInfo)
  {
    return 0;
  }

  this->Internal->ClearCollection();
  this->Internal->PlanValid = false;

  outputInfo->Remove(vtkStreamingDemandDrivenPipeline::TIME_STEPS());
  outputInfo->Remove(vtkStreamingDemandDrivenPipeline::TIME_RANGE());

  if (this->ResolveTimeVarying(inputInfo))
  {
    // Pass the input time steps through untouched. Widening the set here would
    // poison the time keeper aggregated from every registered source and break
    // "Snap to TimeSteps" for the rest of the scene.
    const int count = inputInfo->Length(vtkStreamingDemandDrivenPipeline::TIME_STEPS());
    if (count > 0)
    {
      const double* steps = inputInfo->Get(vtkStreamingDemandDrivenPipeline::TIME_STEPS());
      outputInfo->Set(vtkStreamingDemandDrivenPipeline::TIME_STEPS(), steps, count);
      double range[2] = { steps[0], steps[0] };
      for (int i = 1; i < count; ++i)
      {
        range[0] = std::min(range[0], steps[i]);
        range[1] = std::max(range[1], steps[i]);
      }
      outputInfo->Set(vtkStreamingDemandDrivenPipeline::TIME_RANGE(), range, 2);
    }
    return 1;
  }

  const int           count = std::max(this->FrameCount, 2);
  std::vector<double> steps(static_cast<size_t>(count));
  for (int i = 0; i < count; ++i)
  {
    steps[static_cast<size_t>(i)] = this->TimeStep * static_cast<double>(i);
  }
  outputInfo->Set(vtkStreamingDemandDrivenPipeline::TIME_STEPS(), steps.data(), count);
  const double range[2] = { steps.front(), steps.back() };
  outputInfo->Set(vtkStreamingDemandDrivenPipeline::TIME_RANGE(), range, 2);
  return 1;
}

//------------------------------------------------------------------------------
int vtkSHYXDyeTransport::RequestUpdateExtent(
  vtkInformation*, vtkInformationVector** inputVector, vtkInformationVector* outputVector)
{
  vtkInformation* inputInfo  = inputVector[0]->GetInformationObject(0);
  vtkInformation* outputInfo = outputVector->GetInformationObject(0);
  if (!inputInfo || !outputInfo)
  {
    return 0;
  }

  Internals& state = *this->Internal;
  if (!this->ValidateParameters())
  {
    state.PlanValid = false;
    return 0;
  }

  if (!state.Collecting)
  {
    const bool   timeVarying = this->ResolveTimeVarying(inputInfo);
    const double start       = this->OutputStartTime(inputInfo);
    const double to          = outputInfo->Has(vtkStreamingDemandDrivenPipeline::UPDATE_TIME_STEP())
               ? outputInfo->Get(vtkStreamingDemandDrivenPipeline::UPDATE_TIME_STEP())
               : start;

    const double tolerance = TimeTolerance(to, state.StateTime);
    const bool   reset =
      !state.StateValid || state.StateMTime != this->GetMTime() || to < state.StateTime - tolerance;
    const double from = reset ? start : state.StateTime;

    state.PlanValid   = true;
    state.PlanReset   = reset;
    state.PlanFrom    = from;
    state.PlanTo      = to;
    state.PlanAdvance = to > from + TimeTolerance(from, to);

    if (timeVarying && state.PlanAdvance)
    {
      const int count = inputInfo->Length(vtkStreamingDemandDrivenPipeline::TIME_STEPS());
      if (count <= 1)
      {
        vtkErrorMacro("Time-varying advection needs at least two discrete input time steps.");
        state.PlanValid = false;
        return 0;
      }
      const double*       values = inputInfo->Get(vtkStreamingDemandDrivenPipeline::TIME_STEPS());
      std::vector<double> times(values, values + count);
      std::sort(times.begin(), times.end());
      times.erase(std::unique(times.begin(), times.end()), times.end());

      const double slack = TimeTolerance(times.front(), times.back());
      if (from < times.front() - slack || to > times.back() + slack)
      {
        vtkErrorMacro("Dye interval ["
          << from << ", " << to << "] is outside the input time range [" << times.front() << ", "
          << times.back() << "].");
        state.PlanValid = false;
        return 0;
      }

      auto last = std::lower_bound(times.begin(), times.end(), to);
      if (last == times.end())
      {
        --last;
      }
      auto first = std::upper_bound(times.begin(), times.end(), from);
      if (first != times.begin())
      {
        --first;
      }
      state.RequestedTimes.assign(first, last + 1);
      state.Frames.clear();
      state.HadUpdateTime = inputInfo->Has(vtkStreamingDemandDrivenPipeline::UPDATE_TIME_STEP());
      if (state.HadUpdateTime)
      {
        state.SavedUpdateTime =
          inputInfo->Get(vtkStreamingDemandDrivenPipeline::UPDATE_TIME_STEP());
      }
      state.Collecting = true;
    }
  }

  if (state.Collecting && state.Frames.size() < state.RequestedTimes.size())
  {
    inputInfo->Set(vtkStreamingDemandDrivenPipeline::UPDATE_TIME_STEP(),
      state.RequestedTimes[state.Frames.size()]);
  }
  return 1;
}

//------------------------------------------------------------------------------
int vtkSHYXDyeTransport::RequestData(
  vtkInformation* request, vtkInformationVector** inputVector, vtkInformationVector* outputVector)
{
  vtkInformation*      inputInfo  = inputVector[0]->GetInformationObject(0);
  vtkInformation*      outputInfo = outputVector->GetInformationObject(0);
  vtkUnstructuredGrid* input      = vtkUnstructuredGrid::GetData(inputVector[0], 0);
  vtkUnstructuredGrid* output     = vtkUnstructuredGrid::GetData(outputVector, 0);
  Internals&           state      = *this->Internal;

  // One diagnostic run per execute, so a stalled update leaves the phase it was in.
  state.Run = std::make_unique<vespa::LogRun>(vespa::LogChannel::Dye, "Dye Transport");

  auto finish = [&](int success)
  {
    request->Remove(vtkStreamingDemandDrivenPipeline::CONTINUE_EXECUTING());
    if (state.HadUpdateTime && inputInfo)
    {
      inputInfo->Set(vtkStreamingDemandDrivenPipeline::UPDATE_TIME_STEP(), state.SavedUpdateTime);
    }
    state.ClearCollection();
    state.Run.reset();
    if (!success && output)
    {
      output->Initialize();
    }
    return success;
  };

  if (!state.PlanValid || !this->ValidateParameters())
  {
    return finish(0);
  }
  if (!input || !output)
  {
    vtkErrorMacro("A nonempty unstructured grid input and an output are required.");
    return finish(0);
  }
  if (input->GetNumberOfCells() == 0 || input->GetNumberOfPoints() == 0)
  {
    vtkErrorMacro("The input contains no cells; a volume mesh is required.");
    return finish(0);
  }
  if (this->CheckAbort())
  {
    return finish(0);
  }

  if (!this->BuildTopology(input))
  {
    return finish(0);
  }

  const bool timeVarying = this->ResolveTimeVarying(inputInfo);
  if (state.Run)
  {
    state.Run->Write("request time=" + Num(state.PlanTo) + " from=" + Num(state.PlanFrom) +
      " advance=" + (state.PlanAdvance ? "1" : "0") + " reset=" + (state.PlanReset ? "1" : "0") +
      " time_varying=" + (timeVarying ? "1" : "0") +
      " collecting=" + (state.Collecting ? "1" : "0"));
  }

  // Collection phase: one input snapshot per execute, as in vtkFTLEFilter.
  if (state.Collecting)
  {
    std::vector<double> velocity;
    if (!this->ExtractCellVelocity(input, velocity))
    {
      return finish(0);
    }
    VelocityFrame frame;
    frame.Time         = state.RequestedTimes[state.Frames.size()];
    frame.CellVelocity = std::move(velocity);
    state.Frames.push_back(std::move(frame));
    if (state.Frames.size() < state.RequestedTimes.size())
    {
      request->Set(vtkStreamingDemandDrivenPipeline::CONTINUE_EXECUTING(), 1);
      return 1;
    }
  }

  if (state.PlanAdvance && !timeVarying)
  {
    std::vector<double> velocity;
    if (!this->ExtractCellVelocity(input, velocity))
    {
      return finish(0);
    }
    VelocityFrame frame;
    frame.Time         = state.PlanFrom;
    frame.CellVelocity = std::move(velocity);
    state.Frames.clear();
    state.Frames.push_back(std::move(frame));
  }

  const double start = this->OutputStartTime(inputInfo);
  if (state.PlanReset)
  {
    if (!this->BuildSourceRegion(input))
    {
      return finish(0);
    }
    state.ResetState(start);
    state.StateMTime = this->GetMTime();
    if (state.Run)
    {
      state.Run->Write("state reset at=" + Num(start));
    }
    if (this->SourceMode == SOURCE_INITIAL_BLOB)
    {
      for (int cell : state.SourceCells)
      {
        state.Concentration[static_cast<size_t>(cell)] = 1.0;
      }
    }
  }

  if (state.PlanAdvance)
  {
    if (!this->Advance(state.StateTime, state.PlanTo))
    {
      return finish(0);
    }
    state.StateTime = state.PlanTo;
  }

  // Emit the mesh unchanged, plus the dye as a cell array.
  output->CopyStructure(input);
  output->GetPointData()->ShallowCopy(input->GetPointData());
  output->GetCellData()->ShallowCopy(input->GetCellData());
  output->GetFieldData()->Initialize();

  vtkNew<vtkDoubleArray> dye;
  dye->SetName(this->DyeArrayName);
  dye->SetNumberOfComponents(1);
  dye->SetNumberOfTuples(state.NumCells);
  if (state.NumCells > 0)
  {
    std::copy(state.Concentration.begin(), state.Concentration.end(), dye->GetPointer(0));
  }
  output->GetCellData()->AddArray(dye);
  output->GetCellData()->SetActiveScalars(this->DyeArrayName);

  output->GetInformation()->Set(vtkDataObject::DATA_TIME_STEP(), state.PlanTo);
  this->ReportDiagnostics(output, state.PlanTo);
  this->UpdateProgress(1.0);
  return finish(1);
}

//------------------------------------------------------------------------------
bool vtkSHYXDyeTransport::BuildTopology(vtkUnstructuredGrid* input)
{
  Internals& state = *this->Internal;

  unsigned long signature =
    input->GetPoints() ? static_cast<unsigned long>(input->GetPoints()->GetMTime()) : 0ul;
  signature = signature * 1315423911ul +
    (input->GetCells() ? static_cast<unsigned long>(input->GetCells()->GetMTime()) : 0ul);
  signature = signature * 1315423911ul +
    (input->GetCellTypesArray() ? static_cast<unsigned long>(input->GetCellTypesArray()->GetMTime())
                                : 0ul);
  signature = signature * 1315423911ul + static_cast<unsigned long>(input->GetNumberOfCells());
  if (state.Collecting && state.TopologyValid && state.TopologySignature != signature)
  {
    vtkErrorMacro("The input geometry changed between time steps; time-varying dye transport "
                  "requires a fixed mesh.");
    return false;
  }
  if (state.TopologyValid && state.TopologySignature == signature)
  {
    if (state.Run)
    {
      state.Run->Write(
        "topology reuse cells=" + Num(state.NumCells) + " faces=" + Num(state.Faces.size()));
    }
    return true;
  }

  const auto buildStart = std::chrono::steady_clock::now();
  auto       beat       = buildStart;

  state.TopologyValid       = false;
  state.NumCells            = input->GetNumberOfCells();
  const vtkIdType numCells  = state.NumCells;
  const vtkIdType numPoints = input->GetNumberOfPoints();
  if (state.Run)
  {
    state.Run->Write("topology build start cells=" + Num(numCells) + " points=" + Num(numPoints));
  }

  std::vector<double> coordinates(static_cast<size_t>(3 * numPoints));
  for (vtkIdType point = 0; point < numPoints; ++point)
  {
    input->GetPoint(point, &coordinates[static_cast<size_t>(3 * point)]);
  }

  struct Occurrence
  {
    std::uint64_t Hash;
    vtkIdType     Cell;
    vtkIdType     Offset;
    int           Count;
  };
  std::vector<Occurrence> occurrences;
  occurrences.reserve(static_cast<size_t>(4) * numCells);
  std::vector<vtkIdType> storedIds;
  std::vector<vtkIdType> buffer(MaxFacePoints);
  std::vector<vtkIdType> hashed(MaxFacePoints);

  if (numCells > 5000000)
  {
    // Roughly 5 face occurrences per cell on a hexahedral mesh; each occurrence
    // costs sizeof(Occurrence) plus its vertex ids in the parallel id array.
    const double scratchGb =
      static_cast<double>(numCells) * 5.0 * (sizeof(Occurrence) + 4 * sizeof(vtkIdType)) / 1e9;
    const std::string message = "The input has " + Num(numCells) +
      " cells. Rebuilding the face topology needs roughly " + Num(scratchGb) +
      " GB of scratch, so the update can take minutes and may run out of memory.";
    if (state.Run)
    {
      state.Run->Write(message, {}, vespa::LogLevel::Warning);
    }
    vtkWarningMacro(<< message);
  }

  vtkNew<vtkGenericCell> cell;
  for (vtkIdType cellId = 0; cellId < numCells; ++cellId)
  {
    if (state.Run && (cellId & 0x3FF) == 0)
    {
      const auto now = std::chrono::steady_clock::now();
      if (now - beat > std::chrono::milliseconds(500))
      {
        beat = now;
        state.Run->Write("topology build cells=" + Num(cellId) + "/" + Num(numCells) +
          " elapsed_ms=" + Num(MillisecondsSince(buildStart)));
      }
    }
    input->GetCell(cellId, cell);
    if (cell->GetCellDimension() != 3)
    {
      vtkErrorMacro("Cell " << cellId << " has type " << input->GetCellType(cellId)
                            << ", which is not a 3D volume cell. A tetrahedral / hexahedral / "
                               "polyhedral volume mesh is required.");
      return false;
    }
    const int faceCount = cell->GetNumberOfFaces();
    if (faceCount <= 0)
    {
      vtkErrorMacro("Cell " << cellId
                            << " exposes no faces; the mesh cannot be used for a "
                               "finite-volume update.");
      return false;
    }
    for (int faceId = 0; faceId < faceCount; ++faceId)
    {
      vtkCell* face = cell->GetFace(faceId);
      if (!face)
      {
        continue;
      }
      const int pointCount = face->GetNumberOfPoints();
      if (pointCount < 3)
      {
        continue;
      }
      if (pointCount > MaxFacePoints)
      {
        vtkErrorMacro("Cell " << cellId << " has a face with " << pointCount << " points; at most "
                              << MaxFacePoints << " are supported.");
        return false;
      }
      for (int k = 0; k < pointCount; ++k)
      {
        buffer[static_cast<size_t>(k)] = face->GetPointId(k);
      }
      // The winding order is what makes the polygon area vector meaningful, so it
      // is stored as returned; the hash uses a sorted copy so that both cells
      // sharing a face produce the same key.
      std::copy(buffer.begin(), buffer.begin() + pointCount, hashed.begin());
      std::sort(hashed.begin(), hashed.begin() + pointCount);
      Occurrence occurrence;
      occurrence.Hash   = HashIds(hashed.data(), pointCount);
      occurrence.Cell   = cellId;
      occurrence.Offset = static_cast<vtkIdType>(storedIds.size());
      occurrence.Count  = pointCount;
      occurrences.push_back(occurrence);
      storedIds.insert(storedIds.end(), buffer.begin(), buffer.begin() + pointCount);
    }
  }

  const size_t occurrenceCount = occurrences.size();
  if (state.Run)
  {
    // Both scratch arrays below are sized by the occurrence count, so report them
    // before the phase that can take minutes on a very large mesh.
    const double peakGb = (static_cast<double>(occurrenceCount) * sizeof(Occurrence) +
                            static_cast<double>(storedIds.size()) * sizeof(vtkIdType)) /
      1e9;
    state.Run->Write("face extraction done occurrences=" + Num(occurrenceCount) +
      " ids=" + Num(storedIds.size()) + " scratch_gb=" + Num(peakGb) +
      " elapsed_ms=" + Num(MillisecondsSince(buildStart)));
  }

  // Group identical faces. Equal hashes form one contiguous run after sorting; a
  // run holds one face (two occurrences) plus, rarely, 64-bit collisions. The
  // occurrences are sorted in place: an index permutation would double the peak
  // memory, and this array is the largest thing in the build.
  auto sameFace = [&](const Occurrence& a, const Occurrence& b)
  {
    if (a.Count != b.Count)
    {
      return false;
    }
    std::vector<vtkIdType> firstSet(
      storedIds.begin() + a.Offset, storedIds.begin() + a.Offset + a.Count);
    std::vector<vtkIdType> secondSet(
      storedIds.begin() + b.Offset, storedIds.begin() + b.Offset + b.Count);
    std::sort(firstSet.begin(), firstSet.end());
    std::sort(secondSet.begin(), secondSet.end());
    return firstSet == secondSet;
  };
  const auto sortStart = std::chrono::steady_clock::now();
  if (state.Run)
  {
    state.Run->Write("face sort start occurrences=" + Num(occurrenceCount));
  }
  std::sort(occurrences.begin(), occurrences.end(),
    [](const Occurrence& left, const Occurrence& right) { return left.Hash < right.Hash; });
  if (state.Run)
  {
    state.Run->Timing("face sort", MillisecondsSince(sortStart));
  }

  state.CellCenter.assign(static_cast<size_t>(3 * numCells), 0.0);
  state.CellVolume.assign(static_cast<size_t>(numCells), 0.0);
  state.Faces.clear();
  state.Faces.reserve(static_cast<size_t>(numCells) * 2);

  // Cell centres are the average of their corner points: enough for face
  // orientation, source region tests and the volume reference point.
  {
    vtkNew<vtkGenericCell> centreCell;
    for (vtkIdType cellId = 0; cellId < numCells; ++cellId)
    {
      input->GetCell(cellId, centreCell);
      const vtkIdType count  = centreCell->GetNumberOfPoints();
      double          sum[3] = { 0.0, 0.0, 0.0 };
      for (vtkIdType k = 0; k < count; ++k)
      {
        const double* point = &coordinates[static_cast<size_t>(3 * centreCell->GetPointId(k))];
        sum[0] += point[0];
        sum[1] += point[1];
        sum[2] += point[2];
      }
      if (count > 0)
      {
        state.CellCenter[static_cast<size_t>(3 * cellId)]     = sum[0] / count;
        state.CellCenter[static_cast<size_t>(3 * cellId) + 1] = sum[1] / count;
        state.CellCenter[static_cast<size_t>(3 * cellId) + 2] = sum[2] / count;
      }
    }
  }

  const auto groupStart = std::chrono::steady_clock::now();
  size_t     runStart   = 0;
  while (runStart < occurrenceCount)
  {
    size_t runEnd = runStart + 1;
    while (runEnd < occurrenceCount && occurrences[runEnd].Hash == occurrences[runStart].Hash)
    {
      ++runEnd;
    }

    size_t index = runStart;
    while (index < runEnd)
    {
      size_t end = index + 1;
      while (end < runEnd && sameFace(occurrences[index], occurrences[end]))
      {
        ++end;
      }
      const Occurrence& first  = occurrences[index];
      const size_t      shared = end - index;
      if (shared > 2)
      {
        vtkErrorMacro("A face is shared by " << shared
                                             << " cells. The mesh is non-manifold or has duplicate "
                                                "cells; repair it before advecting.");
        return false;
      }

      const vtkIdType* ids       = storedIds.data() + first.Offset;
      const int        count     = first.Count;
      double           center[3] = { 0.0, 0.0, 0.0 };
      for (int k = 0; k < count; ++k)
      {
        const double* point = &coordinates[static_cast<size_t>(3 * ids[k])];
        center[0] += point[0];
        center[1] += point[1];
        center[2] += point[2];
      }
      center[0] /= count;
      center[1] /= count;
      center[2] /= count;

      // Area vector by a fan from the first vertex: exact for convex planar
      // faces, which is what all supported volume cell types produce.
      double        areaVector[3] = { 0.0, 0.0, 0.0 };
      const double* origin        = &coordinates[static_cast<size_t>(3 * ids[0])];
      for (int k = 1; k + 1 < count; ++k)
      {
        const double* next    = &coordinates[static_cast<size_t>(3 * ids[k + 1])];
        const double* current = &coordinates[static_cast<size_t>(3 * ids[k])];
        const double  a[3]    = { current[0] - origin[0], current[1] - origin[1],
              current[2] - origin[2] };
        const double  b[3]    = { next[0] - origin[0], next[1] - origin[1], next[2] - origin[2] };
        areaVector[0] += 0.5 * (a[1] * b[2] - a[2] * b[1]);
        areaVector[1] += 0.5 * (a[2] * b[0] - a[0] * b[2]);
        areaVector[2] += 0.5 * (a[0] * b[1] - a[1] * b[0]);
      }
      const double magnitude = std::sqrt(areaVector[0] * areaVector[0] +
        areaVector[1] * areaVector[1] + areaVector[2] * areaVector[2]);
      if (!(magnitude > 0.0))
      {
        // Degenerate face: contributes no flux and no volume.
        index = end;
        continue;
      }

      const vtkIdType owner     = first.Cell;
      const vtkIdType neighbour = shared == 2 ? occurrences[index + 1].Cell : -1;
      if (neighbour == owner)
      {
        vtkErrorMacro("Cell " << owner << " contains the same face twice.");
        return false;
      }

      double       outward[3] = { center[0] - state.CellCenter[static_cast<size_t>(3 * owner)],
              center[1] - state.CellCenter[static_cast<size_t>(3 * owner) + 1],
              center[2] - state.CellCenter[static_cast<size_t>(3 * owner) + 2] };
      const double alignment =
        outward[0] * areaVector[0] + outward[1] * areaVector[1] + outward[2] * areaVector[2];
      if (alignment < 0.0)
      {
        areaVector[0] = -areaVector[0];
        areaVector[1] = -areaVector[1];
        areaVector[2] = -areaVector[2];
      }

      FaceRecord record;
      record.Cell[0] = owner;
      record.Cell[1] = neighbour;
      for (int k = 0; k < 3; ++k)
      {
        record.AreaVector[k] = areaVector[k];
        record.Center[k]     = center[k];
      }
      state.Faces.push_back(record);

      for (int side = 0; side < 2; ++side)
      {
        const vtkIdType cellId = record.Cell[side];
        if (cellId < 0)
        {
          continue;
        }
        const double sign = side == 0 ? 1.0 : -1.0;
        const double d[3] = { center[0] - state.CellCenter[static_cast<size_t>(3 * cellId)],
          center[1] - state.CellCenter[static_cast<size_t>(3 * cellId) + 1],
          center[2] - state.CellCenter[static_cast<size_t>(3 * cellId) + 2] };
        state.CellVolume[static_cast<size_t>(cellId)] +=
          sign * (d[0] * areaVector[0] + d[1] * areaVector[1] + d[2] * areaVector[2]) / 3.0;
      }

      index = end;
    }
    runStart = runEnd;
  }

  // The id scratch is dead once the faces are grouped; release it before the
  // volume pass so the two peaks do not overlap.
  std::vector<Occurrence>().swap(occurrences);
  std::vector<vtkIdType>().swap(storedIds);
  if (state.Run)
  {
    state.Run->Timing("face grouping", MillisecondsSince(groupStart));
    state.Run->Write("faces grouped unique=" + Num(state.Faces.size()) +
      " elapsed_ms=" + Num(MillisecondsSince(buildStart)));
  }

  for (vtkIdType cellId = 0; cellId < numCells; ++cellId)
  {
    if (!(state.CellVolume[static_cast<size_t>(cellId)] > 0.0))
    {
      vtkErrorMacro("Cell " << cellId << " has a non-positive volume ("
                            << state.CellVolume[static_cast<size_t>(cellId)]
                            << "). The mesh has inverted or degenerate cells.");
      return false;
    }
  }

  // Cell to face adjacency in CSR form.
  state.CellFaceOffset.assign(static_cast<size_t>(numCells) + 1, 0);
  for (const FaceRecord& face : state.Faces)
  {
    for (int side = 0; side < 2; ++side)
    {
      if (face.Cell[side] >= 0)
      {
        state.CellFaceOffset[static_cast<size_t>(face.Cell[side]) + 1] += 1;
      }
    }
  }
  for (vtkIdType cellId = 0; cellId < numCells; ++cellId)
  {
    state.CellFaceOffset[static_cast<size_t>(cellId) + 1] +=
      state.CellFaceOffset[static_cast<size_t>(cellId)];
  }
  state.CellFaces.assign(
    static_cast<size_t>(state.CellFaceOffset[static_cast<size_t>(numCells)]), 0);
  std::vector<vtkIdType> cursor(state.CellFaceOffset.begin(), state.CellFaceOffset.end() - 1);
  for (size_t faceId = 0; faceId < state.Faces.size(); ++faceId)
  {
    for (int side = 0; side < 2; ++side)
    {
      const vtkIdType cellId = state.Faces[faceId].Cell[side];
      if (cellId >= 0)
      {
        state.CellFaces[static_cast<size_t>(cursor[static_cast<size_t>(cellId)]++)] =
          static_cast<int>(faceId);
      }
    }
  }

  const size_t faceCount = state.Faces.size();
  state.Flux.assign(faceCount, 0.0);
  state.OutFlux.assign(static_cast<size_t>(numCells), 0.0);
  state.SumFlux.assign(static_cast<size_t>(numCells), 0.0);
  state.SumAbsFlux.assign(static_cast<size_t>(numCells), 0.0);
  state.Rhs.assign(static_cast<size_t>(numCells), 0.0);
  state.Concentration.assign(static_cast<size_t>(numCells), 0.0);
  state.StateValid = false;

  if (state.Run)
  {
    std::size_t boundary = 0;
    for (const FaceRecord& face : state.Faces)
    {
      boundary += face.Cell[1] < 0 ? 1 : 0;
    }
    state.Run->Timing("topology build", MillisecondsSince(buildStart));
    state.Run->Write("topology done cells=" + Num(numCells) + " faces=" + Num(state.Faces.size()) +
      " boundary=" + Num(boundary));
  }

  state.TopologySignature = signature;
  state.TopologyValid     = true;
  return true;
}

//------------------------------------------------------------------------------
bool vtkSHYXDyeTransport::ExtractCellVelocity(
  vtkUnstructuredGrid* input, std::vector<double>& velocity)
{
  const vtkIdType numCells = this->Internal->NumCells;
  velocity.assign(static_cast<size_t>(3 * numCells), 0.0);

  vtkDataArray* array        = nullptr;
  bool          cellCentered = true;
  if (this->VelocityArrayName && this->VelocityArrayName[0] != '\0')
  {
    array = input->GetCellData()->GetArray(this->VelocityArrayName);
    if (!array)
    {
      array        = input->GetPointData()->GetArray(this->VelocityArrayName);
      cellCentered = false;
    }
    if (!array)
    {
      vtkErrorMacro(
        "Velocity array '" << this->VelocityArrayName << "' was not found on the input.");
      return false;
    }
  }
  else
  {
    array = input->GetCellData()->GetVectors();
    if (!array)
    {
      array        = input->GetPointData()->GetVectors();
      cellCentered = false;
    }
    if (!array)
    {
      vtkErrorMacro("The input has no active vectors. Set VelocityArrayName to a 3-component "
                    "velocity array (cell or point data).");
      return false;
    }
  }

  if (array->GetNumberOfComponents() != 3)
  {
    vtkErrorMacro("Velocity array '" << array->GetName() << "' has "
                                     << array->GetNumberOfComponents()
                                     << " components; exactly 3 are required.");
    return false;
  }

  // Mesh length units per second: keeps the finite-volume update unit free.
  const double unit = this->MeshLengthUnit;

  if (cellCentered)
  {
    if (array->GetNumberOfTuples() < numCells)
    {
      vtkErrorMacro("Cell velocity array '" << array->GetName() << "' has only "
                                            << array->GetNumberOfTuples() << " tuples for "
                                            << numCells << " cells.");
      return false;
    }
    std::atomic<vtkIdType> invalid(-1);
    vtkSMPTools::For(0, numCells,
      [&](vtkIdType begin, vtkIdType end)
      {
        double value[3];
        for (vtkIdType cellId = begin; cellId < end; ++cellId)
        {
          array->GetTuple(cellId, value);
          if (!std::isfinite(value[0]) || !std::isfinite(value[1]) || !std::isfinite(value[2]))
          {
            invalid.store(cellId, std::memory_order_relaxed);
          }
          velocity[static_cast<size_t>(3 * cellId)]     = value[0] / unit;
          velocity[static_cast<size_t>(3 * cellId) + 1] = value[1] / unit;
          velocity[static_cast<size_t>(3 * cellId) + 2] = value[2] / unit;
        }
      });
    if (invalid.load() >= 0)
    {
      vtkErrorMacro("Cell " << invalid.load() << " has a non-finite velocity.");
      return false;
    }
    return true;
  }

  const vtkIdType numPoints = input->GetNumberOfPoints();
  if (array->GetNumberOfTuples() < numPoints)
  {
    vtkErrorMacro("Point velocity array '" << array->GetName() << "' has only "
                                           << array->GetNumberOfTuples() << " tuples for "
                                           << numPoints << " points.");
    return false;
  }

  // Averaging a point array onto cells needs a cell object per thread.
  vtkSMPThreadLocalObject<vtkGenericCell> cells;
  std::atomic<vtkIdType>                  invalid(-1);
  vtkSMPTools::For(0, numCells,
    [&](vtkIdType begin, vtkIdType end)
    {
      vtkGenericCell* cell = cells.Local();
      double          value[3];
      for (vtkIdType cellId = begin; cellId < end; ++cellId)
      {
        input->GetCell(cellId, cell);
        const vtkIdType count = cell->GetNumberOfPoints();
        if (count <= 0)
        {
          invalid.store(cellId, std::memory_order_relaxed);
          continue;
        }
        double sum[3] = { 0.0, 0.0, 0.0 };
        for (vtkIdType k = 0; k < count; ++k)
        {
          const vtkIdType pointId = cell->GetPointId(k);
          array->GetTuple(pointId, value);
          sum[0] += value[0];
          sum[1] += value[1];
          sum[2] += value[2];
        }
        for (int component = 0; component < 3; ++component)
        {
          const double averaged = sum[component] / static_cast<double>(count);
          if (!std::isfinite(averaged))
          {
            invalid.store(cellId, std::memory_order_relaxed);
          }
          velocity[static_cast<size_t>(3 * cellId) + static_cast<size_t>(component)] =
            averaged / unit;
        }
      }
    });
  if (invalid.load() >= 0)
  {
    vtkErrorMacro("Cell " << invalid.load() << " has no points or a non-finite averaged velocity.");
    return false;
  }
  return true;
}

//------------------------------------------------------------------------------
bool vtkSHYXDyeTransport::BuildSourceRegion(vtkUnstructuredGrid*)
{
  Internals& state = *this->Internal;
  state.SourceCells.clear();
  state.SourceVolumePhysical = 0.0;

  const double radiusSquared = this->SourceRadius * this->SourceRadius;
  double       volume        = 0.0;
  for (vtkIdType cellId = 0; cellId < state.NumCells; ++cellId)
  {
    const double dx = state.CellCenter[static_cast<size_t>(3 * cellId)] - this->SourceCenter[0];
    const double dy = state.CellCenter[static_cast<size_t>(3 * cellId) + 1] - this->SourceCenter[1];
    const double dz = state.CellCenter[static_cast<size_t>(3 * cellId) + 2] - this->SourceCenter[2];
    if (dx * dx + dy * dy + dz * dz <= radiusSquared)
    {
      state.SourceCells.push_back(static_cast<int>(cellId));
      volume += state.CellVolume[static_cast<size_t>(cellId)];
    }
  }

  if (state.SourceCells.empty())
  {
    vtkErrorMacro("The source sphere at (" << this->SourceCenter[0] << ", " << this->SourceCenter[1]
                                           << ", " << this->SourceCenter[2] << ") with radius "
                                           << this->SourceRadius
                                           << " contains no cell centre. Check SourceCenter, "
                                              "SourceRadius and MeshLengthUnit.");
    return false;
  }

  const double unit          = this->MeshLengthUnit;
  state.SourceVolumePhysical = volume * unit * unit * unit;
  if (state.Run)
  {
    state.Run->Write("source cells=" + Num(state.SourceCells.size()) + " volume_m3=" +
      Num(state.SourceVolumePhysical) + " mode=" + std::to_string(this->SourceMode));
  }
  return true;
}

//------------------------------------------------------------------------------
bool vtkSHYXDyeTransport::SampleVelocity(double time, std::vector<double>& velocity) const
{
  const std::vector<VelocityFrame>& frames = this->Internal->Frames;
  if (frames.empty())
  {
    return false;
  }
  if (frames.size() == 1)
  {
    velocity = frames.front().CellVelocity;
    return true;
  }

  size_t upper = 0;
  while (upper < frames.size() && frames[upper].Time < time)
  {
    ++upper;
  }
  if (upper == 0)
  {
    velocity = frames.front().CellVelocity;
    return true;
  }
  if (upper >= frames.size())
  {
    velocity = frames.back().CellVelocity;
    return true;
  }

  const VelocityFrame& lower  = frames[upper - 1];
  const VelocityFrame& higher = frames[upper];
  const double         span   = higher.Time - lower.Time;
  double               alpha  = span > 0.0 ? (time - lower.Time) / span : 0.0;
  alpha                       = std::min(1.0, std::max(0.0, alpha));

  velocity.resize(lower.CellVelocity.size());
  const vtkIdType cells = static_cast<vtkIdType>(velocity.size() / 3);
  vtkSMPTools::For(0, cells,
    [&](vtkIdType begin, vtkIdType end)
    {
      for (vtkIdType cell = begin; cell < end; ++cell)
      {
        const size_t base = static_cast<size_t>(3 * cell);
        for (size_t k = 0; k < 3; ++k)
        {
          velocity[base + k] = lower.CellVelocity[base + k] +
            alpha * (higher.CellVelocity[base + k] - lower.CellVelocity[base + k]);
        }
      }
    });
  return true;
}

//------------------------------------------------------------------------------
bool vtkSHYXDyeTransport::ComputeFlux(const std::vector<double>& velocity)
{
  Internals&      state     = *this->Internal;
  const vtkIdType faceCount = static_cast<vtkIdType>(state.Faces.size());
  const vtkIdType cellCount = state.NumCells;

  // Pass 1: every face writes only its own flux, so this needs no reduction.
  vtkSMPTools::For(0, faceCount,
    [&](vtkIdType begin, vtkIdType end)
    {
      for (vtkIdType faceId = begin; faceId < end; ++faceId)
      {
        const FaceRecord& face  = state.Faces[static_cast<size_t>(faceId)];
        const size_t      owner = static_cast<size_t>(face.Cell[0]);
        double u[3] = { velocity[3 * owner], velocity[3 * owner + 1], velocity[3 * owner + 2] };
        if (face.Cell[1] >= 0)
        {
          const size_t neighbour = static_cast<size_t>(face.Cell[1]);
          for (int k = 0; k < 3; ++k)
          {
            u[k] = 0.5 * (u[k] + velocity[3 * neighbour + static_cast<size_t>(k)]);
          }
        }
        state.Flux[static_cast<size_t>(faceId)] =
          u[0] * face.AreaVector[0] + u[1] * face.AreaVector[1] + u[2] * face.AreaVector[2];
      }
    });

  // Pass 2: each cell reads only its own faces, so the per-cell sums are race free
  // and the divergence diagnostic reduces to a thread-local maximum.
  vtkSMPThreadLocal<double> worstLocal(0.0);
  vtkSMPTools::For(0, cellCount,
    [&](vtkIdType begin, vtkIdType end)
    {
      double& worst = worstLocal.Local();
      for (vtkIdType cellId = begin; cellId < end; ++cellId)
      {
        const size_t index   = static_cast<size_t>(cellId);
        double       outFlux = 0.0;
        double       sum     = 0.0;
        double       sumAbs  = 0.0;
        for (vtkIdType k = state.CellFaceOffset[index]; k < state.CellFaceOffset[index + 1]; ++k)
        {
          const int         faceId     = state.CellFaces[static_cast<size_t>(k)];
          const FaceRecord& face       = state.Faces[static_cast<size_t>(faceId)];
          const double      flux       = state.Flux[static_cast<size_t>(faceId)];
          const double      signedFlux = face.Cell[0] == cellId ? flux : -flux;
          if (signedFlux > 0.0)
          {
            outFlux += signedFlux;
          }
          sum += signedFlux;
          sumAbs += std::abs(flux);
        }
        state.OutFlux[index]    = outFlux;
        state.SumFlux[index]    = sum;
        state.SumAbsFlux[index] = sumAbs;
        if (sumAbs > 0.0)
        {
          worst = std::max(worst, std::abs(sum) / sumAbs);
        }
      }
    });

  double worst = 0.0;
  for (auto it = worstLocal.begin(); it != worstLocal.end(); ++it)
  {
    worst = std::max(worst, *it);
  }
  this->MaxDivergenceError = worst;
  return true;
}

//------------------------------------------------------------------------------
double vtkSHYXDyeTransport::CourantLimit() const
{
  const Internals&          state = *this->Internal;
  vtkSMPThreadLocal<double> limitLocal(std::numeric_limits<double>::infinity());
  vtkSMPTools::For(0, state.NumCells,
    [&](vtkIdType begin, vtkIdType end)
    {
      double& limit = limitLocal.Local();
      for (vtkIdType cellId = begin; cellId < end; ++cellId)
      {
        const size_t index = static_cast<size_t>(cellId);
        const double out   = state.OutFlux[index];
        if (out > 0.0)
        {
          limit = std::min(limit, state.CellVolume[index] / out);
        }
      }
    });

  double limit = std::numeric_limits<double>::infinity();
  for (auto it = limitLocal.begin(); it != limitLocal.end(); ++it)
  {
    limit = std::min(limit, *it);
  }
  return limit * this->MaxCourant;
}

//------------------------------------------------------------------------------
bool vtkSHYXDyeTransport::Advect(double dt)
{
  Internals& state = *this->Internal;

  // Each cell assembles its own face contributions from a read-only concentration
  // field, which keeps the update race free without atomics; the second pass then
  // writes the new values.
  vtkSMPTools::For(0, state.NumCells,
    [&](vtkIdType begin, vtkIdType end)
    {
      for (vtkIdType cellId = begin; cellId < end; ++cellId)
      {
        const size_t index = static_cast<size_t>(cellId);
        double       rhs   = 0.0;
        for (vtkIdType k = state.CellFaceOffset[index]; k < state.CellFaceOffset[index + 1]; ++k)
        {
          const int         faceId = state.CellFaces[static_cast<size_t>(k)];
          const FaceRecord& face   = state.Faces[static_cast<size_t>(faceId)];
          const double      flux   = state.Flux[static_cast<size_t>(faceId)];
          double            upwind;
          if (flux > 0.0)
          {
            upwind = state.Concentration[static_cast<size_t>(face.Cell[0])];
          }
          else if (face.Cell[1] >= 0)
          {
            upwind = state.Concentration[static_cast<size_t>(face.Cell[1])];
          }
          else
          {
            // Inflow across a boundary face carries clean fluid.
            upwind = 0.0;
          }
          const double transported = flux * upwind;
          rhs += face.Cell[0] == cellId ? -transported : transported;
        }
        state.Rhs[index] = rhs;
      }
    });

  vtkSMPTools::For(0, state.NumCells,
    [&](vtkIdType begin, vtkIdType end)
    {
      for (vtkIdType cellId = begin; cellId < end; ++cellId)
      {
        const size_t index = static_cast<size_t>(cellId);
        double value = state.Concentration[index] + dt * state.Rhs[index] / state.CellVolume[index];
        if (!(value > 0.0))
        {
          // The upwind update is monotone for Courant <= 1; a negative value here
          // is roundoff, and clamping it cannot leak the scalar anywhere.
          value = 0.0;
        }
        state.Concentration[index] = value;
      }
    });
  return true;
}

//------------------------------------------------------------------------------
void vtkSHYXDyeTransport::InjectSource(double time, double dt)
{
  Internals& state = *this->Internal;
  if (this->SourceMode == SOURCE_INITIAL_BLOB || state.SourceCells.empty() ||
    state.SourceVolumePhysical <= 0.0)
  {
    return;
  }
  double rate = this->InjectionRate;
  if (this->SourceMode == SOURCE_BOLUS && (time < 0.0 || time > this->BolusDuration))
  {
    rate = 0.0;
  }
  if (rate <= 0.0)
  {
    return;
  }
  const double    increment   = rate * dt / state.SourceVolumePhysical;
  const vtkIdType sourceCount = static_cast<vtkIdType>(state.SourceCells.size());
  vtkSMPTools::For(0, sourceCount,
    [&](vtkIdType begin, vtkIdType end)
    {
      for (vtkIdType i = begin; i < end; ++i)
      {
        state.Concentration[static_cast<size_t>(state.SourceCells[static_cast<size_t>(i)])] +=
          increment;
      }
    });
}

//------------------------------------------------------------------------------
bool vtkSHYXDyeTransport::Advance(double from, double to)
{
  Internals&                 state     = *this->Internal;
  const double               tolerance = TimeTolerance(from, to);
  double                     time      = from;
  int                        subSteps  = 0;
  const std::vector<double>* velocity  = nullptr;
  if (state.Frames.size() == 1)
  {
    velocity = &state.Frames.front().CellVelocity;
  }

  const auto advanceStart = std::chrono::steady_clock::now();
  auto       beat         = advanceStart;
  double     firstStep    = 0.0;
  double     lastStep     = 0.0;
  if (state.Run)
  {
    state.Run->Write(
      "advance start from=" + Num(from) + " to=" + Num(to) + " frames=" + Num(state.Frames.size()));
  }

  while (time < to - tolerance)
  {
    if (this->CheckAbort())
    {
      return false;
    }
    if (!velocity)
    {
      if (!this->SampleVelocity(time, state.Blended))
      {
        vtkErrorMacro("No velocity frame is available for time " << time << ".");
        return false;
      }
      velocity = &state.Blended;
    }
    if (!this->ComputeFlux(*velocity))
    {
      return false;
    }

    double dt = this->CourantLimit();
    if (!std::isfinite(dt) || dt <= 0.0)
    {
      dt = to - time;
    }
    dt = std::min(dt, to - time);
    if (!(dt > 0.0))
    {
      break;
    }

    this->InjectSource(time, dt);
    if (!this->Advect(dt))
    {
      return false;
    }

    time += dt;
    if (subSteps == 0)
    {
      firstStep = dt;
    }
    lastStep = dt;
    if (++subSteps > this->MaxSubSteps)
    {
      if (state.Run)
      {
        state.Run->Write(
          "advance aborted substeps=" + Num(subSteps) + " time=" + Num(time) + " dt=" + Num(dt), {},
          vespa::LogLevel::Error);
      }
      vtkErrorMacro("Exceeded MaxSubSteps (" << this->MaxSubSteps << ") while advancing from "
                                             << from << " to " << to
                                             << ". Increase MaxCourant, coarsen the mesh, or check "
                                                "MeshLengthUnit and the velocity units.");
      return false;
    }
    if (state.Frames.size() > 1)
    {
      velocity = nullptr;
    }
    if (state.Run)
    {
      const auto now = std::chrono::steady_clock::now();
      if (now - beat > std::chrono::milliseconds(500))
      {
        beat = now;
        state.Run->Write("advance substeps=" + Num(subSteps) + " t=" + Num(time) +
          " dt=" + Num(dt) + " elapsed_ms=" + Num(MillisecondsSince(advanceStart)));
      }
    }
    if ((subSteps % 64) == 0)
    {
      const double span = to - from;
      this->UpdateProgress(span > 0.0 ? 0.9 * ((time - from) / span) : 0.9);
    }
  }
  if (state.Run)
  {
    state.Run->Timing("advance", MillisecondsSince(advanceStart));
    state.Run->Write("advance done substeps=" + Num(subSteps) + " reached=" + Num(time) +
      " dt_first=" + Num(firstStep) + " dt_last=" + Num(lastStep) +
      " divergence=" + Num(this->MaxDivergenceError));
  }
  return true;
}

//------------------------------------------------------------------------------
void vtkSHYXDyeTransport::ReportDiagnostics(vtkUnstructuredGrid* output, double time)
{
  const Internals&          state = *this->Internal;
  vtkSMPThreadLocal<double> totalLocal(0.0);
  vtkSMPTools::For(0, state.NumCells,
    [&](vtkIdType begin, vtkIdType end)
    {
      double& total = totalLocal.Local();
      for (vtkIdType cellId = begin; cellId < end; ++cellId)
      {
        total += state.Concentration[static_cast<size_t>(cellId)] *
          state.CellVolume[static_cast<size_t>(cellId)];
      }
    });
  double total = 0.0;
  for (auto it = totalLocal.begin(); it != totalLocal.end(); ++it)
  {
    total += *it;
  }
  const double unit = this->MeshLengthUnit;
  this->TotalDye    = total * unit * unit * unit;

  vtkFieldData*          field = output->GetFieldData();
  vtkNew<vtkDoubleArray> dyeTime;
  dyeTime->SetName("DyeTime");
  dyeTime->SetNumberOfComponents(1);
  dyeTime->SetNumberOfTuples(1);
  dyeTime->SetValue(0, time);
  field->AddArray(dyeTime);

  vtkNew<vtkDoubleArray> dyeTotal;
  dyeTotal->SetName("DyeTotal");
  dyeTotal->SetNumberOfComponents(1);
  dyeTotal->SetNumberOfTuples(1);
  dyeTotal->SetValue(0, this->TotalDye);
  field->AddArray(dyeTotal);

  vtkNew<vtkDoubleArray> divergence;
  divergence->SetName("MaxDivergenceError");
  divergence->SetNumberOfComponents(1);
  divergence->SetNumberOfTuples(1);
  divergence->SetValue(0, this->MaxDivergenceError);
  field->AddArray(divergence);
}

VTK_ABI_NAMESPACE_END
