/**
 * @class   vtkSHYXSelectionFillAlphaReunionFilter
 * @brief   Split mesh by selection; hole-fill the rest; hole-fill + Alpha Wrapping the selection;
 *          then CGAL boolean union with face-origin tracking; optionally clean the AW/original bridge.
 *
 * Port 0 accepts one or more vtkDataSet connections (repeatable). Each non-PolyData input is
 * converted to a surface with vtkGeometryFilter, then all connections are merged with
 * vtkAppendPolyData (same as ParaView Append Geometry) before the rest of the pipeline runs.
 * Port 1 is a matching optional/repeatable vtkSelection: connection i is evaluated on original
 * input i. Original cell ids map selected volume cells to their exterior faces on the full
 * input surface. Append remapping respects verts/lines/polys/strips ordering. Non-surface
 * cells are discarded before hole filling; volume cells with no exterior faces add no patch.
 * After union, faces imported from the Alpha-Wrapped mesh are marked exactly via a corefinement
 * visitor (no distance heuristic). By default that AW
 * region is dilated by a few face rings; optionally the cleanup seed is only the AW/original
 * boolean seam, then dilated the same way. EnableBridgeRemesh and EnableBridgeSmooth are independent:
 * a local CGAL isotropic remesh (with relaxation) and/or a constrained smooth_shape / MCF or fair
 * (C0–C2) can run on that patch. Output cell array SHYXBridgeCleanupMask (1 = cleanup patch) is
 * always attached when a cleanup mask exists; after remesh it tracks the remeshed cleanup region.
 * When wrapping runs, field arrays SHYXSelectionFillAlpha / SHYXSelectionFillOffset record
 * the resolved absolute lengths used by that execution.
 *
 * @sa vtkSHYXHoleFillFilter, vtkCGALAlphaWrapping, vtkSHYXBooleanOperationFilter
 */

#ifndef vtkSHYXSelectionFillAlphaReunionFilter_h
#define vtkSHYXSelectionFillAlphaReunionFilter_h

#include "vtkCGALPolyDataAlgorithm.h"

#include "vtkSHYXSelectionFillAlphaReunionFilterModule.h"

