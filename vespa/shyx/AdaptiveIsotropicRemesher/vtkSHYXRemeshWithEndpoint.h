/**
 * @class   vtkSHYXRemeshWithEndpoint
 * @brief   Optionally threshold negative EndpointIndex markers, then remesh that wall patch (Vespa ICC),
 *          and optionally hole-fill + remesh caps.
 *
 * Intended for surfaces tagged by vtkCGALVesselEndClipper (cell \c EndpointIndex: cap triangles
 * &gt; 0, bulk typically -1). When **EnableEndpointCull** is ON and an endpoint array is set,
 * **vtkThreshold** + **vtkGeometryFilter** extract markers in [-1e200, -1e-9] (inclusive);
 * an empty extraction falls back to the full input. Optionally only the **largest**
 * point-connected surface patch is kept. When EnableEndpointCull is
 * OFF, or the named array is missing, no cull is applied — the entire input surface is treated as
 * wall. CGAL remeshes that surface in full (no patch-on-full-mesh bookkeeping), unless wall remesh
 * is disabled. Independently, open boundary loops can be filled and the filled patches remeshed
 * (EnableCapRemesh). With wall remesh OFF, cap work fixes seam vertices and edges to preserve the
 * extracted wall. With both switches OFF, only the ICC sizing field and diagnostics are exported.
 * Filled cap triangles are written back to the fixed cell-data array \c EndpointIndex:
 * wall values are retained/interpolated when present, otherwise initialized to -1.
 * Each disconnected fill patch gets a 1-based id ordered
 * by area (largest → 1). Interior cap vertices get the same id on point data; seam vertices
 * keep the wall value so shared-loop wall triangles are not pulled into cap partitions.
 * Output port 0 is the remeshed wall (+ optional caps), not a rejoin of a separate vessel+caps
 * pipeline. Same ICC sizing stack as vtkSHYXAdaptiveIsotropicRemesher, without selection, feature
 * detection, or mask logic, plus **SizingFieldScale** (uniform multiplier on the final wall ICC
 * field; default 1). CGAL split/collapse/flip follow CGAL defaults (all enabled); only
 * protect/collapse/relax constraint flags are exposed besides sizing and iteration controls.
 *
 * After remesh (or sizing-only when wall remesh is off), port 0 point data includes sizing vs
 * realized edge length diagnostics: **VespaSizeGlobal** (target), **VespaMeanEdgeLength** /
 * **VespaMinEdgeLength**, and absolute deltas (**VespaEdgeLengthDelta**, **VespaMinEdgeLengthDelta**,
 * relative **VespaEdgeLengthRelDelta**). Cap interior vertices use \c v:vespa_cap_size when present.
 *
 * Multi-iteration note: wall remesh runs one CGAL \c isotropic_remeshing pass per iteration and may
 * call \c recompute_curvature between passes. After each remesh, CGAL \c Surface_mesh often retains
 * large amounts of removed-element garbage; a subsequent remesh without \c collect_garbage() can
 * hang for a very long time even when the mesh is combinatorially valid and the sizing field looks
 * healthy. This filter therefore calls \c collect_garbage() around remesh/recompute. See
 * AdaptiveIsotropicRemesher/README.md §3.
 */

#ifndef vtkSHYXRemeshWithEndpoint_h
#define vtkSHYXRemeshWithEndpoint_h

#include "vtkCGALPolyDataAlgorithm.h"

#include "vtkSHYXAdaptiveIsotropicRemesherModule.h"

#include <vector>
#include <memory>
#include <vtkSmartPointer.h>

class vtkInformation;
class vtkDoubleArray;
class vtkSHYXRemeshSizingCache;

class VTKSHYXADAPTIVEISOTROPICREMESHER_EXPORT vtkSHYXRemeshWithEndpoint : public vtkCGALPolyDataAlgorithm
{
public:
    static vtkSHYXRemeshWithEndpoint* New();
    vtkTypeMacro(vtkSHYXRemeshWithEndpoint, vtkCGALPolyDataAlgorithm);
    void PrintSelf(ostream& os, vtkIndent indent) override;

