/**
 * @class   vtkSHYXDyeTransport
 * @brief   Conservative cell-centered dye transport on an unstructured volume mesh.
 *
 * Advects a passive scalar (dye / contrast agent) through a single-block
 * vtkUnstructuredGrid with a finite-volume upwind scheme driven by a cell- or
 * point-centered velocity array. The interior faces of the mesh are rebuilt once
 * per input geometry; every face carries an outward area vector for its owner
 * cell, so a face shared by two cells transports between exactly those two cells
 * and a wall face carries no flux at all. The scalar therefore cannot leave the
 * fluid domain except through a boundary face on which the flow is leaving, and
 * the update is bounded and conservative by construction rather than by clipping.
 *
 * The filter is a temporal source. A stationary input (no advertised time steps,
 * or a single frame) gets FrameCount synthesized time steps spaced TimeStep
 * seconds apart and the dye keeps advancing across them. A time-varying input is
 * passed through unchanged -- the advertised time steps are never widened, which
 * would corrupt the ParaView time keeper -- and the velocity is linearly
 * interpolated in time between the discrete input snapshots. OutputFrameCount
 * optionally resamples that grid to a chosen number of evenly spaced frames, and
 * FluxSamplesPerFrame caps how often the flux is rebuilt inside one input frame
 * interval (the cost knob for a long time-varying run).
 *
 * State is carried between updates: advancing forward integrates from the last
 * computed time, while a backward seek or any parameter change restarts from the
 * first output time and re-integrates.
 *
 * The per-substep face and cell loops run through vtkSMPTools. Each cell
 * accumulates from its own face list, so no shared write needs a lock and the
 * concentration field is independent of the thread count.
 *
 * Diagnostics land in the output field data: DyeTime, DyeTotal (in mesh volume
 * units) and MaxDivergenceError.
 *
 * @sa
 * vtkFTLEFilter vtkUnstructuredGridAlgorithm
 */

#ifndef vtkSHYXDyeTransport_h
#define vtkSHYXDyeTransport_h

#include "vtkSHYXDyeTransportModule.h"
#include "vtkUnstructuredGridAlgorithm.h"

#include <cstddef>
#include <limits>
#include <string>
#include <vector>

VTK_ABI_NAMESPACE_BEGIN

class vtkDataArray;

class VTKSHYXDYETRANSPORT_EXPORT vtkSHYXDyeTransport : public vtkUnstructuredGridAlgorithm
{
public:
  static vtkSHYXDyeTransport* New();
  vtkTypeMacro(vtkSHYXDyeTransport, vtkUnstructuredGridAlgorithm);
  void PrintSelf(ostream& os, vtkIndent indent) override;

  /// How the dye advances in time. There is no auto-detect: the input either drives the
  /// clock (Time Varying) or is frozen and the node synthesizes FrameCount steps
  /// (Stationary), and the panel only shows the properties that belong to the choice.
  enum TimeModeType
  {
    TIME_MODE_STATIONARY   = 1,
    TIME_MODE_TIME_VARYING = 2
  };

  enum SourceModeType
  {
    SOURCE_CONTINUOUS   = 0,
    SOURCE_BOLUS        = 1,
    SOURCE_INITIAL_BLOB = 2
  };

  enum PrecisionType
  {
    PRECISION_FLOAT32 = 0,
    PRECISION_FLOAT64 = 1
  };

  /// Where the unknowns live.
  enum SpatialSchemeType
  {
    /// Cell-centred finite volume: one unknown per cell, flux across the mesh faces.
    /// Output is a cell array (plus an optional point copy).
    SCHEME_CELL_FVM = 0,
    /// P1 finite element with lumped mass: one unknown per vertex, advected by upwind
    /// fluxes across the dual faces (the median dual of the mesh). The lumped mass
    /// matrix is diagonal -- each vertex's dual volume -- so a substep is the same
    /// explicit form as the finite-volume one, on roughly 1/5.6 of the unknowns of a
    /// tetrahedral mesh and with a Courant step that much larger. Output is a point
    /// array and nothing else: the solution *is* the vertex field.
    SCHEME_VERTEX_FEM = 1
  };

