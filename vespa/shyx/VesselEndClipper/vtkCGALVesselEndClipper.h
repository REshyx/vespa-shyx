/**
 * @class   vtkCGALVesselEndClipper
 * @brief   Clips vessel tips at skeleton endpoints to create flat cross-sections.
 *
 * vtkCGALVesselEndClipper takes a vascular surface mesh and its extracted
 * centerline (e.g. from vtkCGALSkeletonExtraction) as inputs. It identifies
 * the leaf nodes (degree-1 vertices) of the centerline graph and clips the
 * vessel surface at each endpoint with a plane perpendicular to the local
 * centerline direction. The result is a surface mesh with flat-cut ends,
 * suitable for CFD inlet/outlet boundary conditions.
 *
 * Each discovered endpoint appears as a checkable item in the Properties
 * panel (via vtkDataArraySelection). Only checked endpoints are clipped.
 * MinBranchLength can leave short centerline branches (leaf to nearest junction)
 * unchecked by default when endpoints are first discovered.
 *
 * Tangent depth and clip offset are per endpoint. EndpointTangentDepths stores
 * (endpoint id, depth) pairs; EndpointClipOffsets stores (endpoint id, offset)
 * pairs. An id with no pair uses TangentDepth (default 1) or ClipOffset (default 0).
 * A valid InteractiveCutPacked string replaces every endpoint's plane, so those
 * per-endpoint values are not used while it matches the endpoint count.
 *
 * After each successful clip, a warning is issued when the plane origin (the
 * cut widget center) lies outside the opening polygon on that plane. The rim
 * counts as inside. The clip result is unchanged.
 *
 * Output polydata (port 0) carries cell-data array \c EndpointIndex when
 * CapEndpoints is on: each triangle introduced by CGAL hole filling at
 * endpoint \e k (1-based: first leaf is 1, second is 2, ...) is tagged with
 * \e k; all other triangles are \c -1.
 * Capping runs once per successful clip so each cap is attributed to the
 * endpoint that opened that hole. Port 1 visualization geometry also exposes
 * point-data \c EndpointIndex with the same 1-based endpoint id for glyphs.
 */

#ifndef vtkCGALVesselEndClipper_h
#define vtkCGALVesselEndClipper_h

#include "vtkCGALPolyDataAlgorithm.h"

#include "vtkSHYXVesselEndClipperModule.h" // For export macro
#include <vtkDataArraySelection.h>
#include <vtkSmartPointer.h>

#include <vector>

class VTKSHYXVESSELENDCLIPPER_EXPORT vtkCGALVesselEndClipper : public vtkCGALPolyDataAlgorithm
{
public:
    static vtkCGALVesselEndClipper* New();
    vtkTypeMacro(vtkCGALVesselEndClipper, vtkCGALPolyDataAlgorithm);
    void PrintSelf(ostream& os, vtkIndent indent) override;

    /**
     * Set the centerline input connection (port 1).
     * The centerline should be a vtkPolyData containing lines,
     * typically produced by vtkCGALSkeletonExtraction.
     */
    void SetCenterlineConnection(vtkAlgorithmOutput* algOutput);

    ///@{
    /**
     * Offset distance to shift each cutting plane along the centerline
     * tangent direction. Positive values move the plane outward (further
     * from the vessel body), negative values move it inward.
     * Default is 0.0.
     * Used for an endpoint that has no entry in EndpointClipOffsets.
     * Ignored for every endpoint when InteractiveCutPacked matches the
     * endpoint count.
     */
    vtkGetMacro(ClipOffset, double);
    vtkSetMacro(ClipOffset, double);
    ///@}

    ///@{
    /**
     * Per-endpoint clip offset, one (endpointId, offset) pair per tuple.
     * endpointId is the 1-based index shown as "Endpoint NNNNN".
     * Missing ids use ClipOffset.
     */
    void SetNumberOfEndpointClipOffsets(int n);
    void SetEndpointClipOffset(int index, double endpointId, double offset);
    int GetNumberOfEndpointClipOffsets() const;
    ///@}

