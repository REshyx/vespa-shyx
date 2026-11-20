/**
 * @class   vtkSHYXAdaptiveIsotropicRemesher
 * @brief   Curvature-aware isotropic remesh with min/max edge length, tolerance, and configurable
 *          relaxation steps per iteration.
 *
 * Uses CGAL Polygon_mesh_processing isotropic remeshing with **Vespa
 * FeatureAwareAdaptiveSizingField** always (custom interpolated_corrected_curvatures math with
 * per-vertex caps on a named CGAL property map — not CGAL `Adaptive_sizing_field`). After
 * `PrepareIccVertexNormalsForAdaptiveSizing` (CGAL area-weighted `v:vespa_icc_normal`, and dual
 * per-vertex normals when the Feature mask applies), curvature-driven targets mirror CGAL's ICC
 * sizing formula inside min/max bounds, with mutually exclusive ICC neighborhood
 * (**IccNeighborhoodMode**: mesh rings vs Euclidean ball), and **AdaptiveSizingNeighborMaxRatio**
 * smoothing of adjacent vertex targets (**> 1** reduces sharp spatial sizing jumps).
 *
 * Remesh region: either an optional vtkSelection on port 1 (copied/active selection) or a scalar
 * value-range on the input polydata (point- or cell-centered array; same name resolution as the
 * feature mask). With Protect constraints enabled and Relax constraints disabled, the region
 * boundary stays fixed.
 * Edges on the boundary between remeshed and untouched faces are also marked as
 * CGAL feature/constrained edges for isotropic_remeshing (independent of DetectFeatureEdges).
 * Angle-based sharp edges and optional FeatureMask filtering apply only when DetectFeatureEdges
 * is ON (default OFF).
 * With an empty remesh region (no selection, invalid scalar-range setup, or no cells in range),
 * the whole surface is remeshed.
 *
 * Output port 0: remeshed vtkPolyData (no **VespaIccNonMaskVertexNormal** export; interpolated point/cell
 * arrays only when UpdateAttributes is enabled).
 * Output port 1: vtkMultiBlockDataSet with three named blocks (see DiagnosticsBlock). The pieces are
 * different meshes, so they are blocks rather than partitions of one dataset.
 * Block 0 Sharp features: **lines** only. Uses the input mask patch when the feature mask is valid
 * and non-empty; otherwise the full remeshed surface (with optional mask filtering). Empty when
 * Detect feature edges is OFF.
 * Block 1 Mask patch: input faces that pass the feature mask. Empty when the mask is off or fails.
 * Block 2 Sizing ICC preview: mesh **immediately before the final remesh sub-step**.
 * NumberOfIterations==1: same topology as the CGAL input; NumberOfIterations>1: the mesh after
 * NumberOfIterations-1 single-iteration passes. `RemeshRecomputeCurvatureEachIteration` (default ON)
 * refreshes curvature and `v:vespa_size_global` immediately before this snapshot and the last
 * iteration. With NumberOfIterations>1 and Feature mask, the preview probes mask arrays from the
 * input (`UpdateAttributes` ON) and builds dual ICC normals when evaluation succeeds.
 * (`v:vespa_icc_normal` is not exported.) Arrays on the sizing block: VespaAdaptiveSizeGlobal from
 * `v:vespa_size_global` (after optional neighbor ratio limiting), VespaIccPrincipalCurvatureMin/Max
 * and uncapped sizing from the sizing field's ICC pass. For a local region, vertices outside
 * the sizing field have NaN sizes and curvatures. With recomputation disabled, curvature
 * samples are carried forward on surviving vertices. **VespaIccNonMaskVertexNormal** matches
 * `v:vespa_icc_n_nonmask`, or the area blend `v:vespa_icc_normal` when the dual bundle is absent.
 * Active scalars on that block default to **VespaAdaptiveSizeGlobal**.
 *
 * Requires CGAL 6.0 or newer.
 */