class VTKSHYXSELECTIONFILLALPHAREUNIONFILTER_EXPORT vtkSHYXSelectionFillAlphaReunionFilter
  : public vtkCGALPolyDataAlgorithm
{
public:
  static vtkSHYXSelectionFillAlphaReunionFilter* New();
  vtkTypeMacro(vtkSHYXSelectionFillAlphaReunionFilter, vtkCGALPolyDataAlgorithm);
  void PrintSelf(ostream& os, vtkIndent indent) override;

  /** Port 1: optional vtkSelection. Replaces all selection connections. */
  void SetSourceConnection(vtkAlgorithmOutput* algOutput);

  /** Port 1: add another vtkSelection (index-aligned with port-0 Inputs). */
  void AddSourceConnection(vtkAlgorithmOutput* algOutput);

  /** Port 1: drop every selection connection (does not touch port 0). */
  void RemoveAllSelectionInputs();

  /**
   * When port 1 has no usable selection: name of a cell data array on port 0. A cell is selected
   * if the first component is &gt; 0.5 (float) or != 0 (integral), same as vtkSHYXDeleteSelectedCellsFilter.
   */
  vtkSetStringMacro(SelectionCellArrayName);
  vtkGetStringMacro(SelectionCellArrayName);

  /** Passthrough to vtkSHYXHoleFillFilter (both branches). */
  vtkGetMacro(FairingContinuity, int);
  vtkSetClampMacro(FairingContinuity, int, 0, 2);

  //@{
  /**
   * Maximum circumradius of wrap faces on the selected part (absolute length).
   * <= 0 means 0.1 times the longest AABB side of the original selection extraction,
   * matching panel Copy/Reset. A zero-extent selection uses 0.1, like scaled_extent.
   * Without valid extraction bounds, a cell-mask fallback uses the original masked-cell
   * bounds before surface conversion, matching the domain.
   */
  vtkGetMacro(Alpha, double);
  vtkSetMacro(Alpha, double);
  //@}

  //@{
  /**
   * Dilatation of the wrap relative to the selected part (absolute length, must stay > 0
   * after auto-resolve). <= 0 follows the same original-selection bounds and zero-extent
   * fallback as Alpha, matching the panel Copy/Reset suggestion.
   */
  vtkGetMacro(Offset, double);
  vtkSetMacro(Offset, double);
  //@}

  /** If true, only hole-fill the selected part (skip Alpha Wrapping). */
  vtkGetMacro(SkipAlphaWrapping, bool);
  vtkSetMacro(SkipAlphaWrapping, bool);
  vtkBooleanMacro(SkipAlphaWrapping, bool);

  /** Same options as vtkSHYXBooleanOperationFilter (union). */
  vtkGetMacro(ThrowOnSelfIntersection, bool);
  vtkSetMacro(ThrowOnSelfIntersection, bool);
  vtkBooleanMacro(ThrowOnSelfIntersection, bool);

  vtkGetMacro(OrientToBoundVolumeWhenNeeded, bool);
  vtkSetMacro(OrientToBoundVolumeWhenNeeded, bool);
  vtkBooleanMacro(OrientToBoundVolumeWhenNeeded, bool);

  //@{
  /**
   * After a successful boolean union, mark faces that originated from the Alpha-Wrapped mesh
   * (corefinement visitor), seed a cleanup patch (all AW faces, or the AW/original seam when
   * BridgeDilateFromSeam is on), dilate, then optionally remesh and/or smooth/fair. Default ON.
   * No-op when the unselected part is empty (no union).
   */
  vtkGetMacro(EnableBridgeCleanup, bool);
  vtkSetMacro(EnableBridgeCleanup, bool);
  vtkBooleanMacro(EnableBridgeCleanup, bool);
  //@}

  //@{
  /**
   * Local CGAL isotropic remesh on the cleanup patch. Independent of EnableBridgeSmooth
   * (uncheck smooth to remesh only). Default ON. Ignored when EnableBridgeCleanup is off.
   */
  vtkGetMacro(EnableBridgeRemesh, bool);
  vtkSetMacro(EnableBridgeRemesh, bool);
  vtkBooleanMacro(EnableBridgeRemesh, bool);
  //@}

  //@{
  /**
   * Constrained smooth_shape (MCF) or fair on the cleanup patch (see BridgeSmoothMethod).
   * Independent of EnableBridgeRemesh. Default ON. Ignored when EnableBridgeCleanup is off.
   */
  vtkGetMacro(EnableBridgeSmooth, bool);
  vtkSetMacro(EnableBridgeSmooth, bool);
  vtkBooleanMacro(EnableBridgeSmooth, bool);
  //@}

  //@{
  /**
   * Face-ring dilation of the cleanup seed. Default 2.
   * Seed is either all AW faces (BridgeDilateFromSeam off) or only the AW/original seam band
   * (BridgeDilateFromSeam on).
   */
  vtkGetMacro(BridgeDilateLayers, int);
  vtkSetClampMacro(BridgeDilateLayers, int, 0, 64);
  //@}

  //@{
  /**
   * When true, start cleanup from faces on the AW/original boolean seam (edge-adjacent to the
   * opposite origin), then dilate BridgeDilateLayers. When false (default), start from all faces
   * imported from the Alpha-Wrapped operand, then dilate.
   */
  vtkGetMacro(BridgeDilateFromSeam, bool);
  vtkSetMacro(BridgeDilateFromSeam, bool);
  vtkBooleanMacro(BridgeDilateFromSeam, bool);
  //@}

  //@{
  /**
   * Target edge length for the local isotropic remesh. &lt;= 0 means auto: mean edge length of the
   * marked patch. Default -1.
   */
  vtkGetMacro(BridgeTargetEdgeLength, double);
  vtkSetMacro(BridgeTargetEdgeLength, double);
  //@}

  //@{
  /** CGAL isotropic_remeshing iterations on the dilated patch. Default 3. */
  vtkGetMacro(BridgeRemeshIterations, int);
  vtkSetClampMacro(BridgeRemeshIterations, int, 1, 50);
  //@}

  //@{
  /**
   * CGAL isotropic_remeshing number_of_relaxation_steps (vertex relocation during remesh).
   * Default 3.
   */
  vtkGetMacro(BridgeRemeshRelaxationSteps, int);
  vtkSetClampMacro(BridgeRemeshRelaxationSteps, int, 0, 50);
  //@}

  //@{
  /**
   * Smoothing algorithm when EnableBridgeSmooth is on (strict interior free; outside + boundary
   * fixed):
   *  - 0: None — skip this pass even if EnableBridgeSmooth is on
   *  - 1: CGAL smooth_shape (mean curvature flow) — C0 at the seam
   *  - 2: CGAL fair — C0/C1/C2 at the seam via BridgeFairContinuity
   * Default 2 (fair).
   */
  vtkGetMacro(BridgeSmoothMethod, int);
  vtkSetClampMacro(BridgeSmoothMethod, int, 0, 2);
  //@}

  //@{
  /**
   * CGAL smooth_shape iterations when BridgeSmoothMethod is Shape MCF. 0 skips the MCF pass
   * (no vertex motion). Default 8.
   */
  vtkGetMacro(BridgeSmoothIterations, int);
  vtkSetClampMacro(BridgeSmoothIterations, int, 0, 50);
  //@}

  //@{
  /**
   * Time step for smooth_shape. Larger = stronger motion per iteration (and more shrinkage).
   * Default 0.0025.
   */
  vtkGetMacro(BridgeSmoothTimeStep, double);
  vtkSetMacro(BridgeSmoothTimeStep, double);
  //@}

  //@{
  /**
   * CGAL fairing_continuity when BridgeSmoothMethod is Fair: 0 = C0, 1 = C1, 2 = C2.
   * Higher continuity needs a wider fixed collar; the keep-fixed mask (outside + patch boundary)
   * is enough for C1. Default 1.
   */
  vtkGetMacro(BridgeFairContinuity, int);
  vtkSetClampMacro(BridgeFairContinuity, int, 0, 2);
  //@}

protected:
  vtkSHYXSelectionFillAlphaReunionFilter();
  ~vtkSHYXSelectionFillAlphaReunionFilter() override;

  int RequestData(vtkInformation*, vtkInformationVector**, vtkInformationVector*) override;
  int FillInputPortInformation(int port, vtkInformation* info) override;

  int FairingContinuity = 1;
  double Alpha = 0.0;
  double Offset = 0.0;
  bool SkipAlphaWrapping = false;
  bool ThrowOnSelfIntersection = false;
  bool OrientToBoundVolumeWhenNeeded = true;
  char* SelectionCellArrayName = nullptr;

  bool EnableBridgeCleanup = true;
  bool EnableBridgeRemesh = true;
  bool EnableBridgeSmooth = true;
  int BridgeDilateLayers = 2;
  bool BridgeDilateFromSeam = false;
  double BridgeTargetEdgeLength = -1.0;
  int BridgeRemeshIterations = 3;
  int BridgeRemeshRelaxationSteps = 3;
  int BridgeSmoothMethod = 2; // 0 = none, 1 = MCF, 2 = fair
  int BridgeSmoothIterations = 8;
  double BridgeSmoothTimeStep = 0.0025;
  int BridgeFairContinuity = 1;

private:
  vtkSHYXSelectionFillAlphaReunionFilter(const vtkSHYXSelectionFillAlphaReunionFilter&) = delete;
  void operator=(const vtkSHYXSelectionFillAlphaReunionFilter&) = delete;
};

#endif
