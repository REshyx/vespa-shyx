#include "vespaLog.h"
#include "vtkSHYXDyeTransport.h"

#include "vtkCellData.h"
#include "vtkDoubleArray.h"
#include "vtkInformation.h"
#include "vtkInformationVector.h"
#include "vtkNew.h"
#include "vtkPointData.h"
#include "vtkPoints.h"
#include "vtkSMPTools.h"
#include "vtkStreamingDemandDrivenPipeline.h"
#include "vtkUnstructuredGrid.h"

#include <chrono>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <string>

namespace
{
int Failures = 0;

void Check(bool condition, const char* message)
{
  if (!condition)
  {
    std::cerr << "FAIL: " << message << "\n";
    ++Failures;
  }
}

/// `across` x `across` cells of cross section and `length` cells long, every cell
/// moving at 1 m/s in +z. All side faces are perpendicular to the flow, so they
/// are true no-flux walls; only the first and last z faces are open.
vtkSmartPointer<vtkUnstructuredGrid> MakeTube(int length, int across, double step)
{
  const int         stride = across + 1;
  const vtkIdType   slice  = static_cast<vtkIdType>(stride) * stride;
  vtkNew<vtkPoints> points;
  points->SetDataTypeToDouble();
  for (int k = 0; k <= length; ++k)
  {
    for (int j = 0; j <= across; ++j)
    {
      for (int i = 0; i <= across; ++i)
      {
        points->InsertNextPoint(i * step, j * step, k * step);
      }
    }
  }

  vtkNew<vtkUnstructuredGrid> grid;
  grid->SetPoints(points);

  for (int k = 0; k < length; ++k)
  {
    for (int j = 0; j < across; ++j)
    {
      for (int i = 0; i < across; ++i)
      {
        const vtkIdType base   = k * slice + j * stride + i;
        const vtkIdType ids[8] = { base, base + 1, base + stride + 1, base + stride, base + slice,
          base + slice + 1, base + slice + stride + 1, base + slice + stride };
        grid->InsertNextCell(VTK_HEXAHEDRON, 8, ids);
      }
    }
  }

  const vtkIdType        cellCount = grid->GetNumberOfCells();
  vtkNew<vtkDoubleArray> velocity;
  velocity->SetName("Velocity");
  velocity->SetNumberOfComponents(3);
  velocity->SetNumberOfTuples(cellCount);
  const double value[3] = { 0.0, 0.0, 1.0 };
  for (vtkIdType cell = 0; cell < cellCount; ++cell)
  {
    velocity->SetTuple(cell, value);
  }
  grid->GetCellData()->AddArray(velocity);
  grid->GetCellData()->SetVectors(velocity);
  return grid;
}

/// Minimal time-varying source: the same mesh at three advertised time steps, so
/// the filter's temporal pass-through and interpolation can be exercised.
class SweepSource : public vtkUnstructuredGridAlgorithm
{
public:
  static SweepSource* New() { return new SweepSource; }
  vtkTypeMacro(SweepSource, vtkUnstructuredGridAlgorithm);

  void SetMesh(vtkUnstructuredGrid* mesh) { this->Mesh = mesh; }

  int RequestInformation(
    vtkInformation*, vtkInformationVector**, vtkInformationVector* outputVector) override
  {
    vtkInformation* outInfo = outputVector->GetInformationObject(0);
    outInfo->Set(vtkStreamingDemandDrivenPipeline::TIME_STEPS(), this->Times, TimeCount);
    const double range[2] = { this->Times[0], this->Times[TimeCount - 1] };
    outInfo->Set(vtkStreamingDemandDrivenPipeline::TIME_RANGE(), range, 2);
    return 1;
  }