    //@{
    /**
     * When ON (default), extract wall cells via EndpointIndexArrayName (first component in
     * [-1e200, -1e-9], inclusive) before remesh. A missing array or an extraction with no cells
     * falls back to treating the whole surface as wall (no warning). When OFF, skip cull entirely. Output always carries cell-data
     * \c EndpointIndex regardless of this flag (missing wall values initialize to -1;
     * existing/interpolated values are kept, and filled caps get 1..n when cap remesh runs).
     */
    vtkGetMacro(EnableEndpointCull, bool);
    vtkSetMacro(EnableEndpointCull, bool);
    vtkBooleanMacro(EnableEndpointCull, bool);
    //@}

    /**
     * Endpoint / marker array name (cell preferred when resolving). Used when EnableEndpointCull
     * is ON. Default \c EndpointIndex; if absent on the input, cull is skipped (full surface as wall).
     */
    vtkGetStringMacro(EndpointIndexArrayName);
    vtkSetStringMacro(EndpointIndexArrayName);

    //@{
    /**
     * When the chosen array is point-centered: if true, every corner must have first component
     * in [-1e200, -1e-9]; if false, one corner in that interval suffices. Ignored for cell data.
     */
    vtkGetMacro(EndpointIndexAllScalars, bool);
    vtkSetMacro(EndpointIndexAllScalars, bool);
    vtkBooleanMacro(EndpointIndexAllScalars, bool);
    //@}

    //@{
    /**
     * When ON, after threshold + geometry + triangulation, keep only the largest point-connected
     * component (vtkPolyDataConnectivityFilter, largest region). Default ON.
     */
    vtkGetMacro(LargestConnectedRegionOnly, bool);
    vtkSetMacro(LargestConnectedRegionOnly, bool);
    vtkBooleanMacro(LargestConnectedRegionOnly, bool);
    //@}

    vtkGetMacro(MinEdgeLength, double);
    vtkSetMacro(MinEdgeLength, double);
    vtkGetMacro(MaxEdgeLength, double);
    vtkSetMacro(MaxEdgeLength, double);
    vtkGetMacro(AdaptiveTolerance, double);
    vtkSetMacro(AdaptiveTolerance, double);
    vtkGetMacro(IccNeighborhoodMode, int);
    vtkSetClampMacro(IccNeighborhoodMode, int, 0, 1);
    vtkGetMacro(IccNeighborhoodRings, int);
    vtkSetClampMacro(IccNeighborhoodRings, int, 1, 32);
    /**
     * Euclidean ICC `ball_radius` when IccNeighborhoodMode is 1 (same semantics as
     * vtkSHYXAdaptiveIsotropicRemesher). Ignored in mesh-rings mode. Not Cap expansion ratio.
     */
    vtkGetMacro(IccBallRadius, double);
    vtkSetMacro(IccBallRadius, double);
    vtkGetMacro(AdaptiveSizingNeighborMaxRatio, double);
    vtkSetClampMacro(AdaptiveSizingNeighborMaxRatio, double, 0.0, 1.0e6);
    //@{
    /**
     * When ON, open-boundary vertex targets are the mean length of their border edges, and
     * Expansion ratio clamps the wall field to change by at most that factor per hop away from
     * the boundary. Border ICC values are not expansion seeds. The anchor is geometric edge
     * length (not SizingFieldScale). Expansion ratio &lt;= 1 only rewrites the boundary vertices.
     * With Protect constraints OFF, each opening can take its own Boundary scale (see
     * OpeningBoundaryScales). Openings that share one factor, or an empty per-opening list, use
     * BoundarySizeScale. With Anchor OFF, BoundarySizeScale instead multiplies the curvature
     * (ICC) target on opening vertices only. Default OFF. Cap remesh is unaffected.
     */
    vtkGetMacro(AnchorBoundarySize, bool);
    vtkSetMacro(AnchorBoundarySize, bool);
    vtkBooleanMacro(AnchorBoundarySize, bool);
    //@}
    /**
     * Boundary size multiplier. **1** (default) leaves the opening on the same pipeline as the wall.
     * **&gt; 1** coarsens the boundary; **&lt; 1** refines it.
     * Anchor OFF: each opening vertex's clamped ICC (curvature) target times this factor, not
     * also times SizingFieldScale. Anchor ON and Protect OFF: input opening edge length times
     * this factor when every opening uses the same scale (not compounded across iterations).
     * Ignored when Anchor and Protect are both ON. Per-opening factors, when they differ, replace
     * this number for the loops they match.
     */
    vtkGetMacro(BoundarySizeScale, double);
    vtkSetClampMacro(BoundarySizeScale, double, 1.0e-6, 1.0e6);

#ifndef __VTK_WRAP__
    /**
     * One open boundary on the extracted wall. Centroid is the mean of that loop's vertices
     * (the key OpeningBoundaryScales matches). SamplePoint is one vertex on the loop, nearest
     * the centroid, so a panel can point at the opening.
     */
    struct OpeningLoop
    {
        /** Cell EndpointIndex of this opening. 0 = a bare boundary loop, not an endpoint id. */
        int EndpointId = 0;
        double Centroid[3] = { 0.0, 0.0, 0.0 };
        double SamplePoint[3] = { 0.0, 0.0, 0.0 };
        double MeanEdgeLength = 0.0;
        int PointCount = 0;
    };
    /**
     * One entry per positive EndpointIndex on the input (the clipper cap id). Sorted by that
     * id. When the input has no such ids, falls back to open boundary loops of the extracted
     * wall (EndpointId stays 0). Does not remesh. Returns false when no surface can be read.
     * Not wrapped: the panel calls it on the client.
     */
    bool CollectOpeningLoops(vtkPolyData* input, std::vector<OpeningLoop>& loops) const;
#endif

