/**
 * @class   vtkSIDyeCacheTimelineProperty
 * @brief   Publish the dye frame cache timeline to the client.
 *
 * vtkSIProperty has no generic way to read arbitrary data from the algorithm: only
 * si_class subclasses do. This one copies the cached frame times that
 * vtkSHYXDyeTransport stores under the DyeCachedTimes output information key into
 * an information-only double vector property, so a property widget can draw them.
 *
 * @sa vtkSITimeStepsProperty
 */

#ifndef vtkSIDyeCacheTimelineProperty_h
#define vtkSIDyeCacheTimelineProperty_h

#include "vtkSIDyeCacheTimelineModule.h"
#include "vtkSIProperty.h"

VTK_ABI_NAMESPACE_BEGIN

class VTKSIDYECACHETIMELINE_EXPORT vtkSIDyeCacheTimelineProperty : public vtkSIProperty
{
public:
  static vtkSIDyeCacheTimelineProperty* New();
  vtkTypeMacro(vtkSIDyeCacheTimelineProperty, vtkSIProperty);
  void PrintSelf(ostream& os, vtkIndent indent) override;

protected:
  vtkSIDyeCacheTimelineProperty();
  ~vtkSIDyeCacheTimelineProperty() override;

  bool Pull(vtkSMMessage* message) override;

private:
  vtkSIDyeCacheTimelineProperty(const vtkSIDyeCacheTimelineProperty&) = delete;
  void operator=(const vtkSIDyeCacheTimelineProperty&) = delete;
};

VTK_ABI_NAMESPACE_END
#endif