  int RequestData(
    vtkInformation*, vtkInformationVector**, vtkInformationVector* outputVector) override
  {
    vtkInformation*      outInfo = outputVector->GetInformationObject(0);
    const double         time   = outInfo->Has(vtkStreamingDemandDrivenPipeline::UPDATE_TIME_STEP())
                ? outInfo->Get(vtkStreamingDemandDrivenPipeline::UPDATE_TIME_STEP())
                : 0.0;
    vtkUnstructuredGrid* output = this->GetOutput();
    // CopyStructure copies geometry and topology only, so the arrays have to be
    // carried over explicitly.
    output->CopyStructure(this->Mesh);
    output->GetPointData()->ShallowCopy(this->Mesh->GetPointData());
    output->GetCellData()->ShallowCopy(this->Mesh->GetCellData());
    output->GetCellData()->SetVectors(output->GetCellData()->GetArray("Velocity"));
    output->GetInformation()->Set(vtkDataObject::DATA_TIME_STEP(), time);
    return 1;
  }

protected:
  SweepSource() { this->SetNumberOfInputPorts(0); }
  ~SweepSource() override = default;

private:
  static constexpr int TimeCount        = 3;
  double               Times[TimeCount] = { 0.0, 0.1, 0.2 };
  vtkUnstructuredGrid* Mesh             = nullptr;
};

struct Sample
{
  double Sum       = 0.0; // sum of the cell values; exact for congruent cells
  double Minimum   = 0.0;
  double Maximum   = 0.0;
  double CentroidZ = 0.0;
  double LastCell  = 0.0;
};

Sample Measure(vtkUnstructuredGrid* grid, const char* name, double step)
{
  Sample          sample;
  vtkDoubleArray* dye = vtkDoubleArray::SafeDownCast(grid->GetCellData()->GetArray(name));
  if (!dye)
  {
    std::cerr << "FAIL: output is missing the " << name << " cell array\n";
    ++Failures;
    return sample;
  }
  const vtkIdType cells = dye->GetNumberOfTuples();
  sample.Minimum        = dye->GetValue(0);
  sample.Maximum        = dye->GetValue(0);
  double weightedZ      = 0.0;
  for (vtkIdType cell = 0; cell < cells; ++cell)
  {
    const double value = dye->GetValue(cell);
    sample.Sum += value;
    sample.Minimum = std::min(sample.Minimum, value);
    sample.Maximum = std::max(sample.Maximum, value);
    weightedZ += value * (static_cast<double>(cell) + 0.5) * step;
  }
  sample.CentroidZ = sample.Sum > 0.0 ? weightedZ / sample.Sum : 0.0;
  sample.LastCell  = dye->GetValue(cells - 1);
  return sample;
}
}

/// Optional timing mode: `TestDyeTransportSource -bench`. Compares the serial and
/// the default (threaded) backends on a mesh large enough for the face loops to
/// dominate. Not part of the pass/fail suite.
int RunBenchmark()
{
  const int    length = 200;
  const int    across = 40;
  const double step   = 0.1;
  const int    frames = 20;

  auto grid = MakeTube(length, across, step);
  std::cout << "benchmark mesh: " << grid->GetNumberOfCells() << " cells, " << frames
            << " frames of 0.05 s\n";

  const std::string original = vtkSMPTools::GetBackend();
  for (const std::string& backend : { std::string("Sequential"), original })
  {
    vtkSMPTools::SetBackend(backend.c_str());

    vtkNew<vtkSHYXDyeTransport> filter;
    filter->SetInputData(grid);
    filter->SetTimeModeToStationary();
    filter->SetFrameCount(61);
    filter->SetTimeStep(0.05);
    filter->SetSourceModeToInitialBlob();
    filter->SetSourceCenter(0.05, 0.05, 0.1);
    filter->SetSourceRadius(0.11);
    filter->SetMeshLengthUnit(1.0);
    filter->SetMaxCourant(0.9);

    filter->UpdateTimeStep(0.0); // the one-off topology build is not timed

    const auto start = std::chrono::steady_clock::now();
    for (int frame = 1; frame <= frames; ++frame)
    {
      filter->UpdateTimeStep(0.05 * frame);
    }
    const auto   stop = std::chrono::steady_clock::now();
    const double ms   = std::chrono::duration<double, std::milli>(stop - start).count();
    std::cout << "  backend=" << vtkSMPTools::GetBackend()
              << " threads=" << vtkSMPTools::GetEstimatedNumberOfThreads() << "  " << ms
              << " ms total, " << ms / frames << " ms/frame\n";
  }
  vtkSMPTools::SetBackend(original.c_str());
  return EXIT_SUCCESS;
}