#ifndef vtkSHYXAdaptiveIsotropicRemesher_h
#define vtkSHYXAdaptiveIsotropicRemesher_h

#include "vtkCGALPolyDataAlgorithm.h"

#include "vtkSHYXAdaptiveIsotropicRemesherModule.h"

#include <vtkSmartPointer.h>

#include <vector>
#include <memory>

class vtkAlgorithmOutput;
class vtkInformation;
class vtkDoubleArray;
class vtkSHYXRemeshSizingCache;

class VTKSHYXADAPTIVEISOTROPICREMESHER_EXPORT vtkSHYXAdaptiveIsotropicRemesher : public vtkCGALPolyDataAlgorithm
{
public:
  static vtkSHYXAdaptiveIsotropicRemesher* New();
  vtkTypeMacro(vtkSHYXAdaptiveIsotropicRemesher, vtkCGALPolyDataAlgorithm);
  void PrintSelf(ostream& os, vtkIndent indent) override;

  /**
   * Block index and NAME() on output port 1 (vtkMultiBlockDataSet).
   * Sharp features = old output port 1, Mask patch = old port 2, Sizing preview = old port 3.
   */
  enum DiagnosticsBlock : int
  {
    SharpFeaturesBlock = 0,
    MaskPatchBlock = 1,
    SizingPreviewBlock = 2
  };

  /** vtkSelection input (port 1), same pattern as SHYX Delete Selected Cells. */
  void SetSourceConnection(vtkAlgorithmOutput* algOutput);

  //@{
  /**
   * How the remesh face subset is chosen. 0 (default): vtkSelection on port 1 when connected and
   * non-empty. 1: cells on the input whose chosen array's tuple magnitude lies in
   * [RemeshRangeMin, RemeshRangeMax] (RemeshRange* properties); port 1 is ignored for this purpose.
   */
  vtkGetMacro(RemeshRegionMode, int);
  vtkSetClampMacro(RemeshRegionMode, int, 0, 1);
  //@}

  /**
   * Remesh-range array name for RemeshRegionMode == 1. Stored on vtkAlgorithm input-array slot 0
   * so ParaView can use ArrayListDomain + ArrayRangeDomain (5-tuple SetInputArrayToProcess).
   */
  void SetRemeshRangeArrayName(const char* name);
  const char* GetRemeshRangeArrayName();

  //@{
  /**
   * Inclusive scalar range for RemeshRegionMode == 1 (tuple magnitude). Cells outside the
   * interval are not remeshed; requires RemeshRangeMin <= RemeshRangeMax.
   */
  vtkGetMacro(RemeshRangeMin, double);
  vtkSetMacro(RemeshRangeMin, double);
  //@}

  //@{
  vtkGetMacro(RemeshRangeMax, double);
  vtkSetMacro(RemeshRangeMax, double);
  //@}

  //@{
  /**
   * When the chosen remesh-range array is point-centered: if true, every corner of a cell must
   * fall in [RemeshRangeMin, RemeshRangeMax]; if false, one in-range corner suffices. Ignored for
   * cell-centered arrays. Default false.
   */
  vtkGetMacro(RemeshRangeAllScalars, bool);
  vtkSetMacro(RemeshRangeAllScalars, bool);
  vtkBooleanMacro(RemeshRangeAllScalars, bool);
  //@}

  //@{
  /**
   * Lower bound for the ICC target field before subsequent field adjustments. Must be
   * strictly positive; this is not a hard lower bound on realized output edge lengths.
   * ParaView exposes BoundsDomain (scaled_extent 0.001) on this property for suggested values.
   */
  vtkGetMacro(MinEdgeLength, double);
  vtkSetMacro(MinEdgeLength, double);
  //@}

  //@{
  /**
   * Upper bound for the ICC target field before subsequent field adjustments. Must be
   * greater than MinEdgeLength; this is not a hard upper bound on output edge lengths.
   * ParaView exposes BoundsDomain (scaled_extent 0.1) on this property for suggested values.
   */
  vtkGetMacro(MaxEdgeLength, double);
  vtkSetMacro(MaxEdgeLength, double);
  //@}

