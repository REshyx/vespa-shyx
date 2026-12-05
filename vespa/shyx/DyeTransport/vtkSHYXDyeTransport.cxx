#include "vtkSHYXDyeTransport.h"
#include "vtkSHYXDyeGpuBackend.h"

#include "vespaLog.h"

#include "vtkAOSDataArrayTemplate.h"
#include "vtkCell.h"
#include "vtkCellArray.h"
#include "vtkCellData.h"
#include "vtkDataArray.h"
#include "vtkDoubleArray.h"
#include "vtkFieldData.h"
#include "vtkGenericCell.h"
#include "vtkIdList.h"
#include "vtkIdTypeArray.h"
#include "vtkInformation.h"
#include "vtkIntArray.h"
#include "vtkInformationVector.h"
#include "vtkNew.h"
#include "vtkObjectFactory.h"
#include "vtkPointData.h"
#include "vtkPoints.h"
#include "vtkSMPThreadLocal.h"
#include "vtkSMPThreadLocalObject.h"
#include "vtkSMPTools.h"
#include "vtkStreamingDemandDrivenPipeline.h"
#include "vtkStringArray.h"
#include "vtkUnstructuredGrid.h"
#include "vtkUnsignedCharArray.h"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <iomanip>
#include <limits>
#include <locale>
#include <memory>
#include <numeric>
#include <sstream>
#include <string>
#include <type_traits>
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

/// A cell-to-face entry names the face the cell reaches through and whether the cell
/// owns it (i.e. the face's area vector points out of the cell). Packing the direction
/// into the id costs nothing and removes a random 56-byte FaceRecord read per entry
/// from the two passes that build the flux: on a 6M-cell mesh those two passes are most
/// of a time-varying run, because the flux is rebuilt once per velocity sample while a
/// substep is two orders of magnitude cheaper.
inline int EncodeCellFace(vtkIdType face, bool owner)
{
  return owner ? static_cast<int>(face) : -static_cast<int>(face) - 1;
}
/// Face id of a cell-to-face entry, without the direction bit.
inline int FaceOfCellFace(int entry)
{
  return entry >= 0 ? entry : -entry - 1;
}
/// True when the cell owns the face, so the face's area vector points out of it.
inline bool OwnsCellFace(int entry)
{
  return entry >= 0;
}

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

/// The handful of ways solvers and readers name a velocity field: U (OpenFOAM),
/// V (Fluent), velocity / Velocity (CGNS, EnSight, most VTK writers). Only ever a
/// tiebreak against other 3-component arrays, so a miss costs nothing but a slightly
/// less lucky guess.
bool LooksLikeVelocityName(const char* name)
{
  if (!name || name[0] == '\0')
  {
    return false;
  }
  std::string lower(name);
  for (char& c : lower)
  {
    c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  }
  for (const char* candidate : { "u", "v", "vel", "velocity", "vectors" })
  {
    if (lower == candidate)
    {
      return true;
    }
  }
  return lower.rfind("velocity", 0) == 0;
}

/// A 3-component array under `attributes` whose name reads like a velocity, or nullptr.
vtkDataArray* FindNamedVelocity(vtkDataSetAttributes* attributes)
{
  const int count = attributes->GetNumberOfArrays();
  for (int index = 0; index < count; ++index)
  {
    vtkDataArray* array = attributes->GetArray(index);
    if (array && array->GetNumberOfComponents() == 3 && LooksLikeVelocityName(array->GetName()))
    {
      return array;
    }
  }
  return nullptr;
}

/// First 3-component array under `attributes` in the order the input stores them, or
/// nullptr. The only candidate is the velocity by elimination; several make it a bet.
vtkDataArray* FindTripleArray(vtkDataSetAttributes* attributes)
{
  const int count = attributes->GetNumberOfArrays();
  for (int index = 0; index < count; ++index)
  {
    vtkDataArray* array = attributes->GetArray(index);
    if (array && array->GetNumberOfComponents() == 3)
    {
      return array;
    }
  }
  return nullptr;
}


