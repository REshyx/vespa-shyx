#include "vespaLog.h"
#include "vtkSHYXDyeTransport.h"

#include "vtkCellData.h"
#include "vtkDataArray.h"
#include "vtkFieldData.h"
#include "vtkDoubleArray.h"
#include "vtkInformation.h"
#include "vtkInformationVector.h"
#include "vtkNew.h"
#include "vtkPointData.h"
#include "vtkPoints.h"
#include "vtkSMPTools.h"
#include "vtkStreamingDemandDrivenPipeline.h"
#include "vtkStringArray.h"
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

  /// Make the velocity depend on the snapshot's time: Uz(t) = 1 + ramp * t. A constant
  /// field cannot tell whether the filter really advanced the velocity between
  /// snapshots or just re-sampled the first one.
  void SetVelocityRamp(double ramp) { this->VelocityRamp = ramp; }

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
    if (this->VelocityRamp != 0.0)
    {
      vtkNew<vtkDoubleArray> velocity;
      velocity->SetName("Velocity");
      velocity->SetNumberOfComponents(3);
      velocity->SetNumberOfTuples(output->GetNumberOfCells());
      const double value[3] = { 0.0, 0.0, 1.0 + this->VelocityRamp * time };
      for (vtkIdType cell = 0; cell < output->GetNumberOfCells(); ++cell)
      {
        velocity->SetTuple(cell, value);
      }
      output->GetCellData()->AddArray(velocity);
    }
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
  double               VelocityRamp     = 0.0;
};

struct Sample
{
  double Sum       = 0.0; // sum of the cell values; exact for congruent cells
  double Minimum   = 0.0;
  double Maximum   = 0.0;
  double CentroidZ = 0.0;
  double LastCell  = 0.0;
};

/// Reads the first component of a one-tuple field array, or -1 when absent.
double FieldValue(vtkUnstructuredGrid* grid, const char* name)
{
  vtkDataArray* array = grid->GetFieldData()->GetArray(name);
  return array ? array->GetComponent(0, 0) : -1.0;
}
Sample Measure(vtkUnstructuredGrid* grid, const char* name, double step)
{
  Sample        sample;
  vtkDataArray* dye = grid->GetCellData()->GetArray(name);
  if (!dye)
  {
    std::cerr << "FAIL: output is missing the " << name << " cell array\n";
    ++Failures;
    return sample;
  }
  const vtkIdType cells = dye->GetNumberOfTuples();
  sample.Minimum        = dye->GetComponent(0, 0);
  sample.Maximum        = dye->GetComponent(0, 0);
  double weightedZ      = 0.0;
  for (vtkIdType cell = 0; cell < cells; ++cell)
  {
    const double value = dye->GetComponent(cell, 0);
    sample.Sum += value;
    sample.Minimum = std::min(sample.Minimum, value);
    sample.Maximum = std::max(sample.Maximum, value);
    weightedZ += value * (static_cast<double>(cell) + 0.5) * step;
  }
  sample.CentroidZ = sample.Sum > 0.0 ? weightedZ / sample.Sum : 0.0;
  sample.LastCell  = dye->GetComponent(cells - 1, 0);
  return sample;
}
}

/// Optional timing mode: `TestDyeTransportSource -bench-flux [samples] [across]`.
/// Isolates the cost of rebuilding the face flux, the term a time-varying run pays most
/// often. A single run cannot separate it from the per-frame work both regimes pay
/// (collection, output, the point copy), so the benchmark runs the same mesh twice per
/// backend -- once rebuilding at almost every input interval, once at every substep --
/// and reports the difference per extra rebuild. `across` sizes the mesh (40 = 320k
/// cells, 100 = 2.0M, 160 = 5.12M). Not part of the pass/fail suite.
int RunFluxBenchmark(int samples, int across)
{
  const int    length = 200;
  const double step   = 0.1;
  const int    frames = 10;

  auto grid = MakeTube(length, across, step);

  struct Result
  {
    double      Milliseconds = 0.0;
    vtkIdType   Rebuilds     = 0;
    std::string Backend      = "?";
  };
  // [0] = gpu off, [1] = gpu on; [0] = one rebuild per interval, [1] = per substep.
  Result table[2][2];
  const int regimeSamples[2] = { 1, samples };

  for (int gpu = 0; gpu < 2; ++gpu)
  {
    for (int regime = 0; regime < 2; ++regime)
    {
      vtkNew<SweepSource> velocitySource;
      velocitySource->SetMesh(grid);
      // A ramp keeps the velocity (and therefore the flux) moving between snapshots,
      // which is what forces a rebuild per sample instead of one for the whole run.
      velocitySource->SetVelocityRamp(1.0);

      vtkNew<vtkSHYXDyeTransport> filter;
      filter->SetInputConnection(velocitySource->GetOutputPort());
      filter->SetTimeModeToTimeVarying();
      filter->SetVelocityArrayName("Velocity");
      filter->SetSourceModeToInitialBlob();
      filter->SetSourceCenter(0.05, 0.05, 0.1);
      filter->SetSourceRadius(0.11);
      filter->SetMaxCourant(0.9);
      filter->SetSubstep(0.002);
      filter->SetFluxSamplesPerFrame(regimeSamples[regime]);
      filter->SetUseGPU(gpu);

      filter->UpdateTimeStep(0.0);
      const auto start = std::chrono::steady_clock::now();
      vtkIdType  rebuilds = 0;
      for (int frame = 1; frame <= frames; ++frame)
      {
        filter->UpdateTimeStep(0.2 * static_cast<double>(frame) / frames);
        rebuilds += filter->GetFluxRebuilds();
      }
      const auto stop = std::chrono::steady_clock::now();

      Result& result      = table[gpu][regime];
      result.Milliseconds = std::chrono::duration<double, std::milli>(stop - start).count();
      result.Rebuilds     = rebuilds;
      if (auto* output = vtkUnstructuredGrid::SafeDownCast(filter->GetOutputDataObject(0)))
      {
        if (auto* text =
              vtkStringArray::SafeDownCast(output->GetFieldData()->GetAbstractArray("FluxBackend")))
        {
          result.Backend = text->GetValue(0);
        }
      }
    }
  }

  std::cout << "flux benchmark: " << grid->GetNumberOfCells() << " cells, " << frames
            << " frames\n";
  double marginal[2] = { 0.0, 0.0 };
  for (int gpu = 0; gpu < 2; ++gpu)
  {
    const double    deltaMs       = table[gpu][1].Milliseconds - table[gpu][0].Milliseconds;
    const vtkIdType extraRebuilds = table[gpu][1].Rebuilds - table[gpu][0].Rebuilds;
    marginal[gpu] = extraRebuilds > 0 ? deltaMs / static_cast<double>(extraRebuilds) : 0.0;
    std::cout << "  " << (gpu ? "gpu on " : "gpu off") << " flux backend "
              << table[gpu][1].Backend << ": " << table[gpu][1].Milliseconds / frames
              << " ms/frame at " << table[gpu][1].Rebuilds << " rebuilds";
    if (extraRebuilds > 0)
    {
      std::cout << ", " << marginal[gpu] << " ms per extra rebuild";
    }
    std::cout << "\n";
  }
  if (marginal[1] > 0.0 && marginal[0] > 0.0)
  {
    std::cout << "  device rebuild is " << marginal[0] / marginal[1] << "x the host rebuild\n";
  }
  return EXIT_SUCCESS;
}