  /// Unknowns per cell (finite volume) or per vertex (P1 finite element). Changing it
  /// rebuilds the topology and restarts the integration -- it is a different
  /// discretisation, not a display option.
  vtkSetClampMacro(SpatialScheme, int, SCHEME_CELL_FVM, SCHEME_VERTEX_FEM);
  vtkGetMacro(SpatialScheme, int);
  void SetSpatialSchemeToCellFvm() { this->SetSpatialScheme(SCHEME_CELL_FVM); }
  void SetSpatialSchemeToVertexFem() { this->SetSpatialScheme(SCHEME_VERTEX_FEM); }
  /// True when the scheme keeps its unknowns on the mesh vertices.
  bool IsVertexCentred() const { return this->SpatialScheme == SCHEME_VERTEX_FEM; }

  /// Storage and arithmetic precision of the dye field. Float halves the working
  /// set (field, fluxes, velocity frames and frame cache) at the cost of roughly
  /// 1e-5 relative mass drift over a long run.
  vtkSetClampMacro(Precision, int, PRECISION_FLOAT32, PRECISION_FLOAT64);
  vtkGetMacro(Precision, int);
  void SetPrecisionToFloat32() { this->SetPrecision(PRECISION_FLOAT32); }
  void SetPrecisionToFloat64() { this->SetPrecision(PRECISION_FLOAT64); }

  vtkSetClampMacro(TimeMode, int, TIME_MODE_STATIONARY, TIME_MODE_TIME_VARYING);  vtkGetMacro(TimeMode, int);
  void SetTimeModeToStationary() { this->SetTimeMode(TIME_MODE_STATIONARY); }
  void SetTimeModeToTimeVarying() { this->SetTimeMode(TIME_MODE_TIME_VARYING); }

  /// 0-based index of the input time step whose velocity field a stationary run freezes.
  /// -1 keeps whichever slice the pipeline delivers (the first step of a loaded series).
  /// Ignored while Time Mode is Time Varying, where the input's own steps drive the run.
  /// This is what makes an upstream Extract Time Steps filter unnecessary when only one
  /// frame of a transient should drive the dye.
  vtkSetMacro(StationaryTimeIndex, int);
  vtkGetMacro(StationaryTimeIndex, int);

  /// Number of synthesized time steps for a stationary input. Ignored when the
  /// input advertises more than one time step.
  vtkSetClampMacro(FrameCount, int, 2, 100000);
  vtkGetMacro(FrameCount, int);

  /// Physical seconds between synthesized steps. Ignored for a time-varying input.
  vtkSetMacro(TimeStep, double);
  vtkGetMacro(TimeStep, double);

  /// Output frames for a time-varying input. 0 (the default) passes the input's own
  /// time steps through unchanged, which is what keeps the scene's aggregated time
  /// keeper and "Snap to TimeSteps" intact. A value of 2 or more instead advertises
  /// that many evenly spaced times over the same input range: a display and frame-cache
  /// granularity choice, not a physics one. Ignored while Time Mode is Stationary,
  /// where FrameCount already sets the grid.
  vtkSetClampMacro(OutputFrameCount, int, 0, 1000000);
  vtkGetMacro(OutputFrameCount, int);

  /// Upper bound on how many times the face-flux field is rebuilt inside one *input*
  /// velocity frame interval. The velocity is sampled and the flux rebuilt at most this
  /// many times between two input snapshots; inside each slice both are held. Below the
  /// substep count of the interval the slice is a few substeps wide, and a single flux
  /// rebuild then serves all of them, which is what makes a time-varying run cost about
  /// what a stationary one does. When the interval has fewer substeps than this, every
  /// substep rebuilds and the result is the exact per-substep interpolation.
  vtkSetClampMacro(FluxSamplesPerFrame, int, 1, 1000000);
  vtkGetMacro(FluxSamplesPerFrame, int);

  /// Number of flux rebuilds the last advance performed. Compare with the substep count
  /// it reports: the ratio is the saving FluxSamplesPerFrame bought on that interval.
  vtkGetMacro(FluxRebuilds, vtkIdType);