int main(int argc, char* argv[])
{
  if (argc > 1 && std::string(argv[1]) == "-bench")
  {
    return RunBenchmark();
  }

  const int    length   = 20;
  const double step     = 0.1;
  const double velocity = 1.0;

  // Point the diagnostic log at a scratch directory so the run can be inspected.
  const auto      logRoot = std::filesystem::temp_directory_path() / "vespa-dye-log-test";
  std::error_code ignored;
  std::filesystem::remove_all(logRoot, ignored);
  vespa::Log::Configure({ true, logRoot });

  auto grid = MakeTube(length, 1, step);

  vtkNew<vtkSHYXDyeTransport> filter;
  filter->SetInputData(grid);
  filter->SetTimeModeToStationary();
  filter->SetFrameCount(61);
  filter->SetTimeStep(0.01);
  filter->SetSourceModeToInitialBlob();
  filter->SetSourceCenter(0.05, 0.05, 0.1);
  filter->SetSourceRadius(0.11);
  filter->SetMeshLengthUnit(1.0);
  filter->SetMaxCourant(0.9);

  // A static input must make the filter a temporal source of FrameCount steps.
  filter->UpdateTimeStep(0.0);
  vtkInformation* outInfo    = filter->GetOutputInformation(0);
  const int       advertised = outInfo->Length(vtkStreamingDemandDrivenPipeline::TIME_STEPS());
  Check(advertised == 61, "a stationary input must advertise FrameCount time steps");

  auto* output = vtkUnstructuredGrid::SafeDownCast(filter->GetOutputDataObject(0));
  Check(output != nullptr, "the filter produced no output");
  if (!output)
  {
    return EXIT_FAILURE;
  }
  Check(output->GetNumberOfCells() == length, "the output must keep the input cells");
  Check(output->GetNumberOfPoints() == grid->GetNumberOfPoints(),
    "the output must keep the input points");

  const Sample start = Measure(output, "DyeConcentration", step);
  Check(std::abs(start.Maximum - 1.0) < 1e-12, "an initial blob fills the region with 1");
  Check(start.Minimum >= 0.0, "the dye must not be negative");
  Check(start.Sum > 0.0, "the initial blob must inject dye");

  double sumAtFrame30 = 0.0;
  for (int frame = 1; frame <= 60; ++frame)
  {
    const double time = 0.01 * frame;
    filter->UpdateTimeStep(time);
    output              = vtkUnstructuredGrid::SafeDownCast(filter->GetOutputDataObject(0));
    const Sample sample = Measure(output, "DyeConcentration", step);

    Check(sample.Minimum >= 0.0, "the upwind update must stay non-negative");
    Check(sample.Maximum <= start.Maximum + 1e-12, "the upwind update must not overshoot");

    // Conservation is checked while nothing has reached the open outlet yet: the
    // flux form conserves sum(c) exactly for congruent cells.
    if (frame <= 20)
    {
      Check(std::abs(sample.Sum - start.Sum) <= 1e-12 * start.Sum,
        "the dye must be conserved while nothing leaves the domain");
      Check(filter->GetMaxDivergenceError() < 1e-12,
        "a uniform velocity must be discretely divergence free on this mesh");
    }

    // The first-order upwind scheme smears the front symmetrically, so the
    // centroid still travels at the bulk velocity.
    const double expected = start.CentroidZ + velocity * time;
    Check(std::abs(sample.CentroidZ - expected) <= 0.02 * velocity * time + 1e-6,
      "the dye centroid must travel with the flow");

    if (frame == 30)
    {
      sumAtFrame30 = sample.Sum;
    }
    if (frame == 60)
    {
      // Upwind's numerical diffusion legitimately puts an exponential tail far
      // downstream; a leak would instead put bulk dye at the outlet.
      Check(sample.LastCell > 0.0, "numerical diffusion must carry a tail downstream");
      Check(sample.LastCell < 1e-3 * sample.Maximum, "no bulk dye may leak to the outlet");
    }
  }

  // Scrubbing backwards restarts from the first output time; the recomputation is
  // deterministic, so the state must match the forward sweep exactly.
  filter->UpdateTimeStep(0.3);
  output               = vtkUnstructuredGrid::SafeDownCast(filter->GetOutputDataObject(0));
  const Sample rewound = Measure(output, "DyeConcentration", step);
  Check(std::abs(rewound.Sum - sumAtFrame30) <= 1e-12 * sumAtFrame30,
    "a backward seek must reproduce the forward state");

  // A time-varying input keeps its own time steps -- widening them would corrupt
  // the ParaView time keeper -- while the dye still advances through the interval.
  {
    vtkNew<SweepSource> sweep;
    sweep->SetMesh(grid);

    vtkNew<vtkSHYXDyeTransport> varying;
    varying->SetInputConnection(sweep->GetOutputPort());
    varying->SetTimeModeToTimeVarying();
    varying->SetVelocityArrayName("Velocity");
    varying->SetSourceModeToInitialBlob();
    varying->SetSourceCenter(0.05, 0.05, 0.1);
    varying->SetSourceRadius(0.11);
    varying->SetMeshLengthUnit(1.0);
    varying->SetMaxCourant(0.9);

    varying->UpdateTimeStep(0.2);
    vtkInformation* varyingInfo = varying->GetOutputInformation(0);
    const int       count = varyingInfo->Length(vtkStreamingDemandDrivenPipeline::TIME_STEPS());
    Check(count == 3, "a time-varying input must pass its time steps through unchanged");
    if (count == 3)
    {
      const double* steps = varyingInfo->Get(vtkStreamingDemandDrivenPipeline::TIME_STEPS());
      Check(steps[0] == 0.0 && std::abs(steps[1] - 0.1) < 1e-15 && std::abs(steps[2] - 0.2) < 1e-15,
        "the passed-through time steps must keep their values");
    }

    output              = vtkUnstructuredGrid::SafeDownCast(varying->GetOutputDataObject(0));
    const Sample sample = Measure(output, "DyeConcentration", step);
    Check(sample.Minimum >= 0.0, "time-varying advection must stay non-negative");
    Check(sample.Sum > 0.0, "time-varying advection must move the injected dye");
    Check(std::abs(sample.CentroidZ - 0.3) <= 0.02 * 0.2 + 1e-6,
      "time-varying advection must advance the dye over the whole interval");
  }

  // A stalled update is diagnosed from this file alone, so check the phases a
  // support engineer would look for are actually recorded.
  {
    const auto        path = vespa::Log::FilePath(vespa::LogChannel::Dye);
    std::ifstream     stream(path);
    const std::string text(
      (std::istreambuf_iterator<char>(stream)), std::istreambuf_iterator<char>());
    Check(!text.empty(), "the diagnostic log was not written");
    Check(text.find("topology build start") != std::string::npos,
      "the log must record the start of the topology build");
    Check(
      text.find("topology done") != std::string::npos, "the log must record the topology summary");
    Check(text.find("stage=\"topology build\"") != std::string::npos,
      "the log must record the topology build duration");
    Check(
      text.find("advance done") != std::string::npos, "the log must record the advance summary");
    Check(text.find("divergence=") != std::string::npos,
      "the log must record the divergence diagnostic");
  }
  vespa::Log::ResetConfiguration();

  if (Failures == 0)
  {
    std::cout << "DyeTransport source validation passed\n";
    return EXIT_SUCCESS;
  }
  std::cerr << Failures << " check(s) failed\n";
  return EXIT_FAILURE;
}
