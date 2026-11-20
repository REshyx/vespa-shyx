#include "vtkFTLEFilter.h"

#include "vtkCallbackCommand.h"
#include "vtkCellData.h"
#include "vtkCommand.h"
#include "vtkDataArray.h"
#include "vtkDoubleArray.h"
#include "vtkFieldData.h"
#include "vtkImageAlgorithm.h"
#include "vtkImageData.h"
#include "vtkInformation.h"
#include "vtkInformationVector.h"
#include "vtkNew.h"
#include "vtkObjectFactory.h"
#include "vtkPointData.h"
#include "vtkStreamingDemandDrivenPipeline.h"
#include "vtkStringArray.h"

#include <algorithm>
#include <cmath>
#include <iostream>
#include <limits>
#include <string>
#include <vector>

namespace
{
int                 Failures = 0;
int                 Checks   = 0;
constexpr vtkIdType Center   = 4 * 81 + 4 * 9 + 4;

void Expect(bool ok, const std::string& what)
{
  ++Checks;
  if (!ok)
  {
    std::cerr << "FAIL: " << what << '\n';
    ++Failures;
  }
}

void Near(double actual, double expected, double tolerance, const std::string& what)
{
  std::cout << what << ": actual=" << actual << " expected=" << expected << '\n';
  Expect(std::isfinite(actual) && std::abs(actual - expected) <= tolerance, what);
}

vtkSmartPointer<vtkImageData> MakeImage(
  double lambda, bool translation = false, bool cellVectors = false)
{
  vtkNew<vtkImageData> image;
  image->SetDimensions(9, 9, 9);
  image->SetOrigin(-2.0, -2.0, -2.0);
  image->SetSpacing(0.5, 0.5, 0.5);
  vtkNew<vtkDoubleArray> vectors;
  vectors->SetName("Velocity");
  vectors->SetNumberOfComponents(3);
  const vtkIdType count = cellVectors ? image->GetNumberOfCells() : image->GetNumberOfPoints();
  for (vtkIdType i = 0; i < count; ++i)
  {
    double x[3];
    image->GetPoint(i, x);
    vectors->InsertNextTuple3(translation ? lambda : lambda * x[0],
      translation ? -0.1 : -lambda * x[1], translation ? 0.05 : 0.0);
  }
  if (cellVectors)
  {
    image->GetCellData()->SetVectors(vectors);
  }
  else
  {
    image->GetPointData()->SetVectors(vectors);
  }
  vtkNew<vtkDoubleArray> marker;
  marker->SetName("PointMarker");
  marker->SetNumberOfTuples(image->GetNumberOfPoints());
  marker->FillValue(42.0);
  image->GetPointData()->SetScalars(marker);
  vtkNew<vtkDoubleArray> cells;
  cells->SetName("CellMarker");
  cells->SetNumberOfTuples(image->GetNumberOfCells());
  cells->FillValue(17.0);
  image->GetCellData()->AddArray(cells);
  vtkNew<vtkStringArray> field;
  field->SetName("FieldMarker");
  field->InsertNextValue("preserved");
  image->GetFieldData()->AddArray(field);
  return image;
}

class TemporalSource : public vtkImageAlgorithm
{
public:
  static TemporalSource* New();
  vtkTypeMacro(TemporalSource, vtkImageAlgorithm);
  std::vector<double> Requested;
  bool                MovingMesh = false;
  bool                WrongTime  = false;
  bool                RangeOnly  = false;
  bool                Piecewise  = false;

protected:
  TemporalSource() { this->SetNumberOfInputPorts(0); }
  int RequestInformation(
    vtkInformation*, vtkInformationVector**, vtkInformationVector* out) override
  {
    auto*     info     = out->GetInformationObject(0);
    const int extent[] = { 0, 8, 0, 8, 0, 8 };
    info->Set(vtkStreamingDemandDrivenPipeline::WHOLE_EXTENT(), extent, 6);
    const double steps[] = { 0.0, 0.5, 1.0, 1.5, 2.0 };
    const double range[] = { 0.0, 2.0 };
    if (!this->RangeOnly)
    {
      info->Set(vtkStreamingDemandDrivenPipeline::TIME_STEPS(), steps, 5);
    }
    info->Set(vtkStreamingDemandDrivenPipeline::TIME_RANGE(), range, 2);
    return 1;
  }
  int RequestData(vtkInformation*, vtkInformationVector**, vtkInformationVector* out) override
  {
    auto*        info = out->GetInformationObject(0);
    const double t    = info->Has(vtkStreamingDemandDrivenPipeline::UPDATE_TIME_STEP())
         ? info->Get(vtkStreamingDemandDrivenPipeline::UPDATE_TIME_STEP())
         : 0.0;
    this->Requested.push_back(t);
    double lambda = 1.0 + t;
    if (this->Piecewise)
    {
      const double values[] = { 1.0, 2.0, 1.0, 3.0, 2.0 };
      const double q        = std::max(0.0, std::min(4.0, t * 2.0));
      const int    lower    = std::min(3, static_cast<int>(q));
      lambda                = values[lower] + (q - lower) * (values[lower + 1] - values[lower]);
    }
    auto image = MakeImage(lambda);
    image->GetPointData()->GetArray("PointMarker")->FillComponent(0, t);
    if (this->MovingMesh)
    {
      image->SetOrigin(-2.0 + t, -2.0, -2.0);
    }
    auto* output = vtkImageData::GetData(out, 0);
    output->ShallowCopy(image);
    output->GetInformation()->Set(vtkDataObject::DATA_TIME_STEP(), this->WrongTime ? t + 0.1 : t);
    return 1;
  }
};
vtkStandardNewMacro(TemporalSource);

void Configure(vtkFTLEFilter* filter, int rk, double duration = 0.2, double step = 0.01)
{
  filter->SetIntegratorType(rk);
  filter->SetIntegrationTime(duration);
  filter->SetStepSize(step);
}

double CenterValue(vtkFTLEFilter* filter)
{
  auto* values = filter->GetOutput()->GetPointData()->GetArray("FTLE");
  auto* valid  = filter->GetOutput()->GetPointData()->GetArray("FTLEValid");
  Expect(values && valid, "FTLE and FTLEValid exist");
  if (!values || !valid || values->GetNumberOfTuples() <= Center)
  {
    return std::numeric_limits<double>::quiet_NaN();
  }
  Expect(valid->GetTuple1(Center) == 1.0, "center valid");
  return values->GetTuple1(Center);
}

void TestSteady()
{
  for (int rk : { vtkFTLEFilter::INTEGRATOR_RK2, vtkFTLEFilter::INTEGRATOR_RK4 })
  {
    for (double t : { 0.2, -0.2 })
    {
      auto                  input = MakeImage(1.0);
      vtkNew<vtkFTLEFilter> filter;
      filter->SetInputData(input);
      Configure(filter, rk, t);
      filter->Update();
      Near(CenterValue(filter), 1.0, 1e-4,
        "steady linear RK" + std::to_string(rk) + " T=" + std::to_string(t));
      auto* output = filter->GetOutput();
      Expect(output->GetPointData()->GetArray("PointMarker") != nullptr, "point data preserved");
      Expect(output->GetCellData()->GetArray("CellMarker") != nullptr, "cell data preserved");
      Expect(
        output->GetFieldData()->GetAbstractArray("FieldMarker") != nullptr, "field data preserved");
      Expect(input->GetPointData()->GetArray("FTLE") == nullptr, "input arrays not mutated");
      Expect(std::string(input->GetPointData()->GetScalars()->GetName()) == "PointMarker",
        "input active scalar preserved");
      auto* mask = output->GetPointData()->GetArray("FTLEValid");
      Expect(mask->GetTuple1(0) == 0.0, "out-of-domain corner invalid");
      Expect(
        std::isnan(output->GetPointData()->GetArray("FTLE")->GetTuple1(0)), "invalid FTLE is NaN");
    }
    for (bool cell : { false, true })
    {
      auto                  input = MakeImage(0.2, true, cell);
      vtkNew<vtkFTLEFilter> filter;
      filter->SetInputData(input);
      Configure(filter, rk);
      filter->Update();
      Near(CenterValue(filter), 0.0, 1e-10,
        "constant translation / cell vectors=" + std::to_string(cell));
    }
  }
  auto                  input = MakeImage(1.0);
  vtkNew<vtkFTLEFilter> filter;
  filter->SetInputData(input);
  Configure(filter, vtkFTLEFilter::INTEGRATOR_RK4, 0.2, 0.03);
  filter->Update();
  Near(CenterValue(filter), 1.0, 1e-6, "fractional final step");
  input = MakeImage(5.0, true);
  filter->SetInputData(input);
  filter->SetIntegrationTime(1.0);
  filter->Update();
  auto* mask = filter->GetOutput()->GetPointData()->GetArray("FTLEValid");
  Expect(mask && mask->GetRange()[1] == 0.0, "all escaping trajectories are invalid");
}

void TestTemporal()
{
  for (int rk : { vtkFTLEFilter::INTEGRATOR_RK2, vtkFTLEFilter::INTEGRATOR_RK4 })
  {
    for (auto interval : { std::pair<double, double>{ 0.25, 0.5 }, { 1.0, 0.5 }, { 1.25, -0.5 } })
    {
      vtkNew<TemporalSource> source;
      vtkNew<vtkFTLEFilter>  filter;
      filter->SetInputConnection(source->GetOutputPort());
      Configure(filter, rk, interval.second);
      filter->SetAdvectionModeToPathline();
      filter->SetStartTime(interval.first);
      filter->Update();
      const double expected = 1.0 + interval.first + interval.second / 2.0;
      Near(CenterValue(filter), expected, 3e-4,
        "pathline RK" + std::to_string(rk) + " start=" + std::to_string(interval.first));
      Expect(source->Requested.size() >= 2 && source->Requested.size() <= 3,
        "only required temporal snapshots fetched (exact endpoints need two)");
      Expect(filter->GetOutput()->GetInformation()->Get(vtkDataObject::DATA_TIME_STEP()) ==
          interval.first,
        "pathline output time is StartTime");
      Near(filter->GetOutput()->GetPointData()->GetArray("PointMarker")->GetTuple1(Center),
        interval.first, 1e-12, "floating point attributes interpolated at StartTime");
      Near(filter->GetOutput()->GetPointData()->GetVectors()->GetComponent(Center + 1, 0),
        0.5 * (1.0 + interval.first), 1e-12, "output velocity belongs to StartTime");
      source->Requested.clear();
      filter->SetStartTime(0.1);
      filter->SetIntegrationTime(0.2);
      filter->Update();
      Near(CenterValue(filter), 1.2, 3e-4, "changed StartTime re-requests snapshots");
      Expect(!source->Requested.empty() && source->Requested.size() <= 2,
        "short interval fetches at most two snapshots");
    }
  }
  vtkNew<TemporalSource> source;
  vtkNew<vtkFTLEFilter>  steady;
  steady->SetInputConnection(source->GetOutputPort());
  Configure(steady, vtkFTLEFilter::INTEGRATOR_RK4);
  steady->UpdateTimeStep(1.5);
  Near(CenterValue(steady), 2.5, 1e-5, "Streamline freezes the requested scene time");
  Expect(
    source->Requested.size() == 1 && source->Requested[0] == 1.5, "Streamline fetches one frame");
  vtkNew<TemporalSource> piecewise;
  piecewise->Piecewise = true;
  vtkNew<vtkFTLEFilter> path;
  path->SetInputConnection(piecewise->GetOutputPort());
  path->SetAdvectionModeToPathline();
  path->SetStartTime(0.25);
  Configure(path, vtkFTLEFilter::INTEGRATOR_RK4, 0.5, 0.3);
  path->Update();
  Near(CenterValue(path), 1.75, 0.003, "RK steps split at piecewise temporal knots");
  auto staticInput = MakeImage(1.0);
  path->SetInputData(staticInput);
  path->SetStartTime(12.0);
  path->SetIntegrationTime(-0.2);
  path->SetStepSize(0.01);
  path->Update();
  Near(CenterValue(path), 1.0, 1e-6, "Pathline accepts stationary input without time steps");
}

void CountError(vtkObject*, unsigned long, void* clientData, void*)
{
  ++*static_cast<int*>(clientData);
}

void ExpectError(vtkFTLEFilter* filter, const std::string& label)
{
  std::cout << "Checking rejection: " << label << std::endl;
  int                        errors = 0;
  vtkNew<vtkCallbackCommand> observer;
  observer->SetClientData(&errors);
  observer->SetCallback(CountError);
  const auto tag = filter->AddObserver(vtkCommand::ErrorEvent, observer);
  filter->Update();
  filter->RemoveObserver(tag);
  Expect(errors > 0, label);
  Expect(filter->GetOutput()->GetNumberOfPoints() == 0, label + ": stale output cleared");
}

void TestFailures()
{
  auto input = MakeImage(1.0);
  for (double bad : { 0.0, -0.1, std::numeric_limits<double>::quiet_NaN(),
         std::numeric_limits<double>::infinity() })
  {
    vtkNew<vtkFTLEFilter> f;
    f->SetInputData(input);
    f->SetStepSize(bad);
    ExpectError(f, "invalid StepSize rejected");
  }
  for (double bad :
    { 0.0, std::numeric_limits<double>::quiet_NaN(), std::numeric_limits<double>::infinity() })
  {
    vtkNew<vtkFTLEFilter> f;
    f->SetInputData(input);
    f->SetIntegrationTime(bad);
    ExpectError(f, "invalid IntegrationTime rejected");
  }
  vtkNew<vtkFTLEFilter> missing;
  missing->SetInputData(input);
  missing->SetVelocityArrayName("missing");
  ExpectError(missing, "missing velocity rejected");
  for (int badArray = 0; badArray < 2; ++badArray)
  {
    auto  malformed = MakeImage(1.0);
    auto* velocity  = malformed->GetPointData()->GetVectors();
    if (badArray == 0)
    {
      velocity->SetNumberOfComponents(2);
    }
    else
    {
      velocity->SetNumberOfTuples(1);
    }
    vtkNew<vtkFTLEFilter> f;
    f->SetInputData(malformed);
    ExpectError(f, "malformed velocity rejected");
  }
  for (double bad : { -0.1, 2.1, std::numeric_limits<double>::quiet_NaN(),
         std::numeric_limits<double>::infinity() })
  {
    vtkNew<TemporalSource> source;
    vtkNew<vtkFTLEFilter>  f;
    f->SetInputConnection(source->GetOutputPort());
    f->SetAdvectionModeToPathline();
    f->SetStartTime(bad);
    f->SetIntegrationTime(-0.2);
    ExpectError(f, "invalid or out-of-range StartTime rejected");
  }
  vtkNew<vtkFTLEFilter> tinyStep;
  tinyStep->SetInputData(input);
  tinyStep->SetStepSize(std::numeric_limits<double>::min());
  ExpectError(tinyStep, "unrepresentable step accumulation rejected");
  for (int mode = 0; mode < 4; ++mode)
  {
    vtkNew<TemporalSource> source;
    source->MovingMesh = mode == 1;
    source->WrongTime  = mode == 2;
    source->RangeOnly  = mode == 3;
    vtkNew<vtkFTLEFilter> f;
    f->SetInputConnection(source->GetOutputPort());
    f->SetAdvectionModeToPathline();
    f->SetStartTime(mode == 0 ? 1.8 : 0.25);
    f->SetIntegrationTime(0.5);
    ExpectError(f, "invalid temporal input rejected mode=" + std::to_string(mode));
    // A failed temporal collection must not leave CONTINUE_EXECUTING/cache state stuck.
    f->SetInputData(input);
    f->SetStartTime(0.0);
    f->SetIntegrationTime(0.2);
    f->SetStepSize(0.01);
    f->Update();
    Near(CenterValue(f), 1.0, 1e-6, "recovery after temporal error");
  }
}
} // namespace

int TestFTLEFilter(int, char*[])
{
  std::cout.precision(15);
  TestSteady();
  TestTemporal();
  TestFailures();
  std::cout << "FTLE checks: " << Checks << ", failures: " << Failures << std::endl;
  return Failures ? 1 : 0;
}

#ifdef FTLE_STANDALONE_TEST
int main(int argc, char* argv[])
{
  return TestFTLEFilter(argc, argv);
}
#endif