  /// The array the transport reads velocity from. Left empty, the filter finds one the
  /// way the streamline filters do: the active vectors first, then a 3-component array
  /// whose name reads like a velocity, then the first 3-component array on the input.
  /// Cell data wins between otherwise equal candidates. A name the current input does not
  /// carry falls back to that search instead of failing, so moving to another case does
  /// not need the panel touched. A name that *is* present must have exactly 3 components.
  vtkSetStringMacro(VelocityArrayName);
  vtkGetStringMacro(VelocityArrayName);

  vtkSetClampMacro(SourceMode, int, SOURCE_CONTINUOUS, SOURCE_INITIAL_BLOB);
  vtkGetMacro(SourceMode, int);
  void SetSourceModeToContinuous() { this->SetSourceMode(SOURCE_CONTINUOUS); }
  void SetSourceModeToBolus() { this->SetSourceMode(SOURCE_BOLUS); }
  void SetSourceModeToInitialBlob() { this->SetSourceMode(SOURCE_INITIAL_BLOB); }

  vtkSetVector3Macro(SourceCenter, double);
  vtkGetVector3Macro(SourceCenter, double);

  vtkSetMacro(SourceRadius, double);
  vtkGetMacro(SourceRadius, double);

  /// Client-side only: shows the interactive injection sphere in the render view.
  /// It never affects the transport, so changing it does not restart the calculation.
  vtkSetMacro(SourceWidgetVisible, int);
  vtkGetMacro(SourceWidgetVisible, int);

  /// Dye volume per second added inside the source region, in mesh volume units.
  vtkSetMacro(InjectionRate, double);
  vtkGetMacro(InjectionRate, double);

  /// Length of the injection window for the bolus source (physical seconds).
  vtkSetMacro(BolusDuration, double);
  vtkGetMacro(BolusDuration, double);

  /// On by default. Adds a point-data copy of the dye as <DyeArrayName>Point: the
  /// solve stays cell centred, this only gives a smooth field to contour or volume
  /// render. The copy is cached with the frame; turning it off saves about a fifth
  /// of the frame-cache memory. Toggling it never restarts the calculation.
  vtkSetMacro(PointDyeArray, int);
  vtkGetMacro(PointDyeArray, int);

  vtkSetStringMacro(DyeArrayName);
  vtkGetStringMacro(DyeArrayName);

  /// Largest accepted Courant number of the explicit upwind update.
  vtkSetClampMacro(MaxCourant, double, 1e-6, 1.0);
  vtkGetMacro(MaxCourant, double);

  /// Run the substep loop on the GPU when the machine has a usable one. Off by
  /// default: the CPU path stays the reference, and the two agree to roundoff rather
  /// than bitwise. The device keeps the topology, flux and both concentration buffers
  /// resident, so a substep is one kernel launch; the host copy is synced at the
  /// boundaries of an advance and at every frame the advance has to keep.
  vtkSetMacro(UseGPU, int);
  vtkGetMacro(UseGPU, int);
  void SetUseGPUBool(bool enabled) { this->SetUseGPU(enabled ? 1 : 0); }

  /// True when a GPU backend is usable here; `device` (optional) receives its name.
  /// The probe behind this is cached, so it is cheap to call from a panel or a test.
  static bool IsGpuAccelerationAvailable(std::string* device = nullptr);

  /// The backend the last execute actually used: "CPU" or "OpenCL: <device>". When
  /// GPU acceleration was requested but could not be used, the reason is appended.
  std::string GetComputeBackend() const;

  /// Safety valve: exceeding it fails instead of silently truncating the interval.
  vtkSetClampMacro(MaxSubSteps, int, 1, 100000000);
  vtkGetMacro(MaxSubSteps, int);

  /// Substep of the explicit update, in the time unit of the input. 0 (the default)
  /// takes the CFL choice: MaxCourant times the smallest cell volume per outflow flux.
  /// A positive value pins the step; one above the CFL limit is accepted and the log
  /// warns that the upwind update can overshoot there. The panel's refresh button
  /// resets it through the domain, i.e. to the exact CFL step the filter publishes.
  vtkSetClampMacro(Substep, double, 0.0, 1e9);
  vtkGetMacro(Substep, double);

