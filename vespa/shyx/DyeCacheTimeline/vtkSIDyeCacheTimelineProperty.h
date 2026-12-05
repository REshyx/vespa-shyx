/**
 * @class   vtkSIDyeCacheTimelineProperty
 * @brief   Publish the dye frame cache timeline to the client.
 *
 * vtkSIProperty has no generic way to read arbitrary data from the algorithm: only
 * si_class subclasses do. This one asks vtkSHYXDyeTransport for the cached frame
 * times through GetCachedFrameTimes() and copies them into an information-only
 * double vector property, so a property widget can draw them. It goes through the
 * accessor rather than a vtkInformation key because a key has to be the *same
 * instance* on both sides (vtkInformation hashes entries by key pointer), which two
 * separately compiled modules cannot guarantee.
 *
 * vtkSIDyeCacheUsageProperty is the companion that publishes the memory those frames
 * hold, pulled in the same round trip.
 *
 * @sa vtkSIDyeCacheUsageProperty vtkSITimeStepsProperty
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