  //@{
  /**
   * Tolerance passed to Vespa ICC adaptive sizing (global / non-feature edges via
   * `FeatureAwareAdaptiveSizingField`); together with interpolated corrected curvature and Min/Max
   * edge length. Smaller values generally yield finer meshes within the bounds. Must be strictly
   * positive.
   */
  vtkGetMacro(AdaptiveTolerance, double);
  vtkSetMacro(AdaptiveTolerance, double);
  //@}

  enum IccNeighborhoodModeType
  {
    ICC_NEIGHBORHOOD_RINGS = 0, ///< k-ring of faces (hop 1 = incident faces)
    ICC_NEIGHBORHOOD_BALL  = 1  ///< Euclidean ICC ball_radius
  };

  //@{
  /**
   * Mutually exclusive ICC neighborhood. **0** (default): mesh rings (`IccNeighborhoodRings`).
   * **1**: Euclidean ball (`IccBallRadius`). Only one is applied.
   */
  vtkGetMacro(IccNeighborhoodMode, int);
  vtkSetClampMacro(IccNeighborhoodMode, int, 0, 1);
  //@}

  //@{
  /**
   * Face-hop count when IccNeighborhoodMode is Mesh rings. **1** (default) = incident faces only
   * (same as the old ICC `ball_radius = -1`). Each extra hop adds faces sharing an edge with the
   * previous layer. Ignored in Euclidean-ball mode.
   */
  vtkGetMacro(IccNeighborhoodRings, int);
  vtkSetClampMacro(IccNeighborhoodRings, int, 1, 32);
  //@}

  //@{
  /**
   * CGAL interpolated-corrected-curvatures `ball_radius` (model units) when IccNeighborhoodMode is
   * Euclidean ball. **< 0** (default **-1**) sums only incident faces. **0** uses a tiny epsilon
   * times average edge length. **> 0** expands a Euclidean ball around each vertex (faces weighted
   * by inclusion). Ignored in mesh-rings mode. Not Expansion ratio.
   */
  vtkGetMacro(IccBallRadius, double);
  vtkSetMacro(IccBallRadius, double);
  //@}

  //@{
  /**
   * Spatial cap on ICC sizing jumps: after per-vertex targets are clamped to min/max edge length,
   * when **> 1**, relax both `v:vespa_size_global` and `v:vespa_size_feature` so across any mesh edge
   * the ratio of larger to smaller endpoint target does not exceed this value (iterative symmetric
   * lowering of the larger target only). Typical values ~1.2–2 soften abrupt coarsening next to refined
   * regions. **<= 1** disables — behavior matches the raw ICC sizing field only. Default **1.6**;
   * set **0** to disable.
   */
  vtkGetMacro(AdaptiveSizingNeighborMaxRatio, double);
  vtkSetClampMacro(AdaptiveSizingNeighborMaxRatio, double, 0.0, 1.0e6);
  //@}

  //@{
  /**
   * When true, the computed per-vertex ICC sizing targets are linearly remapped so the actual
   * minimum maps to MinEdgeLength and the actual maximum maps to MaxEdgeLength, stretching the
   * curvature distribution to fill the full sizing interval. Default false.
   */
  vtkGetMacro(ScaleToRange, bool);
  vtkSetMacro(ScaleToRange, bool);
  vtkBooleanMacro(ScaleToRange, bool);
  //@}

  //@{
  /**
   * Uniform multiplier on the **final** ICC sizing field after clamp, expansion ratio, and
   * ScaleToRange. **1** (default) leaves targets unchanged. **< 1** densifies; **> 1** coarsens.
   * Not re-clamped to [Min, Max]. Reapplied on each recompute_curvature.
   */
  vtkGetMacro(SizingFieldScale, double);
  vtkSetClampMacro(SizingFieldScale, double, 1.0e-6, 1.0e6);
  //@}

