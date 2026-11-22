/**
 * @class   vtkSHYXVmtkOpeningCenterlines
 * @brief   Scalar-range patches → connected openings → seed points; optional VMTK centerlines.
 *
 * Single input: tubular vessel surface (vtkPolyData). Select cells whose chosen array magnitude
 * is greater than zero (fixed rule; only the array is user-selectable). Default threshold array is
 * cell-data \c EndpointIndex (e.g. vtkCGALVesselEndClipper); override via VTK
 * \c SetInputArrayToProcess (ParaView array picker).
 * Each resulting connected component yields one representative surface point (closest mesh
 * vertex to the patch centroid). Each opening’s list entry is keyed by **SeedPoint: &lt;SurfacePointId&gt;**
 * (the representative surface vertex id), listed in ascending SurfacePointId order so the panel
 * matches Point Label numbering; duplicate labels get **#2**, **#3** suffixes.
 * vtkDataArraySelection \c InletSelection — checked entries are VMTK source seeds (inlets);
 * unchecked entries are targets (outlets). \c ExcludedOpeningSelection — checked entries are omitted
 * from seed output and from centerline seeds (deleted openings). Changing the threshold array
 * clears prior checks when pushed; the UI can refresh and assign new roles before a single Apply.
 * ExtraColumnCount / ExtraRoles: optional Extra_1 … Extra_n columns. Each column is an
 * independent many-to-many extra Voronoi group (in × out). Delaunay/Voronoi are cached.
 *
 * CenterlineMethod (when CalculateCenterline is on):
 * - 0 Voronoi: vtkvmtkPolyDataCenterlines on the closed input (source = checked inlets,
 *   target = unchecked outlets). Tree topology; loops keep only the cheaper arm.
 * - 1 Network: delete every cell that passed the threshold (typically EndpointIndex caps),
 *   leaving boundary rings, then vtkvmtkPolyDataNetworkExtraction. No inlet/outlet seeds.
 *
 * Optional post-process (when CalculateCenterline is on), matching the usual VMTK pipe
 * vmtkcenterlineattributes → vmtkbranchextractor → vmtkcenterlinegeometry:
 * - ComputeCenterlineAttributes: Abscissas, ParallelTransportNormals (point data).
 * - ExtractCenterlineBranches: CenterlineIds, TractIds, GroupIds, Blanking (cell data).
 *   Intended for Voronoi overlapping source–target paths; Network Topology is not preserved.
 * - ComputeCenterlineGeometry: Length/Curvature/Torsion/Tortuosity (cell) and Frenet frames (point).
 *
 * Outputs:
 * - Port 0: centerline/network polydata when CalculateCenterline is on and the chosen method
 *   has valid input; otherwise empty. Voronoi seed resolution uses an internal shallow copy
 *   of the input surface carrying point GlobalIds; that surface is not the port-0 output.
 * - Port 1: one vertex per non-excluded opening with PointData OpeningArrayValue (mean magnitude),
 *   OpeningIndex (0-based among emitted openings after SurfacePointId sort), SurfacePointId, IsInlet.
 */

#ifndef vtkSHYXVmtkOpeningCenterlines_h
#define vtkSHYXVmtkOpeningCenterlines_h

#include "vtkPolyDataAlgorithm.h"
#include "vtkSHYXVmtkOpeningCenterlinesModule.h"

#include <string>
#include <array>
#include <memory>
#include <vector>

#include <vtkIdList.h>
#include <vtkPolyData.h>
#include <vtkSmartPointer.h>

class vtkDataArraySelection;
class vtkSHYXVmtkCenterlineAdapter;
class SHYXVmtkTimingLog;
struct SHYXVmtkVoronoiData;
struct SHYXVmtkInnerSeedCache;

VTK_ABI_NAMESPACE_BEGIN

class VTKSHYXVMTKOPENINGCENTERLINES_EXPORT vtkSHYXVmtkOpeningCenterlines : public vtkPolyDataAlgorithm
{
public:
  static vtkSHYXVmtkOpeningCenterlines* New();
  vtkTypeMacro(vtkSHYXVmtkOpeningCenterlines, vtkPolyDataAlgorithm);
  void PrintSelf(ostream& os, vtkIndent indent) override;

