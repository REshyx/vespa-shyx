#include "vtkFTLEFilter.h"

#include "vtkAbstractInterpolatedVelocityField.h"
#include "vtkCellData.h"
#include "vtkCellLocatorStrategy.h"
#include "vtkCompositeInterpolatedVelocityField.h"
#include "vtkDataArray.h"
#include "vtkDataSet.h"
#include "vtkDataSetAttributes.h"
#include "vtkDoubleArray.h"
#include "vtkFunctionSet.h"
#include "vtkGradientFilter.h"
#include "vtkIdList.h"
#include "vtkInformation.h"
#include "vtkInformationVector.h"
#include "vtkInitialValueProblemSolver.h"
#include "vtkMath.h"
#include "vtkMultiBlockDataSet.h"
#include "vtkNew.h"
#include "vtkObjectFactory.h"
#include "vtkPointData.h"
#include "vtkRungeKutta2.h"
#include "vtkRungeKutta4.h"
#include "vtkStreamingDemandDrivenPipeline.h"
#include "vtkUnsignedCharArray.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>
#include <string>
#include <vector>

VTK_ABI_NAMESPACE_BEGIN
namespace
{
struct VelocityFrame
{
  double                                                 Time = 0.0;
  vtkSmartPointer<vtkDataSet>                            Data;
  vtkSmartPointer<vtkCompositeInterpolatedVelocityField> Field;
};

double TimeTolerance(double a, double b)
{
  return 64.0 * std::numeric_limits<double>::epsilon() *
    std::max({ 1.0, std::abs(a), std::abs(b) });
}

bool SameMesh(vtkDataSet* a, vtkDataSet* b)
{
  if (std::strcmp(a->GetClassName(), b->GetClassName()) != 0 ||
    a->GetNumberOfPoints() != b->GetNumberOfPoints() ||
    a->GetNumberOfCells() != b->GetNumberOfCells())
  {
    return false;
  }
  for (vtkIdType i = 0; i < a->GetNumberOfPoints(); ++i)
  {
    double x[3], y[3];
    a->GetPoint(i, x);
    b->GetPoint(i, y);
    for (int c = 0; c < 3; ++c)
    {
      if (x[c] != y[c])
      {
        return false;
      }
    }
  }
  vtkNew<vtkIdList> idsA;
  vtkNew<vtkIdList> idsB;
  for (vtkIdType i = 0; i < a->GetNumberOfCells(); ++i)
  {
    if (a->GetCellType(i) != b->GetCellType(i))
    {
      return false;
    }
    a->GetCellPoints(i, idsA);
    b->GetCellPoints(i, idsB);
    if (idsA->GetNumberOfIds() != idsB->GetNumberOfIds())
    {
      return false;
    }
    for (vtkIdType j = 0; j < idsA->GetNumberOfIds(); ++j)
    {
      if (idsA->GetId(j) != idsB->GetId(j))
      {
        return false;
      }
    }
  }
  return true;
}

void InterpolateAttributes(
  vtkDataSetAttributes* a, vtkDataSetAttributes* b, vtkDataSetAttributes* output, double alpha)
{
  for (int i = 0; i < a->GetNumberOfArrays(); ++i)
  {
    vtkDataArray* first = a->GetArray(i);
    if (!first || !first->GetName() ||
      (first->GetDataType() != VTK_FLOAT && first->GetDataType() != VTK_DOUBLE))
    {
      continue;
    }
    vtkDataArray* second = b->GetArray(first->GetName());
    if (!second || first->GetNumberOfComponents() != second->GetNumberOfComponents() ||
      first->GetNumberOfTuples() != second->GetNumberOfTuples())
    {
      continue;
    }
    vtkSmartPointer<vtkDataArray> values;
    values.TakeReference(first->NewInstance());
    values->DeepCopy(first);
    for (vtkIdType j = 0; j < first->GetNumberOfTuples(); ++j)
    {
      for (int c = 0; c < first->GetNumberOfComponents(); ++c)
      {
        values->SetComponent(
          j, c, (1.0 - alpha) * first->GetComponent(j, c) + alpha * second->GetComponent(j, c));
      }
    }
    output->AddArray(values);
  }
}

bool InitializeFrame(VelocityFrame& frame, const char* selectedName, std::string& resolvedName,
  int& association, std::string& error)
{
  vtkDataSet*   data    = frame.Data;
  vtkDataArray* vectors = nullptr;
  if (selectedName && selectedName[0])
  {
    vectors = data->GetPointData()->GetArray(selectedName);
    if (!vectors)
    {
      vectors = data->GetCellData()->GetArray(selectedName);
    }
  }
  else
  {
    vectors = data->GetPointData()->GetVectors();
    if (!vectors)
    {
      vectors = data->GetCellData()->GetVectors();
    }
  }
  if (!vectors || !vectors->GetName() || !vectors->GetName()[0] ||
    vectors->GetNumberOfComponents() != 3)
  {
    error = "Velocity must be a named, three-component point or cell array.";
    return false;
  }
  const int       currentAssociation = data->GetPointData()->GetArray(vectors->GetName()) == vectors
          ? vtkDataObject::FIELD_ASSOCIATION_POINTS
          : vtkDataObject::FIELD_ASSOCIATION_CELLS;
  const vtkIdType expected           = currentAssociation == vtkDataObject::FIELD_ASSOCIATION_POINTS
              ? data->GetNumberOfPoints()
              : data->GetNumberOfCells();
  if (vectors->GetNumberOfTuples() != expected)
  {
    error = "Velocity tuple count does not match its point/cell association.";
    return false;
  }
  if (!resolvedName.empty() &&
    (resolvedName != vectors->GetName() || association != currentAssociation))
  {
    error = "Velocity name and point/cell association must be consistent across time steps.";
    return false;
  }
  resolvedName = vectors->GetName();
  association  = currentAssociation;
  frame.Field  = vtkSmartPointer<vtkCompositeInterpolatedVelocityField>::New();
  vtkNew<vtkCellLocatorStrategy> strategy;
  frame.Field->SetFindCellStrategy(strategy);
  frame.Field->SelectVectors(association, resolvedName.c_str());
  frame.Field->AddDataSet(data);
  vtkNew<vtkMultiBlockDataSet> blocks;
  blocks->SetBlock(0, data);
  frame.Field->Initialize(blocks);
  if (frame.Field->GetInitializationState() ==
    vtkAbstractInterpolatedVelocityField::NOT_INITIALIZED)
  {
    error = "Could not initialize the velocity field interpolator.";
    return false;
  }
  return true;
}

// RK2/RK4 call FunctionValues with (x,y,z,t) at each stage. Each spatial
// interpolator owns a deep-copied snapshot; no upstream update occurs here.
class TemporalVelocity : public vtkFunctionSet
{
public:
  static TemporalVelocity* New();
  vtkTypeMacro(TemporalVelocity, vtkFunctionSet);
  const std::vector<VelocityFrame>* Frames = nullptr;

