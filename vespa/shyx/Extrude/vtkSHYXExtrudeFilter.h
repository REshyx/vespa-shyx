/**
 * @class   vtkSHYXExtrudeFilter
 * @brief   Point vs Poly extrusion with Threshold mask, vtkSelection, and Front/Side/Back output.
 *
 * Type Point moves shared vertices along point normals (or a point vector array). With only
 * Output Front, coordinates change in place (neighbors stretch on a subset). Turning on Side
 * or Back switches to a connected-patch extrusion: one offset copy per region vertex, optional
 * original faces (Back; reversed if Front is also on), and a single ring of side quads on the
 * patch boundary (Side). Average Normals (off by default) uses one area-weighted average of
 * the selected face normals for every vertex and writes field data SHYX_Extrude_AvgNormal
 * (the unit average, before Flip Direction). Avoid Intersection (off by default) instead places
 * each vertex on the offset planes of its faces, then smooths and shortens vertices that would
 * invert, collapse, or hit a non-adjacent part of the input. Average Normals is ignored while
 * Avoid Intersection succeeds.
 *
 * Type Poly extrudes each selected polygon independently along its face normal (unique vertices
 * per face). Side walls attach to the original edge vertices; adjacent selected faces do not
 * share cap vertices.
 *
 * Region: Use Selection and Use Mask Array are independent and off by default. Off means that
 * input does not restrict the region (all selected / extrude everything from that input).
 * Either, both (intersection), or neither (whole mesh). Invert flips the combined set.
 */

#ifndef vtkSHYXExtrudeFilter_h
#define vtkSHYXExtrudeFilter_h

#include "vtkPolyDataAlgorithm.h"
#include "vtkSHYXExtrudeFilterModule.h"

VTK_ABI_NAMESPACE_BEGIN

class VTKSHYXEXTRUDEFILTER_EXPORT vtkSHYXExtrudeFilter : public vtkPolyDataAlgorithm
{
public:
  static vtkSHYXExtrudeFilter* New();
  vtkTypeMacro(vtkSHYXExtrudeFilter, vtkPolyDataAlgorithm);
  void PrintSelf(ostream& os, vtkIndent indent) override;

  enum ExtrudeTypeEnum
  {
    EXTRUDE_POINT = 0,
    EXTRUDE_POLY = 1
  };

  enum ThresholdMethodEnum
  {
    THRESHOLD_BETWEEN = 0,
    THRESHOLD_BELOW_LOWER = 1,
    THRESHOLD_ABOVE_UPPER = 2
  };

  /** Selection input (port 1): vtkSelection. Ignored unless UseSelection is on. */
  void SetSourceConnection(vtkAlgorithmOutput* algOutput);

  vtkSetMacro(UseSelection, int);
  vtkGetMacro(UseSelection, int);
  vtkBooleanMacro(UseSelection, int);

  vtkSetClampMacro(ExtrudeType, int, EXTRUDE_POINT, EXTRUDE_POLY);
  vtkGetMacro(ExtrudeType, int);

  vtkSetMacro(OutputFront, int);
  vtkGetMacro(OutputFront, int);
  vtkBooleanMacro(OutputFront, int);

  vtkSetMacro(OutputSide, int);
  vtkGetMacro(OutputSide, int);
  vtkBooleanMacro(OutputSide, int);

  vtkSetMacro(OutputBack, int);
  vtkGetMacro(OutputBack, int);
  vtkBooleanMacro(OutputBack, int);

  vtkSetMacro(ExtrusionDistance, double);
  vtkGetMacro(ExtrusionDistance, double);

  vtkSetMacro(FlipDirection, int);
  vtkGetMacro(FlipDirection, int);
  vtkBooleanMacro(FlipDirection, int);

  vtkSetMacro(UseNormalsForDirection, int);
  vtkGetMacro(UseNormalsForDirection, int);
  vtkBooleanMacro(UseNormalsForDirection, int);

  /**
   * Point type only. One area-weighted average face normal for every selected vertex.
   * Ignored when Avoid Intersection succeeds. Field data SHYX_Extrude_AvgNormal stores the
   * unit average before Flip Direction.
   */
  vtkSetMacro(AverageNormals, int);
  vtkGetMacro(AverageNormals, int);
  vtkBooleanMacro(AverageNormals, int);

  /** Point type only. Face-plane offset with shortening instead of vertex-normal displacement. */
  vtkSetMacro(AvoidIntersection, int);
  vtkGetMacro(AvoidIntersection, int);
  vtkBooleanMacro(AvoidIntersection, int);

  vtkSetStringMacro(DirectionArrayName);
  vtkGetStringMacro(DirectionArrayName);

  vtkSetMacro(UseDistanceMultiplierArray, int);
  vtkGetMacro(UseDistanceMultiplierArray, int);
  vtkBooleanMacro(UseDistanceMultiplierArray, int);

  vtkSetStringMacro(DistanceMultiplierArrayName);
  vtkGetStringMacro(DistanceMultiplierArrayName);

  /** Threshold mask. Ignored unless UseMaskArray is on (off = extrude everything from the mask). */
  vtkSetMacro(UseMaskArray, int);
  vtkGetMacro(UseMaskArray, int);
  vtkBooleanMacro(UseMaskArray, int);

  vtkSetStringMacro(MaskArrayName);
  vtkGetStringMacro(MaskArrayName);

  vtkSetClampMacro(ThresholdMethod, int, THRESHOLD_BETWEEN, THRESHOLD_ABOVE_UPPER);
  vtkGetMacro(ThresholdMethod, int);

  vtkSetMacro(LowerThreshold, double);
  vtkGetMacro(LowerThreshold, double);

  vtkSetMacro(UpperThreshold, double);
  vtkGetMacro(UpperThreshold, double);

  vtkSetMacro(AllScalars, int);
  vtkGetMacro(AllScalars, int);
  vtkBooleanMacro(AllScalars, int);

  vtkSetMacro(Invert, int);
  vtkGetMacro(Invert, int);
  vtkBooleanMacro(Invert, int);

protected:
  vtkSHYXExtrudeFilter();
  ~vtkSHYXExtrudeFilter() override;

  int FillInputPortInformation(int port, vtkInformation* info) override;
  int FillOutputPortInformation(int port, vtkInformation* info) override;
  int RequestData(vtkInformation*, vtkInformationVector**, vtkInformationVector*) override;

  int ExtrudeType = EXTRUDE_POINT;
  int OutputFront = 1;
  int OutputSide = 0;
  int OutputBack = 0;
  double ExtrusionDistance = 1.0;
  int FlipDirection = 0;
  int UseNormalsForDirection = 1;
  int AverageNormals = 0;
  int AvoidIntersection = 0;
  int UseDistanceMultiplierArray = 0;
  char* DirectionArrayName = nullptr;
  char* DistanceMultiplierArrayName = nullptr;
  char* MaskArrayName = nullptr;
  int UseMaskArray = 0;
  int ThresholdMethod = THRESHOLD_BETWEEN;
  double LowerThreshold = 0.0;
  double UpperThreshold = 1.0;
  int AllScalars = 0;
  int UseSelection = 0;
  int Invert = 0;

private:
  vtkSHYXExtrudeFilter(const vtkSHYXExtrudeFilter&) = delete;
  void operator=(const vtkSHYXExtrudeFilter&) = delete;
};

VTK_ABI_NAMESPACE_END
#endif
