/**
 * @class   vtkSHYXTetGen
 * @brief   Generates tetrahedral volume mesh from a closed surface using TetGen.
 *
 * vtkSHYXTetGen takes a closed triangulated surface mesh (vtkPolyData) as input
 * and generates a tetrahedral volume mesh (vtkUnstructuredGrid) that fills the
 * interior of the surface. It uses the TetGen library to create constrained
 * Delaunay tetrahedralization. InteriorPointMode selects quality Steiner
 * meshing, or prescribed interior vertices from an optional pipeline node
 * (surface vertices plus that node's points; no new Steiner points).
 *
 * The input surface must be:
 * - Closed (watertight) and manifold
 * - Composed of triangles only
 */

#ifndef vtkSHYXTetGen_h
#define vtkSHYXTetGen_h

#include "vtkSHYXTetGenModule.h"
#include "vtkDataSetAlgorithm.h"

class vtkAlgorithmOutput;

class VTKSHYXTETGEN_EXPORT vtkSHYXTetGen : public vtkDataSetAlgorithm
{
public:
    static vtkSHYXTetGen* New();
    vtkTypeMacro(vtkSHYXTetGen, vtkDataSetAlgorithm);
    void PrintSelf(ostream& os, vtkIndent indent) override;

    ///@{
    /**
     * When ON, apply a maximum tetrahedron volume constraint (TetGen -a) if MaxVolume is positive.
     * Default OFF: no volume limit is passed to TetGen.
     */
    vtkGetMacro(LimitMaxVolume, bool);
    vtkSetMacro(LimitMaxVolume, bool);
    vtkBooleanMacro(LimitMaxVolume, bool);
    ///@}

    ///@{
    /**
     * Maximum tetrahedron volume constraint. TetGen refines tets larger than this (-a).
     * When LimitMaxVolume is ON, a positive value is required; otherwise -a is not passed.
     */
    vtkGetMacro(MaxVolume, double);
    vtkSetMacro(MaxVolume, double);
    ///@}

    ///@{
    /**
     * Maximum radius-edge ratio for quality meshing. TetGen -q.
     * When > 0, enables quality mesh generation with this constraint.
     * Default 1.8. Values in (0, 1.2) fall back to 1.8. Zero disables the explicit ratio,
     * except that surface density sizing uses 1.8 when both quality limits are zero.
     */
    vtkGetMacro(MaxRadiusEdgeRatio, double);
    vtkSetClampMacro(MaxRadiusEdgeRatio, double, 0.0, 10.0);
    ///@}

    ///@{
    /**
     * Minimum dihedral angle (degrees) for quality meshing. TetGen -q.
     * When > 0, enables quality mesh generation with this constraint.
     * Default 0.0 (no limit on dihedral angle). Must be > 0 and < 90 when enabled. Set to 0 for no limit.
     */
    vtkGetMacro(MinDihedralAngle, double);
    vtkSetClampMacro(MinDihedralAngle, double, 0.0, 89.0);
    ///@}

    ///@{
    /**
     * Preserve input surface (no Steiner points on boundary). TetGen -Y.
     * When ON, the input surface mesh is not modified. Default ON.
     */
    vtkGetMacro(Nobisect, bool);
    vtkSetMacro(Nobisect, bool);
    vtkBooleanMacro(Nobisect, bool);
    ///@}

    ///@{
    /** Check mesh consistency after generation. TetGen -C. Default OFF. */
    vtkGetMacro(DoCheck, bool);
    vtkSetMacro(DoCheck, bool);
    vtkBooleanMacro(DoCheck, bool);
    ///@}

    ///@{
    /** Use constrained Delaunay refinement. TetGen -D. Incompatible with Nobisect. */
    vtkGetMacro(UseCDT, bool);
    vtkSetMacro(UseCDT, bool);
    vtkBooleanMacro(UseCDT, bool);
    ///@}

    ///@{
    /** TetGen -D# refinement bit mask (1: segments, 2: facets, 4: volume). Default 7.
     * Used in quality mode when UseCDT is ON and Nobisect is OFF; not a monotonic density level. */
    vtkGetMacro(CDTRefine, int);
    vtkSetClampMacro(CDTRefine, int, 1, 7);
    ///@}

    ///@{
    /** Tolerance for coplanar test. TetGen -T. Default 1e-8. */
    vtkGetMacro(Epsilon, double);
    vtkSetMacro(Epsilon, double);
    ///@}