  int FunctionValues(double* x, double* f) override
  {
    const auto& frames = *this->Frames;
    if (frames.size() == 1)
    {
      return this->Evaluate(frames.front(), x, f);
    }
    const double t   = x[3];
    const double tol = TimeTolerance(frames.front().Time, frames.back().Time);
    if (t < frames.front().Time - tol || t > frames.back().Time + tol)
    {
      return 0;
    }
    auto upper = std::upper_bound(frames.begin(), frames.end(), t,
      [](double time, const VelocityFrame& frame) { return time < frame.Time; });
    if (upper == frames.begin())
    {
      return this->Evaluate(frames.front(), x, f);
    }
    if (upper == frames.end())
    {
      return this->Evaluate(frames.back(), x, f);
    }
    const VelocityFrame& lower = *(upper - 1);
    if (std::abs(t - lower.Time) <= tol)
    {
      return this->Evaluate(lower, x, f);
    }
    double a[3], b[3];
    if (!this->Evaluate(lower, x, a) || !this->Evaluate(*upper, x, b))
    {
      return 0;
    }
    const double alpha = (t - lower.Time) / (upper->Time - lower.Time);
    for (int c = 0; c < 3; ++c)
    {
      f[c] = (1.0 - alpha) * a[c] + alpha * b[c];
    }
    return 1;
  }

protected:
  TemporalVelocity()
  {
    this->NumFuncs     = 3;
    this->NumIndepVars = 4;
  }

private:
  bool Evaluate(const VelocityFrame& frame, double* x, double* f)
  {
    return frame.Field->FunctionValues(x, f) && std::isfinite(f[0]) && std::isfinite(f[1]) &&
      std::isfinite(f[2]);
  }
};
vtkStandardNewMacro(TemporalVelocity);
} // namespace