  /// Smallest cell step (volume / outflow flux) of the last flux build, over the whole
  /// mesh and not a sample: the automatic choice multiplies it by MaxCourant. Published
  /// to the client so the Substep domain can offer it as the reference step.
  double GetCflLimitStep() const;

  /// Memory budget in MB for remembering computed frames. Revisiting a frame that
  /// is still cached costs nothing; 0 disables the cache.
  vtkSetClampMacro(CacheBudgetMB, double, 0.0, 1e9);
  vtkGetMacro(CacheBudgetMB, double);

  /// Total dye in the last computed output, in mesh volume units.
  vtkGetMacro(TotalDye, double);
  /// Largest concentration in the last output, and the cell carrying it. A value far
  /// above the injected level means the velocity field has a numerical sink there:
  /// the flux form only keeps the concentration bounded where the face fluxes sum to
  /// zero cell by cell, and a cell with net inflow lets the dye pile up.
  vtkGetMacro(DyeMax, double);
  vtkGetMacro(DyeMaxCell, vtkIdType);
  /// Largest |sum of face fluxes| / sum |face flux| over all cells in the last
  /// computed output. Nonzero means the supplied velocity is not discretely
  /// divergence free with respect to these faces.
  vtkGetMacro(MaxDivergenceError, double);

  /// Times currently held in the frame cache, ascending. This is what the panel
  /// timeline draws, and it is read through this method rather than through a
  /// vtkInformation key: a key has to be the *same instance* in the writer and the
  /// reader (vtkInformation maps keys by pointer), which two separately compiled
  /// modules cannot guarantee.
  void GetCachedFrameTimes(std::vector<double>& times) const;

  /// Bytes the frame cache is holding right now: one field copy per kept frame, plus
  /// that frame's point-data copy when it was stored with PointDyeArray on. This is
  /// what the panel shows against CacheBudgetMB, and the number the log prints as
  /// `cache store ... mb=`. 0 while the cache is empty or disabled. Read through a
  /// method for the same reason as the timeline: a vtkInformation key has to be the
  /// same instance on both sides, which two separately compiled modules cannot promise.
  std::size_t GetCachedFrameBytes() const;

  /// How the last execute was served: 0 integrated, 1 cache hit, 2 resumed from a
  /// cached frame.
  int GetCacheStatus() const;

protected:
  vtkSHYXDyeTransport();
  ~vtkSHYXDyeTransport() override;

  int RequestInformation(vtkInformation*, vtkInformationVector**, vtkInformationVector*) override;
  int RequestUpdateExtent(vtkInformation*, vtkInformationVector**, vtkInformationVector*) override;
  int RequestData(vtkInformation*, vtkInformationVector**, vtkInformationVector*) override;
  int FillInputPortInformation(int port, vtkInformation* info) override;

private:
  vtkSHYXDyeTransport(const vtkSHYXDyeTransport&) = delete;
  void operator=(const vtkSHYXDyeTransport&)      = delete;

  class Internals;
  Internals* Internal;

