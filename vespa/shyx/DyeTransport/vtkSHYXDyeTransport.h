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
 * interpolated in time between the discrete input snapshots.
 *
 * State is carried between updates: advancing forward integrates from the last
 * computed time, while a backward seek or any parameter change restarts from the
 * first output time and re-integrates.
 *
 * The per-substep face and cell loops run through vtkSMPTools. Each cell
 * accumulates from its own face list, so no shared write needs a lock and the
 * concentration field is independent of the thread count.
 *
 * Diagnostics land in the output field data: DyeTime, DyeTotal (physical volume
 * units when MeshLengthUnit is set) and MaxDivergenceError.
 *
 * @sa
 * vtkFTLEFilter vtkUnstructuredGridAlgorithm
 */

#ifndef vtkSHYXDyeTransport_h
#define vtkSHYXDyeTransport_h

#include "vtkSHYXDyeTransportModule.h"
#include "vtkUnstructuredGridAlgorithm.h"

VTK_ABI_NAMESPACE_BEGIN

class VTKSHYXDYETRANSPORT_EXPORT vtkSHYXDyeTransport : public vtkUnstructuredGridAlgorithm
{
public:
  static vtkSHYXDyeTransport* New();
  vtkTypeMacro(vtkSHYXDyeTransport, vtkUnstructuredGridAlgorithm);
  void PrintSelf(ostream& os, vtkIndent indent) override;

  enum TimeModeType
  {
    TIME_MODE_AUTO         = 0,
    TIME_MODE_STATIONARY   = 1,
    TIME_MODE_TIME_VARYING = 2
  };

  enum SourceModeType
  {
    SOURCE_CONTINUOUS   = 0,
    SOURCE_BOLUS        = 1,
    SOURCE_INITIAL_BLOB = 2
  };

  vtkSetClampMacro(TimeMode, int, TIME_MODE_AUTO, TIME_MODE_TIME_VARYING);
  vtkGetMacro(TimeMode, int);
  void SetTimeModeToAuto() { this->SetTimeMode(TIME_MODE_AUTO); }
  void SetTimeModeToStationary() { this->SetTimeMode(TIME_MODE_STATIONARY); }
  void SetTimeModeToTimeVarying() { this->SetTimeMode(TIME_MODE_TIME_VARYING); }

  /// Number of synthesized time steps for a stationary input. Ignored when the
  /// input advertises more than one time step.
  vtkSetClampMacro(FrameCount, int, 2, 100000);
  vtkGetMacro(FrameCount, int);

  /// Physical seconds between synthesized steps. Ignored for a time-varying input.
  vtkSetMacro(TimeStep, double);
  vtkGetMacro(TimeStep, double);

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

  /// Dye volume per second added inside the source region (physical units).
  vtkSetMacro(InjectionRate, double);
  vtkGetMacro(InjectionRate, double);

  /// Length of the injection window for the bolus source (physical seconds).
  vtkSetMacro(BolusDuration, double);
  vtkGetMacro(BolusDuration, double);

  vtkSetStringMacro(DyeArrayName);
  vtkGetStringMacro(DyeArrayName);

  /// Largest accepted Courant number of the explicit upwind update.
  vtkSetClampMacro(MaxCourant, double, 1e-6, 1.0);
  vtkGetMacro(MaxCourant, double);

  /// Safety valve: exceeding it fails instead of silently truncating the interval.
  vtkSetClampMacro(MaxSubSteps, int, 1, 100000000);
  vtkGetMacro(MaxSubSteps, int);

  /// Physical metres represented by one mesh length unit (mm meshes use 0.001).
  vtkSetClampMacro(MeshLengthUnit, double, 1e-12, 1e12);
  vtkGetMacro(MeshLengthUnit, double);

  /// Total dye in the last computed output, in physical volume units.
  vtkGetMacro(TotalDye, double);
  /// Largest |sum of face fluxes| / sum |face flux| over all cells in the last
  /// computed output. Nonzero means the supplied velocity is not discretely
  /// divergence free with respect to these faces.
  vtkGetMacro(MaxDivergenceError, double);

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
  bool   ResolveTimeVarying(vtkInformation* inputInfo);
  double OutputStartTime(vtkInformation* inputInfo);
  bool   BuildTopology(vtkUnstructuredGrid* input);
  bool   ExtractCellVelocity(vtkUnstructuredGrid* input, std::vector<double>& velocity);
  bool   BuildSourceRegion(vtkUnstructuredGrid* input);
  void   ResetState();
  bool   SampleVelocity(double time, std::vector<double>& velocity) const;
  bool   ComputeFlux(const std::vector<double>& velocity);
  double CourantLimit() const;
  bool   Advect(double dt);
  void   InjectSource(double time, double dt);
  bool   Advance(double from, double to);
  void   ReportDiagnostics(vtkUnstructuredGrid* output, double time);

  int    TimeMode           = TIME_MODE_AUTO;
  int    FrameCount         = 60;
  double TimeStep           = 1.0 / 30.0;
  int    SourceMode         = SOURCE_CONTINUOUS;
  double SourceCenter[3]    = { 0.0, 0.0, 0.0 };
  double SourceRadius       = 2.0;
  double InjectionRate      = 1e-6;
  double BolusDuration      = 1.0;
  double MaxCourant         = 0.9;
  int    MaxSubSteps        = 200000;
  double MeshLengthUnit     = 1.0;
  double TotalDye           = 0.0;
  double MaxDivergenceError = 0.0;
  char*  VelocityArrayName  = nullptr;
  char*  DyeArrayName       = nullptr;
};

VTK_ABI_NAMESPACE_END
#endif