/// The same tube as MakeTube, split into six tetrahedra per cube with the shared
/// Freudenthal diagonal, so neighbouring cells agree on every face diagonal and the mesh
/// is conforming. Tetrahedra are where the P1 scheme pays: roughly 5.6 cells per vertex.
vtkSmartPointer<vtkUnstructuredGrid> MakeTetTube(int length, int across, double step)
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
  static const int tets[6][4] = { { 0, 1, 2, 6 }, { 0, 2, 3, 6 }, { 0, 3, 7, 6 },
    { 0, 7, 4, 6 }, { 0, 4, 5, 6 }, { 0, 5, 1, 6 } };
  for (int k = 0; k < length; ++k)
  {
    for (int j = 0; j < across; ++j)
    {
      for (int i = 0; i < across; ++i)
      {
        const vtkIdType base   = k * slice + j * stride + i;
        const vtkIdType corner[8] = { base, base + 1, base + stride + 1, base + stride,
          base + slice, base + slice + 1, base + slice + stride + 1, base + slice + stride };
        for (const auto& tet : tets)
        {
          const vtkIdType ids[4] = { corner[tet[0]], corner[tet[1]], corner[tet[2]],
            corner[tet[3]] };
          grid->InsertNextCell(VTK_TETRA, 4, ids);
        }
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

/// Optional timing mode: `TestDyeTransportSource -bench-scheme [across]`. Runs the two
/// discretisations on the same tetrahedral tube for the same physical interval and prints
/// what each cost: the unknown count, the internal substeps and the time. The P1 scheme
/// has far fewer unknowns and a much larger Courant step, so this is where its advantage
/// is visible; on a hexahedral mesh the two have the same unknown count and it is not.
/// Not part of the pass/fail suite.
int RunSchemeBenchmark(int across)
{
  const int    length = 100;
  const double step   = 0.1;
  const double end    = 0.5;

  auto grid = MakeTetTube(length, across, step);
  std::cout << "scheme benchmark: " << grid->GetNumberOfCells() << " tetrahedra, "
            << grid->GetNumberOfPoints() << " vertices, " << end << " s of transport\n";
  for (const int scheme : { 0, 1 })
  {
    vtkNew<vtkSHYXDyeTransport> filter;
    filter->SetInputData(grid);
    filter->SetTimeModeToStationary();
    filter->SetFrameCount(2);
    filter->SetTimeStep(end);
    filter->SetSpatialScheme(scheme);
    filter->SetSourceModeToInitialBlob();
    filter->SetSourceCenter(0.05, 0.05, 0.1);
    filter->SetSourceRadius(0.11);
    filter->SetMaxCourant(0.9);

    // The first update builds the topology; the second does the integration.
    filter->UpdateTimeStep(0.0);
    auto*        initial     = vtkUnstructuredGrid::SafeDownCast(filter->GetOutputDataObject(0));
    double       initialDye  = 0.0;
    if (initial)
    {
      if (auto* total = initial->GetFieldData()->GetArray("DyeTotal"))
      {
        initialDye = total->GetComponent(0, 0);
      }
    }
    const auto start = std::chrono::steady_clock::now();
    filter->UpdateTimeStep(end);
    const auto stop = std::chrono::steady_clock::now();

    auto* output = vtkUnstructuredGrid::SafeDownCast(filter->GetOutputDataObject(0));
    double dye   = 0.0;
    int    unknowns = 0;
    if (output)
    {
      vtkDataArray* array = scheme == 0 ? output->GetCellData()->GetArray("DyeConcentration")
                                        : output->GetPointData()->GetArray("DyeConcentration");
      if (array)
      {
        unknowns = static_cast<int>(array->GetNumberOfTuples());
        double low = array->GetComponent(0, 0);
        double high = low;
        for (vtkIdType i = 1; i < array->GetNumberOfTuples(); ++i)
        {
          low  = std::min(low, array->GetComponent(i, 0));
          high = std::max(high, array->GetComponent(i, 0));
        }
        dye = high;
        // Value centroid: proves the dye actually travelled, which a peak alone does not.
        double centroidSum = 0.0;
        double centroidWeight = 0.0;
        // Points for the P1 scheme, cell centres for the finite-volume one: the tuple
        // index means different things in the two outputs.
        vtkNew<vtkIdList> cellPoints;
        for (vtkIdType i = 0; i < array->GetNumberOfTuples(); ++i)
        {
          double position[3] = { 0.0, 0.0, 0.0 };
          if (scheme == 0)
          {
            output->GetCellPoints(i, cellPoints);
            const vtkIdType count = cellPoints->GetNumberOfIds();
            for (vtkIdType k = 0; k < count; ++k)
            {
              double point[3];
              output->GetPoint(cellPoints->GetId(k), point);
              for (int c = 0; c < 3; ++c)
              {
                position[c] += point[c] / static_cast<double>(count);
              }
            }
          }
          else
          {
            output->GetPoint(i, position);
          }
          const double value = array->GetComponent(i, 0);
          centroidSum += value * position[2];
          centroidWeight += value;
        }
        std::cout << "  centroid " << (centroidWeight > 0.0 ? centroidSum / centroidWeight : 0.0)
                  << " (expected near " << 0.1 + 1.0 * end << ")\n";
        if (low < 0.0)
        {
          std::cout << "  warning: negative concentration " << low << "\n";
        }
      }
    }
    double finalDye = 0.0;
    if (output)
    {
      if (auto* total = output->GetFieldData()->GetArray("DyeTotal"))
      {
        finalDye = total->GetComponent(0, 0);
      }
    }
    std::cout << "  " << (scheme == 0 ? "finite volume" : "P1 element   ") << ": "
              << unknowns << " unknowns, " << filter->GetFluxRebuilds() << " rebuilds, "
              << std::chrono::duration<double, std::milli>(stop - start).count()
              << " ms, peak " << dye << ", dye " << initialDye << " -> " << finalDye
              << ", cfl " << filter->GetCflLimitStep() << "\n";
  }
  return EXIT_SUCCESS;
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
    filter->SetMaxCourant(0.9);
  filter->SetPointDyeArray(1);

    const auto topologyStart = std::chrono::steady_clock::now();
    filter->UpdateTimeStep(0.0);
    const double topologyMs =
      std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - topologyStart)
        .count();

    const auto start = std::chrono::steady_clock::now();
    for (int frame = 1; frame <= frames; ++frame)
    {
      filter->UpdateTimeStep(0.05 * frame);
    }
    const auto   stop = std::chrono::steady_clock::now();
    const double ms   = std::chrono::duration<double, std::milli>(stop - start).count();
    std::cout << "  topology_ms=" << topologyMs;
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
  if (argc > 1 && std::string(argv[1]) == "-bench-scheme")
  {
    return RunSchemeBenchmark(argc > 2 ? std::atoi(argv[2]) : 30);
  }
  if (argc > 1 && std::string(argv[1]) == "-bench-flux")
  {
    return RunFluxBenchmark(argc > 2 ? std::atoi(argv[2]) : 1000000,
      argc > 3 ? std::atoi(argv[3]) : 40);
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
  filter->SetMaxCourant(0.9);
  filter->SetPointDyeArray(1);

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
  {
    vtkDataArray* pointDye = output->GetPointData()->GetArray("DyeConcentrationPoint");
    Check(pointDye != nullptr, "the point copy must be written when it is enabled");
    if (pointDye)
    {
      Check(pointDye->GetNumberOfTuples() == output->GetNumberOfPoints(),
        "the point copy must cover every point");
      Check(pointDye->GetComponent(0, 0) <= 1.0 + 1e-6, "the point copy must stay bounded");
    }
  }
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
      Check(std::abs(sample.Sum - start.Sum) <= 1e-4 * start.Sum,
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

  // A time that was never computed restores the closest earlier cached frame and
  // integrates forward from there instead of restarting from zero.
  filter->UpdateTimeStep(0.305);
  output               = vtkUnstructuredGrid::SafeDownCast(filter->GetOutputDataObject(0));
  const Sample resumed = Measure(output, "DyeConcentration", step);
  Check(resumed.Minimum >= 0.0, "resuming from a cached frame must stay non-negative");
  Check(FieldValue(output, "CacheStatus") == 2.0,
    "resuming from a cached frame must be reported on the output");
  Check(std::abs(resumed.CentroidZ - (start.CentroidZ + 0.305)) <= 0.02 * 0.305 + 1e-6,
    "resuming from a cached frame must keep travelling with the flow");

  // Scrubbing back onto a computed frame comes straight out of the cache, so it
  // reproduces the forward state exactly without integrating anything.
  filter->UpdateTimeStep(0.3);
  output               = vtkUnstructuredGrid::SafeDownCast(filter->GetOutputDataObject(0));
  const Sample rewound = Measure(output, "DyeConcentration", step);
  Check(std::abs(rewound.Sum - sumAtFrame30) <= 1e-12 * sumAtFrame30,
    "a backward seek must reproduce the forward state");
  Check(FieldValue(output, "CacheStatus") == 1.0, "a cache hit must be reported on the output");
  {
    // The point-data copy is cached with the frame; serving a hit must not drop it.
    vtkDataArray* rewoundPoints = output->GetPointData()->GetArray("DyeConcentrationPoint");
    Check(rewoundPoints != nullptr &&
        rewoundPoints->GetNumberOfTuples() == output->GetNumberOfPoints(),
      "a cache hit must still serve the point-data copy");
    if (rewoundPoints)
    {
      double pointRange[2] = { 0.0, 0.0 };
      rewoundPoints->GetRange(pointRange);
      Check(pointRange[0] >= rewound.Minimum - 1e-6 && pointRange[1] <= rewound.Maximum + 1e-6,
        "the point copy must stay inside the cell range on a cache hit");
    }
  }
  Check(output->GetFieldData()->GetArray("CachedFrameTimes") != nullptr &&
      output->GetFieldData()->GetArray("CachedFrameTimes")->GetNumberOfTuples() > 0,
    "the cached frame times must be published for a timeline");

  // The panel timeline is filled by vtkSIDyeCacheTimelineProperty::Pull, which asks
  // the filter for its cache through this accessor. It deliberately does not go
  // through a vtkInformation key: vtkInformation hashes entries by key *pointer*, so
  // a MakeKey() in another module builds a different key and would always miss.
  {
    std::vector<double> cachedTimes;
    filter->GetCachedFrameTimes(cachedTimes);
    Check(!cachedTimes.empty(), "the frame cache must publish its contents to the timeline");
    bool found = false;
    for (const double time : cachedTimes)
    {
      found = found || std::abs(time - 0.3) <= 1e-9;
    }
    Check(found, "the cached time 0.3 must appear in the published timeline");
    Check(filter->GetCacheStatus() == 1, "the served-from-cache state must be readable");

    // The used-MB readout is bound to this accessor (vtkSIDyeCacheUsageProperty asks the
    // filter for it), so it has to account for exactly what the cache holds: one copy of
    // the concentration plus the cached point copy per frame, at the selected precision.
    // A frame stored without the point copy is the only legitimate smaller one, and this
    // run stores every frame with PointDyeArray on.
    vtkDataArray* dyeCells = output->GetCellData()->GetArray("DyeConcentration");
    Check(dyeCells != nullptr, "the dye array must be cell data for the finite-volume scheme");
    const std::size_t elementBytes = dyeCells ? dyeCells->GetDataTypeSize() : sizeof(float);
    const std::size_t perFrameBytes =
      (static_cast<std::size_t>(output->GetNumberOfCells()) +
        static_cast<std::size_t>(output->GetNumberOfPoints())) *
      elementBytes;
    Check(filter->GetCachedFrameBytes() == cachedTimes.size() * perFrameBytes,
      "the cache must account one field copy per cached frame");

    // Scripts and the spreadsheet read the footprint from the field data instead of the
    // panel, so the two have to be the same number.
    const double cachedMB = FieldValue(output, "CachedFrameMB");
    Check(std::abs(cachedMB -
          static_cast<double>(filter->GetCachedFrameBytes()) / (1024.0 * 1024.0)) <= 1e-9,
      "the cached-memory field data must match the accessor");
  }

  // Dropping the budget must drop what an earlier, larger one kept: the panel prints
  // "cache off" from CacheBudgetMB, and leaving green blocks (or a nonzero used MB)
  // behind it would contradict the label the user just set.
  {
    vtkNew<vtkSHYXDyeTransport> uncached;
    uncached->SetInputData(grid);
    uncached->SetTimeModeToStationary();
    uncached->SetFrameCount(61);
    uncached->SetTimeStep(0.01);
    uncached->SetSourceModeToInitialBlob();
    uncached->SetSourceCenter(0.05, 0.05, 0.1);
    uncached->SetSourceRadius(0.11);
    uncached->SetMaxCourant(0.9);

    uncached->UpdateTimeStep(0.3);
    Check(uncached->GetCachedFrameBytes() > 0, "the first run must fill the cache");

    uncached->SetCacheBudgetMB(0.0);
    uncached->UpdateTimeStep(0.4);
    vtkUnstructuredGrid* uncachedOutput =
      vtkUnstructuredGrid::SafeDownCast(uncached->GetOutputDataObject(0));
    std::vector<double> none;
    uncached->GetCachedFrameTimes(none);
    Check(none.empty(), "a disabled cache must hold no frames");
    Check(uncached->GetCachedFrameBytes() == 0, "a disabled cache must report no memory");
    Check(uncachedOutput != nullptr, "the disabled-cache run must still produce an output");
    Check(uncachedOutput && uncachedOutput->GetFieldData()->GetArray("CachedFrameMB") != nullptr,
      "a disabled cache must still publish a footprint");
    Check(uncachedOutput && FieldValue(uncachedOutput, "CachedFrameMB") == 0.0,
      "a disabled cache must publish a zero footprint");
  }

  // Jumping straight to a late frame must remember the output frames it integrated
  // through; otherwise scrubbing back over them integrates the whole run again.
  {
    vtkNew<vtkSHYXDyeTransport> jumper;
    jumper->SetInputData(grid);
    jumper->SetTimeModeToStationary();
    jumper->SetFrameCount(61);
    jumper->SetTimeStep(0.01);
    jumper->SetSourceModeToInitialBlob();
    jumper->SetSourceCenter(0.05, 0.05, 0.1);
    jumper->SetSourceRadius(0.11);
    jumper->SetMaxCourant(0.9);

    jumper->UpdateTimeStep(0.30);
    jumper->UpdateTimeStep(0.61);
    std::vector<double> cached;
    jumper->GetCachedFrameTimes(cached);
    int crossed = 0;
    for (const double time : cached)
    {
      crossed += (time > 0.305 && time < 0.605) ? 1 : 0;
    }
    Check(crossed == 30, "a forward jump must cache the 30 output frames it crossed");
  }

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

  // The velocity must actually advance between snapshots. A constant field cannot tell
  // the difference between "collected every snapshot" and "collected the first one N
  // times", so this ramp (Uz(t) = 1 + t) is what catches a collection that never changes
  // the requested input time, or a flux cached from the first substep of the interval:
  // both keep the dye at 0.30 instead of the time-integrated 0.32.
  {
    auto configureRamp = [&](vtkSHYXDyeTransport* target, SweepSource* source)
    {
      source->SetMesh(grid);
      source->SetVelocityRamp(1.0);
      target->SetInputConnection(source->GetOutputPort());
      target->SetTimeModeToTimeVarying();
      target->SetVelocityArrayName("Velocity");
      target->SetSourceModeToInitialBlob();
      target->SetSourceCenter(0.05, 0.05, 0.1);
      target->SetSourceRadius(0.11);
      target->SetMaxCourant(0.9);
    };

    vtkNew<SweepSource>         steppedSource;
    vtkNew<vtkSHYXDyeTransport> stepped;
    configureRamp(stepped, steppedSource);
    stepped->UpdateTimeStep(0.0);
    stepped->UpdateTimeStep(0.1);
    stepped->UpdateTimeStep(0.2);
    const Sample steppedSample =
      Measure(vtkUnstructuredGrid::SafeDownCast(stepped->GetOutputDataObject(0)),
        "DyeConcentration", step);

    vtkNew<SweepSource>         jumpedSource;
    vtkNew<vtkSHYXDyeTransport> jumped;
    configureRamp(jumped, jumpedSource);
    jumped->UpdateTimeStep(0.2);
    const Sample jumpedSample = Measure(
      vtkUnstructuredGrid::SafeDownCast(jumped->GetOutputDataObject(0)), "DyeConcentration", step);

    // \int_0^0.2 (1 + t) dt = 0.22, so a blob starting at 0.1 ends near 0.32. The 5%
    // band absorbs the coarse mesh and the explicit Euler sampling of the ramp; the
    // stale-velocity answer is 0.30, which falls outside it.
    Check(std::abs(jumpedSample.CentroidZ - 0.32) <= 0.05 * 0.22 + 1e-6,
      "the dye must follow the time-integrated velocity of a ramped input");
    Check(std::abs(steppedSample.CentroidZ - jumpedSample.CentroidZ) <= 1e-3,
      "stepping through the snapshots must match one jump over the same interval");
  }

  // The flux sampling cap: a time-varying run must not rebuild the flux once per substep
  // when the interval holds many of them. The capped run holds each sample for a slice of
  // the input frame, so its dye has to stay within the discretisation error of the exact
  // per-substep path while rebuilding far fewer times.
  {
    auto configureCapped = [&](vtkSHYXDyeTransport* target, SweepSource* source, int samples)
    {
      source->SetMesh(grid);
      source->SetVelocityRamp(1.0);
      target->SetInputConnection(source->GetOutputPort());
      target->SetTimeModeToTimeVarying();
      target->SetVelocityArrayName("Velocity");
      target->SetSourceModeToInitialBlob();
      target->SetSourceCenter(0.05, 0.05, 0.1);
      target->SetSourceRadius(0.11);
      target->SetMaxCourant(0.9);
      target->SetSubstep(0.002); // 50 substeps inside each 0.1 s input frame
      target->SetFluxSamplesPerFrame(samples);
    };

    vtkNew<SweepSource>         exactSource;
    vtkNew<vtkSHYXDyeTransport> exact;
    configureCapped(exact, exactSource, 1000000); // more slices than substeps: exact path
    exact->UpdateTimeStep(0.2);
    const Sample exactSample = Measure(
      vtkUnstructuredGrid::SafeDownCast(exact->GetOutputDataObject(0)), "DyeConcentration", step);

    vtkNew<SweepSource>         cappedSource;
    vtkNew<vtkSHYXDyeTransport> capped;
    configureCapped(capped, cappedSource, 4);
    capped->UpdateTimeStep(0.2);
    const Sample cappedSample = Measure(
      vtkUnstructuredGrid::SafeDownCast(capped->GetOutputDataObject(0)), "DyeConcentration", step);

    Check(exact->GetFluxRebuilds() >= 90,
      "more slices than substeps must rebuild the flux once per substep");
    Check(capped->GetFluxRebuilds() <= 10,
      "the sampling cap must cut the rebuilds to the requested slices per input frame");
    Check(capped->GetFluxRebuilds() * 5 < exact->GetFluxRebuilds(),
      "the sampling cap must save rebuilds by an order of magnitude");
    Check(std::abs(cappedSample.CentroidZ - exactSample.CentroidZ) <= 5e-3,
      "a held velocity sample must stay within the discretisation error of the exact path");
    Check(cappedSample.Minimum >= 0.0, "a capped advance must stay non-negative");
  }

  // Output Frame Count resamples the advertised grid. The integration is the same, so the
  // dye must land where the pass-through run does; only the kept frames differ.
  {
    auto configureFrames = [&](vtkSHYXDyeTransport* target, SweepSource* source, int frames)
    {
      source->SetMesh(grid);
      source->SetVelocityRamp(1.0);
      target->SetInputConnection(source->GetOutputPort());
      target->SetTimeModeToTimeVarying();
      target->SetOutputFrameCount(frames);
      target->SetVelocityArrayName("Velocity");
      target->SetSourceModeToInitialBlob();
      target->SetSourceCenter(0.05, 0.05, 0.1);
      target->SetSourceRadius(0.11);
      target->SetMaxCourant(0.9);
      target->SetSubstep(0.001);
    };

    vtkNew<SweepSource>         resampledSource;
    vtkNew<vtkSHYXDyeTransport> resampled;
    configureFrames(resampled, resampledSource, 5);
    resampled->UpdateTimeStep(0.2);

    vtkInformation* info  = resampled->GetOutputInformation(0);
    const int       count = info->Length(vtkStreamingDemandDrivenPipeline::TIME_STEPS());
    Check(count == 5, "Output Frame Count must advertise exactly that many time steps");
    if (count == 5)
    {
      const double* steps = info->Get(vtkStreamingDemandDrivenPipeline::TIME_STEPS());
      Check(std::abs(steps[0]) < 1e-12 && std::abs(steps[4] - 0.2) < 1e-12,
        "a resampled grid must keep the input's own time range");
      Check(std::abs(steps[2] - 0.1) < 1e-12, "a resampled grid must be evenly spaced");
    }
    const Sample resampledSample = Measure(
      vtkUnstructuredGrid::SafeDownCast(resampled->GetOutputDataObject(0)), "DyeConcentration",
      step);

    vtkNew<SweepSource>         passthroughSource;
    vtkNew<vtkSHYXDyeTransport> passthrough;
    configureFrames(passthrough, passthroughSource, 0);
    passthrough->UpdateTimeStep(0.2);
    const Sample passthroughSample = Measure(
      vtkUnstructuredGrid::SafeDownCast(passthrough->GetOutputDataObject(0)), "DyeConcentration",
      step);

    Check(std::abs(resampledSample.CentroidZ - passthroughSample.CentroidZ) <= 5e-3,
      "resampling the output grid must not change the transported dye");
  }

  // Stationary can pin one input frame by index, so a single snapshot of a transient can
  // drive the dye without an upstream Extract Time Steps filter. Uz(t) = 1 + t makes the
  // chosen step visible: 0.1 s at 1.2 (index 2) lands at 0.22, at 1.0 (index 0) at 0.20.
  {
    auto configureFrozen = [&](vtkSHYXDyeTransport* target, SweepSource* source, int index)
    {
      source->SetMesh(grid);
      source->SetVelocityRamp(1.0);
      target->SetInputConnection(source->GetOutputPort());
      target->SetTimeModeToStationary();
      target->SetStationaryTimeIndex(index);
      target->SetFrameCount(2);
      target->SetTimeStep(0.1);
      target->SetVelocityArrayName("Velocity");
      target->SetSourceModeToInitialBlob();
      target->SetSourceCenter(0.05, 0.05, 0.1);
      target->SetSourceRadius(0.11);
      target->SetMaxCourant(0.9);
    };

    vtkNew<SweepSource>         lastSource;
    vtkNew<vtkSHYXDyeTransport> last;
    configureFrozen(last, lastSource, 2);
    last->UpdateTimeStep(0.1);
    const Sample lastSample =
      Measure(vtkUnstructuredGrid::SafeDownCast(last->GetOutputDataObject(0)), "DyeConcentration", step);
    Check(std::abs(lastSample.CentroidZ - 0.22) <= 0.02 * 0.12 + 1e-6,
      "a frozen input step must supply the velocity of a stationary run");

    vtkNew<SweepSource>         firstSource;
    vtkNew<vtkSHYXDyeTransport> first;
    configureFrozen(first, firstSource, 0);
    first->UpdateTimeStep(0.1);
    const Sample firstSample =
      Measure(vtkUnstructuredGrid::SafeDownCast(first->GetOutputDataObject(0)), "DyeConcentration", step);
    Check(std::abs(firstSample.CentroidZ - lastSample.CentroidZ) > 1e-3,
      "two different frozen steps must produce different transport");
  }

  // Substep pins the step when positive and keeps the CFL choice at 0; the exact
  // whole-mesh limit a reset would land on is published either way.
  {
    vtkNew<vtkSHYXDyeTransport> pinned;
    pinned->SetInputData(grid);
    pinned->SetTimeModeToStationary();
    pinned->SetFrameCount(2);
    pinned->SetTimeStep(0.01);
    pinned->SetSourceModeToInitialBlob();
    pinned->SetSourceCenter(0.05, 0.05, 0.1);
    pinned->SetSourceRadius(0.11);
    pinned->SetMaxCourant(0.9);
    pinned->UpdateTimeStep(0.01);
    Check(pinned->GetCflLimitStep() > 0.0,
      "the CFL limit must be published for the Substep domain to reset to");

    pinned->SetSubstep(0.002);
    pinned->UpdateTimeStep(0.01);
    Check(std::abs(pinned->GetSubstep() - 0.002) <= 1e-12,
      "a pinned substep must be the step the filter reports");

    pinned->SetSubstep(0.0);
    pinned->UpdateTimeStep(0.01);
    Check(pinned->GetSubstep() == 0.0, "substep 0 must fall back to the CFL choice");
  }

  // Opening another case leaves the panel's velocity array name behind, so the filter has
  // to find one instead of insisting on a name that may no longer exist. Both entry points
  // are exercised on a mesh with no active vectors at all, and with a 3-component force
  // field registered ahead of the velocity: a positional "first 3-component array" would
  // land on its zeros and never move the dye, so the centroid is what proves the
  // velocity-name rule ran.
  {
    auto                          anonymous = MakeTube(20, 1, step);
    vtkSmartPointer<vtkDataArray> velocityArray = anonymous->GetCellData()->GetArray("Velocity");
    Check(velocityArray != nullptr, "the fixture mesh must carry its velocity array");
    if (velocityArray)
    {
      anonymous->GetCellData()->RemoveArray("Velocity");
      anonymous->GetCellData()->SetVectors(nullptr);
      vtkNew<vtkDoubleArray> force;
      force->SetName("CellForce");
      force->SetNumberOfComponents(3);
      force->SetNumberOfTuples(anonymous->GetNumberOfCells());
      for (vtkIdType cell = 0; cell < anonymous->GetNumberOfCells(); ++cell)
      {
        force->SetTuple3(cell, 0.0, 0.0, 0.0);
      }
      anonymous->GetCellData()->AddArray(force);
      anonymous->GetCellData()->AddArray(velocityArray);

      auto configureGuess = [](vtkSHYXDyeTransport* guesser, vtkUnstructuredGrid* mesh)
      {
        guesser->SetInputData(mesh);
        guesser->SetTimeModeToStationary();
        guesser->SetFrameCount(61);
        guesser->SetTimeStep(0.01);
        guesser->SetSourceModeToInitialBlob();
        guesser->SetSourceCenter(0.05, 0.05, 0.1);
        guesser->SetSourceRadius(0.11);
        guesser->SetMaxCourant(0.9);
      };

      // nullptr: the name was never set. "U": it names the previous case's array.
      const char* staleNames[] = { nullptr, "U" };
      for (const char* stale : staleNames)
      {
        vtkNew<vtkSHYXDyeTransport> guesser;
        configureGuess(guesser, anonymous);
        guesser->SetVelocityArrayName(stale);
        guesser->UpdateTimeStep(0.0);
        auto* found = vtkUnstructuredGrid::SafeDownCast(guesser->GetOutputDataObject(0));
        Check(found != nullptr, "an input without active vectors produced no output");
        if (!found)
        {
          continue;
        }
        auto* reported =
          vtkStringArray::SafeDownCast(found->GetFieldData()->GetAbstractArray("VelocityArray"));
        Check(reported != nullptr && reported->GetValue(0) == "Velocity",
          "the velocity must be found by name, not taken from the input's array order");
        Check(FieldValue(found, "VelocityArrayGuessed") == 1.0,
          "an array the filter chose itself must be reported as such");
        const Sample before = Measure(found, "DyeConcentration", step);
        for (int frame = 1; frame <= 10; ++frame)
        {
          guesser->UpdateTimeStep(0.01 * frame);
        }
        found              = vtkUnstructuredGrid::SafeDownCast(guesser->GetOutputDataObject(0));
        const Sample after = Measure(found, "DyeConcentration", step);
        Check(std::abs(after.CentroidZ - (before.CentroidZ + velocity * 0.1)) <=
            0.02 * velocity * 0.1 + 1e-6,
          "the dye must travel with the velocity the filter found for itself");
      }

      // Nothing to find: one honest failure beats silently transporting zeros. The first
      // output time is the initial state and integrates nothing, so the failure belongs to
      // the step after it.
      auto starvedMesh = MakeTube(20, 1, step);
      starvedMesh->GetCellData()->RemoveArray("Velocity");
      starvedMesh->GetCellData()->SetVectors(nullptr);
      vtkNew<vtkSHYXDyeTransport> starved;
      configureGuess(starved, starvedMesh);
      starved->UpdateTimeStep(0.01);
      auto* starvedOutput = vtkUnstructuredGrid::SafeDownCast(starved->GetOutputDataObject(0));
      Check(starvedOutput == nullptr || starvedOutput->GetNumberOfCells() == 0,
        "an input with no 3-component array must fail instead of transporting zeros");
    }
  }

  // Double precision keeps the same invariants with a much tighter tolerance.
  {
    vtkNew<vtkSHYXDyeTransport> exact;
    exact->SetInputData(grid);
    exact->SetPrecisionToFloat64();
    exact->SetTimeModeToStationary();
    exact->SetFrameCount(61);
    exact->SetTimeStep(0.01);
    exact->SetSourceModeToInitialBlob();
    exact->SetSourceCenter(0.05, 0.05, 0.1);
    exact->SetSourceRadius(0.11);
    exact->SetMaxCourant(0.9);

    exact->UpdateTimeStep(0.0);
    auto*        exactOutput = vtkUnstructuredGrid::SafeDownCast(exact->GetOutputDataObject(0));
    const Sample exactStart  = Measure(exactOutput, "DyeConcentration", step);
    for (int frame = 1; frame <= 20; ++frame)
    {
      const double time = 0.01 * frame;
      exact->UpdateTimeStep(time);
      exactOutput         = vtkUnstructuredGrid::SafeDownCast(exact->GetOutputDataObject(0));
      const Sample sample = Measure(exactOutput, "DyeConcentration", step);
      Check(sample.Minimum >= 0.0, "double precision must stay non-negative");
      Check(std::abs(sample.Sum - exactStart.Sum) <= 1e-12 * exactStart.Sum,
        "double precision must conserve to roundoff");
      Check(std::abs(sample.CentroidZ - (exactStart.CentroidZ + velocity * time)) <=
          0.02 * velocity * time + 1e-6,
        "double precision must travel with the flow");
    }
  }

  // Switching precision on a live filter must reallocate the payload without
  // rebuilding the topology, and must still produce a usable field.
  {
    filter->SetPrecisionToFloat64();
    filter->UpdateTimeStep(0.4);
    auto*        switched = vtkUnstructuredGrid::SafeDownCast(filter->GetOutputDataObject(0));
    const Sample sample   = Measure(switched, "DyeConcentration", step);
    Check(sample.Minimum >= 0.0, "a precision switch must produce a valid field");
    Check(std::abs(sample.CentroidZ - (start.CentroidZ + 0.4)) <= 0.02 * 0.4 + 1e-6,
      "a precision switch must not restart the transport");
  }

  // The global step is set by the single worst cell, so one degenerate cell can
  // multiply the substep count for the whole mesh while every other diagnostic
  // still looks healthy. Collapse the layer at z = 0.1 onto z = 1e-4: the cell
  // below it keeps a positive volume (the mesh stays valid, the scheme stays
  // conservative), but its step drops a thousandfold and the run must say so.
  {
    auto squashed = MakeTube(20, 1, 0.1);
    const vtkIdType layer = 4; // (across + 1)^2 points per layer
    for (vtkIdType offset = 0; offset < layer; ++offset)
    {
      double point[3];
      squashed->GetPoint(layer + offset, point);
      point[2] = 1e-4;
      squashed->GetPoints()->SetPoint(layer + offset, point);
    }

    vtkNew<vtkSHYXDyeTransport> sliver;
    sliver->SetInputData(squashed);
    sliver->SetTimeModeToStationary();
    sliver->SetFrameCount(2);
    sliver->SetTimeStep(0.01);
    sliver->SetSourceModeToInitialBlob();
    sliver->SetSourceCenter(0.05, 0.05, 5e-5);
    sliver->SetSourceRadius(0.02);
    sliver->SetMaxCourant(0.9);

    // The first output time only stores the initial state; a step has to be taken
    // before any flux (and therefore any Courant estimate) exists.
    sliver->UpdateTimeStep(0.01);
    auto* report = vtkUnstructuredGrid::SafeDownCast(sliver->GetOutputDataObject(0));
    Check(report != nullptr, "the squashed mesh produced no output");
    if (report)
    {
      Check(FieldValue(report, "CflLimitedCell") == 0.0,
        "the collapsed cell must be the one that sets the global step");
      // 19 cells allow 0.1 s and the sliver allows 1e-4 s.
      Check(FieldValue(report, "CflLimitRatio") > 100.0,
        "a sliver must be reported as orders of magnitude more expensive than the median");
      Check(FieldValue(report, "CflLimitedStep") < 1e-3,
        "the reported step must be the sliver's, not a healthy cell's");
      // Only the squashed cell is anywhere near the limit, so the report has to say
      // "one cell" rather than "a region": the two need different remedies.
      Check(FieldValue(report, "CflTightCells") == 1.0,
        "only the sliver may be counted as tightening the step");
      const Sample sample = Measure(report, "DyeConcentration", 0.1);
      Check(sample.Minimum >= 0.0, "the squashed mesh must still be transported monotonically");
    }

    // The substep count is known before the first step is taken when the velocity is
    // constant, so exceeding the limit is reported instead of ground through.
    vtkNew<vtkSHYXDyeTransport> aborting;
    aborting->SetInputData(squashed);
    aborting->SetTimeModeToStationary();
    aborting->SetFrameCount(2);
    aborting->SetTimeStep(0.01);
    aborting->SetSourceModeToInitialBlob();
    aborting->SetSourceCenter(0.05, 0.05, 5e-5);
    aborting->SetSourceRadius(0.02);
    aborting->SetMaxSubSteps(5);
    aborting->UpdateTimeStep(0.01);
    auto* aborted = vtkUnstructuredGrid::SafeDownCast(aborting->GetOutputDataObject(0));
    Check(aborted == nullptr || aborted->GetNumberOfCells() == 0,
      "an interval that cannot fit in MaxSubSteps must fail before integrating");
  }

  // The P1 scheme: the unknowns are the mesh vertices, so the output is a point array and
  // there is no separate point copy to make. The properties the finite-volume scheme
  // guarantees have to hold on the dual volumes instead of the cell volumes -- the total
  // published in the field data is built from them, which is what makes this check
  // meaningful rather than a tautology.
  {
    vtkNew<vtkSHYXDyeTransport> fem;
    fem->SetInputData(grid);
    fem->SetTimeModeToStationary();
    fem->SetFrameCount(61);
    fem->SetTimeStep(0.01);
    fem->SetSpatialSchemeToVertexFem();
    fem->SetSourceModeToInitialBlob();
    fem->SetSourceCenter(0.05, 0.05, 0.1);
    fem->SetSourceRadius(0.11);
    fem->SetMaxCourant(0.9);
    fem->SetPointDyeArray(1); // has no meaning here; it must not add a second array

    fem->UpdateTimeStep(0.0);
    auto* output = vtkUnstructuredGrid::SafeDownCast(fem->GetOutputDataObject(0));
    Check(output != nullptr, "the P1 scheme produced no output");
    if (output)
    {
      vtkDataArray* pointDye = output->GetPointData()->GetArray("DyeConcentration");
      Check(pointDye != nullptr, "the P1 scheme must write the dye on the points");
      Check(output->GetCellData()->GetArray("DyeConcentration") == nullptr,
        "the P1 scheme must not write a cell array");
      Check(output->GetPointData()->GetArray("DyeConcentrationPoint") == nullptr,
        "the P1 scheme has no separate point copy");
      if (pointDye)
      {
        Check(pointDye->GetNumberOfTuples() == output->GetNumberOfPoints(),
          "the P1 unknowns are the vertices");
        Check(output->GetPointData()->GetScalars() == pointDye,
          "the P1 dye must be the active point array");
      }
    }

    const double total = FieldValue(output, "DyeTotal");
    Check(total > 0.0, "the P1 initial blob must inject dye");

    // The initial blob fills vertices, and the only ones inside the sphere are the four
    // at z = 0.1, so the value centroid starts there.
    auto valueCentroid = [&](vtkUnstructuredGrid* result)
    {
      vtkDataArray* dye = result->GetPointData()->GetArray("DyeConcentration");
      if (!dye)
      {
        return 0.0;
      }
      double sum = 0.0;
      double weighted = 0.0;
      for (vtkIdType point = 0; point < dye->GetNumberOfTuples(); ++point)
      {
        const double value = dye->GetComponent(point, 0);
        double       position[3];
        result->GetPoint(point, position);
        sum += value;
        weighted += value * position[2];
      }
      return sum > 0.0 ? weighted / sum : 0.0;
    };
    const double startCentroid = valueCentroid(output);
    Check(std::abs(startCentroid - 0.1) < 1e-6,
      "the P1 initial blob must sit at the injection plane");

    double maximum = 0.0;
    {
      vtkDataArray* dye = output->GetPointData()->GetArray("DyeConcentration");
      if (dye)
      {
        for (vtkIdType point = 0; point < dye->GetNumberOfTuples(); ++point)
        {
          maximum = std::max(maximum, dye->GetComponent(point, 0));
        }
      }
    }

    for (int frame = 1; frame <= 60; ++frame)
    {
      const double time = 0.01 * frame;
      fem->UpdateTimeStep(time);
      output = vtkUnstructuredGrid::SafeDownCast(fem->GetOutputDataObject(0));
      Check(output != nullptr, "the P1 scheme produced no output");
      if (!output)
      {
        break;
      }
      vtkDataArray* dye = output->GetPointData()->GetArray("DyeConcentration");
      if (!dye)
      {
        Check(false, "the P1 solution disappeared");
        break;
      }
      double low  = dye->GetComponent(0, 0);
      double high = low;
      for (vtkIdType point = 1; point < dye->GetNumberOfTuples(); ++point)
      {
        const double value = dye->GetComponent(point, 0);
        low                = std::min(low, value);
        high               = std::max(high, value);
      }
      Check(low >= 0.0, "the P1 upwind update must stay non-negative");
      if (frame == 1)
      {
        Check(fem->GetCflLimitStep() > 0.0,
          "the P1 scheme must publish its Courant step");
      }
      Check(high <= maximum + 1e-12, "the P1 upwind update must not overshoot");

      // The flux form conserves the dual-volume integral: that is exactly the DyeTotal
      // the filter reports, and nothing has reached the open outlet in the first 20
      // frames.
      if (frame <= 20)
      {
        Check(std::abs(FieldValue(output, "DyeTotal") - total) <= 1e-4 * total,
          "the P1 scheme must be conservative on the dual volumes");
      }
      if (frame == 60)
      {
        const double travelled = valueCentroid(output) - startCentroid;
        Check(std::abs(travelled - 0.6) <= 0.08,
          "the P1 dye centroid must travel with the flow");
      }
    }
  }

  // The GPU path has to produce the same physics as the CPU path, not merely
  // something plausible: same bounds, same conservation, and the same field to
  // roundoff. Skipped (not failed) on a machine without an OpenCL device, which is
  // what a build machine usually is.
  {
    std::string device;
    if (!vtkSHYXDyeTransport::IsGpuAccelerationAvailable(&device))
    {
      std::cout << "  GPU check skipped: " << device << "\n";
    }
    else
    {
      std::cout << "  GPU check on: " << device << std::endl;
      auto configure = [&](vtkSHYXDyeTransport* filter, bool useGpu)
      {
        filter->SetInputData(grid);
        filter->SetTimeModeToStationary();
        filter->SetFrameCount(21);
        filter->SetTimeStep(0.01);
        // Continuous rather than a blob: this also exercises the injection kernel,
        // which the initial blob never reaches (it writes the host field directly).
        filter->SetSourceModeToContinuous();
        filter->SetInjectionRate(1e-3);
        filter->SetSourceCenter(0.05, 0.05, 0.1);
        filter->SetSourceRadius(0.11);
        filter->SetMaxCourant(0.9);
        filter->SetPointDyeArray(0); // the GPU test compares cells only
        filter->SetUseGPU(useGpu ? 1 : 0);
      };
      vtkNew<vtkSHYXDyeTransport> reference;
      vtkNew<vtkSHYXDyeTransport> accelerated;
      configure(reference, false);
      configure(accelerated, true);
      reference->UpdateTimeStep(0.0);
      accelerated->UpdateTimeStep(0.0);
      for (int frame = 1; frame <= 20; ++frame)
      {
        const double time = 0.01 * frame;
        reference->UpdateTimeStep(time);
        accelerated->UpdateTimeStep(time);
      }
      Check(reference->GetComputeBackend() == "CPU", "the CPU run must report the CPU backend");
      Check(accelerated->GetComputeBackend().rfind("OpenCL", 0) == 0,
        "the GPU run must report the OpenCL backend");

      auto* expected = vtkUnstructuredGrid::SafeDownCast(reference->GetOutputDataObject(0));
      auto* actual   = vtkUnstructuredGrid::SafeDownCast(accelerated->GetOutputDataObject(0));
      Check(expected != nullptr && actual != nullptr, "the comparison runs produced no output");
      if (expected && actual)
      {
        vtkDataArray* referenceDye = expected->GetCellData()->GetArray("DyeConcentration");
        vtkDataArray* actualDye    = actual->GetCellData()->GetArray("DyeConcentration");
        Check(referenceDye != nullptr && actualDye != nullptr,
          "both runs must produce the dye array");
        if (referenceDye && actualDye &&
          referenceDye->GetNumberOfTuples() == actualDye->GetNumberOfTuples())
        {
          double worst = 0.0;
          double scale = 0.0;
          for (vtkIdType cell = 0; cell < referenceDye->GetNumberOfTuples(); ++cell)
          {
            const double a = referenceDye->GetComponent(cell, 0);
            const double b = actualDye->GetComponent(cell, 0);
            worst = std::max(worst, std::abs(a - b));
            scale = std::max(scale, std::abs(a));
          }
          std::cout << "  GPU vs CPU max |diff| = " << worst << " at scale " << scale << std::endl;
          Check(scale > 0.0 && worst <= 1e-5 * scale,
            "the GPU path must agree with the CPU path to roundoff");
          const Sample gpuSample = Measure(actual, "DyeConcentration", 0.1);
          const Sample cpuSample = Measure(expected, "DyeConcentration", 0.1);
          Check(gpuSample.Minimum >= 0.0, "the GPU path must stay non-negative");
          Check(std::abs(gpuSample.Sum - cpuSample.Sum) <= 1e-4 * std::abs(cpuSample.Sum),
            "the GPU path must conserve like the CPU path");
          // A string array, so it has to be looked up as one: GetArray() downcasts
          // to vtkDataArray and would report every string array as missing.
          Check(actual->GetFieldData()->GetAbstractArray("ComputeBackend") != nullptr,
            "the backend that ran must be published on the output");
          // The flux rebuild runs on its own path: with a device present it has to be
          // the device that built it, otherwise this test would silently be comparing
          // two host builds.
          vtkAbstractArray* fluxBackend = actual->GetFieldData()->GetAbstractArray("FluxBackend");
          Check(fluxBackend != nullptr, "the flux rebuild backend must be published");
          if (auto* text = vtkStringArray::SafeDownCast(fluxBackend))
          {
            Check(text->GetValue(0).rfind("OpenCL", 0) == 0,
              "the device must rebuild the flux when it is available");
          }
        }
      }
    }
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
    Check(text.find("cfl limit cell=") != std::string::npos,
      "the log must record which cell sets the global time step");
    Check(text.find("velocity array=") != std::string::npos,
      "the log must record which array carried the velocity");
    Check(text.find("cache hit at=0.3") != std::string::npos,
      "revisiting a computed frame must come from the cache");
    Check(text.find("cache restore at=0.3") != std::string::npos,
      "a new time must resume from the closest earlier cached frame");
    Check(text.find("cache clear reason=budget") != std::string::npos,
      "lowering the budget to zero must be logged as a cache clear");
  }
  vespa::Log::ResetConfiguration();

  if (Failures == 0)
  {
    std::cout << "DyeTransport source validation passed" << std::endl;
    return EXIT_SUCCESS;
  }
  std::cerr << Failures << " check(s) failed\n";
  return EXIT_FAILURE;
}