  bool   ValidateParameters();
  unsigned long long ParameterSignature() const;
  bool   ResolveTimeVarying(vtkInformation* inputInfo);
  double OutputStartTime(vtkInformation* inputInfo);
  /// Output times strictly inside (from, to), ascending: the frames an advance
  /// should snapshot on the way, so a later backward seek over them is free.
  void   CollectStoreTimes(vtkInformation* inputInfo, bool timeVarying, double from, double to);
  /// The grid advertised for a time-varying input: the input's own steps, or
  /// OutputFrameCount evenly spaced times over the same range. Sorted and unique.
  /// Returns false when the input advertises no time steps.
  bool   OutputTimeGrid(vtkInformation* inputInfo, std::vector<double>& times) const;
  bool   BuildTopology(vtkUnstructuredGrid* input);
  bool   BuildSourceRegion(vtkUnstructuredGrid* input);
  /// Replaces the cell-centred unknowns of the freshly built face topology with the
  /// vertex unknowns of the P1 scheme: dual volumes, one merged dual face per mesh edge,
  /// and the vertex-to-vertex CSR the substep loop walks. Called from BuildTopology when
  /// the scheme is FEM, using the face polygons it kept for this purpose.
  bool   BuildVertexTopology(const std::vector<double>& coordinates,
           const std::vector<vtkIdType>& faceVertexOffset,
           const std::vector<vtkIdType>& faceVertices);
  /// Vertex to incident cell, in CSR form, in ascending cell order. Built from the
  /// input's cells rather than from the face walk: a vertex that is never the smallest
  /// id of one of its faces would get no cells from that walk. Used by the point-data
  /// copy and, in the P1 scheme, to lump a cell-centred velocity onto the vertices.
  bool   BuildPointCells(vtkUnstructuredGrid* input);
  /// Volume / total face area of one cell: a length. Shared by the sampled median and
  /// the Courant report so both measure a cell the same way.
  double CellThickness(vtkIdType cellId) const;

  // The transported scalar, its fluxes and the carried state are stored in the
  // precision selected by Precision. Geometry, time and the Courant estimate stay
  // in double.
  //
  // Which array provided the velocity, and how it got chosen. `Guessed` says the filter
  // picked it itself, which is what to look at first when the dye goes the wrong way.
  struct VelocitySource
  {
    vtkDataArray* Array        = nullptr;
    bool          CellCentered = true;
    bool          Guessed      = false;
    /// VelocityArrayName was set, but this input does not carry it.
    bool          NameMissing  = false;
  };
  /// Resolves the velocity array for `input` and records the choice: it fills the
  /// field-data report, warns once per distinct stale array name and logs one line per
  /// change of resolution. Cheap (a handful of hash lookups), so it runs once per execute
  /// even when the execute only serves a cached frame and never reads the velocity.
  VelocitySource ResolveVelocityArray(vtkUnstructuredGrid* input);

  /// What a flux build measures, and everything the Courant / divergence report is
  /// built from. The host build feeds it from its entry walk and the device build from
  /// the three per-cell sums it reads back; both then go through the same aggregation
  /// and the same reporting, so the two paths cannot drift apart in what they publish.
  struct FluxReduction
  {
    double    Worst           = 0.0;
    vtkIdType SinkCell        = -1;
    double    SinkRelative    = 0.0;
    /// |sum| of the sink cell's fluxes, so the report can give its absolute inflow
    /// without the ordering pass having to keep a per-cell array.
    double    SinkSumAbs      = 0.0;
    vtkIdType ImbalancedCells = 0;
    double    CourantStep     = std::numeric_limits<double>::infinity();
    vtkIdType CourantCell     = -1;
    /// V / outflow and the cell thickness over a stride sample, for the median that
    /// says whether the limiting cell is one sliver or a whole region.
    std::vector<double> Steps;
    std::vector<double> Thicknesses;

    /// One cell of the per-cell pass: its outflow sum, the signed and absolute sums.
    void Add(vtkIdType cellId, double volume, double outFlux, double sum, double sumAbs);
    void PushSample(double step, double thickness)
    {
      this->Steps.push_back(step);
      this->Thicknesses.push_back(thickness);
    }
    /// Folds another thread's partial reduction into this one.
    void Merge(const FluxReduction& other);
  };