class vtkFTLEFilter::Internals
{
public:
  std::vector<double>        RequestedTimes;
  std::vector<VelocityFrame> Frames;
  bool                       Collecting         = false;
  bool                       UpdateExtentFailed = false;
  bool                       HadUpdateTime      = false;
  double                     SavedUpdateTime    = 0.0;
};

vtkStandardNewMacro(vtkFTLEFilter);

vtkFTLEFilter::vtkFTLEFilter()
  : Internal(new Internals)
{
  this->SetNumberOfInputPorts(1);
  this->SetNumberOfOutputPorts(1);
}

vtkFTLEFilter::~vtkFTLEFilter()
{
  this->SetVelocityArrayName(nullptr);
  delete this->Internal;
}

int vtkFTLEFilter::FillInputPortInformation(int port, vtkInformation* info)
{
  if (port != 0)
  {
    return 0;
  }
  info->Set(vtkAlgorithm::INPUT_REQUIRED_DATA_TYPE(), "vtkDataSet");
  return 1;
}

void vtkFTLEFilter::PrintSelf(ostream& os, vtkIndent indent)
{
  this->Superclass::PrintSelf(os, indent);
  os << indent << "Integration Time: " << this->IntegrationTime << "\n";
  os << indent << "Step Size: " << this->StepSize << "\n";
  os << indent << "Start Time: " << this->StartTime << "\n";
  os << indent << "Integrator Type: " << (this->IntegratorType == INTEGRATOR_RK4 ? "RK4" : "RK2")
     << "\n";
  os << indent
     << "Advection Mode: " << (this->AdvectionMode == MODE_PATHLINE ? "Pathline" : "Streamline")
     << "\n";
  os << indent
     << "Velocity Array Name: " << (this->VelocityArrayName ? this->VelocityArrayName : "(auto)")
     << "\n";
}

bool vtkFTLEFilter::ValidateParameters()
{
  if (!std::isfinite(this->IntegrationTime) || this->IntegrationTime == 0.0 ||
    !std::isfinite(this->StepSize) || this->StepSize <= 0.0)
  {
    vtkErrorMacro(
      "IntegrationTime must be finite and nonzero; StepSize must be finite and positive.");
    return false;
  }
  if (this->AdvectionMode == MODE_PATHLINE &&
    (!std::isfinite(this->StartTime) || !std::isfinite(this->StartTime + this->IntegrationTime) ||
      this->StartTime + this->IntegrationTime == this->StartTime))
  {
    vtkErrorMacro("Pathline StartTime and end time must be finite and distinct.");
    return false;
  }
  const double steps = std::abs(this->IntegrationTime) / this->StepSize;
  if (!std::isfinite(steps) || steps > 1.0 / (4.0 * std::numeric_limits<double>::epsilon()))
  {
    vtkErrorMacro("StepSize is too small to accumulate IntegrationTime in double precision.");
    return false;
  }
  return true;
}