  //@{
  /**
   * When true (default), CGAL isotropic remeshing performs **one CGAL iteration per pass** and calls
   * FeatureAwareAdaptiveSizingField::recompute_curvature before each subsequent pass so ICC is
   * re-evaluated on the updated mesh using the current remesh region and ICC neighborhood.
   * When false, ICC runs in the sizing-field constructor immediately before multi-iteration remesh,
   * and splits only interpolate neighbor targets (faster when the iteration count is large).
   *
   * Between passes the Surface_mesh must be \c collect_garbage()'d; otherwise the next
   * \c isotropic_remeshing can hang despite a valid mesh / healthy sizing (README §3).
   */
  vtkGetMacro(RemeshRecomputeCurvatureEachIteration, bool);
  vtkSetMacro(RemeshRecomputeCurvatureEachIteration, bool);
  vtkBooleanMacro(RemeshRecomputeCurvatureEachIteration, bool);
  //@}

  //@{
  /**
   * Feature edge angle threshold (degrees); protected during remeshing.
   * Default 70.
   */
  vtkGetMacro(ProtectAngle, double);
  vtkSetMacro(ProtectAngle, double);
  //@}

  //@{
  /**
   * Number of CGAL isotropic remeshing iterations. Default 3.
   */
  vtkGetMacro(NumberOfIterations, int);
  vtkSetMacro(NumberOfIterations, int);
  //@}

  //@{
  /**
   * Relaxation steps per CGAL isotropic remeshing iteration (vertex relocation
   * smoothing strength). Larger values tend to produce a smoother mesh; 0 disables
   * relaxation. Default 3.
   */
  vtkGetMacro(NumberOfRelaxationSteps, int);
  vtkSetMacro(NumberOfRelaxationSteps, int);
  //@}

  //@{
  /**
   * After detect_sharp_edges, optionally remove interior sharp edges on one side of the
   * signed dihedral (CGAL::approximate_dihedral_angle). 0 = none; 1 = exclude concave
   * (signed angle &lt; 0); 2 = exclude convex (signed angle &gt; 0). Boundary edges are
   * unchanged. Sign depends on mesh face orientation; swap 1/2 if results look inverted.
   */
  vtkGetMacro(SharpFeatureSideFilter, int);
  vtkSetClampMacro(SharpFeatureSideFilter, int, 0, 2);
  //@}

  //@{
  /**
   * CGAL protect_constraints for isotropic_remeshing. When true, edges marked constrained in
   * edge_is_constrained_map (here: sharp features) are neither split nor collapsed. When false,
   * constrained edges may be split or collapsed per CGAL (subject to collapse_constraints); sizing
   * is still curvature-driven Vespa ICC on the remeshed patch. Default true.
   */
  vtkGetMacro(RemeshProtectConstraints, bool);
  vtkSetMacro(RemeshProtectConstraints, bool);
  vtkBooleanMacro(RemeshProtectConstraints, bool);
  //@}

  //@{
  /**
   * CGAL collapse_constraints: allow collapsing constrained edges when RemeshProtectConstraints
   * is false. Ignored by CGAL when RemeshProtectConstraints is true. Default true (CGAL default).
   */
  vtkGetMacro(RemeshCollapseConstraints, bool);
  vtkSetMacro(RemeshCollapseConstraints, bool);
  vtkBooleanMacro(RemeshCollapseConstraints, bool);
  //@}

  //@{
  /**
   * CGAL relax_constraints: move endpoints of constrained and boundary edges along constrained
   * polylines during tangential relaxation. Default false (CGAL default).
   */
  vtkGetMacro(RemeshRelaxConstraints, bool);
  vtkSetMacro(RemeshRelaxConstraints, bool);
  vtkBooleanMacro(RemeshRelaxConstraints, bool);
  //@}