  using Superclass::SetInputArrayToProcess;
  void SetInputArrayToProcess(
    int idx, int port, int connection, int fieldAssociation, const char* name) override;

  vtkSetMacro(CalculateCenterline, int);
  vtkGetMacro(CalculateCenterline, int);
  vtkBooleanMacro(CalculateCenterline, int);

  /** 0 = vtkvmtkPolyDataCenterlines (source–target tree); 1 = punch threshold cells + network. */
  vtkSetClampMacro(CenterlineMethod, int, 0, 1);
  vtkGetMacro(CenterlineMethod, int);

  vtkSetMacro(FlipNormals, int);
  vtkGetMacro(FlipNormals, int);
  vtkBooleanMacro(FlipNormals, int);

  vtkSetMacro(UseOctreeDelaunay, int);
  vtkGetMacro(UseOctreeDelaunay, int);
  vtkBooleanMacro(UseOctreeDelaunay, int);

  /** 0 = VTK; 1 = CGAL parallel (default when CGAL + TBB are available). */
  vtkSetClampMacro(DelaunayBackend, int, 0, 1);
  vtkGetMacro(DelaunayBackend, int);
  int GetCGALParallelDelaunayAvailable();

  vtkSetMacro(StopFastMarchingOnReachingTarget, int);
  vtkGetMacro(StopFastMarchingOnReachingTarget, int);
  vtkBooleanMacro(StopFastMarchingOnReachingTarget, int);

  vtkSetMacro(AppendEndPointsToCenterlines, int);
  vtkGetMacro(AppendEndPointsToCenterlines, int);
  vtkBooleanMacro(AppendEndPointsToCenterlines, int);

  /** Sphere step / local max radius for vtkvmtkPolyDataNetworkExtraction (must be >= 1). */
  vtkSetClampMacro(AdvancementRatio, double, 1.0, 10.0);
  vtkGetMacro(AdvancementRatio, double);

  /** vtkvmtkCenterlineAttributesFilter: Abscissas + ParallelTransportNormals. */
  vtkSetMacro(ComputeCenterlineAttributes, int);
  vtkGetMacro(ComputeCenterlineAttributes, int);
  vtkBooleanMacro(ComputeCenterlineAttributes, int);

  /** vtkvmtkCenterlineBranchExtractor: CenterlineIds, TractIds, GroupIds, Blanking. */
  vtkSetMacro(ExtractCenterlineBranches, int);
  vtkGetMacro(ExtractCenterlineBranches, int);
  vtkBooleanMacro(ExtractCenterlineBranches, int);

  /** vtkvmtkCenterlineGeometry: Length/Curvature/Torsion/Tortuosity + Frenet frames. */
  vtkSetMacro(ComputeCenterlineGeometry, int);
  vtkGetMacro(ComputeCenterlineGeometry, int);
  vtkBooleanMacro(ComputeCenterlineGeometry, int);

  vtkDataArraySelection* GetInletSelection();
  vtkDataArraySelection* GetExcludedOpeningSelection();

  vtkGetMacro(ExtraColumnCount, int);
  void SetExtraColumnCount(int count);

  void RemoveAllExtraRoles();
  void SetExtraRole(const char* columnIndex, const char* openingName, const char* role);

  vtkSetMacro(AddExtraInnerSeedPoint, int);
  vtkGetMacro(AddExtraInnerSeedPoint, int);
  vtkBooleanMacro(AddExtraInnerSeedPoint, int);
  void RemoveAllInnerSeedPaths();
  void AddInnerSeedPath(double ax, double ay, double az, double px, double py, double pz,
    double bx, double by, double bz);
  const char* GetInnerSeedPathResults() { return this->InnerSeedPathResults.c_str(); }
  /** Last raw tree + opening Extra paths, used by the editor without executing the pipeline. */
  vtkPolyData* GetInnerSeedAnchorCenterlines();
  /** Raw added paths retain list identities even when optional branch processing replaces cells. */
  vtkPolyData* GetInnerSeedPreviewCenterlines();

  /** Monotonic counter bumped whenever opening names / selections are rebuilt (ParaView domain refresh). */
  vtkGetMacro(OpeningListRevision, int);

  /** Read-only camera frames for all openings, including excluded ones (last execution). */
  const char* GetOpeningCameraFrames() { return this->OpeningCameraFrames.c_str(); }

