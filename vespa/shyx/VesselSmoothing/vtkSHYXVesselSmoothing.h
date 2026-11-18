/**
 * @class vtkSHYXVesselSmoothing
 * @brief Centerline-guided Gaussian convolution of squared vessel radii.
 *
 * Port 0 takes a vessel surface. Port 1 takes existing centerline polylines.
 * Coincident centerline points and duplicate edges are consolidated into a graph.
 * Each branch is sampled in parallel-transport cross-sectional coordinates.
 * Gaussian widths are measured along the centerline and around each section,
 * and default to multiples of the section's equivalent radius.
 *
 * Only radial displacements are applied to the original surface vertices.
 * Open boundary vertices are fixed. Junctions, blanked centerline tracts and
 * invalid/non-star-shaped sections are protected with a smooth transition.
 * Area and centroid constraints are projected onto the actual output mesh.
 * Port 1 outputs section measurements, including residual constraint errors.
 */
#ifndef vtkSHYXVesselSmoothing_h
#define vtkSHYXVesselSmoothing_h

#include "vtkPolyDataAlgorithm.h"
#include "vtkSHYXVesselSmoothingModule.h"

VTK_ABI_NAMESPACE_BEGIN
class vtkAlgorithmOutput;

class VTKSHYXVESSELSMOOTHING_EXPORT vtkSHYXVesselSmoothing : public vtkPolyDataAlgorithm
{
public:
  static vtkSHYXVesselSmoothing* New();
  vtkTypeMacro(vtkSHYXVesselSmoothing, vtkPolyDataAlgorithm);
  void PrintSelf(ostream& os, vtkIndent indent) override;

  void SetCenterlineConnection(vtkAlgorithmOutput* input);

  /// Gaussian standard deviations. Zero disables the corresponding convolution.
  vtkSetClampMacro(AxialSigma, double, 0.0, VTK_DOUBLE_MAX);
  vtkGetMacro(AxialSigma, double);
  vtkSetClampMacro(CircumferentialSigma, double, 0.0, VTK_DOUBLE_MAX);
  vtkGetMacro(CircumferentialSigma, double);

  /// When on, sigmas are multiples of each section's equivalent radius.
  vtkSetMacro(ScaleByLocalRadius, bool);
  vtkGetMacro(ScaleByLocalRadius, bool);
  vtkBooleanMacro(ScaleByLocalRadius, bool);

  /// Minimum station spacing in branch radii, adapted to axial mesh resolution.
  vtkSetClampMacro(SectionSpacing, double, 0.05, 2.0);
  vtkGetMacro(SectionSpacing, double);
  vtkSetClampMacro(AngularSamples, int, 16, 512);
  vtkGetMacro(AngularSamples, int);

  /// Frozen distance from a junction, in local equivalent radii.
  vtkSetClampMacro(JunctionProtectionRadius, double, 0.0, VTK_DOUBLE_MAX);
  vtkGetMacro(JunctionProtectionRadius, double);
  /// Transition length at openings, junctions and invalid sections, in radii.
  vtkSetClampMacro(TransitionRadius, double, 0.05, VTK_DOUBLE_MAX);
  vtkGetMacro(TransitionRadius, double);

  /// Maximum relative area error and centroid shift / equivalent radius.
  vtkSetClampMacro(ConstraintTolerance, double, 1e-8, 0.01);
  vtkGetMacro(ConstraintTolerance, double);

protected:
  vtkSHYXVesselSmoothing();
  ~vtkSHYXVesselSmoothing() override = default;
  int FillInputPortInformation(int port, vtkInformation* info) override;
  int RequestData(vtkInformation*, vtkInformationVector**, vtkInformationVector*) override;

  double AxialSigma               = 0.5;
  double CircumferentialSigma     = 0.3;
  bool   ScaleByLocalRadius       = true;
  double SectionSpacing           = 0.25;
  int    AngularSamples           = 96;
  double JunctionProtectionRadius = 1.5;
  double TransitionRadius         = 1.0;
  double ConstraintTolerance      = 1e-4;

private:
  vtkSHYXVesselSmoothing(const vtkSHYXVesselSmoothing&) = delete;
  void operator=(const vtkSHYXVesselSmoothing&)         = delete;
};
VTK_ABI_NAMESPACE_END
#endif