void vtkFTLEFilter::ResetTemporalRequest(vtkInformation* inputInfo)
{
  if (this->Internal->Collecting && inputInfo)
  {
    if (this->Internal->HadUpdateTime)
    {
      inputInfo->Set(
        vtkStreamingDemandDrivenPipeline::UPDATE_TIME_STEP(), this->Internal->SavedUpdateTime);
    }
    else
    {
      inputInfo->Remove(vtkStreamingDemandDrivenPipeline::UPDATE_TIME_STEP());
    }
  }
  this->Internal->Collecting = false;
  this->Internal->RequestedTimes.clear();
  this->Internal->Frames.clear();
}

int vtkFTLEFilter::RequestInformation(
  vtkInformation*, vtkInformationVector** inputVector, vtkInformationVector* outputVector)
{
  vtkInformation* inputInfo  = inputVector[0]->GetInformationObject(0);
  vtkInformation* outputInfo = outputVector->GetInformationObject(0);
  this->ResetTemporalRequest(inputInfo);
  if (this->AdvectionMode == MODE_PATHLINE)
  {
    // A pathline result belongs to the configured StartTime, not the scene's
    // current time. Its internal time requests must not become output time steps.
    outputInfo->Remove(vtkStreamingDemandDrivenPipeline::TIME_STEPS());
    outputInfo->Remove(vtkStreamingDemandDrivenPipeline::TIME_RANGE());
  }
  else
  {
    outputInfo->CopyEntry(inputInfo, vtkStreamingDemandDrivenPipeline::TIME_STEPS());
    outputInfo->CopyEntry(inputInfo, vtkStreamingDemandDrivenPipeline::TIME_RANGE());
  }
  return 1;
}

int vtkFTLEFilter::RequestUpdateExtent(
  vtkInformation*, vtkInformationVector** inputVector, vtkInformationVector*)
{
  vtkInformation* inputInfo          = inputVector[0]->GetInformationObject(0);
  this->Internal->UpdateExtentFailed = false;
  auto fail                          = [&]()
  {
    this->Internal->UpdateExtentFailed = true;
    this->ResetTemporalRequest(inputInfo);
    // vtkStreamingDemandDrivenPipeline can continue to RequestData after an
    // update-extent failure. Defer the hard failure to RequestData as well.
    return 1;
  };
  if (!this->ValidateParameters())
  {
    return fail();
  }
  if (this->AdvectionMode != MODE_PATHLINE)
  {
    return 1;
  }
  if (!this->Internal->Collecting)
  {
    std::vector<double> times;
    const int           count = inputInfo->Length(vtkStreamingDemandDrivenPipeline::TIME_STEPS());
    if (count > 0)
    {
      const double* values = inputInfo->Get(vtkStreamingDemandDrivenPipeline::TIME_STEPS());
      times.assign(values, values + count);
      if (std::any_of(times.begin(), times.end(), [](double t) { return !std::isfinite(t); }))
      {
        vtkErrorMacro("Input TIME_STEPS must be finite.");
        return fail();
      }
      std::sort(times.begin(), times.end());
      times.erase(std::unique(times.begin(), times.end()), times.end());
    }
    if (times.size() <= 1)
    {
      if (times.empty() && inputInfo->Has(vtkStreamingDemandDrivenPipeline::TIME_RANGE()))
      {
        const double* range = inputInfo->Get(vtkStreamingDemandDrivenPipeline::TIME_RANGE());
        if (range[0] != range[1])
        {
          vtkErrorMacro("Pathline requires discrete TIME_STEPS for a time-varying input.");
          return fail();
        }
      }
      // Inputs with no temporal steps (or a single frame) are stationary.
      return 1;
    }
    const double end  = this->StartTime + this->IntegrationTime;
    const double low  = std::min(this->StartTime, end);
    const double high = std::max(this->StartTime, end);
    const double tol  = TimeTolerance(times.front(), times.back());
    if (low < times.front() - tol || high > times.back() + tol)
    {
      vtkErrorMacro("Pathline interval is outside the available input time range ["
        << times.front() << ", " << times.back() << "].");
      return fail();
    }
    auto first = std::upper_bound(times.begin(), times.end(), low);
    if (first != times.begin())
    {
      --first;
    }
    auto last = std::lower_bound(times.begin(), times.end(), high);
    if (last == times.end())
    {
      --last;
    }
    this->Internal->RequestedTimes.assign(first, last + 1);
    this->Internal->Frames.clear();
    this->Internal->HadUpdateTime =
      inputInfo->Has(vtkStreamingDemandDrivenPipeline::UPDATE_TIME_STEP());
    if (this->Internal->HadUpdateTime)
    {
      this->Internal->SavedUpdateTime =
        inputInfo->Get(vtkStreamingDemandDrivenPipeline::UPDATE_TIME_STEP());
    }
    this->Internal->Collecting = true;
  }
  inputInfo->Set(vtkStreamingDemandDrivenPipeline::UPDATE_TIME_STEP(),
    this->Internal->RequestedTimes[this->Internal->Frames.size()]);
  return 1;
}

