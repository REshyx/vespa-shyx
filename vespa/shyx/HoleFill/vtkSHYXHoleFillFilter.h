/**
 * @class   vtkSHYXHoleFillFilter
 * @brief   Fill boundary holes on a triangle surface using CGAL PMP (SHYX menu proxy).
 *
 * Accepts any vtkDataSet on port 0; non-PolyData inputs are converted to a surface mesh with
 * vtkGeometryFilter before filling. Optional vtkSelection removes a patch first when UseSelection is enabled.
 *
 * By default (RepairPolygonSoup), the filter matches SHYX Mesh Checker: orient_polygon_soup +
 * repair_polygon_soup + polygon_soup_to_polygon_mesh, then
 * CGAL::Polygon_mesh_processing::triangulate_refine_and_fair_hole() on checked boundary cycles.
 * With both options off, all boundary openings are filled. With only UseSelection on, only that region is replaced.
 * With opening choices enabled and no checks, only detects openings. Both options default off.
 * Exactly duplicate vertices on the hole rim can otherwise make vtkCGALHelper::toCGAL
 * (Euler add_face) produce a mesh that extract_boundary_cycles cannot fill (silent no-op).
 * Soup repair does not provide tolerance-based welding of merely nearby vertices.
 * Turn RepairPolygonSoup off to skip soup cleanup and build the raw CGAL surface.
 *
 * @sa vtkCGALPatchFilling, vtkSHYXMeshChecker
 */

#ifndef vtkSHYXHoleFillFilter_h
#define vtkSHYXHoleFillFilter_h

#include "vtkCGALPolyDataAlgorithm.h"

#include "vtkSHYXHoleFillFilterModule.h"
#include <vtkSmartPointer.h>
#include <vtkDataArraySelection.h>
#include <string>
#include <memory>


class VTKSHYXHOLEFILLFILTER_EXPORT vtkSHYXHoleFillFilter : public vtkCGALPolyDataAlgorithm
{
public:
  static vtkSHYXHoleFillFilter* New();
  vtkTypeMacro(vtkSHYXHoleFillFilter, vtkCGALPolyDataAlgorithm);
  void PrintSelf(ostream& os, vtkIndent indent) override;

  void SetUpdateAttributes(bool update) override;
  vtkMTimeType GetMTime() override;

  /// Optional pre-removal and per-opening control; neither disables filling.
  vtkSetMacro(UseSelection, bool);
  vtkGetMacro(UseSelection, bool);
  vtkBooleanMacro(UseSelection, bool);
  vtkSetMacro(EnableOpeningSelection, bool);
  vtkGetMacro(EnableOpeningSelection, bool);
  vtkBooleanMacro(EnableOpeningSelection, bool);

  /// When enabled, checked boundary loops are filled; no checks means detection only.
  vtkDataArraySelection* GetOpeningSelection();
  const char* GetOpeningMetadata() { return this->OpeningMetadata.c_str(); }
  vtkGetMacro(OpeningListRevision, int);
  /// Internal metadata-only execution used by the property panel probe.
  vtkSetMacro(DetectOpeningsOnly, bool);
  vtkGetMacro(DetectOpeningsOnly, bool);
  vtkSetMacro(OpeningDetectionRevision, int);
  vtkGetMacro(OpeningDetectionRuns, int);
  vtkGetMacro(LocalFillFaces, int);
  vtkGetMacro(FillPreparationRuns, int);
  const char* GetFillExecutionPath() { return this->FillExecutionPath.c_str(); }
  const char* GetOpeningDetectionPath() { return this->OpeningDetectionPath.c_str(); }

  /**
   * Optional selection input (port 1): triangles/points removed before hole filling, same as
   * vtkCGALPatchFilling. Applied before soup repair so original ids remain valid.
   */
  void SetSourceConnection(vtkAlgorithmOutput* algOutput);

  vtkGetMacro(FairingContinuity, int);
  vtkSetClampMacro(FairingContinuity, int, 0, 2);

  ///@{
  /**
   * If on (default), run CGAL orient_polygon_soup + repair_polygon_soup and build a Surface_mesh
   * the same way as vtkSHYXMeshChecker port 0, then fill holes on that mesh. Needed for soups
   * with duplicate vertices that look like a hole but are not a fillable boundary cycle.
   */
  vtkGetMacro(RepairPolygonSoup, bool);
  vtkSetMacro(RepairPolygonSoup, bool);
  vtkBooleanMacro(RepairPolygonSoup, bool);
  ///@}

protected:
  vtkSHYXHoleFillFilter();
  ~vtkSHYXHoleFillFilter() override;

  int RequestData(vtkInformation*, vtkInformationVector**, vtkInformationVector*) override;
  int FillInputPortInformation(int port, vtkInformation* info) override;

  int FairingContinuity = 1;
  bool RepairPolygonSoup = true;
  bool UseSelection = false;
  bool EnableOpeningSelection = false;
  bool DetectOpeningsOnly = false;
  int OpeningDetectionRevision = 0;
  int OpeningDetectionRuns = 0;
  std::string OpeningDetectionPath;
  vtkSmartPointer<vtkDataArraySelection> OpeningSelection;
  std::string OpeningMetadata;
  int OpeningListRevision = 0;
  int LocalFillFaces = 0;
  int FillPreparationRuns = 0;
  std::string FillExecutionPath;
  struct Internals;
  std::unique_ptr<Internals> Internal;

private:
  vtkSHYXHoleFillFilter(const vtkSHYXHoleFillFilter&) = delete;
  void operator=(const vtkSHYXHoleFillFilter&) = delete;
};

#endif