  //@{
  /** CGAL do_split for isotropic_remeshing. Default true. */
  vtkGetMacro(RemeshDoSplit, bool);
  vtkSetMacro(RemeshDoSplit, bool);
  vtkBooleanMacro(RemeshDoSplit, bool);
  //@}

  //@{
  /** CGAL do_collapse for isotropic_remeshing. Default true. */
  vtkGetMacro(RemeshDoCollapse, bool);
  vtkSetMacro(RemeshDoCollapse, bool);
  vtkBooleanMacro(RemeshDoCollapse, bool);
  //@}

  //@{
  /** CGAL do_flip for isotropic_remeshing. Default true. */
  vtkGetMacro(RemeshDoFlip, bool);
  vtkSetMacro(RemeshDoFlip, bool);
  vtkBooleanMacro(RemeshDoFlip, bool);
  //@}

  //@{
  /**
   * CGAL do_project for isotropic_remeshing. When ON (default), vertices are reprojected onto the
   * input surface after creation or displacement. Turn OFF to skip that step.
   */
  vtkGetMacro(RemeshDoProject, bool);
  vtkSetMacro(RemeshDoProject, bool);
  vtkBooleanMacro(RemeshDoProject, bool);
  //@}

  //@{
  /**
   * Master switch for sharp-edge / feature-mask constraints.
   * When false (default), those sources do NOT write feature-edge constraints; remesh sees only
   * vtkSelection-boundary constraints (when a selection input is connected).
   * When true, CGAL detect_sharp_edges (with ProtectAngle / SharpFeatureSideFilter)
   * and feature-mask region/boundary contributions are added to edge_is_constrained_map for
   * isotropic_remeshing; ProtectAngle, SharpFeatureSideFilter, FeatureMaskEnabled, and related
   * properties take effect.
   * vtkSelection behavior is independent of this toggle.
   */
  vtkGetMacro(DetectFeatureEdges, bool);
  vtkSetMacro(DetectFeatureEdges, bool);
  vtkBooleanMacro(DetectFeatureEdges, bool);
  //@}

  //@{
  /**
   * When true, remesh constraints use FeatureMaskArrayName:
   * tuple magnitude must be strictly greater than FeatureMaskThreshold. The array may live on
   * points or cells (same name resolves to cell data if a valid per-cell array exists, otherwise
   * point data). For point-centered arrays, FeatureMaskAllScalars controls whether every corner
   * of a cell must pass (true) or any corner suffices (false). Default false (no mask).
   * Has no effect when DetectFeatureEdges is false.
   */
  vtkGetMacro(FeatureMaskEnabled, bool);
  vtkSetMacro(FeatureMaskEnabled, bool);
  vtkBooleanMacro(FeatureMaskEnabled, bool);
  //@}

  vtkSetStringMacro(FeatureMaskArrayName);
  vtkGetStringMacro(FeatureMaskArrayName);

  //@{
  /**
   * Cells pass the mask when tuple magnitude is strictly greater than this value.
   * Default 0 (common case: mark values &gt; 0).
   */
  vtkGetMacro(FeatureMaskThreshold, double);
  vtkSetMacro(FeatureMaskThreshold, double);
  //@}

  //@{
  /**
   * When the chosen mask array is point-centered: if true, every corner point of a cell must pass
   * the magnitude test; if false, one passing corner is enough. Ignored for cell-centered arrays.
   * Default false.
   */
  vtkGetMacro(FeatureMaskAllScalars, bool);
  vtkSetMacro(FeatureMaskAllScalars, bool);
  vtkBooleanMacro(FeatureMaskAllScalars, bool);
  //@}

  //@{
  /**
   * When ON (default), run CGAL isotropic remesh. When OFF, skip remesh
   * but still compute the first ICC sizing pass (diagnostics sizing block + uncapped histogram). Exposed in
   * ParaView as "Enable remesh"; the Properties histogram panel drives its own preview copy with
   * this off.
   */
  vtkGetMacro(EnableRemesh, bool);
  vtkSetMacro(EnableRemesh, bool);
  vtkBooleanMacro(EnableRemesh, bool);
  //@}