int vtkFTLEFilter::RequestData(
  vtkInformation* request, vtkInformationVector** inputVector, vtkInformationVector* outputVector)
{
  vtkInformation* inputInfo = inputVector[0]->GetInformationObject(0);
  vtkDataSet*     input     = vtkDataSet::GetData(inputVector[0], 0);
  vtkDataSet*     output    = vtkDataSet::GetData(outputVector, 0);
  auto            finish    = [&](int success)
  {
    request->Remove(vtkStreamingDemandDrivenPipeline::CONTINUE_EXECUTING());
    this->ResetTemporalRequest(inputInfo);
    if (!success && output)
    {
      output->Initialize();
    }
    return success;
  };
  if (this->Internal->UpdateExtentFailed || !this->ValidateParameters())
  {
    return finish(0);
  }
  if (!input || !output || input->GetNumberOfPoints() == 0 || input->GetNumberOfCells() == 0)
  {
    vtkErrorMacro("A nonempty dataset with cells is required.");
    return finish(0);
  }
  if (this->CheckAbort())
  {
    return finish(0);
  }
  VelocityFrame frame;
  if (this->Internal->Collecting)
  {
    frame.Time            = this->Internal->RequestedTimes[this->Internal->Frames.size()];
    const double dataTime = input->GetInformation()->Has(vtkDataObject::DATA_TIME_STEP())
      ? input->GetInformation()->Get(vtkDataObject::DATA_TIME_STEP())
      : frame.Time;
    if (!std::isfinite(dataTime) ||
      std::abs(dataTime - frame.Time) > TimeTolerance(frame.Time, frame.Time))
    {
      vtkErrorMacro("Upstream data time does not match the requested temporal snapshot.");
      return finish(0);
    }
    frame.Data.TakeReference(input->NewInstance());
    frame.Data->DeepCopy(input);
    if (!this->Internal->Frames.empty() &&
      !SameMesh(this->Internal->Frames.front().Data, frame.Data))
    {
      vtkErrorMacro("Pathline requires fixed input geometry and topology across time steps.");
      return finish(0);
    }
    this->Internal->Frames.push_back(frame);
    if (this->Internal->Frames.size() < this->Internal->RequestedTimes.size())
    {
      request->Set(vtkStreamingDemandDrivenPipeline::CONTINUE_EXECUTING(), 1);
      return 1;
    }
  }
  else
  {
    frame.Time             = this->AdvectionMode == MODE_PATHLINE ? this->StartTime : 0.0;
    frame.Data             = input;
    this->Internal->Frames = { frame };
  }
  auto reference = this->Internal->Frames.begin();
  if (this->AdvectionMode == MODE_PATHLINE)
  {
    auto afterStart = std::upper_bound(this->Internal->Frames.begin(), this->Internal->Frames.end(),
      this->StartTime, [](double time, const VelocityFrame& f) { return time < f.Time; });
    if (afterStart != this->Internal->Frames.begin())
    {
      reference = afterStart - 1;
    }
  }
  vtkSmartPointer<vtkDataSet> seedData = reference->Data;
  if (reference + 1 != this->Internal->Frames.end() && this->StartTime > reference->Time &&
    this->AdvectionMode == MODE_PATHLINE)
  {
    const VelocityFrame& upper = *(reference + 1);
    const double alpha = (this->StartTime - reference->Time) / (upper.Time - reference->Time);
    seedData.TakeReference(reference->Data->NewInstance());
    seedData->ShallowCopy(reference->Data);
    InterpolateAttributes(
      reference->Data->GetPointData(), upper.Data->GetPointData(), seedData->GetPointData(), alpha);
    InterpolateAttributes(
      reference->Data->GetCellData(), upper.Data->GetCellData(), seedData->GetCellData(), alpha);
  }
  const int success = this->ComputeFTLE(seedData, output);
  if (success && this->AdvectionMode == MODE_PATHLINE)
  {
    output->GetInformation()->Set(vtkDataObject::DATA_TIME_STEP(), this->StartTime);
  }
  return finish(success);
}