    ///@{
    /**
     * Minimum length of the centerline branch attached to a leaf endpoint
     * (from the leaf to the nearest junction with degree != 2, measured along
     * the skeleton). When greater than zero, newly discovered endpoints on
     * branches shorter than this value are unchecked by default in
     * EndpointSelection; longer branches remain checked. Set to 0 to disable
     * auto-filtering (all endpoints checked). Default is 0.
     */
    vtkGetMacro(MinBranchLength, double);
    vtkSetMacro(MinBranchLength, double);
    ///@}

    ///@{
    /**
     * Number of skeleton edges to walk inward from each leaf node
     * when estimating the local tangent direction for the cutting
     * plane.  Larger values produce a smoother, more averaged
     * tangent; smaller values follow the skeleton more locally.
     * Default is 1.  Range [1, 10].
     * Used for an endpoint that has no entry in EndpointTangentDepths.
     */
    vtkGetMacro(TangentDepth, int);
    vtkSetClampMacro(TangentDepth, int, 1, 10);
    ///@}

    ///@{
    /**
     * Per-endpoint tangent depth, one (endpointId, depth) pair per tuple.
     * endpointId is the 1-based index shown as "Endpoint NNNNN" (first leaf is 1).
     * Depth is clamped to [1, 10]. Missing ids use TangentDepth.
     */
    void SetNumberOfEndpointTangentDepths(int n);
    void SetEndpointTangentDepth(int index, int endpointId, int depth);
    int GetNumberOfEndpointTangentDepths() const;
    ///@}

    ///@{
    /**
     * If true, after each successful endpoint clip the open boundary is
     * filled with CGAL PMP (same strategy as vtkCGALPatchFilling), so the
     * mesh is intended to remain closed between clips. A failed fill emits a warning
     * and does not guarantee a closed result. New cap triangles receive cell-data
     * EndpointIndex equal to that endpoint's 1-based index (first endpoint is 1).
     * Patch smoothness is
     * controlled by FairingContinuity. Requires the input vessel mesh to be
     * closed before clipping. Default is true.
     */
    vtkGetMacro(CapEndpoints, bool);
    vtkSetMacro(CapEndpoints, bool);
    vtkBooleanMacro(CapEndpoints, bool);
    ///@}

    ///@{
    /**
     * Tangential continuity of CGAL hole patches when CapEndpoints is on.
     * Passed to CGAL::Polygon_mesh_processing::triangulate_refine_and_fair_hole
     * as fairing_continuity: 0 (C0, planar-style fill), 1 (C1), or 2 (C2).
     * Default is 0.
     */
    vtkGetMacro(FairingContinuity, int);
    vtkSetClampMacro(FairingContinuity, int, 0, 2);
    ///@}

    /**
     * Returns the endpoint selection object. Each discovered leaf
     * endpoint is registered as a named entry that the user can
     * enable (clip) or disable (skip) in the ParaView UI.
     */
    vtkDataArraySelection* GetEndpointSelection();

    /**
     * EndpointSelection MTime that represents genuine user edits only: bumps
     * produced by the in-RequestData endpoint sync are excluded. Filters that
     * nest this clipper must use this instead of
     * GetEndpointSelection()->GetMTime(), otherwise the sync makes the
     * nesting filter look dirty and costs an extra pipeline pass.
     */
    vtkMTimeType GetEndpointSelectionEditMTime();

    vtkMTimeType GetMTime() override;

    ///@{
    /**
     * Interactive plane state from the ParaView widget (whitespace-separated ASCII).
     * When InteractiveCutPackedString parses to exactly 6 * N doubles (N = number of
     * discovered leaf endpoints), each endpoint i uses:
     *   - origin = packed[6*i .. 6*i+2]
     *   - direction handle = packed[6*i+3 .. 6*i+5]
     *   - plane normal = normalize(direction_handle - origin)
     * Otherwise the plane is computed from the centerline as usual.
     */
    vtkGetStringMacro(InteractiveCutPackedString);
    vtkSetStringMacro(InteractiveCutPackedString);
    ///@}