  /** Read-only patch areas keyed by opening name, including excluded openings. */
  const char* GetOpeningAreas() { return this->OpeningAreas.c_str(); }

  vtkMTimeType GetMTime() override;

protected:
  vtkSHYXVmtkOpeningCenterlines();
  ~vtkSHYXVmtkOpeningCenterlines() override;

  int RequestData(vtkInformation*, vtkInformationVector**, vtkInformationVector*) override;
  int FillInputPortInformation(int port, vtkInformation* info) override;
  int FillOutputPortInformation(int port, vtkInformation* info) override;

private:
  vtkSHYXVmtkOpeningCenterlines(const vtkSHYXVmtkOpeningCenterlines&) = delete;
  void operator=(const vtkSHYXVmtkOpeningCenterlines&) = delete;

  static void ClearAllArrays(vtkDataArraySelection* sel);
  void InvalidateInletSelectionIfOpeningThresholdChanged();
  void ApplyCenterlinePostProcess(vtkPolyData* centerlines);
  void ClearVoronoiCache();
  void ClearTreeCache();
  bool TreeCacheMatches(vtkIdList* sources, vtkIdList* targets) const;
  void StoreTreeCache(vtkPolyData* tree, vtkIdList* sources, vtkIdList* targets);
  bool VoronoiCacheMatches(vtkPolyData* surface) const;
  void StoreVoronoiCache(vtkSHYXVmtkCenterlineAdapter* centerlines, vtkPolyData* surface);
  int RunVoronoiCenterlines(
    vtkPolyData* surface, vtkIdList* sources, vtkIdList* targets, vtkPolyData* out,
    const std::shared_ptr<SHYXVmtkTimingLog>& timingLog);

  int CalculateCenterline = 0;
  int CenterlineMethod = 0;

  int FlipNormals = 0;
  int StopFastMarchingOnReachingTarget = 0;
  int AppendEndPointsToCenterlines = 1;
  int UseOctreeDelaunay = 0;
  int DelaunayBackend = 0;
  double AdvancementRatio = 1.02;

  int ComputeCenterlineAttributes = 0;
  int ExtractCenterlineBranches = 0;
  int ComputeCenterlineGeometry = 0;

  vtkSmartPointer<vtkDataArraySelection> InletSelection;
  vtkSmartPointer<vtkDataArraySelection> ExcludedOpeningSelection;

  int ExtraColumnCount = 0;
  struct ExtraRoleEntry
  {
    int Column = 0;
    std::string Name;
    std::string Role;
  };
  std::vector<ExtraRoleEntry> ExtraRoles;

  int AddExtraInnerSeedPoint = 0;
  std::vector<std::array<double, 9>> InnerSeedPaths;
  std::string InnerSeedPathResults;
  vtkSmartPointer<vtkPolyData> InnerSeedAnchorCenterlines;
  vtkSmartPointer<vtkPolyData> InnerSeedPreviewCenterlines;
  std::unique_ptr<SHYXVmtkInnerSeedCache> InnerSeedCache;

  std::shared_ptr<const SHYXVmtkVoronoiData> CachedVoronoiData;
  vtkIdType CachedSurfaceNPoints = -1;
  vtkIdType CachedSurfaceNCells = -1;
  vtkMTimeType CachedPointsMTime = 0;
  vtkMTimeType CachedTopologyMTime = 0;
  int CachedFlipNormals = -1;
  int CachedUseOctreeDelaunay = -1;
  int CachedDelaunayBackend = -1;

  // Independent raw tree snapshot; postprocessing and downstream edits must not
  // change it. Geometry invalidation clears both caches together.
  vtkSmartPointer<vtkPolyData> CachedTreeOutput;
  std::vector<vtkIdType> CachedTreeSources;
  std::vector<vtkIdType> CachedTreeTargets;
  int CachedTreeAppendEndPoints = -1;
  int CachedTreeStopFastMarching = -1;

  /** Last threshold-array fingerprint; empty until first RequestData so pvsm-restored checks are kept. */
  std::string CachedOpeningThresholdFingerprint;

  int OpeningListRevision = 0;
  std::string OpeningCameraFrames;
  std::string OpeningAreas;
};

VTK_ABI_NAMESPACE_END
#endif