    ///@{
    /**
     * When ON, derive a per-vertex TetGen mesh size (target edge length h) from the
     * input surface triangle edge lengths and pass it as point metrics with -m.
     * Each vertex h is the mean length of its incident surface edges, times
     * SurfaceSizingScale. Requires quality meshing (-q). Default ON.
     */
    vtkGetMacro(UseSurfaceDensitySizing, bool);
    vtkSetMacro(UseSurfaceDensitySizing, bool);
    vtkBooleanMacro(UseSurfaceDensitySizing, bool);
    ///@}

    ///@{
    /**
     * Multiplier applied to the mean incident surface edge length when
     * UseSurfaceDensitySizing is ON. Default 1.0.
     */
    vtkGetMacro(SurfaceSizingScale, double);
    vtkSetClampMacro(SurfaceSizingScale, double, 1e-6, 1000.0);
    ///@}

    ///@{
    /**
     * When ON and the input has point data arrays, run vtkProbeFilter after meshing:
     * volume mesh points sample the input surface (point data only; input cell data is not used).
     * No new cell data is produced. Default ON.
     */
    vtkGetMacro(ProbeInputPointData, bool);
    vtkSetMacro(ProbeInputPointData, bool);
    vtkBooleanMacro(ProbeInputPointData, bool);
    ///@}

    ///@{
    /**
     * When ON (and Probe input point data is ON), binarize the chosen array on a deep copy
     * of the input (first component <= 0 -> 0, > 0 -> 1, copied to all components).
     * A missing selected array makes the probing step fail. Cell-centered arrays are converted to point data via
     * vtkCellDataToPointData before probing. Array slot 0 (ParaView picker). Default ON.
     * Default array: cell-centered \c EndpointIndex.
     */
    vtkGetMacro(MaskArrayEnabled, bool);
    vtkSetMacro(MaskArrayEnabled, bool);
    vtkBooleanMacro(MaskArrayEnabled, bool);
    ///@}

    /** Mask array name (input-array slot 0). Default \c EndpointIndex on cell data. */
    const char* GetMaskArrayName();

    ///@{
    /**
     * Where interior vertices may be placed.
     * 0 = quality Steiner (default, current TetGen -q path);
     * 1 = prescribed points: input surface vertices plus points from the
     *     optional Interior points pipeline node; no Steiner insertion (-YS0O0).
     *     Leave Interior points empty for surface vertices only.
     */
    vtkGetMacro(InteriorPointMode, int);
    vtkSetClampMacro(InteriorPointMode, int, 0, 1);
    ///@}

    /** Optional pipeline node whose points are allowed interior vertices (port 1). */
    void SetInteriorPointsConnection(vtkAlgorithmOutput* algOutput);

    ///@{
    /**
     * When InteriorPointMode is 1 and the interior-points node has line cells,
     * pass those segments as TetGen input edges. Default ON.
     */
    vtkGetMacro(ConstrainInteriorEdges, bool);
    vtkSetMacro(ConstrainInteriorEdges, bool);
    vtkBooleanMacro(ConstrainInteriorEdges, bool);
    ///@}

    ///@{
    /**
     * Drop interior-source points closer than this to any surface vertex (mode 1).
     * <= 0 uses 0.001 times the longest AABB side of the input.
     */
    vtkGetMacro(InteriorSurfaceClearance, double);
    vtkSetMacro(InteriorSurfaceClearance, double);
    ///@}

protected:
    vtkSHYXTetGen();
    ~vtkSHYXTetGen() override = default;

    int FillInputPortInformation(int port, vtkInformation* info) override;
    int FillOutputPortInformation(int port, vtkInformation* info) override;
    int RequestData(vtkInformation*, vtkInformationVector**, vtkInformationVector*) override;

    bool LimitMaxVolume = false;
    double MaxVolume = 0.0;
    double MaxRadiusEdgeRatio = 1.8;
    double MinDihedralAngle = 0.0;
    bool Nobisect = true;
    bool DoCheck = false;
    bool UseCDT = false;
    int CDTRefine = 7;
    double Epsilon = 1e-8;
    bool UseSurfaceDensitySizing = true;
    double SurfaceSizingScale = 1.0;
    bool ProbeInputPointData = true;
    bool MaskArrayEnabled = true;
    int InteriorPointMode = 0;
    bool ConstrainInteriorEdges = true;
    double InteriorSurfaceClearance = 0.0;

private:
    vtkSHYXTetGen(const vtkSHYXTetGen&) = delete;
    void operator=(const vtkSHYXTetGen&) = delete;
};

#endif