    /**
     * Per-opening anchor scales, packed as (EndpointIndex, centroid x, y, z, scale). Empty keeps
     * BoundarySizeScale for every opening. A loop is matched to the nearest centroid within
     * its own perimeter (and half the gap to the next opening). Unmatched openings keep
     * BoundarySizeScale. Ignored unless Anchor boundary size is ON and Protect constraints
     * is OFF.
     */
    void SetNumberOfOpeningBoundaryScales(int n);
    void SetOpeningBoundaryScale(
        int index, double endpointId, double x, double y, double z, double scale);
    int GetNumberOfOpeningBoundaryScales() const;
    vtkGetMacro(ScaleToRange, bool);
    vtkSetMacro(ScaleToRange, bool);
    vtkBooleanMacro(ScaleToRange, bool);
    /**
     * Uniform multiplier applied to the **final** wall ICC sizing field after clamp, expansion
     * ratio, and ScaleToRange. **1** (default) leaves targets unchanged. **&lt; 1** densifies;
     * **&gt; 1** coarsens. Not re-clamped to [Min, Max]. Cap remesh is unaffected.
     */
    vtkGetMacro(SizingFieldScale, double);
    vtkSetClampMacro(SizingFieldScale, double, 1.0e-6, 1.0e6);
    vtkGetMacro(RemeshRecomputeCurvatureEachIteration, bool);
    vtkSetMacro(RemeshRecomputeCurvatureEachIteration, bool);
    vtkBooleanMacro(RemeshRecomputeCurvatureEachIteration, bool);
    /**
     * Wall remesh iteration count. Each count is one \c isotropic_remeshing(..., iterations=1).
     * When &gt; 1, Surface_mesh garbage is compacted between passes (see class comment / README §3);
     * chaining two filters with iterations=1 is not identical to one filter with iterations=2.
     */
    vtkGetMacro(NumberOfIterations, int);
    vtkSetMacro(NumberOfIterations, int);
    vtkGetMacro(NumberOfRelaxationSteps, int);
    vtkSetMacro(NumberOfRelaxationSteps, int);