    ///@{
    /**
     * ParaView UI only: show per-endpoint implicit-plane widgets in the render view.
     * Does not disable use of InteractiveCutPackedString after Apply (same as
     * vtkSHYXSelectionPlaneClipper::UseInteractiveCutPlanes).
     */
    vtkGetMacro(UseInteractiveCutPlanes, bool);
    void SetUseInteractiveCutPlanes(bool flag);
    vtkBooleanMacro(UseInteractiveCutPlanes, bool);
    ///@}

    /**
     * Read-only diagnostic text from the last pipeline update (RequestData).
     */
    vtkGetStringMacro(OutputMessage);

    /**
     * Scan tangent depth for checked endpoints in parallel. Each scan clips
     * only that opening; the plane origin
     * stays on the leaf. Depth runs from 1 through min(10, the edge count to
     * the first skeleton node whose degree is not 2). The kept depth is the
     * smallest one whose opening area is within 0.5% of that endpoint's
     * minimum. When the area is still falling at that bound, the bound is
     * kept and the result marks the endpoint stuck.
     *
     * TangentDepthScanResult is a whitespace list of (id, depth, stuck)
     * triples, or one of "nodata", "packed", "none". This does not write
     * EndpointTangentDepths and does not call Modified().
     */
    void ScanCheckedTangentDepths();
    vtkGetStringMacro(TangentDepthScanResult);

protected:
    vtkCGALVesselEndClipper();
    ~vtkCGALVesselEndClipper() override;

    int FillOutputPortInformation(int port, vtkInformation* info) override;
    int ProcessRequest(vtkInformation*, vtkInformationVector**, vtkInformationVector*) override;
    int RequestData(vtkInformation*, vtkInformationVector**, vtkInformationVector*) override;

    /** Updates OutputMessage without calling Modified() (avoids update loops). */
    void SetOutputMessageNoModified(const char* msg);

    /** Updates TangentDepthScanResult without calling Modified(). */
    void SetTangentDepthScanResultNoModified(const char* msg);

    /** Depth in [1, 10] for a 1-based endpoint id, or TangentDepth when unset. */
    int TangentDepthForEndpoint(int endpointId) const;

    /** Clip offset for a 1-based endpoint id, or ClipOffset when unset. */
    double ClipOffsetForEndpoint(int endpointId) const;

    void LogUpdateReasonAtRequestData(
        vtkPolyData* vesselMesh, vtkPolyData* centerline, vtkPolyData* existingOutput);

    double ClipOffset       = 0.0;
    /** Packed (endpointId, offset) pairs. Empty means every endpoint uses ClipOffset. */
    std::vector<double> EndpointClipOffsetPacked;
    double MinBranchLength  = 0.0;
    int    TangentDepth = 1;
    /** Packed (endpointId, depth) pairs. Empty means every endpoint uses TangentDepth. */
    std::vector<int> EndpointTangentDepthPacked;
    bool   CapEndpoints = true;
    int    FairingContinuity = 0;

    char* InteractiveCutPackedString = nullptr;
    bool  UseInteractiveCutPlanes     = false;

    vtkSmartPointer<vtkDataArraySelection> EndpointSelection;

    /**
     * EndpointSelection MTime right after the in-RequestData endpoint sync.
     * Changes up to this point are self-inflicted by the sync (add/remove/
     * enable/disable) and must not mark this filter dirty, otherwise every
     * sync would cost one extra pipeline pass. Only MTime values above this
     * baseline (i.e. real user checkbox toggles) count in GetMTime().
     */
    vtkMTimeType AbsorbedSelectionMTime = 0;

    char* OutputMessage = nullptr;
    char* TangentDepthScanResult = nullptr;

    vtkIdType UpdateCount = 0;
    vtkMTimeType LastLoggedInput0MTime = 0;
    vtkMTimeType LastLoggedInput1MTime = 0;
    vtkMTimeType LastLoggedFilterParamsMTime = 0;
    vtkMTimeType LastLoggedFilterFullMTime = 0;
    vtkMTimeType LastLoggedEndpointSelectionMTime = 0;
    vtkMTimeType LastLoggedOutputMTime = 0;

private:
    vtkCGALVesselEndClipper(const vtkCGALVesselEndClipper&) = delete;
    void operator=(const vtkCGALVesselEndClipper&)          = delete;
};

#endif