int vtkFTLEFilter::ComputeFTLE(vtkDataSet* reference, vtkDataSet* output)
{
  std::string name;
  std::string error;
  int         association = -1;
  for (auto& frame : this->Internal->Frames)
  {
    if (!InitializeFrame(frame, this->VelocityArrayName, name, association, error))
    {
      vtkErrorMacro(<< error);
      return 0;
    }
  }
  vtkNew<TemporalVelocity> velocity;
  velocity->Frames = &this->Internal->Frames;
  vtkSmartPointer<vtkInitialValueProblemSolver> integrator;
  if (this->IntegratorType == INTEGRATOR_RK2)
  {
    integrator = vtkSmartPointer<vtkRungeKutta2>::New();
  }
  else
  {
    integrator = vtkSmartPointer<vtkRungeKutta4>::New();
  }
  integrator->SetFunctionSet(velocity);
  const vtkIdType        count     = reference->GetNumberOfPoints();
  const double           nan       = std::numeric_limits<double>::quiet_NaN();
  const double           duration  = std::abs(this->IntegrationTime);
  const double           direction = this->IntegrationTime > 0.0 ? 1.0 : -1.0;
  const double           start     = this->AdvectionMode == MODE_PATHLINE ? this->StartTime : 0.0;
  vtkNew<vtkDoubleArray> flowMap;
  flowMap->SetName("FlowMapVectors");
  flowMap->SetNumberOfComponents(3);
  flowMap->SetNumberOfTuples(count);
  std::vector<unsigned char> completed(static_cast<size_t>(count), 0);
  for (vtkIdType i = 0; i < count; ++i)
  {
    if (this->CheckAbort())
    {
      return 0;
    }
    double x[3];
    reference->GetPoint(i, x);
    double elapsed = 0.0;
    bool   valid   = true;
    while (elapsed < duration)
    {
      if (this->CheckAbort())
      {
        return 0;
      }
      const double t = start + direction * elapsed;
      double       h = std::min(this->StepSize, duration - elapsed);
      // Do not integrate across a temporal interpolation kink in a single RK step.
      for (const auto& frame : this->Internal->Frames)
      {
        const double distance = direction * (frame.Time - t);
        if (distance > TimeTolerance(t, frame.Time))
        {
          h = std::min(h, distance);
        }
      }
      double dt = direction * h;
      if (elapsed + h == elapsed || t + dt == t)
      {
        valid = false;
        break;
      }
      double    next[3]   = { x[0], x[1], x[2] };
      double    stepError = 0.0;
      const int result    = integrator->ComputeNextStep(x, next, t, dt, 1e-6, stepError);
      // VTK's IVP solvers return zero for success; OUT_OF_DOMAIN is nonzero.
      double endPoint[4] = { next[0], next[1], next[2], t + dt };
      double endVelocity[3];
      if (result != 0 || !std::isfinite(next[0]) || !std::isfinite(next[1]) ||
        !std::isfinite(next[2]) || !velocity->FunctionValues(endPoint, endVelocity))
      {
        valid = false;
        break;
      }
      std::copy(next, next + 3, x);
      elapsed = h == duration - elapsed ? duration : elapsed + h;
    }
    completed[static_cast<size_t>(i)] = valid ? 1 : 0;
    if (!valid)
    {
      x[0] = x[1] = x[2] = nan;
    }
    flowMap->SetTuple(i, x);
    this->UpdateProgress(0.8 * static_cast<double>(i + 1) / static_cast<double>(count));
  }
  vtkSmartPointer<vtkDataSet> temporary;
  temporary.TakeReference(reference->NewInstance());
  temporary->CopyStructure(reference);
  temporary->GetPointData()->AddArray(flowMap);
  vtkNew<vtkGradientFilter> gradient;
  gradient->SetInputData(temporary);
  gradient->SetInputScalars(vtkDataObject::FIELD_ASSOCIATION_POINTS, "FlowMapVectors");
  gradient->SetResultArrayName("Jacobian");
  gradient->SetContainerAlgorithm(this);
  gradient->Update();
  vtkDataArray* jacobian = gradient->GetOutput()->GetPointData()->GetArray("Jacobian");
  if (!jacobian || jacobian->GetNumberOfComponents() != 9 || jacobian->GetNumberOfTuples() != count)
  {
    vtkErrorMacro("Could not compute the flow-map gradient.");
    return 0;
  }
  vtkNew<vtkDoubleArray> ftle;
  ftle->SetName("FTLE");
  ftle->SetNumberOfTuples(count);
  ftle->FillValue(nan);
  vtkNew<vtkUnsignedCharArray> validity;
  validity->SetName("FTLEValid");
  validity->SetNumberOfTuples(count);
  validity->FillValue(0);
  for (vtkIdType i = 0; i < count; ++i)
  {
    if (!completed[static_cast<size_t>(i)])
    {
      continue;
    }
    double F[9];
    jacobian->GetTuple(i, F);
    double scale  = 0.0;
    bool   finite = true;
    for (double value : F)
    {
      finite = finite && std::isfinite(value);
      scale  = std::max(scale, std::abs(value));
    }
    if (!finite || scale == 0.0)
    {
      continue;
    }
    // Normalize before F^T F to avoid overflow when the flow stretches strongly.
    double C[3][3] = {};
    for (int r = 0; r < 3; ++r)
      for (int c = 0; c < 3; ++c)
        for (int k = 0; k < 3; ++k)
          C[r][c] += (F[k * 3 + r] / scale) * (F[k * 3 + c] / scale);
    double  eigenvalues[3];
    double* rows[3] = { C[0], C[1], C[2] };
    double  eigenvectors[3][3];
    double* eigenRows[3] = { eigenvectors[0], eigenvectors[1], eigenvectors[2] };
    if (!vtkMath::Jacobi(rows, eigenvalues, eigenRows))
    {
      continue;
    }
    const double largest = std::max({ eigenvalues[0], eigenvalues[1], eigenvalues[2] });
    if (largest <= 0.0)
    {
      continue;
    }
    const double value = (std::log(scale) + 0.5 * std::log(largest)) / duration;
    if (std::isfinite(value))
    {
      ftle->SetValue(i, value);
      validity->SetValue(i, 1);
    }
  }
  output->ShallowCopy(reference);
  output->GetPointData()->AddArray(ftle);
  output->GetPointData()->AddArray(validity);
  output->GetPointData()->SetActiveScalars("FTLE");
  this->UpdateProgress(1.0);
  return 1;
}

VTK_ABI_NAMESPACE_END