    //@{
    /**
     * When ON (default), run CGAL isotropic remesh on the extracted wall patch; optional cap remesh
     * follows independently when EnableCapRemesh is ON. When OFF, skip wall remesh and preserve
     * the extracted wall, including seam positions and connectivity during cap work. The ICC
     * sizing field is still computed and written with length-mismatch diagnostics
     * (**VespaSizeGlobal**, **VespaEdgeLengthDelta**, …) on the output point data.
     */
    vtkGetMacro(EnableWallRemesh, bool);
    vtkSetMacro(EnableWallRemesh, bool);
    vtkBooleanMacro(EnableWallRemesh, bool);
    //@}

    //@{
    /**
     * When ON, freeze open-boundary loops during wall remesh. Border edges are not split or
     * collapsed, and each opening vertex is pinned (\c vertex_is_constrained_map) so an incident
     * collapse cannot delete it and relaxation or projection cannot move it. Collapse constraints
     * and Relax constraints are ignored. Default OFF.
     */
    vtkGetMacro(RemeshProtectConstraints, bool);
    vtkSetMacro(RemeshProtectConstraints, bool);
    vtkBooleanMacro(RemeshProtectConstraints, bool);
    //@}
    vtkGetMacro(RemeshCollapseConstraints, bool);
    vtkSetMacro(RemeshCollapseConstraints, bool);
    vtkBooleanMacro(RemeshCollapseConstraints, bool);
    vtkGetMacro(RemeshRelaxConstraints, bool);
    vtkSetMacro(RemeshRelaxConstraints, bool);
    vtkBooleanMacro(RemeshRelaxConstraints, bool);

    //@{
    /**
     * CGAL \c do_project for wall (and cap) isotropic remesh. When ON (default), vertices are
     * reprojected onto the input surface after creation/displacement. Turn OFF to skip projection.
     */
    vtkGetMacro(RemeshDoProject, bool);
    vtkSetMacro(RemeshDoProject, bool);
    vtkBooleanMacro(RemeshDoProject, bool);
    //@}

    //@{
    /**
     * When ON (default), independently of EnableWallRemesh, all open boundary loops are filled with
     * triangulate_refine_and_fair_hole (FairingContinuity = 0, C0), then the filled
     * cap patch is isotropic-remeshed. New cap cells receive EndpointIndex 1..n
     * (largest connected fill patch is 1); wall values are retained/interpolated when present
     * and otherwise initialize to -1.
     */
    vtkGetMacro(EnableCapRemesh, bool);
    vtkSetMacro(EnableCapRemesh, bool);
    vtkBooleanMacro(EnableCapRemesh, bool);
    //@}

    /**
     * Expansion ratio per BFS hop from the seam for **cap** remesh sizing (not wall ICC
     * Expansion ratio). At seam vertices the target equals the average adjacent wall edge length;
     * each hop into the cap multiplies by this factor. **1.0** → uniform density like the wall;
     * **> 1** → progressively coarser toward the cap centre. No curvature field.
     *
     * Cap multi-iteration remesh also \c collect_garbage()'s between passes (same hang risk as wall).
     */
    vtkGetMacro(CapExpansionRatio, double);
    vtkSetClampMacro(CapExpansionRatio, double, 1.0, 1.0e6);

    vtkGetMacro(CapNumberOfIterations, int);
    vtkSetMacro(CapNumberOfIterations, int);
    vtkGetMacro(CapNumberOfRelaxationSteps, int);
    vtkSetMacro(CapNumberOfRelaxationSteps, int);

    /** Default ON: protect cap seams. Always enforced, with pinned vertices, when wall remesh is OFF. */
    vtkGetMacro(CapRemeshProtectConstraints, bool);
    vtkSetMacro(CapRemeshProtectConstraints, bool);
    vtkBooleanMacro(CapRemeshProtectConstraints, bool);