  // Lightweight client-side preview. Only histogram samples are populated in this mode.
  vtkSetMacro(HistogramOnly, bool);
  vtkDoubleArray* GetHistogramSizes();
  unsigned long GetSizingCurvatureBuildCount() const;

  //@{
  /**
   * Static histogram of the **pre-remesh** uncapped ICC sizing field (same formula as
   * VespaAdaptiveSizeGlobalUncapped). Filled once at the start of RequestData and not refreshed
   * across remesh iterations. Panel-only; not linked to Min/Max edge length.
   */
  static constexpr int UncappedSizeHistBinCount = 64;
  /** Manual getters (not vtkGetVectorMacro) so create-time SM info pulls can be logged. */
  double* GetUncappedSizeHistCenters();
  double* GetUncappedSizeHistCounts();
  double* GetUncappedSizeHistRange();
  int GetUncappedSizeHistSampleCount();
  //@}

protected:
  vtkSHYXAdaptiveIsotropicRemesher();
  ~vtkSHYXAdaptiveIsotropicRemesher() override;

  int RequestData(vtkInformation*, vtkInformationVector**, vtkInformationVector*) override;
  int FillInputPortInformation(int port, vtkInformation* info) override;
  int FillOutputPortInformation(int port, vtkInformation* info) override;

  void ClearUncappedSizeHistogram();
  void FillUncappedSizeHistogram(const std::vector<double>& uncappedSizes);

  double MinEdgeLength       = 0.0;
  double MaxEdgeLength       = 0.0;
  double AdaptiveTolerance   = 0.01;
  int    IccNeighborhoodMode  = ICC_NEIGHBORHOOD_RINGS;
  int    IccNeighborhoodRings = 1;
  double IccBallRadius       = -1.0;
  double AdaptiveSizingNeighborMaxRatio = 1.6;
  bool   ScaleToRange                          = false;
  double SizingFieldScale                      = 1.0;
  bool   RemeshRecomputeCurvatureEachIteration = true;
  double ProtectAngle        = 70.0;
  int    NumberOfIterations  = 3;
  int    NumberOfRelaxationSteps = 3;
  int    SharpFeatureSideFilter   = 0;
  bool   RemeshProtectConstraints   = true;
  bool   RemeshCollapseConstraints  = true;
  bool   RemeshRelaxConstraints     = false;
  bool   RemeshDoSplit              = true;
  bool   RemeshDoCollapse           = true;
  bool   RemeshDoFlip               = true;
  bool   RemeshDoProject            = true;

  bool   DetectFeatureEdges    = false;
  bool   FeatureMaskEnabled    = false;
  char*  FeatureMaskArrayName = nullptr;
  double FeatureMaskThreshold  = 0.0;
  bool   FeatureMaskAllScalars   = false;

  int    RemeshRegionMode        = 0;
  double RemeshRangeMin          = 0.0;
  double RemeshRangeMax          = 1.0;
  bool   RemeshRangeAllScalars   = false;

  bool   EnableRemesh            = true;

  bool HistogramOnly = false;
  vtkSmartPointer<vtkDoubleArray> HistogramSizes;
  std::unique_ptr<vtkSHYXRemeshSizingCache> SizingCache;

  double UncappedSizeHistCenters[UncappedSizeHistBinCount] = {};
  double UncappedSizeHistCounts[UncappedSizeHistBinCount] = {};
  double UncappedSizeHistRange[2] = { 0.0, 0.0 };
  int UncappedSizeHistSampleCount = 0;

private:
  vtkSHYXAdaptiveIsotropicRemesher(const vtkSHYXAdaptiveIsotropicRemesher&) = delete;
  void operator=(const vtkSHYXAdaptiveIsotropicRemesher&) = delete;
};

#endif
