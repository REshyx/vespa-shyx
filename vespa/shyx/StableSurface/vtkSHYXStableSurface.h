/**
 * @class   vtkSHYXStableSurface
 * @brief   Extract a boundary surface whose cell order is stable across re-execution.
 *
 * vtkGeometryFilter (ParaView Extract Surface) extracts the same boundary faces on each run,
 * but concatenates per-thread results in vtkSMPThreadLocal iteration order, which VTK does
 * not guarantee. Cell indices therefore change between runs, and any later filter that stores
 * those indices (for example SHYX Delete Selected Cells in a state file) hits different faces.
 *
 * This filter runs that extraction in parallel, then orders cells inside each primitive group
 * (verts, lines, polys, strips) by a key that does not depend on thread order:
 * number of points, the point-id sequence as stored, then vtkOriginalCellIds.
 * Point numbering is vtkGeometryFilter's: with merging on, used points are numbered by
 * increasing input point id. vtkOriginalCellIds is always written and is the tie-break,
 * not a unique face id (one volume cell can contribute several boundary faces).
 *
 * @sa vtkGeometryFilter vtkSHYXDeleteSelectedCellsFilter
 */

#ifndef vtkSHYXStableSurface_h
#define vtkSHYXStableSurface_h

#include "vtkPolyDataAlgorithm.h"
#include "vtkSHYXStableSurfaceModule.h"

VTK_ABI_NAMESPACE_BEGIN

class VTKSHYXSTABLESURFACE_EXPORT vtkSHYXStableSurface : public vtkPolyDataAlgorithm
{
public:
  static vtkSHYXStableSurface* New();
  vtkTypeMacro(vtkSHYXStableSurface, vtkPolyDataAlgorithm);
  void PrintSelf(ostream& os, vtkIndent indent) override;

  /** Match ParaView Extract Surface: request one ghost level when numPieces > 1. Default on. */
  vtkSetMacro(PieceInvariant, int);
  vtkGetMacro(PieceInvariant, int);
  vtkBooleanMacro(PieceInvariant, int);

  /** Forwarded to vtkGeometryFilter. 0 discards higher-order midpoints. Default 1. */
  vtkSetClampMacro(NonlinearSubdivisionLevel, int, 0, 4);
  vtkGetMacro(NonlinearSubdivisionLevel, int);

  /** Forwarded to vtkGeometryFilter. Approximate structured extraction. Default off. */
  vtkSetMacro(FastMode, int);
  vtkGetMacro(FastMode, int);
  vtkBooleanMacro(FastMode, int);

  /** Forwarded to vtkGeometryFilter. Drop faces that exist only on ghost interfaces. Default on. */
  vtkSetMacro(RemoveGhostInterfaces, int);
  vtkGetMacro(RemoveGhostInterfaces, int);
  vtkBooleanMacro(RemoveGhostInterfaces, int);

  /**
   * Forwarded to vtkGeometryFilter. Drop internal faces between volume cells of different order
   * that only share corners. Default off.
   */
  vtkSetMacro(MatchBoundariesIgnoringCellOrder, int);
  vtkGetMacro(MatchBoundariesIgnoringCellOrder, int);
  vtkBooleanMacro(MatchBoundariesIgnoringCellOrder, int);

protected:
  vtkSHYXStableSurface();
  ~vtkSHYXStableSurface() override = default;

  int RequestUpdateExtent(vtkInformation*, vtkInformationVector**, vtkInformationVector*) override;
  int RequestData(vtkInformation*, vtkInformationVector**, vtkInformationVector*) override;
  int FillInputPortInformation(int port, vtkInformation* info) override;

  int PieceInvariant = 1;
  int NonlinearSubdivisionLevel = 1;
  int FastMode = 0;
  int RemoveGhostInterfaces = 1;
  int MatchBoundariesIgnoringCellOrder = 0;

private:
  vtkSHYXStableSurface(const vtkSHYXStableSurface&) = delete;
  void operator=(const vtkSHYXStableSurface&) = delete;
};

VTK_ABI_NAMESPACE_END
#endif