    //@{
    /**
     * When ON, the BFS expansion field is recomputed from seam vertices before each
     * iteration after the first.  New vertices added by previous splits receive sizes
     * anchored to their actual hop-distance from the seam rather than interpolation drift.
     * Default ON (one BFS refresh per iteration after the first; turn OFF for a faster path when
     * interpolation drift is acceptable).
     */
    vtkGetMacro(CapRefineSizingField, bool);
    vtkSetMacro(CapRefineSizingField, bool);
    vtkBooleanMacro(CapRefineSizingField, bool);
    //@}

    //@{
    /**
     * Static histogram of the **pre-remesh** uncapped ICC sizing field on the extracted wall
     * (same formula as VespaAdaptiveSizeGlobalUncapped). Filled once at the start of RequestData
     * and not refreshed across remesh iterations. Panel-only; not linked to Min/Max edge length.
     */
    static constexpr int UncappedSizeHistBinCount = 64;
    /** Manual getters (not vtkGetVectorMacro) so create-time SM info pulls can be logged. */
    double* GetUncappedSizeHistCenters();
    double* GetUncappedSizeHistCounts();
    double* GetUncappedSizeHistRange();
    int GetUncappedSizeHistSampleCount();
    // Internal preview API. Skip all surface export, attribute and cap work.
    vtkSetMacro(HistogramOnly, bool);
    vtkDoubleArray* GetHistogramSizes();
    unsigned long GetSizingCurvatureBuildCount() const;
    //@}

protected:
    vtkSHYXRemeshWithEndpoint();
    ~vtkSHYXRemeshWithEndpoint() override;

    int RequestData(vtkInformation*, vtkInformationVector**, vtkInformationVector*) override;
    int FillInputPortInformation(int port, vtkInformation* info) override;

    void ClearUncappedSizeHistogram();
    void FillUncappedSizeHistogram(const std::vector<double>& uncappedSizes);

    char* EndpointIndexArrayName = nullptr;
    bool EnableEndpointCull = true;
    bool HistogramOnly = false;
    vtkSmartPointer<vtkDoubleArray> HistogramSizes;
    std::unique_ptr<vtkSHYXRemeshSizingCache> SizingCache;
    bool EndpointIndexAllScalars = false;
    bool LargestConnectedRegionOnly = true;

    double MinEdgeLength = 0.0;
    double MaxEdgeLength = 0.0;
    double AdaptiveTolerance = 0.02;
    int IccNeighborhoodMode = 0;
    int IccNeighborhoodRings = 2;
    double IccBallRadius = -1.0;
    double AdaptiveSizingNeighborMaxRatio = 1.6;
    bool AnchorBoundarySize = false;
    double BoundarySizeScale = 1.0;
    /** Packed (EndpointIndex, cx, cy, cz, scale) per opening. Empty = BoundarySizeScale for all. */
    std::vector<double> OpeningBoundaryScales;
    bool ScaleToRange = false;
    double SizingFieldScale = 1.0;
    bool RemeshRecomputeCurvatureEachIteration = true;
    int NumberOfIterations = 3;
    int NumberOfRelaxationSteps = 3;
    bool EnableWallRemesh = true;

    bool RemeshProtectConstraints = false;
    bool RemeshCollapseConstraints = true;
    bool RemeshRelaxConstraints = false;
    bool RemeshDoProject = true;

    bool EnableCapRemesh = true;
    double CapExpansionRatio = 1.6;
    int CapNumberOfIterations = 3;
    int CapNumberOfRelaxationSteps = 3;
    bool CapRemeshProtectConstraints = true;
    bool CapRefineSizingField = true;

    double UncappedSizeHistCenters[UncappedSizeHistBinCount] = {};
    double UncappedSizeHistCounts[UncappedSizeHistBinCount] = {};
    double UncappedSizeHistRange[2] = { 0.0, 0.0 };
    int UncappedSizeHistSampleCount = 0;

private:
    vtkSHYXRemeshWithEndpoint(const vtkSHYXRemeshWithEndpoint&) = delete;
    void operator=(const vtkSHYXRemeshWithEndpoint&) = delete;
};

#endif