/// Signature of the mesh content actually used by the solver. Upstream filters may
/// republish the same geometry with new timestamps on every execute (a resample or
/// reader rewrite bumps the points/cells MTime without changing anything), and
/// keying a rebuild on MTime then discards the face topology and the frame cache
/// on every time step. Sampling the connectivity keeps a rebuild tied to a real
/// change at negligible cost.
unsigned long long ContentSignature(vtkUnstructuredGrid* input)
{
  std::uint64_t hash = 1469598103934665603ull;
  auto          mixBits = [&hash](std::uint64_t bits)
  {
    hash ^= bits;
    hash *= 1099511628211ull;
  };
  auto mixDouble = [&mixBits](double value)
  {
    std::uint64_t bits = 0;
    std::memcpy(&bits, &value, sizeof(bits));
    mixBits(bits);
  };

  const vtkIdType cells = input->GetNumberOfCells();
  mixBits(static_cast<std::uint64_t>(cells));
  mixBits(static_cast<std::uint64_t>(input->GetNumberOfPoints()));
  if (cells <= 0)
  {
    return static_cast<unsigned long long>(hash);
  }

  const vtkIdType samples = std::min<vtkIdType>(cells, 32);
  const vtkIdType stride  = std::max<vtkIdType>(1, cells / samples);
  vtkNew<vtkGenericCell> cell;
  for (vtkIdType cellId = 0; cellId < cells; cellId += stride)
  {
    input->GetCell(cellId, cell);
    const vtkIdType count = cell->GetNumberOfPoints();
    mixBits(static_cast<std::uint64_t>(count));
    for (vtkIdType k = 0; k < count; ++k)
    {
      const vtkIdType pointId = cell->GetPointId(k);
      mixBits(static_cast<std::uint64_t>(pointId));
      double coordinates[3];
      input->GetPoint(pointId, coordinates);
      mixDouble(coordinates[0]);
      mixDouble(coordinates[1]);
      mixDouble(coordinates[2]);
    }
  }
  return static_cast<unsigned long long>(hash);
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
  unsigned long long      TopologySignature = 0;
  int                     TopologyPrecision = -1;
  /// Scheme the resident topology was built for: the two schemes share the mesh but not
  /// the unknowns, so switching has to rebuild even though the geometry is unchanged.
  int                     TopologyScheme = -1;
  /// One CFL warning per offending cell: the limiting cell is usually a property of
  /// the mesh, so repeating it on every execute of a time-varying input would only
  /// bury the log. A different cell, or a much larger ratio, warns again.
  bool                    CourantReported   = false;
  vtkIdType               CourantWarnedCell  = -1;
  double                  CourantWarnedRatio = 0.0;
  /// What the last written CFL report said, so a time-varying run (a flux rebuild per
  /// substep) does not repeat the same 14 lines into the log over and over.
  vtkIdType               CourantReportedCell  = -1;
  double                  CourantReportedRatio = 0.0;

  /// The largest flux imbalance in the mesh. A cell with net inflow is where the
  /// update stops being a convex combination, so it is also where dye piles up; the
  /// coordinates let the patch be found in the view.
  vtkIdType SinkCell        = -1;
  double    SinkNet         = 0.0;
  double    SinkRelative    = 0.0;
  double    SinkAmplification = 0.0;
  vtkIdType ImbalancedCells = 0;
  vtkIdType               NumCells          = 0;
  std::vector<double>     CellCenter; // 3 * NumCells, mesh units
  std::vector<double>     CellVolume; // NumCells, mesh units^3
  std::vector<FaceRecord> Faces;
  std::vector<vtkIdType>  CellFaceOffset; // NumCells + 1
  std::vector<int>        CellFaces;
  std::vector<int>        CellFaceNeighbour; // per CSR entry, -1 on a boundary
  /// Vertex to incident cell, in CSR form, in increasing cell order. Only the
  /// point-data copy uses it: it turns that average from a scatter over the cells
  /// (single threaded, because two cells write the same vertex) into a gather over
  /// the vertices. Costs one int per cell-vertex incidence. The P1 scheme also uses it
  /// to lump a cell-centred velocity onto the vertices.
  std::vector<vtkIdType> PointCellOffset; // NumPoints + 1
  std::vector<int>       PointCells;
  /// P1 scheme only: the signed area vector of each dual face, outward from the entry's
  /// own vertex (3 floats per cell-to-vertex entry). The finite-volume scheme keeps the
  /// same information in its FaceRecord instead.
  std::vector<float> EntryArea;
  /// P1 scheme only: the primal cell volumes, kept because a cell-centred velocity is
  /// lumped onto the vertices by volume and the dual volumes replaced CellVolume.
  std::vector<double> PrimalCellVolume;
  /// Volume the dual cells add up to, for the topology log: it has to equal the mesh
  /// volume, which is the cheapest check that the dual decomposition is right.
  double VertexVolume = 0.0;

  // Source region, rebuilt on reset.
  std::vector<int> SourceCells;
  double           SourceVolume = 0.0;

  // Optional GPU mirror of the substep loop. The counters say when the device copy
  // of the flux, the source region or the state is stale; the backend itself only
  // compares sizes, which cannot see a new mesh with the same cell count.
  std::unique_ptr<vespa::DyeGpuBackend> Gpu;
  bool          GpuFailed        = false; // do not retry until the next rebuild
  bool          GpuStateOnDevice = false; // the device holds the newest concentration
  std::string   GpuMessage;               // why it is not in use, logged once
  unsigned long long FluxEpoch      = 0;
  unsigned long long SourceEpoch    = 0;
  unsigned long long GpuFluxEpoch   = 0;
  unsigned long long GpuSourceEpoch = 0;
  /// Bumped whenever the collected velocity frames change, so the device knows its
  /// copy of the two frames that bracket the interval is stale.
  unsigned long long FramesEpoch = 0;
  /// Readback of the device flux rebuild: three planes (outflow, signed sum, absolute
  /// sum) in one float buffer, so it costs one blocking read rather than three and half
  /// the bytes.
  std::vector<float> GpuSums;
  /// Backend of the last execute, for the field-data report and the tests.
  std::string LastBackend = "CPU";
  /// Where the last flux rebuild ran: "CPU" or "OpenCL: <device>". The rebuild and the
  /// substep loop are separate paths and the rebuild is the expensive one on a
  /// time-varying run, so which of them did it is worth publishing.
  std::string LastFluxBackend = "CPU";

  /// Velocity array the last resolution settled on, whether the filter picked it
  /// itself, and where it lives. Reported as field data: a guessed array is the usual
  /// reason the dye travels the wrong way, and nothing else on the output says so.
  std::string LastVelocityArray;
  int         LastVelocityArrayAuto = 0;
  /// One warning per distinct stale array name, one log line per resolution change:
  /// repeating either on every executed frame would bury the rest of the log.
  std::string VelocityNameWarned;
  std::string VelocityResolutionLogged;

  // Temporal collection across CONTINUE_EXECUTING re-entries.
  bool                Collecting      = false;
  bool                HadUpdateTime   = false;
  double              SavedUpdateTime = 0.0;
  std::vector<double> RequestedTimes;
  std::size_t         CollectedFrames = 0;

  /// The input time step a stationary run pinned through StationaryTimeIndex, for the
  /// log: without it the panel gives no sign of which frame supplied the velocity.
  double FrozenInputTime      = 0.0;
  bool   FrozenInputTimeValid = false;

  // Plan agreed between RequestUpdateExtent and RequestData.
  bool   PlanValid   = false;
  bool   PlanReset   = false;
  bool   PlanAdvance = false;
  double PlanFrom    = 0.0;
  double PlanTo      = 0.0;

  // How this execute was served: 0 integrated, 1 cache hit, 2 resumed from cache.
  int CacheServing = 0;

  // Output times the current advance snapshots as it passes them (ascending), the
  // next one to take, and the budget those snapshots share with the endpoint frame.
  std::vector<double> StoreTimes;
  std::size_t         StoreNext        = 0;
  std::size_t         StoreBudgetBytes = 0;

  // Hash of the parameter values that affect the result. Comparing this instead of
  // GetMTime() keeps the cache alive when the pipeline merely re-pushes or re-runs
  // without changing any value.
  unsigned long long StateSignature = 0;

  // Dye state carried between updates.
  bool          StateValid = false;
  double        StateTime  = 0.0;
  unsigned long StateMTime = 0;

  // Everything whose precision follows Precision: the field itself, its fluxes,
  // the velocity snapshots and the frame cache. Only one of the two instances is
  // ever allocated, so the other costs nothing.
  template <typename Real>
  struct Field
  {
    struct Frame
    {
      double            Time = 0.0;
      std::vector<Real> CellVelocity;
    };
    struct Cached
    {
      double            Time = 0.0;
      std::vector<Real> Concentration;
      /// Point-data copy of Concentration. Empty when the frame was stored with
      /// PointDyeArray off; such a frame still serves its cells and only has to
      /// rebuild the point average.
      std::vector<Real> PointConcentration;
      std::size_t       Bytes = 0;
    };

    std::vector<Real> Concentration;
    std::vector<Real> Rhs;
    std::vector<Real> Flux;         // per face
    std::vector<Real> CellFaceFlux; // outward flux per CSR entry
    std::vector<Real> OutFlux;
    std::vector<Real> Blended;
    // Flux and Courant step of the current velocity, reused by every substep while
    // the velocity stays the same (that is the whole stationary case).
    bool                FluxValid   = false;
    /// The current flux lives only on the device, so the host has none to advect with.
    /// Set by the device rebuild, cleared by the host build and by Allocate.
    bool                FluxOnDevice = false;
    double              CourantStep = 0.0;
    // What the Courant step looks like away from its minimum: the median over a
    // stride sample of the cells, and the geometry of the limiting cell. Written by
    // ComputeFlux and reported by ReportCourantLimit; they never feed the update.
    double              CourantMedian          = 0.0;
    double              CourantMedianThickness = 0.0;
    double              CourantThickness       = 0.0;
    double              CourantVolume          = 0.0;
    double              CourantSpeed           = 0.0;
    double              CourantOutFlux         = 0.0;
    vtkIdType           CourantCell            = -1;
    /// The worst few cells, so the report can say whether the step is held hostage by
    /// one cell or by a region: removing one cell and remeshing a region are
    /// different jobs. `CourantTight*` counts how many cells sit within 2x / 10x /
    /// 100x of the limit, which is what decides between them.
    struct Limiter
    {
      vtkIdType Cell      = -1;
      double    Step      = 0.0;
      double    Thickness = 0.0;
      double    Speed     = 0.0;
    };
    std::vector<Limiter> CourantWorst;
    vtkIdType            CourantTight2   = 0;
    vtkIdType            CourantTight10  = 0;
    vtkIdType            CourantTight100 = 0;
    std::vector<Frame>  Frames;
    std::vector<Cached> Cache;
    std::size_t         CacheBytes = 0;
    /// `faces` is the face count, `entries` the cell-to-face CSR length. Both are
    /// allocated here rather than lazily so the device mirror has them even when the
    /// flux is only ever built on the device.
    void Allocate(vtkIdType cells, std::size_t faces, std::size_t entries)
    {
      this->Concentration.assign(static_cast<size_t>(cells), Real(0));
      this->Rhs.assign(static_cast<size_t>(cells), Real(0));
      this->OutFlux.assign(static_cast<size_t>(cells), Real(0));
      this->Blended.assign(static_cast<size_t>(cells) * 3, Real(0));
      this->Flux.assign(faces, Real(0));
      this->CellFaceFlux.assign(entries, Real(0));
      this->FluxValid    = false;
      this->FluxOnDevice = false;
      this->CourantStep  = 0.0;
      this->Frames.clear();
      this->ClearCache();
    }

    void ClearCache()
    {
      this->Cache.clear();
      this->CacheBytes = 0;
    }

    const Cached* FindExact(double time) const
    {
      const double tolerance = 1e-9 * std::max(1.0, std::abs(time));
      for (const Cached& frame : this->Cache)
      {
        if (std::abs(frame.Time - time) <= tolerance)
        {
          return &frame;
        }
      }
      return nullptr;
    }

    const Cached* FindAtOrBelow(double time) const
    {
      const Cached* best = nullptr;
      for (const Cached& frame : this->Cache)
      {
        if (frame.Time <= time && (!best || frame.Time > best->Time))
        {
          best = &frame;
        }
      }
      return best;
    }

    void StoreFrame(double time, const std::vector<Real>& concentration, std::size_t budgetBytes,
      const std::vector<Real>* pointValues = nullptr)
    {
      const std::size_t frameBytes = concentration.size() * sizeof(Real) +
        (pointValues ? pointValues->size() * sizeof(Real) : 0);
      if (budgetBytes == 0 || frameBytes == 0 || frameBytes > budgetBytes)
      {
        // Nothing can be kept under this budget, so drop what is held instead of
        // freezing it: a budget lowered below one frame has to shrink the cache, and
        // the eviction below never runs because the incoming frame cannot be stored.
        this->ClearCache();
        return;
      }
      if (this->FindExact(time))
      {
        // Already held. Re-storing it would only add a duplicate the lookup then has
        // to skip, and would churn the budget for nothing.
        return;
      }
      // Oldest first: the expensive restarts are the late frames, and an early
      // frame only needs a short forward run from the initial state.
      while (!this->Cache.empty() && this->CacheBytes + frameBytes > budgetBytes)
      {
        this->CacheBytes -= this->Cache.front().Bytes;
        this->Cache.erase(this->Cache.begin());
      }
      Cached frame;
      frame.Time          = time;
      frame.Concentration = concentration;
      if (pointValues)
      {
        frame.PointConcentration = *pointValues;
      }
      frame.Bytes = frameBytes;
      this->Cache.push_back(std::move(frame));
      this->CacheBytes += frameBytes;
    }
  };

  Field<float>  Float;
  Field<double> Double;

  // Exact whole-mesh smallest cell step of the last flux build. The Substep domain
  // resets to it, so the panel can follow the mesh instead of asking the user to guess
  // a number.
  double CflLimit = 0.0;

  // Picks the allocated field for Real. Defined here so the member templates can
  // stay type agnostic.
  template <typename Real>
  struct Select
  {
    static auto& Get(Internals& state)
    {
      if constexpr (std::is_same_v<Real, float>)
      {
        return state.Float;
      }
      else
      {
        return state.Double;
      }
    }
  };

  void ClearCollection()
  {
    this->Collecting      = false;
    this->CollectedFrames = 0;
    this->RequestedTimes.clear();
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
  os << indent << "Spatial Scheme: " << this->SpatialScheme << "\n";
  os << indent << "Stationary Time Index: " << this->StationaryTimeIndex << "\n";
  os << indent << "Frame Count: " << this->FrameCount << "\n";
  os << indent << "Time Step: " << this->TimeStep << "\n";
  os << indent << "Output Frame Count: " << this->OutputFrameCount << "\n";
  os << indent << "Flux Samples Per Frame: " << this->FluxSamplesPerFrame << "\n";
  os << indent << "Flux Rebuilds: " << this->FluxRebuilds << "\n";
  os << indent << "Source Mode: " << this->SourceMode << "\n";
  os << indent << "Source Center: " << this->SourceCenter[0] << " " << this->SourceCenter[1] << " "
     << this->SourceCenter[2] << "\n";
  os << indent << "Source Radius: " << this->SourceRadius << "\n";
  os << indent << "Injection Rate: " << this->InjectionRate << "\n";
  os << indent << "Bolus Duration: " << this->BolusDuration << "\n";
  os << indent << "Max Courant: " << this->MaxCourant << "\n";
  os << indent << "Max Sub Steps: " << this->MaxSubSteps << "\n";
  os << indent << "Substep: " << this->Substep << "\n";

  os << indent << "Dye Array Name: " << (this->DyeArrayName ? this->DyeArrayName : "(none)")
     << "\n";
  os << indent
     << "Velocity Array Name: "
     << (this->VelocityArrayName ? this->VelocityArrayName : "(auto-detect)") << "\n";
}

//------------------------------------------------------------------------------
unsigned long long vtkSHYXDyeTransport::ParameterSignature() const
{
  std::uint64_t hash = 1469598103934665603ull;
  auto mixBits = [&hash](std::uint64_t bits)
  {
    hash ^= bits;
    hash *= 1099511628211ull;
  };
  auto mixDouble = [&mixBits](double value)
  {
    std::uint64_t bits = 0;
    std::memcpy(&bits, &value, sizeof(bits));
    mixBits(bits);
  };
  auto mixInt = [&mixBits](long long value) { mixBits(static_cast<std::uint64_t>(value)); };
  auto mixText = [&mixBits](const char* text)
  {
    for (const char* p = text; p && *p; ++p)
    {
      mixBits(static_cast<std::uint64_t>(static_cast<unsigned char>(*p)));
    }
  };

  // CacheBudgetMB is intentionally absent: changing the budget must not restart
  // the physics, it only changes how many frames are retained.
  mixInt(this->TimeMode);
  mixInt(this->StationaryTimeIndex);
  mixDouble(this->Substep);
  mixInt(this->Precision);
  // A different discretisation is a different set of unknowns: nothing of the old field
  // or its cached frames may survive the switch.
  mixInt(this->SpatialScheme);
  mixInt(this->SourceMode);
  mixInt(this->FrameCount);
  // Both change the numbers this node produces, so they belong in the signature: editing
  // either one has to restart the integration rather than mix two samplings in one field.
  mixInt(this->OutputFrameCount);
  mixInt(this->FluxSamplesPerFrame);
  mixInt(this->MaxSubSteps);
  mixDouble(this->TimeStep);
  mixDouble(this->SourceCenter[0]);
  mixDouble(this->SourceCenter[1]);
  mixDouble(this->SourceCenter[2]);
  mixDouble(this->SourceRadius);
  mixDouble(this->InjectionRate);
  mixDouble(this->BolusDuration);
  mixDouble(this->MaxCourant);

  mixText(this->VelocityArrayName);
  mixText(this->DyeArrayName);
  return static_cast<unsigned long long>(hash);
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
  if (!std::isfinite(this->Substep) || this->Substep < 0.0)
  {
    vtkErrorMacro("Substep must be finite and non-negative; 0 means the CFL choice.");
    return false;
  }
  if (this->OutputFrameCount == 1)
  {
    vtkErrorMacro("OutputFrameCount must be 0 (follow the input) or at least 2; a single "
                  "output frame cannot describe an interval.");
    return false;
  }
  if (this->FluxSamplesPerFrame < 1)
  {
    vtkErrorMacro("FluxSamplesPerFrame must be at least 1.");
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
  if (this->TimeMode == TIME_MODE_STATIONARY)
  {
    // The input is frozen and the dye advances over the node's own time steps.
    return false;
  }

  const int stepCount =
    inputInfo ? inputInfo->Length(vtkStreamingDemandDrivenPipeline::TIME_STEPS()) : 0;
  if (inputInfo && stepCount == 0 &&
    inputInfo->Has(vtkStreamingDemandDrivenPipeline::TIME_RANGE()))
  {
    const double* range = inputInfo->Get(vtkStreamingDemandDrivenPipeline::TIME_RANGE());
    if (range[0] != range[1])
    {
      // Time Varying was chosen explicitly, so a reader that only offers a continuous
      // range cannot be papered over with synthesized steps.
      vtkErrorMacro("A continuous TIME_RANGE without discrete TIME_STEPS is not supported. Load a "
                    "dataset with explicit time steps.");
    }
  }
  if (stepCount <= 1)
  {
    // A static input cannot drive a time-varying advection; fall back to the synthesized
    // steps instead of failing the pipeline on every update.
    return false;
  }
  return true;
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
bool vtkSHYXDyeTransport::OutputTimeGrid(
  vtkInformation* inputInfo, std::vector<double>& times) const
{
  times.clear();
  if (!inputInfo)
  {
    return false;
  }
  const int count = inputInfo->Length(vtkStreamingDemandDrivenPipeline::TIME_STEPS());
  if (count <= 0)
  {
    return false;
  }
  const double* values = inputInfo->Get(vtkStreamingDemandDrivenPipeline::TIME_STEPS());
  double        first  = values[0];
  double        last   = values[0];
  for (int i = 1; i < count; ++i)
  {
    first = std::min(first, values[i]);
    last  = std::max(last, values[i]);
  }
  if (this->OutputFrameCount >= 2)
  {
    const int frames = this->OutputFrameCount;
    times.resize(static_cast<std::size_t>(frames));
    for (int i = 0; i < frames; ++i)
    {
      times[static_cast<std::size_t>(i)] =
        first + (last - first) * static_cast<double>(i) / static_cast<double>(frames - 1);
    }
    // The endpoints stay the input's own range rather than a rounding of it: the
    // interval check in RequestUpdateExtent compares a requested time against exactly
    // these values.
    times.front() = first;
    times.back()  = last;
    return true;
  }
  times.assign(values, values + count);
  std::sort(times.begin(), times.end());
  times.erase(std::unique(times.begin(), times.end()), times.end());
  return true;
}

//------------------------------------------------------------------------------
void vtkSHYXDyeTransport::CollectStoreTimes(
  vtkInformation* inputInfo, bool timeVarying, double from, double to)
{
  Internals& state = *this->Internal;
  state.StoreTimes.clear();
  state.StoreNext = 0;
  if (!(to > from))
  {
    return;
  }

  // Only frames strictly between the endpoints: the one at `from` is already in the
  // cache (or is the state we start from) and `to` is stored by the caller.
  const double tolerance = TimeTolerance(from, to);
  auto         keep      = [&](double time)
  {
    if (time > from + tolerance && time < to - tolerance)
    {
      state.StoreTimes.push_back(time);
    }
  };

  if (timeVarying)
  {
    // The advertised grid, which is the input's own steps unless OutputFrameCount asked
    // for a different set of output frames.
    std::vector<double> times;
    if (this->OutputTimeGrid(inputInfo, times) && times.size() > 1)
    {
      for (const double time : times)
      {
        keep(time);
      }
      return;
    }
  }

  // Stationary: the advertised grid is TimeStep * i for i in [0, FrameCount).
  const double step = this->TimeStep;
  if (!(step > 0.0))
  {
    return;
  }
  const long long frames = std::max(this->FrameCount, 2);
  // The 1e-6 nudge keeps an endpoint that sits exactly on the grid on the side that
  // excludes it, whichever way the division rounds.
  const long long first = static_cast<long long>(std::floor(from / step + 1e-6)) + 1;
  const long long last  = static_cast<long long>(std::ceil(to / step - 1e-6)) - 1;
  for (long long i = std::max<long long>(first, 1); i <= std::min<long long>(last, frames - 1);
       ++i)
  {
    keep(step * static_cast<double>(i));
  }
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

  if (this->Internal->Run)
  {
    this->Internal->Run->Write("request information");
  }
  this->Internal->ClearCollection();
  this->Internal->PlanValid = false;

  outputInfo->Remove(vtkStreamingDemandDrivenPipeline::TIME_STEPS());
  outputInfo->Remove(vtkStreamingDemandDrivenPipeline::TIME_RANGE());

  if (this->ResolveTimeVarying(inputInfo))
  {
    // Pass the input time steps through untouched unless OutputFrameCount asks for a
    // different grid. Widening the set silently would poison the time keeper aggregated
    // from every registered source and break "Snap to TimeSteps" for the rest of the
    // scene, so the resampling is an explicit, off-by-default choice.
    std::vector<double> times;
    if (this->OutputTimeGrid(inputInfo, times))
    {
      outputInfo->Set(vtkStreamingDemandDrivenPipeline::TIME_STEPS(), times.data(),
        static_cast<int>(times.size()));
      const double range[2] = { times.front(), times.back() };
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
  if (state.Run)
  {
    state.Run->Write("request update extent collecting=" + Num(state.Collecting ? 1 : 0) +
      " collected=" + Num(state.CollectedFrames));
  }
  if (!this->ValidateParameters())
  {
    state.PlanValid = false;
    return 0;
  }

  // Stationary: optionally freeze the velocity field at one chosen input time step
  // instead of whatever slice the pipeline happens to deliver. The request is constant,
  // so the reader executes once and keeps that frame; an upstream Extract Time Steps
  // filter is then unnecessary.
  if (this->TimeMode == TIME_MODE_STATIONARY && this->StationaryTimeIndex >= 0)
  {
    const int count = inputInfo->Length(vtkStreamingDemandDrivenPipeline::TIME_STEPS());
    if (count > 0)
    {
      if (this->StationaryTimeIndex >= count)
      {
        vtkErrorMacro("Freeze At Time Step is " << this->StationaryTimeIndex
                                                << " but the input has only " << count
                                                << " time steps (0-based indices, so the last is "
                                                << count - 1 << ").");
        state.PlanValid = false;
        return 0;
      }
      const double* values = inputInfo->Get(vtkStreamingDemandDrivenPipeline::TIME_STEPS());
      inputInfo->Set(vtkStreamingDemandDrivenPipeline::UPDATE_TIME_STEP(),
        values[this->StationaryTimeIndex]);
      state.FrozenInputTime      = values[this->StationaryTimeIndex];
      state.FrozenInputTimeValid = true;
    }
  }
  else
  {
    state.FrozenInputTimeValid = false;
  }

  if (!state.Collecting)
  {
    const bool   timeVarying = this->ResolveTimeVarying(inputInfo);
    const double start       = this->OutputStartTime(inputInfo);
    const double to          = outputInfo->Has(vtkStreamingDemandDrivenPipeline::UPDATE_TIME_STEP())
               ? outputInfo->Get(vtkStreamingDemandDrivenPipeline::UPDATE_TIME_STEP())
               : start;

    const double tolerance = TimeTolerance(to, state.StateTime);
    // GetMTime() is not usable here: ParaView bumps it on every pipeline run, which
    // would restart the integration on each time step. The parameter signature only
    // changes when a value actually changes.
    const bool reset = !state.StateValid ||
      state.StateSignature != this->ParameterSignature() || to < state.StateTime - tolerance;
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
      // A frame the cache already holds is served by RequestData without touching the
      // input. Collecting for it would cost one velocity extraction per execute and, worse,
      // leave a snapshot behind that the next advance has to get past.
      const bool cached = this->Internal->Float.FindExact(to) != nullptr ||
        this->Internal->Double.FindExact(to) != nullptr;
      if (cached)
      {
        return 1;
      }

      state.RequestedTimes.assign(first, last + 1);
      state.CollectedFrames = 0;
      state.HadUpdateTime   = inputInfo->Has(vtkStreamingDemandDrivenPipeline::UPDATE_TIME_STEP());
      if (state.HadUpdateTime)
      {
        state.SavedUpdateTime =
          inputInfo->Get(vtkStreamingDemandDrivenPipeline::UPDATE_TIME_STEP());
      }
      state.Collecting = true;
    }
  }

  if (state.Collecting && state.CollectedFrames < state.RequestedTimes.size())
  {
    if (state.Run)
    {
      // Proves the executive came back for the next snapshot, and which input time it is
      // about to be asked for.
      state.Run->Write("collect request input_time=" +
        Num(state.RequestedTimes[state.CollectedFrames]) + " frame=" +
        Num(state.CollectedFrames + 1));
    }
    inputInfo->Set(vtkStreamingDemandDrivenPipeline::UPDATE_TIME_STEP(),
      state.RequestedTimes[state.CollectedFrames]);
  }
  return 1;
}

//------------------------------------------------------------------------------
int vtkSHYXDyeTransport::RequestData(
  vtkInformation* request, vtkInformationVector** inputVector, vtkInformationVector* outputVector)
{
  // A cache hit performs no advance, so the counter has to start at zero here rather
  // than carry the previous interval's number into this report.
  this->FluxRebuilds = 0;
  if (this->Precision == PRECISION_FLOAT32)
  {
    return this->RequestDataImpl<float>(request, inputVector, outputVector);
  }
  return this->RequestDataImpl<double>(request, inputVector, outputVector);
}

//------------------------------------------------------------------------------
template <typename Real>
int vtkSHYXDyeTransport::RequestDataImpl(
  vtkInformation* request, vtkInformationVector** inputVector, vtkInformationVector* outputVector)
{
  vtkInformation*      inputInfo  = inputVector[0]->GetInformationObject(0);
  vtkUnstructuredGrid* input      = vtkUnstructuredGrid::GetData(inputVector[0], 0);
  vtkUnstructuredGrid* output     = vtkUnstructuredGrid::GetData(outputVector, 0);
  Internals&           state      = *this->Internal;
  auto&                field      = Internals::Select<Real>::Get(state);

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

  // Resolve the velocity before anything else. The first execute of a stationary input and
  // every cached one never read it, and the field-data report would otherwise name no
  // array at exactly the frames a user looks at first.
  this->ResolveVelocityArray(input);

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
    std::string request = "request time=" + Num(state.PlanTo) + " from=" + Num(state.PlanFrom) +
      " advance=" + (state.PlanAdvance ? "1" : "0") + " reset=" + (state.PlanReset ? "1" : "0") +
      " time_varying=" + (timeVarying ? "1" : "0") +
      " collecting=" + (state.Collecting ? "1" : "0");
    if (state.FrozenInputTimeValid)
    {
      // Which input frame a stationary run pinned: the panel only shows the index, and
      // the time it resolved to is what the reader actually delivered.
      request += " frozen_input=" + Num(state.FrozenInputTime);
    }
    if (timeVarying && this->OutputFrameCount >= 2)
    {
      // The advertised grid is no longer the input's own: say so, because the scene's
      // aggregated time keeper now carries both sets.
      request += " output_frames=" + Num(this->OutputFrameCount);
    }
    state.Run->Write(request);
  }

  // Collection phase: one input snapshot per execute, as in vtkFTLEFilter.
  if (state.Collecting)
  {
    if (state.CollectedFrames == 0)
    {
      // A new collection supersedes the snapshots the previous advance left in place.
      // Keeping them would both grow without bound and leave SampleVelocity walking a
      // list whose times no longer sort, so the velocity would come from a stale frame.
      field.Frames.clear();
      // The device mirror of the two bracketing frames is stale from here on; the epoch
      // is what its signature is built from.
      ++state.FramesEpoch;
    }
    if (state.Run)
    {
      // One line per snapshot. The collection runs as a chain of re-executes, so a chain
      // that never comes back is otherwise a log that simply stops: these lines say which
      // requested input time it was asking the reader for.
      state.Run->Write("collect frame=" + Num(state.CollectedFrames + 1) + "/" +
        Num(state.RequestedTimes.size()) + " time=" +
        Num(state.RequestedTimes[state.CollectedFrames]));
    }
    const auto        collectStart = std::chrono::steady_clock::now();
    std::vector<Real> velocity;
    if (!this->template ExtractVelocity<Real>(input, velocity))
    {
      return finish(0);
    }
    if (state.Run)
    {
      state.Run->Timing("collect velocity",
        std::chrono::duration<double, std::milli>(
          std::chrono::steady_clock::now() - collectStart)
          .count());
    }
    typename Internals::Field<Real>::Frame frame;
    frame.Time         = state.RequestedTimes[state.CollectedFrames];
    frame.CellVelocity = std::move(velocity);
    field.Frames.push_back(std::move(frame));
    ++state.FramesEpoch;
    // RequestUpdateExtent asks the input for the next snapshot while this counter is
    // still below the size of the list; advancing it here is what makes the next ask a
    // different time step instead of the same one again.
    if (++state.CollectedFrames < state.RequestedTimes.size())
    {
      if (state.Run)
      {
        state.Run->Write("collect continue next=" + Num(state.CollectedFrames) + "/" +
          Num(state.RequestedTimes.size()));
      }
      request->Set(vtkStreamingDemandDrivenPipeline::CONTINUE_EXECUTING(), 1);
      return 1;
    }
    if (state.Run)
    {
      state.Run->Write("collect done frames=" + Num(state.CollectedFrames));
    }
  }

  if (!state.StateValid)
  {
    // A topology rebuild wipes the carried state; RequestUpdateExtent planned
    // before that happened, so force the reset here.
    state.PlanReset = true;
  }

  const double      start = this->OutputStartTime(inputInfo);
  const std::size_t budgetBytes =
    static_cast<std::size_t>(std::max(0.0, this->CacheBudgetMB) * 1024.0 * 1024.0);

  // A zero budget means the cache is off, and that has to take effect now: frames an
  // earlier, larger budget left behind would otherwise keep filling the timeline (and
  // the used-MB readout) with no budget to measure them against.
  if (budgetBytes == 0 && !field.Cache.empty())
  {
    field.ClearCache();
    if (state.Run)
    {
      state.Run->Write("cache clear reason=budget");
    }
  }

  // A parameter change invalidates both the carried state and every cached frame.
  // GetMTime() is deliberately not used here: ParaView re-runs the pipeline on every
  // time change and bumps it for reasons unrelated to the parameters, which would
  // clear the cache and restart the integration on every frame.
  {
    const unsigned long long signature = this->ParameterSignature();
    if (state.StateSignature != signature)
    {
      field.ClearCache();
      state.StateSignature = signature;
      state.PlanReset       = true;
      if (state.Run)
      {
        state.Run->Write("cache clear reason=parameters");
      }
    }
  }

  bool willAdvance   = false;
  // Reset per execute: an execute that only serves a cached frame computes nothing,
  // and Advance sets this again when it does run.
  state.LastBackend  = "CPU";
  state.CacheServing = 0;
  vtkIdType crossed  = 0;
  const typename Internals::Field<Real>::Cached* servedFrame = nullptr;
  if (const auto* hit = field.FindExact(state.PlanTo))
  {
    // Revisiting a frame that is still cached: no integration at all.
    field.Concentration = hit->Concentration;
    state.StateTime     = hit->Time;
    state.StateValid    = true;
    state.CacheServing  = 1;
    servedFrame         = hit;
    if (state.Run)
    {
      state.Run->Write("cache hit at=" + Num(state.PlanTo));
    }
  }
  else
  {
    if (state.PlanReset)
    {
      // Start from the latest cached frame that is still earlier, which is the
      // shortest forward run available; otherwise restart from the initial state.
      const auto* base = field.FindAtOrBelow(state.PlanTo);
      if (base && base->Time > start + TimeTolerance(start, base->Time))
      {
        field.Concentration = base->Concentration;
        state.StateTime     = base->Time;
        state.StateValid    = true;
        state.CacheServing  = 2;
        if (state.Run)
        {
          state.Run->Write("cache restore at=" + Num(base->Time) + " target=" + Num(state.PlanTo));
        }
      }
      else
      {
        if (!this->BuildSourceRegion(input))
        {
          return finish(0);
        }
        field.Concentration.assign(static_cast<size_t>(state.NumCells), Real(0));
        state.StateTime  = start;
        state.StateValid = true;
        state.StateMTime = this->GetMTime();
        if (state.Run)
        {
          state.Run->Write("state reset at=" + Num(start));
        }
        if (this->SourceMode == SOURCE_INITIAL_BLOB)
        {
          for (int cell : state.SourceCells)
          {
            field.Concentration[static_cast<size_t>(cell)] = 1.0;
          }
        }
        // Keep the initial state as well. It is the cheapest frame there is (one
        // copy, no integration), and without it the very first frame is the one
        // time step that can never be served from the cache.
        if (!field.FindExact(start))
        {
          std::vector<Real> initialPoints;
          // No point copy for the P1 scheme: its field already lives on the vertices, and
          // the vertex-to-cell map indexes cells, not the unknowns.
          const bool wantInitialPoints =
            this->PointDyeArray != 0 && state.NumCells > 0 && !this->IsVertexCentred();
          if (wantInitialPoints)
          {
            this->template ComputePointValues<Real>(input, field.Concentration, initialPoints);
          }
          field.StoreFrame(start, field.Concentration, budgetBytes,
            wantInitialPoints ? &initialPoints : nullptr);
          if (state.Run)
          {
            state.Run->Write("cache store at=" + Num(start) + " frames=" +
              Num(field.Cache.size()) +
              " mb=" + Num(static_cast<double>(field.CacheBytes) / (1024.0 * 1024.0)) +
              " initial=1");
          }
        }
      }
    }

    willAdvance = state.StateValid &&
      state.PlanTo > state.StateTime + TimeTolerance(state.PlanTo, state.StateTime);
  }

  if (willAdvance && !timeVarying)
  {
    std::vector<Real> velocity;
    if (!this->template ExtractVelocity<Real>(input, velocity))
    {
      return finish(0);
    }
    if (field.Frames.size() == 1 && field.Frames.front().CellVelocity == velocity)
    {
      // Same velocity as the cached flux was built from: keep both, so the whole
      // per-substep flux and Courant pass is skipped for the rest of the run.
      field.Frames.front().Time = state.StateTime;
    }
    else
    {
      typename Internals::Field<Real>::Frame frame;
      frame.Time         = state.StateTime;
      frame.CellVelocity = std::move(velocity);
      field.Frames.clear();
      field.Frames.push_back(std::move(frame));
      ++state.FramesEpoch;
      field.FluxValid = false;
    }
  }

  if (willAdvance)
  {
    // Snapshot the output frames the integration passes through, not only the one it
    // stops on: jumping straight to frame 10 then scrubbing back over 1..9 would
    // otherwise integrate again for every one of them.
    state.StoreBudgetBytes = budgetBytes;
    this->CollectStoreTimes(inputInfo, timeVarying, state.StateTime, state.PlanTo);
    const bool advanced = this->template Advance<Real>(input, state.StateTime, state.PlanTo);
    crossed             = static_cast<vtkIdType>(state.StoreNext);
    state.StoreTimes.clear();
    state.StoreNext = 0;
    if (!advanced)
    {
      return finish(0);
    }
    state.StateTime = state.PlanTo;
  }

  // The point-data copy belongs to the frame: it is derived from the cell field, and
  // rebuilding it on every execute is a full cell -> vertex pass over the mesh -- the
  // one thing a cache hit could not avoid. Take the stored copy when the frame we are
  // serving has one, otherwise compute it (and the stored frame gains it on the next
  // advance).
  std::vector<Real> pointValues;
  // The P1 scheme has no cell field to average, so there is no copy to make: its output
  // is the vertex array itself.
  const bool wantPoints =
    this->PointDyeArray != 0 && state.NumCells > 0 && !this->IsVertexCentred();
  if (wantPoints)
  {
    const auto pointCount = static_cast<std::size_t>(input->GetNumberOfPoints());
    if (servedFrame && servedFrame->PointConcentration.size() == pointCount)
    {
      pointValues = servedFrame->PointConcentration;
    }
    else
    {
      this->template ComputePointValues<Real>(input, field.Concentration, pointValues);
    }
  }

  if (willAdvance)
  {
    field.StoreFrame(
      state.PlanTo, field.Concentration, budgetBytes, wantPoints ? &pointValues : nullptr);
    if (state.Run)
    {
      state.Run->Write("cache store at=" + Num(state.PlanTo) +
        " frames=" + Num(field.Cache.size()) +
        " mb=" + Num(static_cast<double>(field.CacheBytes) / (1024.0 * 1024.0)) +
        " crossed=" + Num(crossed));
    }
  }

  // Emit the mesh unchanged, plus the dye. The P1 scheme's unknowns are the vertices, so
  // its array is a point array and there is nothing to average: the solve *is* the
  // vertex field. The finite-volume scheme writes a cell array and optionally the
  // averaged point copy.
  output->CopyStructure(input);
  output->GetPointData()->ShallowCopy(input->GetPointData());
  output->GetCellData()->ShallowCopy(input->GetCellData());
  output->GetFieldData()->Initialize();

  if (this->IsVertexCentred())
  {
    vtkNew<vtkAOSDataArrayTemplate<Real>> dye;
    dye->SetName(this->DyeArrayName);
    dye->SetNumberOfComponents(1);
    dye->SetNumberOfTuples(input->GetNumberOfPoints());
    if (state.NumCells > 0)
    {
      std::copy(field.Concentration.begin(), field.Concentration.end(), dye->GetPointer(0));
    }
    output->GetPointData()->AddArray(dye);
    output->GetPointData()->SetActiveScalars(this->DyeArrayName);
    output->GetInformation()->Set(vtkDataObject::DATA_TIME_STEP(), state.PlanTo);
    this->template ReportDiagnostics<Real>(output, state.PlanTo);
    this->UpdateProgress(1.0);
    return finish(1);
  }

  vtkNew<vtkAOSDataArrayTemplate<Real>> dye;
  dye->SetName(this->DyeArrayName);
  dye->SetNumberOfComponents(1);
  dye->SetNumberOfTuples(state.NumCells);
  if (state.NumCells > 0)
  {
    std::copy(field.Concentration.begin(), field.Concentration.end(), dye->GetPointer(0));
  }
  output->GetCellData()->AddArray(dye);
  output->GetCellData()->SetActiveScalars(this->DyeArrayName);

  // Optional point-data copy: the solve stays cell centred, this is an average onto
  // the vertices so contours and volume rendering interpolate smoothly. Averaging is
  // a convex combination, so the result stays inside the cell range.
  if (wantPoints)
  {
    const vtkIdType pointCount = input->GetNumberOfPoints();
    vtkNew<vtkAOSDataArrayTemplate<Real>> pointDye;
    pointDye->SetName((std::string(this->DyeArrayName) + "Point").c_str());
    pointDye->SetNumberOfComponents(1);
    pointDye->SetNumberOfTuples(pointCount);
    if (static_cast<std::size_t>(pointCount) == pointValues.size())
    {
      std::copy(pointValues.begin(), pointValues.end(), pointDye->GetPointer(0));
    }
    output->GetPointData()->AddArray(pointDye);
  }

  output->GetInformation()->Set(vtkDataObject::DATA_TIME_STEP(), state.PlanTo);
  this->template ReportDiagnostics<Real>(output, state.PlanTo);
  this->UpdateProgress(1.0);
  return finish(1);
}

//------------------------------------------------------------------------------
void vtkSHYXDyeTransport::GetCachedFrameTimes(std::vector<double>& times) const
{
  times.clear();
  // Only the instance selected by Precision is ever allocated.
  if (this->Precision == PRECISION_FLOAT32)
  {
    for (const auto& frame : this->Internal->Float.Cache)
    {
      times.push_back(frame.Time);
    }
  }
  else
  {
    for (const auto& frame : this->Internal->Double.Cache)
    {
      times.push_back(frame.Time);
    }
  }
  std::sort(times.begin(), times.end());
}

//------------------------------------------------------------------------------
std::size_t vtkSHYXDyeTransport::GetCachedFrameBytes() const
{
  // Summing both instances rather than reading the one Precision selects keeps this
  // accessor independent of when the last execute ran: only one is ever allocated,
  // and ClearCache() zeroes both when the parameters change.
  return this->Internal->Float.CacheBytes + this->Internal->Double.CacheBytes;
}

//------------------------------------------------------------------------------
double vtkSHYXDyeTransport::GetCflLimitStep() const
{
  // The exact minimum over the whole mesh, computed on the last flux build; 0 until a
  // flux exists, which the domain treats as "no reference yet".
  return this->Internal->CflLimit;
}

//------------------------------------------------------------------------------
int vtkSHYXDyeTransport::GetCacheStatus() const
{
  return this->Internal->CacheServing;
}

//------------------------------------------------------------------------------
bool vtkSHYXDyeTransport::BuildPointCells(vtkUnstructuredGrid* input)
{
  Internals&      state  = *this->Internal;
  const vtkIdType cells  = input->GetNumberOfCells();
  const vtkIdType points = input->GetNumberOfPoints();
  state.PointCellOffset.assign(static_cast<size_t>(points) + 1, 0);
  state.PointCells.clear();
  if (points <= 0)
  {
    return true;
  }
  // Count, then fill. Both passes are serial, so the per-vertex cell lists come out in
  // ascending cell order -- deterministic, no atomics, no sort -- and each (vertex, cell)
  // pair is counted once because GetCellPoints lists a cell's points without repeats.
  vtkNew<vtkIdList> cellPoints;
  for (vtkIdType cellId = 0; cellId < cells; ++cellId)
  {
    input->GetCellPoints(cellId, cellPoints);
    const vtkIdType count = cellPoints->GetNumberOfIds();
    for (vtkIdType k = 0; k < count; ++k)
    {
      const vtkIdType pointId = cellPoints->GetId(k);
      if (pointId >= 0 && pointId < points)
      {
        ++state.PointCellOffset[static_cast<size_t>(pointId) + 1];
      }
    }
  }
  for (vtkIdType pointId = 0; pointId < points; ++pointId)
  {
    state.PointCellOffset[static_cast<size_t>(pointId) + 1] +=
      state.PointCellOffset[static_cast<size_t>(pointId)];
  }
  state.PointCells.assign(
    static_cast<size_t>(state.PointCellOffset[static_cast<size_t>(points)]), 0);
  std::vector<vtkIdType> cursor(state.PointCellOffset.begin(), state.PointCellOffset.end() - 1);
  for (vtkIdType cellId = 0; cellId < cells; ++cellId)
  {
    input->GetCellPoints(cellId, cellPoints);
    const vtkIdType count = cellPoints->GetNumberOfIds();
    for (vtkIdType k = 0; k < count; ++k)
    {
      const vtkIdType pointId = cellPoints->GetId(k);
      if (pointId >= 0 && pointId < points)
      {
        state.PointCells[static_cast<size_t>(cursor[static_cast<size_t>(pointId)]++)] =
          static_cast<int>(cellId);
      }
    }
  }
  return true;
}

//------------------------------------------------------------------------------
bool vtkSHYXDyeTransport::BuildTopology(vtkUnstructuredGrid* input)
{
  Internals& state = *this->Internal;

  const unsigned long long signature = ContentSignature(input);
  if (state.Collecting && state.TopologyValid && state.TopologySignature != signature)
  {
    vtkErrorMacro("The input geometry changed between time steps; time-varying dye transport "
                  "requires a fixed mesh.");
    return false;
  }
  const bool sameGeometry = state.TopologyValid && state.TopologySignature == signature;
  if (sameGeometry && state.TopologyPrecision == this->Precision &&
    state.TopologyScheme == this->SpatialScheme)
  {
    if (state.Run)
    {
      state.Run->Write(
        "topology reuse cells=" + Num(state.NumCells) + " faces=" + Num(state.Faces.size()));
    }
    return true;
  }
  if (sameGeometry)
  {
    // Same mesh, different precision: the geometry stands, only the scalar payload
    // has to move to the other field instance.
    if (this->Precision == PRECISION_FLOAT32)
    {
      state.Float.Allocate(state.NumCells, state.Faces.size(),
      static_cast<std::size_t>(state.CellFaceOffset.back()));
      state.Double = Internals::Field<double>();
    }
    else
    {
      state.Double.Allocate(state.NumCells, state.Faces.size(),
      static_cast<std::size_t>(state.CellFaceOffset.back()));
      state.Float = Internals::Field<float>();
    }
    state.TopologyPrecision = this->Precision;
    state.TopologyScheme    = this->SpatialScheme;
    state.StateValid        = false;
    // The device buffers are typed by precision, and the carried state restarts.
    if (state.Gpu)
    {
      state.Gpu->Release();
    }
    state.GpuFailed        = false;
    state.GpuStateOnDevice = false;
    state.GpuFluxEpoch     = 0;
    state.GpuSourceEpoch   = 0;
    if (state.Run)
    {
      state.Run->Write("precision switch reallocated field precision=" + Num(this->Precision));
    }
    return true;
  }

  const auto buildStart = std::chrono::steady_clock::now();
  auto       beat       = buildStart;

  state.TopologyValid       = false;
  state.CourantReported     = false;
  state.CourantWarnedCell   = -1;
  state.CourantWarnedRatio  = 0.0;
  // A new mesh invalidates every device buffer; the backend only compares sizes, so
  // it would happily keep the old topology for a mesh with the same cell count.
  if (state.Gpu)
  {
    state.Gpu->Release();
  }
  state.GpuFailed        = false;
  state.GpuStateOnDevice = false;
  state.GpuFluxEpoch     = 0;
  state.GpuSourceEpoch   = 0;
  state.NumCells            = input->GetNumberOfCells();
  const vtkIdType numCells  = state.NumCells;
  const vtkIdType numPoints = input->GetNumberOfPoints();
  if (state.Run)
  {
    // The three inputs to the signature are logged so a rebuild that should not
    // happen can be attributed to whichever array is republished every execute.
    state.Run->Write("topology build start cells=" + Num(numCells) + " points=" + Num(numPoints) +
      " points_mtime=" + Num(static_cast<vtkIdType>(input->GetPoints()->GetMTime())) +
      " cells_mtime=" + Num(static_cast<vtkIdType>(input->GetCells()->GetMTime())) +
      " types_mtime=" + Num(static_cast<vtkIdType>(input->GetCellTypesArray()->GetMTime())));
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
    int           MinVertex; // bucket key, see below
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

  // Face extraction dominates the build (one GetFace per face of every cell), so it
  // runs in parallel above a threshold. Per-thread chunks are merged afterwards:
  // that doubles the transient peak, which is why very large meshes stay serial.
  struct Chunk
  {
    std::vector<Occurrence> Occ;
    std::vector<vtkIdType>  Ids;
  };
  std::atomic<int>       badKind(0); // 1 = not 3D, 2 = no faces, 3 = too many points
  std::atomic<vtkIdType> badCell(-1);

  auto appendCell = [&](vtkIdType cellId, vtkGenericCell* gc, Chunk& chunk)
  {
    if (badKind.load(std::memory_order_relaxed) != 0)
    {
      return;
    }
    if (gc->GetCellDimension() != 3)
    {
      badKind.store(1);
      badCell.store(cellId);
      return;
    }
    const int faceCount = gc->GetNumberOfFaces();
    if (faceCount <= 0)
    {
      badKind.store(2);
      badCell.store(cellId);
      return;
    }
    vtkIdType buffer[MaxFacePoints];
    vtkIdType hashed[MaxFacePoints];
    for (int faceId = 0; faceId < faceCount; ++faceId)
    {
      vtkCell* face = gc->GetFace(faceId);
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
        badKind.store(3);
        badCell.store(cellId);
        return;
      }
      for (int k = 0; k < pointCount; ++k)
      {
        buffer[k] = face->GetPointId(k);
      }
      // The winding order is what makes the polygon area vector meaningful, so it
      // is kept; the hash and the bucket key use a sorted copy so that both cells
      // sharing a face agree.
      std::copy(buffer, buffer + pointCount, hashed);
      std::sort(hashed, hashed + pointCount);
      Occurrence occurrence;
      occurrence.Hash      = HashIds(hashed, pointCount);
      occurrence.Cell      = cellId;
      occurrence.Offset    = static_cast<vtkIdType>(chunk.Ids.size());
      occurrence.Count     = pointCount;
      occurrence.MinVertex = static_cast<int>(hashed[0]);
      chunk.Occ.push_back(occurrence);
      chunk.Ids.insert(chunk.Ids.end(), buffer, buffer + pointCount);
    }
  };

  constexpr vtkIdType ParallelExtractionLimit = 10000000;
  const bool          parallelExtraction      = numCells <= ParallelExtractionLimit;
  if (!parallelExtraction)
  {
    Chunk                  chunk;
    vtkNew<vtkGenericCell> single;
    chunk.Occ.reserve(static_cast<size_t>(numCells) * 4);
    chunk.Ids.reserve(static_cast<size_t>(numCells) * 16);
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
      input->GetCell(cellId, single);
      appendCell(cellId, single, chunk);
    }
    occurrences = std::move(chunk.Occ);
    storedIds   = std::move(chunk.Ids);
  }
  else
  {
    vtkSMPThreadLocal<Chunk>                chunks;
    vtkSMPThreadLocalObject<vtkGenericCell> cellTLS;
    vtkSMPTools::For(0, numCells,
      [&](vtkIdType begin, vtkIdType end)
      {
        Chunk&          chunk = chunks.Local();
        vtkGenericCell* gc    = cellTLS.Local();
        chunk.Occ.reserve(static_cast<size_t>(end - begin) * 3);
        chunk.Ids.reserve(static_cast<size_t>(end - begin) * 12);
        for (vtkIdType cellId = begin; cellId < end; ++cellId)
        {
          input->GetCell(cellId, gc);
          appendCell(cellId, gc, chunk);
        }
      });

    size_t totalOcc = 0;
    size_t totalIds = 0;
    for (auto it = chunks.begin(); it != chunks.end(); ++it)
    {
      totalOcc += it->Occ.size();
      totalIds += it->Ids.size();
    }
    occurrences.reserve(totalOcc);
    storedIds.reserve(totalIds);
    for (auto it = chunks.begin(); it != chunks.end(); ++it)
    {
      const vtkIdType base = static_cast<vtkIdType>(storedIds.size());
      for (Occurrence occurrence : it->Occ)
      {
        occurrence.Offset += base;
        occurrences.push_back(occurrence);
      }
      storedIds.insert(storedIds.end(), it->Ids.begin(), it->Ids.end());
    }
  }

  if (badKind.load() != 0)
  {
    const vtkIdType cellId = badCell.load();
    switch (badKind.load())
    {
      case 1:
        vtkErrorMacro("Cell " << cellId << " has type " << input->GetCellType(cellId)
                              << ", which is not a 3D volume cell. A tetrahedral / hexahedral / "
                                 "polyhedral volume mesh is required.");
        break;
      case 2:
        vtkErrorMacro("Cell " << cellId
                              << " exposes no faces; the mesh cannot be used for a "
                                 "finite-volume update.");
        break;
      default:
        vtkErrorMacro("Cell " << cellId << " has a face with more than " << MaxFacePoints
                              << " points, which is not supported.");
        break;
    }
    return false;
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
  // Runs on the same hot path as the grouping walk, so it must not allocate. The two
  // cells that share a face list its vertices from a different starting vertex and in
  // opposite winding, so the ids have to be compared as a multiset. A 16-entry stack
  // bitmap does that without the two copies and the two sorts this used to run per
  // comparison -- on a 6M-cell mesh those sorts were about a third of the whole build.
  auto sameFace = [&](const Occurrence& a, const Occurrence& b)
  {
    if (a.Count != b.Count)
    {
      return false;
    }
    const vtkIdType* left  = storedIds.data() + a.Offset;
    const vtkIdType* right = storedIds.data() + b.Offset;
    bool             matched[MaxFacePoints] = {};
    for (int i = 0; i < a.Count; ++i)
    {
      bool found = false;
      for (int j = 0; j < a.Count; ++j)
      {
        if (!matched[j] && right[j] == left[i])
        {
          matched[j] = true;
          found      = true;
          break;
        }
      }
      if (!found)
      {
        return false;
      }
    }
    return true;
  };
  const auto sortStart = std::chrono::steady_clock::now();
  if (state.Run)
  {
    state.Run->Write(
      "face bucket start occurrences=" + Num(occurrenceCount) + " vertices=" + Num(numPoints));
  }
  // Bucket by the smallest vertex id: both occurrences of a shared face carry the
  // same one, so a face can only be found inside a single bucket, and a bucket holds
  // just the handful of faces around one vertex. This replaces a global sort over
  // every occurrence, which dominated the build on large meshes.
  std::vector<int> bucketOffset(static_cast<size_t>(numPoints) + 1, 0);
  for (const Occurrence& occurrence : occurrences)
  {
    ++bucketOffset[static_cast<size_t>(occurrence.MinVertex) + 1];
  }
  for (size_t i = 1; i < bucketOffset.size(); ++i)
  {
    bucketOffset[i] += bucketOffset[i - 1];
  }
  std::vector<int> order(occurrenceCount);
  {
    std::vector<int> cursor(bucketOffset.begin(), bucketOffset.end() - 1);
    for (size_t i = 0; i < occurrenceCount; ++i)
    {
      order[static_cast<size_t>(cursor[static_cast<size_t>(occurrences[i].MinVertex)]++)] =
        static_cast<int>(i);
    }
  }
  if (state.Run)
  {
    state.Run->Timing("face bucket", MillisecondsSince(sortStart));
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
  const auto occ        = [&](size_t position) -> const Occurrence&
  { return occurrences[static_cast<size_t>(order[position])]; };
  // The P1 scheme needs each face's polygon to build the dual cells, and this walk is the
  // only place that still has it. Not collected for the finite-volume scheme: it is one
  // int per face vertex, which that scheme has no use for.
  const bool             vertexScheme = this->IsVertexCentred();
  std::vector<vtkIdType> faceVertexOffset;
  std::vector<vtkIdType> faceVertices;
  if (vertexScheme)
  {
    faceVertexOffset.reserve(static_cast<size_t>(numCells) * 2);
    faceVertices.reserve(static_cast<size_t>(numCells) * 12);
  }
  for (vtkIdType vertex = 0; vertex < numPoints; ++vertex)
  {
    const size_t runStart = static_cast<size_t>(bucketOffset[static_cast<size_t>(vertex)]);
    const size_t runEnd   = static_cast<size_t>(bucketOffset[static_cast<size_t>(vertex) + 1]);
    if (runEnd > runStart)
    {
      std::sort(order.begin() + runStart, order.begin() + runEnd,
        [&](int left, int right)
        {
          return occurrences[static_cast<size_t>(left)].Hash <
            occurrences[static_cast<size_t>(right)].Hash;
        });
    }

    size_t index = runStart;
    while (index < runEnd)
    {
      size_t end = index + 1;
      while (end < runEnd && sameFace(occ(index), occ(end)))
      {
        ++end;
      }
      const Occurrence& first  = occ(index);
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

      // Canonical owner = smaller cell id, so the record does not depend on which
      // occurrence the parallel extraction happened to append first.
      vtkIdType owner     = first.Cell;
      vtkIdType neighbour = shared == 2 ? occ(index + 1).Cell : -1;
      if (neighbour >= 0 && neighbour < owner)
      {
        std::swap(owner, neighbour);
      }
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

      // The P1 scheme needs each face's polygon to build the dual cells, and this walk
      // is the only place that still has it. Kept only for that scheme: it is one int
      // per face vertex, which a finite-volume run has no use for.
      if (vertexScheme)
      {
        faceVertexOffset.push_back(static_cast<vtkIdType>(faceVertices.size()));
        faceVertices.insert(faceVertices.end(), ids, ids + count);
      }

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

  }
  if (vertexScheme)
  {
    // Terminator of the face-polygon CSR: one offset per face, plus the end.
    faceVertexOffset.push_back(static_cast<vtkIdType>(faceVertices.size()));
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

  // Vertex to incident cell, for the point copy and the P1 velocity lumping. Built from
  // the input cells, not from the face walk: a face is bucketed under its smallest
  // vertex, so that walk misses cells at every other vertex.
  if (!this->BuildPointCells(input))
  {
    return false;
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

  // Cell to face adjacency in CSR form. Built for both schemes: the finite-volume update
  // walks it, and the P1 dual builder needs each cell's faces to find the two faces that
  // meet at an edge.
  const std::size_t csrEntries = [&]
  {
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
    const std::size_t entries =
      static_cast<std::size_t>(state.CellFaceOffset[static_cast<std::size_t>(numCells)]);
    state.CellFaces.assign(entries, 0);
    state.CellFaceNeighbour.assign(entries, -1);
    std::vector<vtkIdType> cursor(state.CellFaceOffset.begin(), state.CellFaceOffset.end() - 1);
    for (size_t faceId = 0; faceId < state.Faces.size(); ++faceId)
    {
      for (int side = 0; side < 2; ++side)
      {
        const vtkIdType cellId = state.Faces[faceId].Cell[side];
        if (cellId >= 0)
        {
          const vtkIdType slot = cursor[static_cast<size_t>(cellId)]++;
          // Direction packed into the id: the passes that build the flux decide which
          // side of the face this cell is on without touching the 56-byte face record.
          state.CellFaces[static_cast<size_t>(slot)] = EncodeCellFace(faceId, side == 0);
          state.CellFaceNeighbour[static_cast<size_t>(slot)] =
            static_cast<int>(state.Faces[faceId].Cell[side == 0 ? 1 : 0]);
        }
      }
    }
    return entries;
  }();

  // Allocate only the field matching the current precision; the other one is
  // released so a precision switch cannot leave a stale copy behind. The P1 scheme
  // replaces the unknowns (and therefore the allocation) in the block below.
  bool vertexReady = true;
  if (vertexScheme)
  {
    vertexReady = this->BuildVertexTopology(coordinates, faceVertexOffset, faceVertices);
    if (!vertexReady)
    {
      return false;
    }
  }
  else
  {
    const std::size_t faceCount = state.Faces.size();
    if (this->Precision == PRECISION_FLOAT32)
    {
      state.Float.Allocate(numCells, faceCount, csrEntries);
      state.Double = Internals::Field<double>();
    }
    else
    {
      state.Double.Allocate(numCells, faceCount, csrEntries);
      state.Float = Internals::Field<float>();
    }
    state.TopologyPrecision = this->Precision;
    state.TopologyScheme    = this->SpatialScheme;
    state.StateValid        = false;
  }

  if (state.Run)
  {
    std::size_t boundary = 0;
    if (!vertexScheme)
    {
      for (const FaceRecord& face : state.Faces)
      {
        boundary += face.Cell[1] < 0 ? 1 : 0;
      }
      state.Run->Write("topology done cells=" + Num(numCells) +
        " faces=" + Num(state.Faces.size()) + " boundary=" + Num(boundary));
    }
    state.Run->Timing("topology build", MillisecondsSince(buildStart));
  }

  state.TopologySignature = signature;
  state.TopologyValid     = true;
  return true;
}

//------------------------------------------------------------------------------
/// P1 finite element with lumped mass. The unknowns are the mesh vertices, the mass
/// matrix is diagonal (each vertex's dual volume), and the advection operator is an
/// upwind flux across the faces of the *dual* mesh. That keeps everything the
/// finite-volume scheme guarantees -- conservation (both ends of a dual face use the same
/// area vector with opposite signs), boundedness (upwind, same Courant criterion) and no
/// leak on the wall (a wall dual face carries no flux) -- while the unknown count drops
/// to one per vertex instead of one per cell.
///
/// The dual mesh is the median dual: within a cell, the dual cell of a vertex is the
/// pyramid from the cell centroid to the cell's face, cut at the face centroid, so each
/// vertex of a face owns 1/n of it. The dual face between two vertices is the quad
/// through the edge midpoint, the centroids of the cell's two faces at that edge and the
/// cell centroid; the pieces of one edge -- one per cell in its ring -- are summed into a
/// single dual face, which is what keeps the entry count at one per edge.
bool vtkSHYXDyeTransport::BuildVertexTopology(const std::vector<double>& coordinates,
  const std::vector<vtkIdType>& faceVertexOffset, const std::vector<vtkIdType>& faceVertices)
{
  Internals&      state      = *this->Internal;
  const auto      buildStart = std::chrono::steady_clock::now();
  const vtkIdType numPoints  = static_cast<vtkIdType>(coordinates.size() / 3);
  const vtkIdType numFaces   = static_cast<vtkIdType>(state.Faces.size());
  if (numPoints <= 0 || numFaces <= 0 ||
    faceVertexOffset.size() != static_cast<size_t>(numFaces) + 1)
  {
    vtkErrorMacro("The P1 scheme needs the face polygons of the mesh.");
    return false;
  }

  auto cross = [](const double* a, const double* b, double* out)
  {
    out[0] = a[1] * b[2] - a[2] * b[1];
    out[1] = a[2] * b[0] - a[0] * b[2];
    out[2] = a[0] * b[1] - a[1] * b[0];
  };
  auto difference = [](const double* a, const double* b, double* out)
  {
    out[0] = a[0] - b[0];
    out[1] = a[1] - b[1];
    out[2] = a[2] - b[2];
  };
  const auto faceBegin = [&](vtkIdType faceId)
  { return static_cast<size_t>(faceVertexOffset[static_cast<size_t>(faceId)]); };
  const auto faceCount = [&](vtkIdType faceId)
  {
    return static_cast<int>(faceVertexOffset[static_cast<size_t>(faceId) + 1] -
      faceVertexOffset[static_cast<size_t>(faceId)]);
  };

  // 1. Dual volumes: 1/3 * |(G_f - G_c) . S_f| is the volume of the pyramid a cell makes
  //    over one of its faces, and each vertex of that face owns 1/n of it.
  std::vector<double> dualVolume(static_cast<size_t>(numPoints), 0.0);
  double              primalVolume = 0.0;
  for (vtkIdType cellId = 0; cellId < state.NumCells; ++cellId)
  {
    primalVolume += state.CellVolume[static_cast<size_t>(cellId)];
  }
  for (vtkIdType faceId = 0; faceId < numFaces; ++faceId)
  {
    const FaceRecord& face  = state.Faces[static_cast<size_t>(faceId)];
    const int         count = faceCount(faceId);
    if (count < 3)
    {
      continue;
    }
    const size_t base = faceBegin(faceId);
    for (int side = 0; side < 2; ++side)
    {
      const vtkIdType cellId = face.Cell[side];
      if (cellId < 0)
      {
        continue;
      }
      const size_t center = static_cast<size_t>(3 * cellId);
      const double d[3]   = { face.Center[0] - state.CellCenter[center],
            face.Center[1] - state.CellCenter[center + 1],
            face.Center[2] - state.CellCenter[center + 2] };
      const double height = std::abs(d[0] * face.AreaVector[0] + d[1] * face.AreaVector[1] +
        d[2] * face.AreaVector[2]);
      const double part   = height / (3.0 * static_cast<double>(count));
      for (int k = 0; k < count; ++k)
      {
        dualVolume[static_cast<size_t>(faceVertices[base + static_cast<size_t>(k)])] += part;
      }
    }
  }
  double vertexVolume = 0.0;
  for (vtkIdType vertex = 0; vertex < numPoints; ++vertex)
  {
    const double volume = dualVolume[static_cast<size_t>(vertex)];
    if (!(volume > 0.0))
    {
      vtkErrorMacro("Vertex " << vertex << " has no positive dual volume ("
                              << volume << "). The mesh has a hole or a degenerate cell.");
      return false;
    }
    vertexVolume += volume;
  }

  // 2. One dual-face piece per (cell, edge): the quad through the edge midpoint, the two
  //    face centroids at that edge and the cell centroid, as two triangles.
  struct EdgePiece
  {
    int   MinVertex = -1;
    int   MaxVertex = -1;
    float Area[3]   = { 0.0f, 0.0f, 0.0f }; // outward from MinVertex
  };
  struct LocalEdge
  {
    int First  = -1;
    int Second = -1;
    int Face1  = -1;
    int Face2  = -1;
  };
  std::vector<EdgePiece> pieces;
  std::vector<LocalEdge> local;
  pieces.reserve(static_cast<size_t>(state.NumCells) * 6);
  for (vtkIdType cellId = 0; cellId < state.NumCells; ++cellId)
  {
    const size_t index = static_cast<size_t>(cellId);
    local.clear();
    const double* centroid = &state.CellCenter[static_cast<size_t>(3 * cellId)];
    for (vtkIdType k = state.CellFaceOffset[index]; k < state.CellFaceOffset[index + 1]; ++k)
    {
      const int faceId = FaceOfCellFace(state.CellFaces[static_cast<size_t>(k)]);
      const int count  = faceCount(faceId);
      const size_t base = faceBegin(faceId);
      for (int i = 0; i < count; ++i)
      {
        const int a  = static_cast<int>(faceVertices[base + static_cast<size_t>(i)]);
        const int b  = static_cast<int>(faceVertices[base + static_cast<size_t>((i + 1) % count)]);
        const int lo = std::min(a, b);
        const int hi = std::max(a, b);
        if (lo == hi)
        {
          continue;
        }
        LocalEdge* edge = nullptr;
        for (LocalEdge& candidate : local)
        {
          if (candidate.First == lo && candidate.Second == hi)
          {
            edge = &candidate;
            break;
          }
        }
        if (!edge)
        {
          LocalEdge fresh;
          fresh.First  = lo;
          fresh.Second = hi;
          fresh.Face1  = faceId;
          local.push_back(fresh);
        }
        else if (edge->Face2 < 0 && edge->Face1 != faceId)
        {
          edge->Face2 = faceId;
        }
      }
    }
    for (const LocalEdge& edge : local)
    {
      // An edge on only one face of the cell has no dual face inside it (a closed cell
      // puts every edge on exactly two).
      if (edge.Face2 < 0)
      {
        continue;
      }
      const double* first  = &coordinates[static_cast<size_t>(3 * edge.First)];
      const double* second = &coordinates[static_cast<size_t>(3 * edge.Second)];
      double        midpoint[3] = { 0.5 * (first[0] + second[0]), 0.5 * (first[1] + second[1]),
             0.5 * (first[2] + second[2]) };
      const FaceRecord& face1 = state.Faces[static_cast<size_t>(edge.Face1)];
      const FaceRecord& face2 = state.Faces[static_cast<size_t>(edge.Face2)];
      double            toFace1[3];
      double            toFace2[3];
      double            toCell[3];
      difference(face1.Center, midpoint, toFace1);
      difference(face2.Center, midpoint, toFace2);
      difference(centroid, midpoint, toCell);
      double firstTriangle[3];
      double secondTriangle[3];
      cross(toFace1, toCell, firstTriangle);
      cross(toCell, toFace2, secondTriangle);
      double area[3] = { 0.5 * (firstTriangle[0] + secondTriangle[0]),
        0.5 * (firstTriangle[1] + secondTriangle[1]),
        0.5 * (firstTriangle[2] + secondTriangle[2]) };
      double direction[3];
      difference(second, first, direction);
      if (area[0] * direction[0] + area[1] * direction[1] + area[2] * direction[2] < 0.0)
      {
        area[0] = -area[0];
        area[1] = -area[1];
        area[2] = -area[2];
      }
      if (!(std::abs(area[0]) + std::abs(area[1]) + std::abs(area[2]) > 0.0))
      {
        continue;
      }
      EdgePiece piece;
      piece.MinVertex = edge.First;
      piece.MaxVertex = edge.Second;
      for (int i = 0; i < 3; ++i)
      {
        piece.Area[i] = static_cast<float>(area[i]);
      }
      pieces.push_back(piece);
    }
  }

  // 3. Sum the pieces of one edge into one dual face. Bucketing by the smaller vertex
  //    keeps both endpoints of an edge in the same bucket, so no global sort is needed.
  std::vector<int> bucketOffset(static_cast<size_t>(numPoints) + 1, 0);
  for (const EdgePiece& piece : pieces)
  {
    ++bucketOffset[static_cast<size_t>(piece.MinVertex) + 1];
  }
  for (size_t i = 1; i < bucketOffset.size(); ++i)
  {
    bucketOffset[i] += bucketOffset[i - 1];
  }
  std::vector<int> order(pieces.size());
  {
    std::vector<int> cursor(bucketOffset.begin(), bucketOffset.end() - 1);
    for (size_t i = 0; i < pieces.size(); ++i)
    {
      order[static_cast<size_t>(cursor[static_cast<size_t>(pieces[i].MinVertex)]++)] =
        static_cast<int>(i);
    }
  }
  std::vector<int>    edgeVertex; // the smaller endpoint
  std::vector<int>    edgeOther;  // the larger one
  std::vector<double> edgeArea;   // 3 per edge, outward from edgeVertex
  for (vtkIdType vertex = 0; vertex < numPoints; ++vertex)
  {
    const size_t start = static_cast<size_t>(bucketOffset[static_cast<size_t>(vertex)]);
    const size_t end   = static_cast<size_t>(bucketOffset[static_cast<size_t>(vertex) + 1]);
    if (end <= start)
    {
      continue;
    }
    std::sort(order.begin() + start, order.begin() + end,
      [&](int left, int right)
      {
        const EdgePiece& a = pieces[static_cast<size_t>(left)];
        const EdgePiece& b = pieces[static_cast<size_t>(right)];
        return a.MaxVertex != b.MaxVertex ? a.MaxVertex < b.MaxVertex : left < right;
      });
    size_t position = start;
    while (position < end)
    {
      const int    other = pieces[static_cast<size_t>(order[position])].MaxVertex;
      double       area[3] = { 0.0, 0.0, 0.0 };
      while (position < end &&
        pieces[static_cast<size_t>(order[position])].MaxVertex == other)
      {
        const EdgePiece& piece = pieces[static_cast<size_t>(order[position])];
        for (int i = 0; i < 3; ++i)
        {
          area[i] += static_cast<double>(piece.Area[i]);
        }
        ++position;
      }
      if (!(std::abs(area[0]) + std::abs(area[1]) + std::abs(area[2]) > 0.0))
      {
        continue;
      }
      edgeVertex.push_back(static_cast<int>(vertex));
      edgeOther.push_back(other);
      for (int i = 0; i < 3; ++i)
      {
        edgeArea.push_back(area[i]);
      }
    }
  }
  std::vector<EdgePiece>().swap(pieces);
  std::vector<int>().swap(order);

  // 4. The wall. A boundary face's piece at a vertex is the quad (v, m_prev, G_f, m_next);
  //    interior faces need nothing here, because their piece is shared by the two cells
  //    and cancels. A wall dual face carries no flux in the upwind update, exactly like a
  //    wall cell face does in the finite-volume scheme.
  struct WallPiece
  {
    int    Vertex = -1;
    double Area[3] = { 0.0, 0.0, 0.0 };
  };
  std::vector<WallPiece> wall;
  for (vtkIdType faceId = 0; faceId < numFaces; ++faceId)
  {
    const FaceRecord& face = state.Faces[static_cast<size_t>(faceId)];
    if (face.Cell[1] >= 0)
    {
      continue;
    }
    const int    count = faceCount(faceId);
    const size_t base  = faceBegin(faceId);
    for (int i = 0; i < count; ++i)
    {
      const int     vertex = static_cast<int>(faceVertices[base + static_cast<size_t>(i)]);
      const int     prev   = static_cast<int>(faceVertices[base + static_cast<size_t>((i + count - 1) % count)]);
      const int     next   = static_cast<int>(faceVertices[base + static_cast<size_t>((i + 1) % count)]);
      const double* point  = &coordinates[static_cast<size_t>(3 * vertex)];
      const double* before = &coordinates[static_cast<size_t>(3 * prev)];
      const double* after  = &coordinates[static_cast<size_t>(3 * next)];
      double        midpointBefore[3] = { 0.5 * (point[0] + before[0]),
               0.5 * (point[1] + before[1]), 0.5 * (point[2] + before[2]) };
      double        midpointAfter[3]  = { 0.5 * (point[0] + after[0]),
               0.5 * (point[1] + after[1]), 0.5 * (point[2] + after[2]) };
      double        toBefore[3];
      double        toAfter[3];
      double        toFace[3];
      difference(midpointBefore, point, toBefore);
      difference(midpointAfter, point, toAfter);
      difference(face.Center, point, toFace);
      double firstTriangle[3];
      double secondTriangle[3];
      cross(toBefore, toFace, firstTriangle);
      cross(toFace, toAfter, secondTriangle);
      double area[3] = { 0.5 * (firstTriangle[0] + secondTriangle[0]),
        0.5 * (firstTriangle[1] + secondTriangle[1]),
        0.5 * (firstTriangle[2] + secondTriangle[2]) };
      if (area[0] * face.AreaVector[0] + area[1] * face.AreaVector[1] +
          area[2] * face.AreaVector[2] < 0.0)
      {
        area[0] = -area[0];
        area[1] = -area[1];
        area[2] = -area[2];
      }
      WallPiece piece;
      piece.Vertex = vertex;
      for (int k = 0; k < 3; ++k)
      {
        piece.Area[k] = area[k];
      }
      wall.push_back(piece);
    }
  }

  // 5. Vertex-to-vertex CSR. Each edge contributes one entry to each endpoint, with the
  //    area vector pointing out of that endpoint's dual cell; a wall piece contributes an
  //    entry with no neighbour, which is how the update knows to take clean fluid.
  std::vector<vtkIdType> offset(static_cast<size_t>(numPoints) + 1, 0);
  for (size_t edge = 0; edge < edgeOther.size(); ++edge)
  {
    ++offset[static_cast<size_t>(edgeVertex[edge]) + 1];
    ++offset[static_cast<size_t>(edgeOther[edge]) + 1];
  }
  for (const WallPiece& piece : wall)
  {
    ++offset[static_cast<size_t>(piece.Vertex) + 1];
  }
  for (vtkIdType vertex = 0; vertex < numPoints; ++vertex)
  {
    offset[static_cast<size_t>(vertex) + 1] += offset[static_cast<size_t>(vertex)];
  }
  const std::size_t entries = static_cast<std::size_t>(offset[static_cast<size_t>(numPoints)]);
  std::vector<int>   neighbour(entries, -1);
  std::vector<float> entryArea(entries * 3, 0.0f);
  {
    std::vector<vtkIdType> cursor(offset.begin(), offset.end() - 1);
    auto                   store = [&](int vertex, int other, const double* area, double sign)
    {
      const vtkIdType slot = cursor[static_cast<size_t>(vertex)]++;
      neighbour[static_cast<size_t>(slot)] = other;
      for (int i = 0; i < 3; ++i)
      {
        entryArea[static_cast<size_t>(3 * slot + i)] = static_cast<float>(sign * area[i]);
      }
    };
    for (size_t edge = 0; edge < edgeOther.size(); ++edge)
    {
      const double* area = &edgeArea[3 * edge];
      store(edgeVertex[edge], edgeOther[edge], area, 1.0);
      store(edgeOther[edge], edgeVertex[edge], area, -1.0);
    }
    for (const WallPiece& piece : wall)
    {
      store(piece.Vertex, -1, piece.Area, 1.0);
    }
  }

  // 6. Closedness of every dual cell. The lateral faces have to add up to zero for a
  //    closed polyhedron; a large value here means the dual geometry is wrong, and
  //    nothing downstream would say so. Reported with the topology, like the divergence
  //    diagnostic of the primal scheme.
  double closedness = 0.0;
  for (vtkIdType vertex = 0; vertex < numPoints; ++vertex)
  {
    double sum[3]  = { 0.0, 0.0, 0.0 };
    double total   = 0.0;
    for (vtkIdType k = offset[static_cast<size_t>(vertex)];
         k < offset[static_cast<size_t>(vertex) + 1]; ++k)
    {
      for (int i = 0; i < 3; ++i)
      {
        sum[i] += static_cast<double>(entryArea[static_cast<size_t>(3 * k + i)]);
      }
      total += std::abs(static_cast<double>(entryArea[static_cast<size_t>(3 * k)])) +
        std::abs(static_cast<double>(entryArea[static_cast<size_t>(3 * k + 1)])) +
        std::abs(static_cast<double>(entryArea[static_cast<size_t>(3 * k + 2)]));
    }
    if (total > 0.0)
    {
      closedness = std::max(closedness, (std::abs(sum[0]) + std::abs(sum[1]) + std::abs(sum[2])) / total);
    }
  }

  // 7. Replace the unknowns: the primal arrays are dead for this scheme.
  state.NumCells = numPoints;
  state.CellCenter.assign(static_cast<size_t>(3 * numPoints), 0.0);
  for (vtkIdType vertex = 0; vertex < numPoints; ++vertex)
  {
    for (int i = 0; i < 3; ++i)
    {
      state.CellCenter[static_cast<size_t>(3 * vertex + i)] =
        coordinates[static_cast<size_t>(3 * vertex + i)];
    }
  }
  state.PrimalCellVolume = std::move(state.CellVolume);
  state.CellVolume = std::move(dualVolume);
  state.CellFaceOffset = std::move(offset);
  state.CellFaceNeighbour = std::move(neighbour);
  state.EntryArea = std::move(entryArea);
  state.VertexVolume = vertexVolume;
  std::vector<FaceRecord>().swap(state.Faces);
  std::vector<int>().swap(state.CellFaces);

  if (this->Precision == PRECISION_FLOAT32)
  {
    state.Float.Allocate(numPoints, 0, entries);
    state.Double = Internals::Field<double>();
  }
  else
  {
    state.Double.Allocate(numPoints, 0, entries);
    state.Float = Internals::Field<float>();
  }
  state.TopologyPrecision = this->Precision;
  state.TopologyScheme    = this->SpatialScheme;
  state.StateValid        = false;

  if (state.Run)
  {
    const double relativeVolume = primalVolume > 0.0 ? vertexVolume / primalVolume - 1.0 : 0.0;
    state.Run->Write("topology done scheme=P1 vertices=" + Num(numPoints) +
      " entries=" + Num(entries) + " dual_volume=" + Num(vertexVolume) +
      " mesh_volume=" + Num(primalVolume) +
      " closedness=" + Num(closedness) +
      " elapsed_ms=" + Num(MillisecondsSince(buildStart)));
    if (std::abs(relativeVolume) > 1e-6)
    {
      state.Run->Write("the dual cells cover " + Num(vertexVolume) + " against a mesh volume of " +
          Num(primalVolume) + " (relative " + Num(relativeVolume) + ")",
        {}, vespa::LogLevel::Warning);
    }
  }
  return true;
}

//------------------------------------------------------------------------------
vtkSHYXDyeTransport::VelocitySource vtkSHYXDyeTransport::ResolveVelocityArray(
  vtkUnstructuredGrid* input)
{
  VelocitySource source;

  if (this->VelocityArrayName && this->VelocityArrayName[0] != '\0')
  {
    // A name the input still carries always wins: that is the user saying which field is
    // the velocity field.
    source.Array = input->GetCellData()->GetArray(this->VelocityArrayName);
    if (!source.Array)
    {
      if (vtkDataArray* point = input->GetPointData()->GetArray(this->VelocityArrayName))
      {
        source.Array        = point;
        source.CellCentered = false;
      }
    }
    if (!source.Array)
    {
      // The name outlived the input it was chosen for -- opening another case leaves the
      // property alone. Guess below instead of failing the update on a stale name.
      source.NameMissing = true;
      source.Guessed     = true;
    }
  }
  else
  {
    source.Guessed = true;
  }

  if (!source.Array)
  {
    // Active vectors, cell data first: what a reader marks, and what this filter used
    // before it had a fallback at all.
    vtkDataArray* vectors = input->GetCellData()->GetVectors();
    if (vectors && vectors->GetNumberOfComponents() == 3)
    {
      source.Array = vectors;
    }
    else if ((vectors = input->GetPointData()->GetVectors()) &&
      vectors->GetNumberOfComponents() == 3)
    {
      source.Array        = vectors;
      source.CellCentered = false;
    }
  }

  if (!source.Array)
  {
    // A name that reads like a velocity beats locality; locality only breaks the tie
    // between equally good names, so a cell array called `vorticity` cannot shadow a
    // point array called `velocity`.
    if (vtkDataArray* pick = FindNamedVelocity(input->GetCellData()))
    {
      source.Array = pick;
    }
    else if (vtkDataArray* pick = FindNamedVelocity(input->GetPointData()))
    {
      source.Array        = pick;
      source.CellCentered = false;
    }
  }

  if (!source.Array)
  {
    // Nothing left but position. One candidate is the velocity by elimination; several
    // make it a bet, which the resolved-array report below says out loud.
    if (vtkDataArray* pick = FindTripleArray(input->GetCellData()))
    {
      source.Array = pick;
    }
    else if (vtkDataArray* pick = FindTripleArray(input->GetPointData()))
    {
      source.Array        = pick;
      source.CellCentered = false;
    }
  }

  // Record the choice. A guessed array is the usual reason the dye travels the wrong way,
  // and nothing else on the output says which array ran: this feeds the field-data report,
  // warns once per distinct stale name and logs one line per change of resolution.
  this->Internal->LastVelocityArray     = source.Array && source.Array->GetName()
      ? source.Array->GetName()
      : "";
  this->Internal->LastVelocityArrayAuto = source.Guessed ? 1 : 0;
  const char* origin = source.NameMissing ? "auto-stale" : (source.Guessed ? "auto" : "name");

  if (source.NameMissing && source.Array &&
    this->Internal->VelocityNameWarned != this->VelocityArrayName)
  {
    // Once per distinct stale name: a long run would otherwise repeat it on every executed
    // frame, and the log line below records the resolution everywhere else. An input with
    // nothing to fall back on is not warned here -- reading the velocity then fails
    // outright, which is the clearer message.
    this->Internal->VelocityNameWarned = this->VelocityArrayName;
    vtkWarningMacro("The input has no array named '" << this->VelocityArrayName << "'; the "
                    << "velocity is read from '" << this->Internal->LastVelocityArray << "' ("
                    << (source.CellCentered ? "cell" : "point")
                    << " data) instead. Set Velocity Array to pin a different one.");
  }

  if (this->Internal->Run)
  {
    std::string resolution = this->Internal->LastVelocityArray;
    resolution += source.CellCentered ? "|cell|" : "|point|";
    resolution += origin;
    if (this->Internal->VelocityResolutionLogged != resolution)
    {
      this->Internal->VelocityResolutionLogged = resolution;
      this->Internal->Run->Write("velocity array=" +
        (this->Internal->LastVelocityArray.empty()
            ? std::string("none")
            : "\"" + this->Internal->LastVelocityArray + "\"") +
        " field=" +
        (this->Internal->LastVelocityArray.empty() ? "none"
                                                   : (source.CellCentered ? "cell" : "point")) +
        " source=" + origin);
    }
  }
  return source;
}

//------------------------------------------------------------------------------
template <typename Real>
bool vtkSHYXDyeTransport::ExtractVelocity(
  vtkUnstructuredGrid* input, std::vector<Real>& velocity)
{
  if (!this->IsVertexCentred())
  {
    return this->ExtractCellVelocity<Real>(input, velocity);
  }
  // P1 scheme: the velocity has to live where the unknowns live. A point array is used
  // as it is; a cell array is lumped onto the vertices by cell volume, which is the
  // consistent (L2-projected) companion of the lumped mass matrix.
  const Internals&     state     = *this->Internal;
  const vtkIdType      numPoints = input->GetNumberOfPoints();
  const VelocitySource source    = this->ResolveVelocityArray(input);
  vtkDataArray* const  array     = source.Array;
  if (!array)
  {
    vtkErrorMacro("The input carries no 3-component array to use as the velocity. Add one "
                  "(U, Velocity, ...) or set VelocityArrayName to a 3-component array "
                  "(cell or point data).");
    return false;
  }
  if (array->GetNumberOfComponents() != 3)
  {
    vtkErrorMacro("Velocity array '" << array->GetName() << "' has "
                                     << array->GetNumberOfComponents()
                                     << " components; exactly 3 are required.");
    return false;
  }
  velocity.assign(static_cast<size_t>(3 * numPoints), 0.0);

  std::atomic<vtkIdType> invalid(-1);
  if (!source.CellCentered)
  {
    if (array->GetNumberOfTuples() < numPoints)
    {
      vtkErrorMacro("Point velocity array '" << array->GetName() << "' has only "
                                             << array->GetNumberOfTuples() << " tuples for "
                                             << numPoints << " mesh vertices.");
      return false;
    }
    vtkSMPTools::For(0, numPoints,
      [&](vtkIdType begin, vtkIdType end)
      {
        double value[3];
        for (vtkIdType pointId = begin; pointId < end; ++pointId)
        {
          array->GetTuple(pointId, value);
          if (!std::isfinite(value[0]) || !std::isfinite(value[1]) || !std::isfinite(value[2]))
          {
            invalid.store(pointId, std::memory_order_relaxed);
          }
          for (size_t i = 0; i < 3; ++i)
          {
            velocity[static_cast<size_t>(3 * pointId) + i] = value[i];
          }
        }
      });
  }
  else
  {
    const vtkIdType cells = input->GetNumberOfCells();
    if (array->GetNumberOfTuples() < cells)
    {
      vtkErrorMacro("Cell velocity array '" << array->GetName() << "' has only "
                                            << array->GetNumberOfTuples() << " tuples for "
                                            << cells << " cells.");
      return false;
    }
    const std::vector<double>& cellVolume = state.PrimalCellVolume;
    if (cellVolume.size() != static_cast<size_t>(cells) ||
      state.PointCellOffset.size() != static_cast<size_t>(numPoints) + 1)
    {
      vtkErrorMacro("The vertex-to-cell map is missing; the P1 scheme cannot lump a "
                    "cell-centred velocity onto the vertices.");
      return false;
    }
    vtkSMPTools::For(0, numPoints,
      [&](vtkIdType begin, vtkIdType end)
      {
        double value[3];
        for (vtkIdType pointId = begin; pointId < end; ++pointId)
        {
          const vtkIdType first = state.PointCellOffset[static_cast<size_t>(pointId)];
          const vtkIdType last  = state.PointCellOffset[static_cast<size_t>(pointId) + 1];
          double          sum[3] = { 0.0, 0.0, 0.0 };
          double          weight = 0.0;
          for (vtkIdType k = first; k < last; ++k)
          {
            const int  cellId = state.PointCells[static_cast<size_t>(k)];
            const double w    = cellVolume[static_cast<size_t>(cellId)];
            array->GetTuple(cellId, value);
            for (size_t i = 0; i < 3; ++i)
            {
              sum[i] += w * value[i];
            }
            weight += w;
          }
          if (!(weight > 0.0))
          {
            invalid.store(pointId, std::memory_order_relaxed);
            continue;
          }
          for (size_t i = 0; i < 3; ++i)
          {
            velocity[static_cast<size_t>(3 * pointId) + i] = sum[i] / weight;
          }
        }
      });
  }
  if (invalid.load() >= 0)
  {
    vtkErrorMacro("Vertex " << invalid.load() << " has a non-finite or missing velocity.");
    return false;
  }
  return true;
}

//------------------------------------------------------------------------------
template <typename Real>
bool vtkSHYXDyeTransport::ExtractCellVelocity(
  vtkUnstructuredGrid* input, std::vector<Real>& velocity)
{
  const vtkIdType numCells = this->Internal->NumCells;
  velocity.assign(static_cast<size_t>(3 * numCells), 0.0);

  const VelocitySource source       = this->ResolveVelocityArray(input);
  vtkDataArray* const  array        = source.Array;
  const bool           cellCentered = source.CellCentered;
  if (!array)
  {
    vtkErrorMacro("The input carries no 3-component array to use as the velocity. Add one "
                  "(U, Velocity, ...) or set VelocityArrayName to a 3-component array "
                  "(cell or point data).");
    return false;
  }

  if (array->GetNumberOfComponents() != 3)
  {
    vtkErrorMacro("Velocity array '" << array->GetName() << "' has "
                                     << array->GetNumberOfComponents()
                                     << " components; exactly 3 are required.");
    return false;
  }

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
          velocity[static_cast<size_t>(3 * cellId)]     = value[0];
          velocity[static_cast<size_t>(3 * cellId) + 1] = value[1];
          velocity[static_cast<size_t>(3 * cellId) + 2] = value[2];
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
          velocity[static_cast<size_t>(3 * cellId) + static_cast<size_t>(component)] = averaged;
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
  state.SourceVolume = 0.0;
  ++state.SourceEpoch;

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
                                           << " contains no cell centre. Check SourceCenter and "
                                              "SourceRadius.");
    return false;
  }

  state.SourceVolume = volume;
  if (state.Run)
  {
    state.Run->Write("source cells=" + Num(state.SourceCells.size()) + " volume=" +
      Num(state.SourceVolume) + " mode=" + std::to_string(this->SourceMode));
  }
  return true;
}

//------------------------------------------------------------------------------
template <typename Real>
bool vtkSHYXDyeTransport::SampleVelocity(double time, std::vector<Real>& velocity)
{
  auto& field  = Internals::Select<Real>::Get(*this->Internal);
  auto& frames = field.Frames;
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

  const auto&  lower  = frames[upper - 1];
  const auto&  higher = frames[upper];
  const double span   = higher.Time - lower.Time;
  double       alpha  = span > 0.0 ? (time - lower.Time) / span : 0.0;
  alpha               = std::min(1.0, std::max(0.0, alpha));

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
template <typename Real>
bool vtkSHYXDyeTransport::ComputeFlux(const std::vector<Real>& velocity)
{
  if (this->IsVertexCentred())
  {
    return this->ComputeFluxFem<Real>(velocity);
  }
  Internals&      state     = *this->Internal;
  auto&           field     = Internals::Select<Real>::Get(state);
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
        field.Flux[static_cast<size_t>(faceId)] =
          u[0] * face.AreaVector[0] + u[1] * face.AreaVector[1] + u[2] * face.AreaVector[2];
      }
    });

  // Pass 2: each cell reads only its own faces, so the per-cell sums are race free
  // and the divergence diagnostic reduces to a thread-local maximum. The same pass
  // flattens the flux onto the cell-to-face layout the advection loop reads, so the
  // rebuild needs one walk over the entries instead of two: what an entry contributes
  // is fully described by the face flux and the direction bit packed into the entry.
  //
  // The same pass records the smallest cell step together with the cell that owns
  // it, and samples the step and the cell thickness over a fixed stride. The stride
  // is derived from the cell count, not from the thread count, so the sampled set
  // (and therefore the reported median) is the same number on every machine.
  const vtkIdType sampleStride = std::max<vtkIdType>(1, cellCount / 8192);
  if (field.CellFaceFlux.size() != state.CellFaces.size())
  {
    field.CellFaceFlux.assign(state.CellFaces.size(), Real(0));
  }
  vtkSMPThreadLocal<FluxReduction> reductionLocal;
  vtkSMPTools::For(0, cellCount,
    [&](vtkIdType begin, vtkIdType end)
    {
      FluxReduction& reduction = reductionLocal.Local();
      for (vtkIdType cellId = begin; cellId < end; ++cellId)
      {
        const size_t index   = static_cast<size_t>(cellId);
        double       outFlux = 0.0;
        double       sum     = 0.0;
        double       sumAbs  = 0.0;
        for (vtkIdType k = state.CellFaceOffset[index]; k < state.CellFaceOffset[index + 1]; ++k)
        {
          const int    entry      = state.CellFaces[static_cast<size_t>(k)];
          const double flux       = field.Flux[static_cast<size_t>(FaceOfCellFace(entry))];
          const double signedFlux = OwnsCellFace(entry) ? flux : -flux;
          field.CellFaceFlux[static_cast<size_t>(k)] = static_cast<Real>(signedFlux);
          if (signedFlux > 0.0)
          {
            outFlux += signedFlux;
          }
          sum += signedFlux;
          sumAbs += std::abs(flux);
        }
        field.OutFlux[index] = static_cast<Real>(outFlux);
        reduction.Add(cellId, state.CellVolume[index], outFlux, sum, sumAbs);
        if (outFlux > 0.0 && cellId % sampleStride == 0)
        {
          // V / sum|S| is a thickness: h/6 for a cube of edge h, t/2 for a sliver of
          // thickness t. Comparing it with the same median says whether the limit is a
          // thin cell or a fast one.
          reduction.PushSample(state.CellVolume[index] / outFlux, this->CellThickness(cellId));
        }
      }
    });

  FluxReduction reduction;
  for (auto it = reductionLocal.begin(); it != reductionLocal.end(); ++it)
  {
    reduction.Merge(*it);
  }
  this->template FinishFluxBuild<Real>(reduction, &velocity, nullptr, 0.0);
  return true;
}

//------------------------------------------------------------------------------
template <typename Real>
bool vtkSHYXDyeTransport::ComputeFluxFem(const std::vector<Real>& velocity)
{
  Internals&      state = *this->Internal;
  auto&           field = Internals::Select<Real>::Get(state);
  const vtkIdType dofs  = state.NumCells;
  if (velocity.size() != static_cast<size_t>(3 * dofs) || state.EntryArea.size() !=
      3 * state.CellFaceNeighbour.size())
  {
    vtkErrorMacro("The P1 flux needs one velocity per vertex and the dual-face geometry.");
    return false;
  }
  if (field.CellFaceFlux.size() != state.CellFaceNeighbour.size())
  {
    field.CellFaceFlux.assign(state.CellFaceNeighbour.size(), Real(0));
  }

  const vtkIdType                  sampleStride = std::max<vtkIdType>(1, dofs / 8192);
  vtkSMPThreadLocal<FluxReduction> reductionLocal;
  vtkSMPTools::For(0, dofs,
    [&](vtkIdType begin, vtkIdType end)
    {
      FluxReduction& reduction = reductionLocal.Local();
      for (vtkIdType dof = begin; dof < end; ++dof)
      {
        const size_t index = static_cast<size_t>(dof);
        const size_t base  = static_cast<size_t>(3 * dof);
        double       outFlux = 0.0;
        double       sum     = 0.0;
        double       sumAbs  = 0.0;
        for (vtkIdType k = state.CellFaceOffset[index]; k < state.CellFaceOffset[index + 1]; ++k)
        {
          const int    other = state.CellFaceNeighbour[static_cast<size_t>(k)];
          const float* area  = &state.EntryArea[static_cast<size_t>(3 * k)];
          double       face[3] = { static_cast<double>(velocity[base]),
                  static_cast<double>(velocity[base + 1]),
                  static_cast<double>(velocity[base + 2]) };
          if (other >= 0)
          {
            const size_t otherBase = static_cast<size_t>(3 * other);
            for (size_t i = 0; i < 3; ++i)
            {
              face[i] = 0.5 * (face[i] + static_cast<double>(velocity[otherBase + i]));
            }
          }
          const double flux = static_cast<double>(area[0]) * face[0] +
            static_cast<double>(area[1]) * face[1] + static_cast<double>(area[2]) * face[2];
          // The dual-face area vector already points out of this vertex, so the flux is
          // the outward one: no per-side sign is needed.
          const Real   stored  = static_cast<Real>(flux);
          const double outward = static_cast<double>(stored);
          field.CellFaceFlux[static_cast<size_t>(k)] = stored;
          if (outward > 0.0)
          {
            outFlux += outward;
          }
          sum += outward;
          sumAbs += std::abs(outward);
        }
        field.OutFlux[index] = static_cast<Real>(outFlux);
        reduction.Add(dof, state.CellVolume[index], outFlux, sum, sumAbs);
        if (outFlux > 0.0 && dof % sampleStride == 0)
        {
          reduction.PushSample(state.CellVolume[index] / outFlux, this->CellThickness(dof));
        }
      }
    });

  FluxReduction reduction;
  for (auto it = reductionLocal.begin(); it != reductionLocal.end(); ++it)
  {
    reduction.Merge(*it);
  }
  this->template FinishFluxBuild<Real>(reduction, &velocity, nullptr, 0.0);
  return true;
}

//------------------------------------------------------------------------------
double vtkSHYXDyeTransport::CellThickness(vtkIdType cellId) const
{
  const Internals& state = *this->Internal;
  const size_t     index = static_cast<size_t>(cellId);
  double           area  = 0.0;
  for (vtkIdType k = state.CellFaceOffset[index]; k < state.CellFaceOffset[index + 1]; ++k)
  {
    if (this->IsVertexCentred())
    {
      // A dual cell's boundary is its dual faces, whose area vectors are stored per entry.
      const size_t base = static_cast<size_t>(3 * k);
      area += std::sqrt(
        static_cast<double>(state.EntryArea[base]) * static_cast<double>(state.EntryArea[base]) +
        static_cast<double>(state.EntryArea[base + 1]) * static_cast<double>(state.EntryArea[base + 1]) +
        static_cast<double>(state.EntryArea[base + 2]) * static_cast<double>(state.EntryArea[base + 2]));
    }
    else
    {
      const FaceRecord& face = state.Faces[static_cast<size_t>(
        FaceOfCellFace(state.CellFaces[static_cast<size_t>(k)]))];
      area += std::sqrt(face.AreaVector[0] * face.AreaVector[0] +
        face.AreaVector[1] * face.AreaVector[1] + face.AreaVector[2] * face.AreaVector[2]);
    }
  }
  return area > 0.0 ? state.CellVolume[index] / area : 0.0;
}

//------------------------------------------------------------------------------
void vtkSHYXDyeTransport::FluxReduction::Add(
  vtkIdType cellId, double volume, double outFlux, double sum, double sumAbs)
{
  if (outFlux > 0.0)
  {
    const double candidate = volume / outFlux;
    if (candidate < this->CourantStep)
    {
      this->CourantStep = candidate;
      this->CourantCell = cellId;
    }
  }
  if (sumAbs > 0.0)
  {
    // Net inflow: the update stops being a convex combination here, so this is where dye
    // accumulates. Ranked by *relative* imbalance, not by absolute flux: what makes a
    // cell a hot spot is sum_in / sum_out, and a cell with tiny fluxes can still amplify
    // a thousandfold.
    const double relative = std::abs(sum) / sumAbs;
    this->Worst           = std::max(this->Worst, relative);
    if (sum < 0.0)
    {
      this->ImbalancedCells += relative > 0.5 ? 1 : 0;
      if (relative > this->SinkRelative)
      {
        this->SinkRelative = relative;
        this->SinkCell     = cellId;
        this->SinkSumAbs   = sumAbs;
      }
    }
  }
}

//------------------------------------------------------------------------------
void vtkSHYXDyeTransport::FluxReduction::Merge(const FluxReduction& other)
{
  this->Worst = std::max(this->Worst, other.Worst);
  if (other.SinkRelative > this->SinkRelative)
  {
    this->SinkRelative = other.SinkRelative;
    this->SinkCell     = other.SinkCell;
    this->SinkSumAbs   = other.SinkSumAbs;
  }
  this->ImbalancedCells += other.ImbalancedCells;
  if (other.CourantStep < this->CourantStep)
  {
    this->CourantStep = other.CourantStep;
    this->CourantCell = other.CourantCell;
  }
  this->Steps.insert(this->Steps.end(), other.Steps.begin(), other.Steps.end());
  this->Thicknesses.insert(
    this->Thicknesses.end(), other.Thicknesses.begin(), other.Thicknesses.end());
}

//------------------------------------------------------------------------------
template <typename Real>
void vtkSHYXDyeTransport::FinishFluxBuild(const FluxReduction& reduction,
  const std::vector<Real>* lower, const std::vector<Real>* upper, double alpha)
{
  Internals&      state     = *this->Internal;
  auto&           field     = Internals::Select<Real>::Get(state);
  const vtkIdType cellCount = state.NumCells;

  this->MaxDivergenceError = reduction.Worst;
  state.SinkCell           = reduction.SinkCell;
  state.SinkRelative       = reduction.SinkRelative;
  state.SinkNet            = 0.0;
  state.SinkAmplification  = 0.0;
  state.ImbalancedCells    = reduction.ImbalancedCells;
  if (reduction.SinkCell >= 0)
  {
    // The absolute inflow and the amplification sum_in / sum_out say how fast dye piles
    // up there. Both come from the reduction, so no per-cell array has to be kept alive
    // for this one cell.
    const double outFlux = field.OutFlux[static_cast<size_t>(reduction.SinkCell)];
    state.SinkNet        = reduction.SinkRelative * reduction.SinkSumAbs;
    // A cell with no outflow at all has nothing to balance the inflow, so the
    // concentration grows without bound: report that as infinity rather than 0.
    state.SinkAmplification = outFlux > 0.0 ? (reduction.SinkSumAbs - outFlux) / outFlux
                                            : std::numeric_limits<double>::infinity();
  }

  const double    courants  = reduction.CourantStep;
  const vtkIdType limitCell = reduction.CourantCell;
  field.CourantStep         = courants;
  field.CourantCell         = limitCell;

  std::vector<double> steps       = reduction.Steps;
  std::vector<double> thicknesses = reduction.Thicknesses;
  std::sort(steps.begin(), steps.end());
  std::sort(thicknesses.begin(), thicknesses.end());
  field.CourantMedian =
    steps.empty() ? courants : steps[steps.size() / 2];
  field.CourantMedianThickness =
    thicknesses.empty() ? 0.0 : thicknesses[thicknesses.size() / 2];

  // The reference the Substep domain resets to: the exact whole-mesh minimum, not the
  // stride sample used for the median above.
  state.CflLimit = courants;

  // A fixed step above the CFL limit is the one thing the automatic choice exists to
  // prevent, so say it once per flux build instead of letting it silently overshoot.
  if (this->Substep > 0.0 && std::isfinite(courants) && courants > 0.0 &&
    this->Substep > courants * 1.05 && state.Run)
  {
    state.Run->Write("substep " + Num(this->Substep) + " is " +
        Num(this->Substep / courants) + " times the CFL limit " + Num(courants) +
        "; the upwind update can overshoot at this step",
      {}, vespa::LogLevel::Warning);
  }

  // Speed of one cell in the field the flux was built from. `upper` is null when `lower`
  // already holds the blended velocity, which is what the host build hands over.
  auto speedAt = [&](vtkIdType cellId)
  {
    const size_t base = static_cast<size_t>(3 * cellId);
    double       speed[3];
    for (size_t k = 0; k < 3; ++k)
    {
      const double lo = static_cast<double>((*lower)[base + k]);
      if (upper)
      {
        const double hi = static_cast<double>((*upper)[base + k]);
        // Rounded through Real because that is what SampleVelocity gives the host build,
        // so both paths report the same number.
        speed[k] = static_cast<double>(static_cast<Real>(lo + alpha * (hi - lo)));
      }
      else
      {
        speed[k] = lo;
      }
    }
    return std::sqrt(speed[0] * speed[0] + speed[1] * speed[1] + speed[2] * speed[2]);
  };

  // Describes one cell: its step, its thickness (volume / total face area) and the speed
  // there. Used for the limiting cell and for the handful of runners-up.
  auto describe = [&](vtkIdType cellId)
  {
    typename Internals::Field<Real>::Limiter limiter;
    limiter.Cell       = cellId;
    const size_t index = static_cast<size_t>(cellId);
    limiter.Step       = field.OutFlux[index] > 0.0
            ? state.CellVolume[index] / field.OutFlux[index]
            : 0.0;
    limiter.Thickness  = this->CellThickness(cellId);
    limiter.Speed      = speedAt(cellId);
    return limiter;
  };

  if (limitCell >= 0)
  {
    const auto   worst     = describe(limitCell);
    const size_t index     = static_cast<size_t>(limitCell);
    field.CourantVolume    = state.CellVolume[index];
    field.CourantOutFlux   = field.OutFlux[index];
    field.CourantThickness = worst.Thickness;
    field.CourantSpeed     = worst.Speed;
  }

  // How many cells sit anywhere near the limit. One bad cell can be removed or merged
  // away; a whole region means the mesh and the velocity field disagree at this
  // resolution, and the remedy is different. The counts decide between them.
  field.CourantWorst.clear();
  field.CourantTight2   = 0;
  field.CourantTight10  = 0;
  field.CourantTight100 = 0;
  if (std::isfinite(courants) && courants > 0.0 && cellCount > 0)
  {
    struct Tight
    {
      vtkIdType Tight2   = 0;
      vtkIdType Tight10  = 0;
      vtkIdType Tight100 = 0;
      // Capped: only the worst few are ever reported, and a pathological mesh must not
      // turn this diagnostic into a second copy of the mesh.
      std::vector<std::pair<double, vtkIdType>> Worst;
    };
    const double             tight2   = courants * 2.0;
    const double             tight10  = courants * 10.0;
    const double             tight100 = courants * 100.0;
    vtkSMPThreadLocal<Tight> tightLocal;
    vtkSMPTools::For(0, cellCount,
      [&](vtkIdType begin, vtkIdType end)
      {
        Tight& tight = tightLocal.Local();
        for (vtkIdType cellId = begin; cellId < end; ++cellId)
        {
          const size_t index   = static_cast<size_t>(cellId);
          const double outFlux = field.OutFlux[index];
          if (!(outFlux > 0.0))
          {
            continue;
          }
          const double step = state.CellVolume[index] / outFlux;
          if (step <= tight2)
          {
            ++tight.Tight2;
            ++tight.Tight10;
            ++tight.Tight100;
            if (tight.Worst.size() < 32)
            {
              tight.Worst.emplace_back(step, cellId);
            }
          }
          else if (step <= tight10)
          {
            ++tight.Tight10;
            ++tight.Tight100;
          }
          else if (step <= tight100)
          {
            ++tight.Tight100;
          }
        }
      });
    std::vector<std::pair<double, vtkIdType>> candidates;
    for (auto it = tightLocal.begin(); it != tightLocal.end(); ++it)
    {
      field.CourantTight2 += it->Tight2;
      field.CourantTight10 += it->Tight10;
      field.CourantTight100 += it->Tight100;
      candidates.insert(candidates.end(), it->Worst.begin(), it->Worst.end());
    }
    std::sort(candidates.begin(), candidates.end());
    const size_t reported = std::min<size_t>(10, candidates.size());
    for (size_t i = 0; i < reported; ++i)
    {
      field.CourantWorst.push_back(describe(candidates[i].second));
    }
  }
  this->template ReportCourantLimit<Real>();

  field.FluxValid    = true;
  field.FluxOnDevice = false;
  ++state.FluxEpoch;
  state.LastFluxBackend = "CPU";
}

//------------------------------------------------------------------------------
template <typename Real>
bool vtkSHYXDyeTransport::ComputeFluxOnGpu(std::uint64_t velocitySignature,
  const std::vector<Real>& lower, const std::vector<Real>& upper, double alpha)
{
  Internals&      state = *this->Internal;
  auto&           field = Internals::Select<Real>::Get(state);
  const vtkIdType cells = state.NumCells;
  // The device rebuild is written against the cell-to-face mapping of the finite-volume
  // scheme; the P1 dual faces have no such array, so that scheme builds on the host and
  // uploads (its rebuild is cheaper to begin with -- one entry per mesh edge).
  if (this->IsVertexCentred())
  {
    return false;
  }
  if (cells <= 0 || lower.size() != static_cast<size_t>(3 * cells) ||
    upper.size() != lower.size())
  {
    return false;
  }
  if (!state.Gpu)
  {
    state.Gpu = std::make_unique<vespa::DyeGpuBackend>();
  }
  std::string reason;
  if (!vespa::DyeGpuBackend::Available(&reason))
  {
    this->AbandonGpu(reason);
    return false;
  }
  if (sizeof(vtkIdType) != sizeof(std::int64_t))
  {
    this->AbandonGpu("this VTK build does not use 64-bit vtkIdType");
    return false;
  }
  const std::int64_t entries = static_cast<std::int64_t>(state.CellFaces.size());
  if (!state.Gpu->SyncTopology(state.TopologySignature, cells, entries,
        state.CellFaceOffset.data(), state.CellFaceNeighbour.data(), state.CellVolume.data(),
        this->Precision == PRECISION_FLOAT64))
  {
    this->AbandonGpu(state.Gpu->LastError());
    return false;
  }
  if (!state.Gpu->SupportsFluxRebuild())
  {
    // The driver refused the flux kernel. That costs the rebuild, not the substeps, so
    // the host build takes this one and the substep loop still runs on the device.
    return false;
  }
  // The face records sit one struct apart on the host, so the area vectors go over as a
  // strided view instead of a gathered copy that would cost hundreds of MB.
  const double* areaVectors = reinterpret_cast<const double*>(state.Faces.data()) +
    offsetof(FaceRecord, AreaVector) / sizeof(double);
  if (!state.Gpu->SyncFluxGeometry(state.TopologySignature,
        static_cast<std::int64_t>(state.Faces.size()), entries, state.CellFaces.data(),
        areaVectors, static_cast<std::int64_t>(sizeof(FaceRecord) / sizeof(double))))
  {
    this->AbandonGpu(state.Gpu->LastError());
    return false;
  }
  if (!state.Gpu->SyncVelocity(velocitySignature, lower.data(), upper.data()))
  {
    this->AbandonGpu(state.Gpu->LastError());
    return false;
  }
  state.GpuSums.resize(static_cast<size_t>(cells) * 3);
  if (!state.Gpu->RebuildFlux(alpha, state.GpuSums.data()))
  {
    this->AbandonGpu(state.Gpu->LastError());
    return false;
  }

  // Only the three per-cell sums come back: the per-entry flux the kernel wrote stays on
  // the device and is what the substep loop reads, so nothing else crosses the bus.
  const float*              sums         = state.GpuSums.data();
  const float*              fluxSum      = sums + cells;
  const float*              fluxSumAbs   = sums + 2 * cells;
  const vtkIdType           sampleStride = std::max<vtkIdType>(1, cells / 8192);
  vtkSMPThreadLocal<FluxReduction> reductionLocal;
  vtkSMPTools::For(0, cells,
    [&](vtkIdType begin, vtkIdType end)
    {
      FluxReduction& reduction = reductionLocal.Local();
      for (vtkIdType cellId = begin; cellId < end; ++cellId)
      {
        const size_t index   = static_cast<size_t>(cellId);
        const double outFlux = static_cast<double>(sums[index]);
        field.OutFlux[index] = static_cast<Real>(outFlux);
        reduction.Add(cellId, state.CellVolume[index], outFlux,
          static_cast<double>(fluxSum[index]), static_cast<double>(fluxSumAbs[index]));
        if (outFlux > 0.0 && cellId % sampleStride == 0)
        {
          reduction.PushSample(state.CellVolume[index] / outFlux, this->CellThickness(cellId));
        }
      }
    });
  FluxReduction reduction;
  for (auto it = reductionLocal.begin(); it != reductionLocal.end(); ++it)
  {
    reduction.Merge(*it);
  }
  this->template FinishFluxBuild<Real>(reduction, &lower, &upper, alpha);
  // The device already holds this flux, so PrepareGpu has nothing to upload for it.
  field.FluxOnDevice = true;
  state.GpuFluxEpoch = state.FluxEpoch;
  state.LastFluxBackend = std::string("OpenCL: ") + vespa::DyeGpuBackend::DeviceName();
  return true;
}

//------------------------------------------------------------------------------
template <typename Real>
void vtkSHYXDyeTransport::ReportCourantLimit()
{
  Internals& state = *this->Internal;
  auto&      field = Internals::Select<Real>::Get(state);
  // An all-stagnant mesh leaves the step at infinity (nothing constrains dt); there
  // is nothing to report and no ratio to compute.
  if (field.CourantCell < 0 || !std::isfinite(field.CourantStep) ||
    !(field.CourantStep > 0.0))
  {
    return;
  }

  const double ratio =
    field.CourantMedian > 0.0 ? field.CourantMedian / field.CourantStep : 1.0;
  // The report is written when the story changes, not on every flux rebuild: a
  // time-varying run rebuilds the flux every substep, and 14 lines plus a flush per
  // substep turns a diagnostic into a second copy of the log. Same cell and a ratio
  // within 20% is the same story.
  const bool sameStory = state.CourantReported && state.CourantReportedCell == field.CourantCell &&
    ratio <= 1.2 * state.CourantReportedRatio && ratio >= 0.8 * state.CourantReportedRatio;
  if (sameStory)
  {
    return;
  }
  state.CourantReported       = true;
  state.CourantReportedCell   = field.CourantCell;
  state.CourantReportedRatio  = ratio;
  // V / sum|S| is a length, so this ratio says whether the limiting cell is thin
  // (a sliver) or merely fast. Comparing speeds would not: a sliver's speed is
  // whatever its neighbours have.
  const double thin = field.CourantThickness > 0.0 && field.CourantMedianThickness > 0.0
    ? field.CourantMedianThickness / field.CourantThickness
    : 0.0;
  const size_t     cell   = static_cast<size_t>(field.CourantCell);
  const double*    centre = &state.CellCenter[3 * cell];
  std::ostringstream line;
  line.imbue(std::locale::classic());
  line << std::setprecision(6) << "cfl limit cell=" << field.CourantCell << " centre=("
       << centre[0] << ", " << centre[1] << ", " << centre[2] << ") dt="
       << field.CourantStep * this->MaxCourant << " step=" << field.CourantStep
       << " median_step=" << field.CourantMedian << " ratio=" << ratio
       << " volume=" << field.CourantVolume << " thickness=" << field.CourantThickness
       << " median_thickness=" << field.CourantMedianThickness
       << " speed=" << field.CourantSpeed << " out_flux=" << field.CourantOutFlux;
  if (state.Run)
  {
    state.Run->Write(line.str());
  }

  // Where the face fluxes do not sum to zero cell by cell, the update is no longer a
  // convex combination and the concentration is free to grow: that is the hot spot a
  // viewer sees as a hard-edged patch, and it is the velocity field, not the scheme.
  if (state.SinkCell >= 0 && this->MaxDivergenceError > 0.05)
  {
    const double*    centre = &state.CellCenter[3 * static_cast<size_t>(state.SinkCell)];
    std::ostringstream sink;
    sink.imbue(std::locale::classic());
    sink << std::setprecision(6) << "divergence sink cell=" << state.SinkCell << " centre=("
         << centre[0] << ", " << centre[1] << ", " << centre[2]
         << ") relative=" << state.SinkRelative << " amplification=" << state.SinkAmplification
         << " net_in=" << state.SinkNet << " cells_over_half=" << state.ImbalancedCells
         << " max=" << this->MaxDivergenceError;
    if (state.Run)
    {
      state.Run->Write(sink.str());
    }
  }

  // Where the rest of the mesh sits, and the worst handful with their geometry. One
  // cell can be removed or merged; a region means the mesh and the velocity disagree
  // at this resolution, and then removing a cell would only move the problem.
  {
    std::ostringstream spread;
    spread.imbue(std::locale::classic());
    spread << "cfl spread cells=" << state.NumCells << " below_2x=" << field.CourantTight2
           << " below_10x=" << field.CourantTight10 << " below_100x=" << field.CourantTight100
           << " median_step=" << field.CourantMedian;
    if (state.Run)
    {
      state.Run->Write(spread.str());
    }
  }
  if (ratio >= 10.0)
  {
    for (size_t i = 0; i < field.CourantWorst.size(); ++i)
    {
      const typename Internals::Field<Real>::Limiter& limiter = field.CourantWorst[i];
      const double* centre = &state.CellCenter[3 * static_cast<size_t>(limiter.Cell)];
      std::ostringstream entry;
      entry.imbue(std::locale::classic());
      entry << std::setprecision(6) << "cfl worst rank=" << (i + 1) << " cell=" << limiter.Cell
            << " centre=(" << centre[0] << ", " << centre[1] << ", " << centre[2]
            << ") step=" << limiter.Step << " thickness=" << limiter.Thickness
            << " speed=" << limiter.Speed;
      if (state.Run)
      {
        state.Run->Write(entry.str());
      }
    }
  }
  // Below 10x the cell is within the spread an unstructured mesh already has; the
  // report above is enough. Above it the run is being paid for by one bad cell.
  if (ratio < 10.0)
  {
    return;
  }
  // Warn once per offending cell, and again if the story changes: a time-varying
  // velocity can move the limit to another cell or make it much worse.
  if (state.CourantWarnedCell == field.CourantCell &&
    ratio < 2.0 * state.CourantWarnedRatio)
  {
    return;
  }
  state.CourantWarnedCell  = field.CourantCell;
  state.CourantWarnedRatio = ratio;
  std::ostringstream text;
  text.imbue(std::locale::classic());
  text << std::setprecision(4) << "Cell " << field.CourantCell << " at (" << centre[0] << ", "
       << centre[1] << ", " << centre[2] << ") sets the global time step to "
       << field.CourantStep * this->MaxCourant << " s. A typical cell in this mesh allows "
       << field.CourantMedian << " s, so every output frame costs about " << ratio
       << " times the substeps the mesh otherwise needs. ";
  if (thin > 3.0)
  {
    text << "Its thickness (volume / total face area) is " << field.CourantThickness
         << ", " << thin << " times thinner than typical, so it is a sliver: the mesh "
         << "has a degenerate cell here. Repair it upstream (MeshChecker, "
         << "AutoMeshRepair) or exclude this region -- the scheme is still conservative "
         << "and bounded, it just needs the extra substeps to get there.";
  }
  else
  {
    text << "Its thickness is normal (" << field.CourantThickness
         << " against " << field.CourantMedianThickness
         << " typical) but its speed is " << field.CourantSpeed
         << ", so the velocity array is the outlier here -- check for a spike at this "
         << "location before blaming the mesh.";
  }
  if (state.Run)
  {
    state.Run->Write(text.str(), {}, vespa::LogLevel::Warning);
  }
  vtkWarningMacro(<< text.str());
}

//------------------------------------------------------------------------------
template <typename Real>
double vtkSHYXDyeTransport::CourantLimit()
{
  if (this->Substep > 0.0)
  {
    // The caller pinned this step; ComputeFlux warned once if it is above the CFL
    // limit, which is the only thing the automatic choice protects against.
    return this->Substep;
  }
  auto& field = Internals::Select<Real>::Get(*this->Internal);
  return field.CourantStep * this->MaxCourant;
}

//------------------------------------------------------------------------------
template <typename Real>
bool vtkSHYXDyeTransport::Advect(double dt)
{
  Internals& state = *this->Internal;
  auto&      field = Internals::Select<Real>::Get(state);

  // One Jacobi pass: each cell reads only the previous concentration and writes its
  // own new value into Rhs, so the two arrays can be swapped afterwards. This used
  // to be two passes (assemble, then update) over the whole mesh.
  vtkSMPTools::For(0, state.NumCells,
    [&](vtkIdType begin, vtkIdType end)
    {
      for (vtkIdType cellId = begin; cellId < end; ++cellId)
      {
        const size_t index = static_cast<size_t>(cellId);
        double       rhs   = 0.0;
        for (vtkIdType k = state.CellFaceOffset[index]; k < state.CellFaceOffset[index + 1]; ++k)
        {
          // CellFaceFlux is already outward from this cell and contiguous.
          const double outward = field.CellFaceFlux[static_cast<size_t>(k)];
          const int    other   = state.CellFaceNeighbour[static_cast<size_t>(k)];
          double       upwind;
          if (outward > 0.0)
          {
            upwind = field.Concentration[index];
          }
          else if (other >= 0)
          {
            upwind = field.Concentration[static_cast<size_t>(other)];
          }
          else
          {
            // Inflow across a boundary face carries clean fluid.
            upwind = 0.0;
          }
          rhs -= outward * upwind;
        }
        double value = field.Concentration[index] + dt * rhs / state.CellVolume[index];
        if (!(value > 0.0))
        {
          // The upwind update is monotone for Courant <= 1; a negative value here
          // is roundoff, and clamping it cannot leak the scalar anywhere.
          value = 0.0;
        }
        field.Rhs[index] = static_cast<Real>(value);
      }
    });

  std::swap(field.Concentration, field.Rhs);
  return true;
}

//------------------------------------------------------------------------------
double vtkSHYXDyeTransport::SourceIncrement(double time, double dt) const
{
  const Internals& state = *this->Internal;
  if (this->SourceMode == SOURCE_INITIAL_BLOB || state.SourceCells.empty() ||
    state.SourceVolume <= 0.0)
  {
    return 0.0;
  }
  double rate = this->InjectionRate;
  if (this->SourceMode == SOURCE_BOLUS && (time < 0.0 || time > this->BolusDuration))
  {
    rate = 0.0;
  }
  return rate > 0.0 ? rate * dt / state.SourceVolume : 0.0;
}

//------------------------------------------------------------------------------
template <typename Real>
void vtkSHYXDyeTransport::InjectSource(double increment)
{
  Internals& state = *this->Internal;
  if (!(increment > 0.0) || state.SourceCells.empty())
  {
    return;
  }
  auto&           field       = Internals::Select<Real>::Get(state);
  const vtkIdType sourceCount = static_cast<vtkIdType>(state.SourceCells.size());
  vtkSMPTools::For(0, sourceCount,
    [&](vtkIdType begin, vtkIdType end)
    {
      for (vtkIdType i = begin; i < end; ++i)
      {
        field.Concentration[static_cast<size_t>(state.SourceCells[static_cast<size_t>(i)])] +=
          increment;
      }
    });
}

//------------------------------------------------------------------------------
template <typename Real>
bool vtkSHYXDyeTransport::PrepareGpu()
{
  Internals& state = *this->Internal;
  auto&      field = Internals::Select<Real>::Get(state);
  if (this->UseGPU == 0 || state.GpuFailed)
  {
    return false;
  }
  if (!state.Gpu)
  {
    state.Gpu = std::make_unique<vespa::DyeGpuBackend>();
  }
  std::string reason;
  if (!vespa::DyeGpuBackend::Available(&reason))
  {
    this->AbandonGpu(reason);
    return false;
  }
  if (sizeof(vtkIdType) != sizeof(std::int64_t))
  {
    this->AbandonGpu("this VTK build does not use 64-bit vtkIdType");
    return false;
  }
  const bool doublePrecision = std::is_same_v<Real, double>;
  if (!state.Gpu->SyncTopology(state.TopologySignature, state.NumCells,
        static_cast<std::int64_t>(field.CellFaceFlux.size()),
        reinterpret_cast<const std::int64_t*>(state.CellFaceOffset.data()),
        state.CellFaceNeighbour.data(), state.CellVolume.data(), doublePrecision))
  {
    this->AbandonGpu(state.Gpu->LastError());
    return false;
  }
  if (state.GpuFluxEpoch != state.FluxEpoch &&
    !state.Gpu->SyncFlux(field.CellFaceFlux.data(),
      static_cast<std::int64_t>(field.CellFaceFlux.size())))
  {
    this->AbandonGpu(state.Gpu->LastError());
    return false;
  }
  state.GpuFluxEpoch = state.FluxEpoch;
  if (state.GpuSourceEpoch != state.SourceEpoch &&
    !state.Gpu->SyncSource(state.SourceCells.data(),
      static_cast<std::int64_t>(state.SourceCells.size())))
  {
    this->AbandonGpu(state.Gpu->LastError());
    return false;
  }
  state.GpuSourceEpoch = state.SourceEpoch;
  if (!state.GpuStateOnDevice &&
    !state.Gpu->SyncConcentration(field.Concentration.data(), state.NumCells))
  {
    this->AbandonGpu(state.Gpu->LastError());
    return false;
  }
  if (!state.GpuStateOnDevice && state.Run)
  {
    state.Run->Write("gpu state uploaded backend=OpenCL device=\"" +
      std::string(vespa::DyeGpuBackend::DeviceName()) + "\"");
  }
  state.GpuStateOnDevice = true;
  state.LastBackend      = std::string("OpenCL: ") + vespa::DyeGpuBackend::DeviceName();
  return true;
}

//------------------------------------------------------------------------------
template <typename Real>
bool vtkSHYXDyeTransport::SyncGpuToHost()
{
  Internals& state = *this->Internal;
  if (!state.Gpu || !state.GpuStateOnDevice)
  {
    return true;
  }
  auto& field = Internals::Select<Real>::Get(state);
  if (!state.Gpu->ReadConcentration(field.Concentration.data(), state.NumCells))
  {
    const std::string reason = state.Gpu->LastError();
    state.GpuFailed        = true;
    state.GpuStateOnDevice = false;
    state.LastBackend      = "CPU";
    if (state.Run)
    {
      state.Run->Write("gpu readback failed: " + reason, {}, vespa::LogLevel::Error);
    }
    // The host array cannot be trusted after this, so the advance cannot continue.
    vtkErrorMacro("Reading the dye field back from the GPU failed: " << reason);
    return false;
  }
  return true;
}

//------------------------------------------------------------------------------
void vtkSHYXDyeTransport::AbandonGpu(const std::string& reason)
{
  Internals& state = *this->Internal;
  if (state.GpuFailed)
  {
    return;
  }
  state.GpuFailed        = true;
  state.GpuStateOnDevice = false;
  state.GpuMessage       = reason;
  state.LastBackend      = "CPU";
  if (state.Run)
  {
    state.Run->Write("gpu disabled: " + reason, {}, vespa::LogLevel::Warning);
  }
  if (this->UseGPU != 0)
  {
    vtkWarningMacro("GPU acceleration was requested but cannot be used: "
      << reason << ". The CPU path runs instead; the dye log records it once.");
  }
}

//------------------------------------------------------------------------------
bool vtkSHYXDyeTransport::IsGpuAccelerationAvailable(std::string* device)
{
  std::string reason;
  const bool  available = vespa::DyeGpuBackend::Available(&reason);
  if (device)
  {
    *device = available ? std::string(vespa::DyeGpuBackend::DeviceName()) : reason;
  }
  return available;
}

//------------------------------------------------------------------------------
std::string vtkSHYXDyeTransport::GetComputeBackend() const
{
  return this->Internal->LastBackend;
}

//------------------------------------------------------------------------------
template <typename Real>
void vtkSHYXDyeTransport::ComputePointValues(vtkUnstructuredGrid* input,
  const std::vector<Real>& concentration, std::vector<Real>& values) const
{
  const Internals& state      = *this->Internal;
  const vtkIdType  pointCount = input->GetNumberOfPoints();
  values.assign(static_cast<size_t>(pointCount), Real(0));
  if (pointCount <= 0 || concentration.empty())
  {
    return;
  }

  // Averaging is a convex combination, so the result stays inside the cell range.
  //
  // The vertex-to-cell map turns this into a gather over the vertices, one vertex per
  // thread, with no shared write. The scatter this replaces had to run single threaded
  // -- several cells write the same vertex -- and on a 6M-cell mesh that was a fifth of
  // a time-varying frame and most of what a cache hit still did.
  if (state.PointCellOffset.size() == static_cast<size_t>(pointCount) + 1)
  {
    vtkSMPTools::For(0, pointCount,
      [&](vtkIdType begin, vtkIdType end)
      {
        for (vtkIdType pointId = begin; pointId < end; ++pointId)
        {
          const vtkIdType first = state.PointCellOffset[static_cast<size_t>(pointId)];
          const vtkIdType last  = state.PointCellOffset[static_cast<size_t>(pointId) + 1];
          if (last <= first)
          {
            continue;
          }
          double sum = 0.0;
          for (vtkIdType k = first; k < last; ++k)
          {
            sum += static_cast<double>(
              concentration[static_cast<size_t>(state.PointCells[static_cast<size_t>(k)])]);
          }
          values[static_cast<size_t>(pointId)] =
            static_cast<Real>(sum / static_cast<double>(last - first));
        }
      });
    return;
  }

  // No map (a field built before this was added, or a mesh whose topology has not been
  // built yet): the scatter still gives the right answer, just slowly.
  std::vector<double> sums(static_cast<size_t>(pointCount), 0.0);
  std::vector<int>    counts(static_cast<size_t>(pointCount), 0);
  vtkNew<vtkIdList>   cellPoints;
  const vtkIdType     cells = static_cast<vtkIdType>(concentration.size());
  for (vtkIdType cellId = 0; cellId < cells; ++cellId)
  {
    input->GetCellPoints(cellId, cellPoints);
    const double    value = static_cast<double>(concentration[static_cast<size_t>(cellId)]);
    const vtkIdType count = cellPoints->GetNumberOfIds();
    for (vtkIdType k = 0; k < count; ++k)
    {
      const vtkIdType pointId = cellPoints->GetId(k);
      sums[static_cast<size_t>(pointId)] += value;
      counts[static_cast<size_t>(pointId)] += 1;
    }
  }
  for (vtkIdType pointId = 0; pointId < pointCount; ++pointId)
  {
    const int count = counts[static_cast<size_t>(pointId)];
    values[static_cast<size_t>(pointId)] =
      count > 0 ? static_cast<Real>(sums[static_cast<size_t>(pointId)] / count) : Real(0);
  }
}

//------------------------------------------------------------------------------
template <typename Real>
bool vtkSHYXDyeTransport::Advance(vtkUnstructuredGrid* input, double from, double to)
{
  Internals&               state     = *this->Internal;
  auto&                    field     = Internals::Select<Real>::Get(state);
  const double             tolerance = TimeTolerance(from, to);
  double                   time      = from;
  int                      subSteps  = 0;
  const std::vector<Real>* velocity  = nullptr;
  const bool               fixedStep = field.Frames.size() == 1;
  if (fixedStep)
  {
    velocity = &field.Frames.front().CellVelocity;
  }

  // How often a time-varying run re-samples the velocity and rebuilds the flux. The
  // slices are cut per *input* frame interval, not per output frame: the velocity's
  // knots are the input snapshots, so the number of output frames must not change the
  // cost. Inside a slice both the blended velocity and the flux are held, which is what
  // turns "one rebuild per substep" into "one rebuild per slice".
  const int samples = std::max(1, this->FluxSamplesPerFrame);
  std::vector<double> frameTimes;
  if (!fixedStep)
  {
    frameTimes.reserve(field.Frames.size());
    for (const auto& frame : field.Frames)
    {
      frameTimes.push_back(frame.Time);
    }
  }
  int       sampleFrame = -1; // index of the input snapshot the held sample came from
  long long sampleSlot  = -1; // which slice of that interval the held sample belongs to
  vtkIdType rebuilds    = 0;
  this->FluxRebuilds    = 0;

  const auto advanceStart = std::chrono::steady_clock::now();
  auto       beat         = advanceStart;
  double     firstStep    = 0.0;
  double     lastStep     = 0.0;
  // The host copy is authoritative at the boundary of an advance; the device picks it
  // up on the first substep and is authoritative until the next sync back.
  state.GpuStateOnDevice = false;
  state.LastBackend      = "CPU";
  bool gpu               = false;

  // Snapshotting every crossed output time costs one field copy each. If the budget
  // cannot hold two frames, eviction would drop each snapshot as the next arrives, so
  // only the endpoint (stored by the caller) is worth keeping.
  const bool snapshot = state.StoreBudgetBytes >
    static_cast<std::size_t>(2) * field.Concentration.size() * sizeof(Real);
  std::vector<Real> pointScratch;
  if (state.Run)
  {
    state.Run->Write("advance start from=" + Num(from) + " to=" + Num(to) +
      " frames=" + Num(field.Frames.size()) + " store_times=" + Num(state.StoreTimes.size()));
    if (!fixedStep)
    {
      // Which sampling policy this advance runs under: with the flux rebuilt once per
      // sub step the interval costs several hundred rebuilds, with slices far fewer.
      state.Run->Write("advance sampling input_frames=" + Num(field.Frames.size()) +
        " samples_per_frame=" + Num(samples));
    }
  }

  while (time < to - tolerance)
  {
    if (this->CheckAbort())
    {
      return false;
    }
    // Where the rebuild runs is decided before it happens: with the geometry and the two
    // velocity frames resident, the device rebuilds the flux in a millisecond and the
    // substep that follows reads what it wrote, so nothing is uploaded.
    const bool gpuWanted = this->UseGPU != 0 && !state.GpuFailed;
    bool       rebuild   = false;
    int        lowerFrame = 0;
    int        upperFrame = 0;
    double     alpha      = 0.0;
    if (!fixedStep)
    {
      // Locate the input interval `time` falls in, then the slice of it. A new interval
      // always rebuilds: the velocity's slope changes there, so a sample carried across
      // the knot would advect with the previous interval's field.
      const int  size  = static_cast<int>(frameTimes.size());
      const int  upper = static_cast<int>(
        std::lower_bound(frameTimes.begin(), frameTimes.end(), time) - frameTimes.begin());
      long long slot = -1;
      if (upper > 0 && upper < size)
      {
        const double span = frameTimes[static_cast<std::size_t>(upper)] -
          frameTimes[static_cast<std::size_t>(upper) - 1];
        alpha = span > 0.0
          ? std::clamp((time - frameTimes[static_cast<std::size_t>(upper) - 1]) / span, 0.0, 1.0)
          : 0.0;
        slot  = static_cast<long long>(alpha * static_cast<double>(samples));
        // alpha reaches 1 exactly on the interval's upper knot; folding that into the last
        // slice keeps the cap exact instead of spending one extra rebuild per interval.
        // The knot itself still rebuilds, because the next substep lands in a new interval.
        slot        = std::min<long long>(slot, samples - 1);
        lowerFrame  = upper - 1;
        upperFrame  = upper;
      }
      else if (upper == 0)
      {
        // Before the first snapshot: SampleVelocity holds the first frame.
        lowerFrame = 0;
        upperFrame = 0;
      }
      else
      {
        // Past the last snapshot: SampleVelocity holds the last frame.
        lowerFrame = size - 1;
        upperFrame = size - 1;
      }
      if (upper != sampleFrame || slot != sampleSlot)
      {
        rebuild     = true;
        sampleFrame = upper;
        sampleSlot  = slot;
      }
    }
    else if (!field.FluxValid)
    {
      // A single frame never changes, so its flux is built once and reused for the whole
      // run -- unless a new velocity arrived on another execute and RequestDataImpl
      // invalidated it.
      rebuild = true;
    }
    if (rebuild)
    {
      const auto& frames = field.Frames;
      bool        built  = false;
      if (gpuWanted && !frames.empty())
      {
        // The pair identity includes the collection epoch, so a new collection at the
        // same times still reloads the two frames.
        std::uint64_t velocitySignature = state.FramesEpoch * 0x9E3779B97F4A7C15ull;
        velocitySignature ^= static_cast<std::uint64_t>(lowerFrame) << 32;
        velocitySignature ^= static_cast<std::uint64_t>(upperFrame) + 0x100000001ull;
        built = this->template ComputeFluxOnGpu<Real>(velocitySignature,
          frames[static_cast<std::size_t>(lowerFrame)].CellVelocity,
          frames[static_cast<std::size_t>(upperFrame)].CellVelocity, alpha);
      }
      if (!built)
      {
        // The host build takes the blended field; the single-frame case passes its one
        // frame through without a copy, exactly as before.
        if (!this->template SampleVelocity<Real>(time, field.Blended))
        {
          vtkErrorMacro("No velocity frame is available for time " << time << ".");
          return false;
        }
        velocity = fixedStep ? &field.Frames.front().CellVelocity : &field.Blended;
        if (!this->template ComputeFlux<Real>(*velocity))
        {
          return false;
        }
      }
      ++rebuilds;
    }
    // Re-armed every substep: a time-varying velocity recomputes the flux, and the
    // device copy has to follow it. Everything else is an epoch comparison.
    if (gpuWanted)
    {
      gpu = this->template PrepareGpu<Real>();
    }
    else
    {
      gpu = false;
    }
    if (!gpu && field.FluxOnDevice)
    {
      // The flux was built on the device, which just turned out to be unusable for the
      // substep: the host has no current flux, so rebuild it here before advecting.
      if (!this->template SampleVelocity<Real>(time, field.Blended))
      {
        vtkErrorMacro("No velocity frame is available for time " << time << ".");
        return false;
      }
      if (!this->template ComputeFlux<Real>(field.Blended))
      {
        return false;
      }
      velocity = &field.Blended;
    }

    double dt = this->template CourantLimit<Real>();
    if (!std::isfinite(dt) || dt <= 0.0)
    {
      dt = to - time;
    }
    // dt below is clamped to the end of the interval; the pre-flight count needs the
    // CFL step itself.
    const double cflStep = std::isfinite(dt) && dt > 0.0 ? dt : 0.0;
    dt                   = std::min(dt, to - time);
    if (subSteps == 0 && fixedStep && cflStep > 0.0)
    {
      // A single velocity frame means the CFL step cannot change inside this
      // interval, so the substep count is known before the first one is taken.
      // Exceeding MaxSubSteps used to be discovered after all the work; say it now.
      const double expected = (to - time) / cflStep;
      if (state.Run)
      {
        state.Run->Write("advance estimate substeps=" + Num(std::ceil(expected)) +
          " dt=" + Num(cflStep));
      }
      if (expected > static_cast<double>(this->MaxSubSteps))
      {
        const std::string message = "Advecting from " + Num(from) + " to " + Num(to) +
          " needs about " + Num(std::ceil(expected)) + " internal substeps at dt=" +
          Num(cflStep) + ", more than MaxSubSteps (" + Num(this->MaxSubSteps) +
          "). The step is set by cell " + Num(field.CourantCell) +
          " (see the CFL report above): repair that cell or shorten the interval instead of "
          "waiting for the substep limit.";
        if (state.Run)
        {
          state.Run->Write(message, {}, vespa::LogLevel::Error);
        }
        vtkErrorMacro(<< message);
        return false;
      }
    }
    if (snapshot && state.StoreNext < state.StoreTimes.size())
    {
      const double next = state.StoreTimes[state.StoreNext];
      if (next > time + tolerance)
      {
        // Land exactly on the output time, so the frame we keep is the one the
        // timeline advertises rather than one substep past it.
        dt = std::min(dt, next - time);
      }
    }
    if (!(dt > 0.0))
    {
      break;
    }

    const double increment = this->SourceIncrement(time, dt);
    if (gpu)
    {
      // A launch that fails leaves the device state untouched, so the substep can be
      // redone on the CPU after the state comes back. Anything that would have to be
      // undone is reported by ReadConcentration instead, which fails the advance.
      const bool injected = increment <= 0.0 || state.Gpu->Inject(increment);
      if (!injected || !state.Gpu->Advect(dt))
      {
        const std::string reason = state.Gpu->LastError();
        if (!this->template SyncGpuToHost<Real>())
        {
          return false;
        }
        this->AbandonGpu(reason);
        gpu = false;
      }
    }
    if (!gpu)
    {
      this->template InjectSource<Real>(increment);
      if (!this->template Advect<Real>(dt))
      {
        return false;
      }
    }

    time += dt;
    if (snapshot)
    {
      while (state.StoreNext < state.StoreTimes.size() &&
        time >= state.StoreTimes[state.StoreNext] - tolerance)
      {
        // The frame is built from the host copy, so a device-side advance has to hand
        // its state back before the snapshot is taken.
        if (gpu && !this->template SyncGpuToHost<Real>())
        {
          return false;
        }
        // The point copy is part of the frame: recomputing it on every revisit costs
        // a full cell -> vertex pass, which is exactly what a cache hit is meant to
        // avoid. It is one averaging pass per snapshot, far below the integration cost
        // of the frame it belongs to.
        const std::vector<Real>* pointValues = nullptr;
        if (this->PointDyeArray != 0 && !this->IsVertexCentred())
        {
          this->template ComputePointValues<Real>(input, field.Concentration, pointScratch);
          pointValues = &pointScratch;
        }
        field.StoreFrame(state.StoreTimes[state.StoreNext], field.Concentration,
          state.StoreBudgetBytes, pointValues);
        ++state.StoreNext;
      }
    }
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
                                                "the velocity magnitude.");
      return false;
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
  if (gpu && !this->template SyncGpuToHost<Real>())
  {
    return false;
  }
  if (state.Run)
  {
    state.Run->Timing("advance", MillisecondsSince(advanceStart));
    state.Run->Write("advance done substeps=" + Num(subSteps) + " reached=" + Num(time) +
      " dt_first=" + Num(firstStep) + " dt_last=" + Num(lastStep) +
      " rebuilds=" + Num(rebuilds) + " samples_per_frame=" + Num(samples) +
      " divergence=" + Num(this->MaxDivergenceError) + " backend=" + state.LastBackend);
  }
  this->FluxRebuilds = rebuilds;
  return true;
}

//------------------------------------------------------------------------------
template <typename Real>
void vtkSHYXDyeTransport::ReportDiagnostics(vtkUnstructuredGrid* output, double time)
{
  const Internals&          state = *this->Internal;
  auto&                     field = Internals::Select<Real>::Get(*this->Internal);
  vtkSMPThreadLocal<double>                      totalLocal(0.0);
  vtkSMPThreadLocal<std::pair<double, vtkIdType>> maxLocal(
    std::make_pair(-std::numeric_limits<double>::infinity(), static_cast<vtkIdType>(-1)));
  vtkSMPTools::For(0, state.NumCells,
    [&](vtkIdType begin, vtkIdType end)
    {
      double&                       total = totalLocal.Local();
      std::pair<double, vtkIdType>& max   = maxLocal.Local();
      for (vtkIdType cellId = begin; cellId < end; ++cellId)
      {
        const double value = static_cast<double>(field.Concentration[static_cast<size_t>(cellId)]);
        total += value * state.CellVolume[static_cast<size_t>(cellId)];
        if (value > max.first)
        {
          max.first  = value;
          max.second = cellId;
        }
      }
    });
  double total = 0.0;
  for (auto it = totalLocal.begin(); it != totalLocal.end(); ++it)
  {
    total += *it;
  }
  std::pair<double, vtkIdType> peak(-std::numeric_limits<double>::infinity(), -1);
  for (auto it = maxLocal.begin(); it != maxLocal.end(); ++it)
  {
    if (it->first > peak.first)
    {
      peak = *it;
    }
  }

  this->TotalDye    = total;
  this->DyeMax      = peak.second >= 0 ? peak.first : 0.0;
  this->DyeMaxCell  = peak.second;
  if (state.Run && peak.second >= 0)
  {
    // A maximum that keeps climbing while the rest of the field is flat is the
    // signature of a sink piling dye up; the cell id is where to look.
    state.Run->Write("dye max=" + Num(this->DyeMax) + " cell=" + Num(peak.second) +
      " total=" + Num(this->TotalDye));
  }

  vtkFieldData* fieldData = output->GetFieldData();

  // Mirror the cache timeline into field data so scripts and the spreadsheet can
  // read it without a client widget.
  {
    std::vector<double> times(field.Cache.size());
    for (size_t i = 0; i < field.Cache.size(); ++i)
    {
      times[i] = field.Cache[i].Time;
    }
    std::sort(times.begin(), times.end());
    vtkNew<vtkDoubleArray> cachedTimes;
    cachedTimes->SetName("CachedFrameTimes");
    cachedTimes->SetNumberOfComponents(1);
    cachedTimes->SetNumberOfTuples(static_cast<vtkIdType>(times.size()));
    for (size_t i = 0; i < times.size(); ++i)
    {
      cachedTimes->SetValue(static_cast<vtkIdType>(i), times[i]);
    }
    fieldData->AddArray(cachedTimes);

    vtkNew<vtkIntArray> cacheStatus;
    cacheStatus->SetName("CacheStatus");
    cacheStatus->SetNumberOfComponents(1);
    cacheStatus->SetNumberOfTuples(1);
    cacheStatus->SetValue(0, state.CacheServing);
    fieldData->AddArray(cacheStatus);

    // What the resident frames actually cost, in the same MB unit as the budget and
    // the `cache store ... mb=` log line, so the panel readout needs no arithmetic.
    vtkNew<vtkDoubleArray> cachedMB;
    cachedMB->SetName("CachedFrameMB");
    cachedMB->SetNumberOfComponents(1);
    cachedMB->SetNumberOfTuples(1);
    cachedMB->SetValue(0, static_cast<double>(this->GetCachedFrameBytes()) / (1024.0 * 1024.0));
    fieldData->AddArray(cachedMB);
  }
  vtkNew<vtkDoubleArray> dyeTime;
  dyeTime->SetName("DyeTime");
  dyeTime->SetNumberOfComponents(1);
  dyeTime->SetNumberOfTuples(1);
  dyeTime->SetValue(0, time);
  fieldData->AddArray(dyeTime);

  vtkNew<vtkDoubleArray> dyeTotal;
  dyeTotal->SetName("DyeTotal");
  dyeTotal->SetNumberOfComponents(1);
  dyeTotal->SetNumberOfTuples(1);
  dyeTotal->SetValue(0, this->TotalDye);
  fieldData->AddArray(dyeTotal);

  vtkNew<vtkDoubleArray> dyeMax;
  dyeMax->SetName("DyeMax");
  dyeMax->SetNumberOfComponents(1);
  dyeMax->SetNumberOfTuples(1);
  dyeMax->SetValue(0, this->DyeMax);
  fieldData->AddArray(dyeMax);

  vtkNew<vtkIdTypeArray> dyeMaxCell;
  dyeMaxCell->SetName("DyeMaxCell");
  dyeMaxCell->SetNumberOfComponents(1);
  dyeMaxCell->SetNumberOfTuples(1);
  dyeMaxCell->SetValue(0, this->DyeMaxCell);
  fieldData->AddArray(dyeMaxCell);

  vtkNew<vtkDoubleArray> divergence;
  divergence->SetName("MaxDivergenceError");
  divergence->SetNumberOfComponents(1);
  divergence->SetNumberOfTuples(1);
  divergence->SetValue(0, this->MaxDivergenceError);
  fieldData->AddArray(divergence);

  // Which cell sets the step, and how far below a typical cell it is. A script or
  // the spreadsheet can read these without parsing the log, and the tests assert on
  // them: a single sliver can multiply the run time by orders of magnitude while
  // every other diagnostic still looks healthy.
  vtkNew<vtkIdTypeArray> limitedCell;
  limitedCell->SetName("CflLimitedCell");
  limitedCell->SetNumberOfComponents(1);
  limitedCell->SetNumberOfTuples(1);
  limitedCell->SetValue(0, field.CourantCell);
  fieldData->AddArray(limitedCell);

  vtkNew<vtkDoubleArray> limitedStep;
  limitedStep->SetName("CflLimitedStep");
  limitedStep->SetNumberOfComponents(1);
  limitedStep->SetNumberOfTuples(1);
  limitedStep->SetValue(0, field.CourantStep);
  fieldData->AddArray(limitedStep);

  vtkNew<vtkDoubleArray> limitRatio;
  limitRatio->SetName("CflLimitRatio");
  limitRatio->SetNumberOfComponents(1);
  limitRatio->SetNumberOfTuples(1);
  limitRatio->SetValue(0,
    std::isfinite(field.CourantStep) && std::isfinite(field.CourantMedian) &&
        field.CourantStep > 0.0
      ? field.CourantMedian / field.CourantStep
      : 1.0);
  fieldData->AddArray(limitRatio);

  // How many cells sit within 10x of the limiting step. 1 means one bad cell; a large
  // number means the mesh and the velocity disagree at this resolution.
  vtkNew<vtkIdTypeArray> tightCells;
  tightCells->SetName("CflTightCells");
  tightCells->SetNumberOfComponents(1);
  tightCells->SetNumberOfTuples(1);
  tightCells->SetValue(0, field.CourantTight10);
  fieldData->AddArray(tightCells);

  // Which backend computed this execute. A string rather than a flag so it can name
  // the device, and so a run whose GPU request was refused says which one ran.
  vtkNew<vtkStringArray> backend;
  backend->SetName("ComputeBackend");
  backend->SetNumberOfComponents(1);
  backend->SetNumberOfTuples(1);
  backend->SetValue(0, state.LastBackend);
  fieldData->AddArray(backend);

  // Where the last flux rebuild ran. The substep loop and the rebuild are separate
  // paths, and on a real case the rebuild is the expensive one: without this the only
  // way to tell whether the device did it is to read the log.
  vtkNew<vtkStringArray> fluxBackend;
  fluxBackend->SetName("FluxBackend");
  fluxBackend->SetNumberOfComponents(1);
  fluxBackend->SetNumberOfTuples(1);
  fluxBackend->SetValue(0, state.LastFluxBackend);
  fieldData->AddArray(fluxBackend);

  // Which array carried the velocity, and whether the filter had to choose it. Opening
  // another case re-picks one silently, so this is the record of what actually ran.
  vtkNew<vtkStringArray> velocityArray;
  velocityArray->SetName("VelocityArray");
  velocityArray->SetNumberOfComponents(1);
  velocityArray->SetNumberOfTuples(1);
  velocityArray->SetValue(0, state.LastVelocityArray);
  fieldData->AddArray(velocityArray);

  vtkNew<vtkIntArray> velocityGuessed;
  velocityGuessed->SetName("VelocityArrayGuessed");
  velocityGuessed->SetNumberOfComponents(1);
  velocityGuessed->SetNumberOfTuples(1);
  velocityGuessed->SetValue(0, state.LastVelocityArrayAuto);
  fieldData->AddArray(velocityGuessed);
}

VTK_ABI_NAMESPACE_END
