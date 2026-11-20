#ifndef vtkSHYXCameraLandmarks_h
#define vtkSHYXCameraLandmarks_h

#include "vtkSHYXCameraAdjust.h"

VTK_ABI_NAMESPACE_BEGIN

/** Named camera presets with independently visible spheres at their focal points. */
class VTKSHYXCAMERAADJUST_EXPORT vtkSHYXCameraLandmarks : public vtkSHYXCameraAdjust
{
public:
  static vtkSHYXCameraLandmarks* New();
  vtkTypeMacro(vtkSHYXCameraLandmarks, vtkSHYXCameraAdjust);
  void PrintSelf(ostream& os, vtkIndent indent) override;

  /** One 0/1 per preset, separated by newlines. Missing entries are visible. */
  vtkSetStringMacro(CameraVisibilities);
  vtkGetStringMacro(CameraVisibilities);

  /** Sphere radius in world units. Zero uses 1% of each camera-to-focus distance. */
  vtkSetClampMacro(MarkerRadius, double, 0.0, VTK_DOUBLE_MAX);
  vtkGetMacro(MarkerRadius, double);

protected:
  vtkSHYXCameraLandmarks() = default;
  ~vtkSHYXCameraLandmarks() override;
  int RequestData(vtkInformation*, vtkInformationVector**, vtkInformationVector*) override;

  char* CameraVisibilities = nullptr;
  double MarkerRadius = 0.0;

private:
  vtkSHYXCameraLandmarks(const vtkSHYXCameraLandmarks&) = delete;
  void operator=(const vtkSHYXCameraLandmarks&) = delete;
};

VTK_ABI_NAMESPACE_END
#endif