  template <typename Real>
  bool ExtractCellVelocity(vtkUnstructuredGrid* input, std::vector<Real>& velocity);
  /// The velocity of the unknowns: cell values for the finite-volume scheme, vertex
  /// values for the finite-element one (point-centred input used as it is, cell-centred
  /// input lumped onto the vertices by volume).
  template <typename Real>
  bool ExtractVelocity(vtkUnstructuredGrid* input, std::vector<Real>& velocity);
  template <typename Real>
  bool ExtractVertexVelocity(vtkUnstructuredGrid* input, std::vector<Real>& velocity,
    bool cellCentred, vtkDataArray* array);
  template <typename Real>
  bool SampleVelocity(double time, std::vector<Real>& velocity);
  template <typename Real>
  bool ComputeFlux(const std::vector<Real>& velocity);
  /// The P1 counterpart of ComputeFlux: one pass over the vertex-to-vertex entries, the
  /// flux of a dual face being `½(u_i + u_j)·S_ij` (or `u_i·S_ij` on the domain wall).
  /// No per-face array is involved -- a dual face belongs to exactly one pair.
  template <typename Real>
  bool ComputeFluxFem(const std::vector<Real>& velocity);
  /// Rebuilds the flux on the device from the resident geometry and the two velocity
  /// frames, then reports it through the same reduction the host build uses. Returns
  /// false when the device cannot do it, and the caller falls back to the host build;
  /// only a real device failure abandons the GPU.
  template <typename Real>
  bool ComputeFluxOnGpu(std::uint64_t velocitySignature, const std::vector<Real>& lower,
    const std::vector<Real>& upper, double alpha);
  /// CFL step, median, sink and Courant report from one reduction. `upper` is null when
  /// `lower` already holds the blended velocity field the flux was built from.
  template <typename Real>
  void FinishFluxBuild(const FluxReduction& reduction, const std::vector<Real>* lower,
    const std::vector<Real>* upper, double alpha);
  template <typename Real>
  double CourantLimit();
  template <typename Real>
  bool Advect(double dt);
  /// Concentration increment the source adds over `dt`, zero when it is off.
  double SourceIncrement(double time, double dt) const;
  template <typename Real>
  void InjectSource(double increment);
  /// Brings the device mirror up to date (topology, flux, state, source) and returns
  /// true when the substep can run there. Cheap when nothing changed.
  template <typename Real>
  bool PrepareGpu();
  /// Downloads the concentration after the device computed it.
  template <typename Real>
  bool SyncGpuToHost();
  void AbandonGpu(const std::string& reason);
  /// Average the cell values onto the mesh vertices (the point-data copy). Cheap to
  /// cache with the frame and too slow to redo on every cache hit.
  template <typename Real>
  void ComputePointValues(vtkUnstructuredGrid* input, const std::vector<Real>& concentration,
    std::vector<Real>& values) const;
  template <typename Real>
  bool Advance(vtkUnstructuredGrid* input, double from, double to);
  template <typename Real>
  int RequestDataImpl(vtkInformation*, vtkInformationVector**, vtkInformationVector*);
  template <typename Real>
  void ReportDiagnostics(vtkUnstructuredGrid* output, double time);
  /// Logs the cell that sets the global Courant step and how much it costs relative
  /// to a typical cell. A single sliver can make an otherwise healthy mesh need
  /// thousands of substeps per frame, and nothing in the result would say so.
  template <typename Real>
  void ReportCourantLimit();

  int    TimeMode            = TIME_MODE_STATIONARY;
  int    StationaryTimeIndex = -1;
  int    Precision           = PRECISION_FLOAT32;
  int    SpatialScheme       = SCHEME_CELL_FVM;
  int    FrameCount          = 60;
  double TimeStep            = 1.0 / 30.0;
  int    SourceMode          = SOURCE_CONTINUOUS;
  double SourceCenter[3]     = { 0.0, 0.0, 0.0 };
  double SourceRadius        = 2.0;
  int    SourceWidgetVisible = 1;
  int    PointDyeArray       = 1;
  double InjectionRate       = 1e-6;
  double BolusDuration       = 1.0;
  double MaxCourant          = 0.9;
  int    MaxSubSteps         = 200000;
  int    OutputFrameCount    = 0;
  int    FluxSamplesPerFrame = 8;
  vtkIdType FluxRebuilds     = 0;
  double Substep             = 0.0;
  int    UseGPU              = 1;
  double CacheBudgetMB       = 4096.0;
  double TotalDye            = 0.0;
  double DyeMax              = 0.0;
  vtkIdType DyeMaxCell       = -1;
  double MaxDivergenceError  = 0.0;
  char*  VelocityArrayName   = nullptr;
  char*  DyeArrayName        = nullptr;
};

VTK_ABI_NAMESPACE_END
#endif
