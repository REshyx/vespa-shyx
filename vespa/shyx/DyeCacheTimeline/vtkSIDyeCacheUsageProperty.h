/**
 * @class   vtkSIDyeCacheUsageProperty
 * @brief   Publish the memory the dye frame cache holds, in MB.
 *
 * The frame cache is not an output array: its footprint lives only inside
 * vtkSHYXDyeTransport. CacheBudgetMB says how much the cache *may* use, and the
 * timeline says which frames are resident, but neither says what those frames cost --
 * so the panel had no way to answer "how much of my 4 GB is actually used?".
 *
 * This SI property asks the filter through GetCachedFrameBytes() and publishes the
 * total in the same MB unit as the budget, which is what lets the timeline widget
 * draw "used / budget" beside the frame count.
 *
 * Like vtkSIDyeCacheTimelineProperty it reads the filter instead of a vtkInformation
 * key: a key has to be the *same instance* on the writing and the reading side
 * (vtkInformation hashes entries by key pointer), which two separately compiled
 * modules cannot guarantee.
 *
 * @sa vtkSIDyeCacheTimelineProperty vtkSHYXDyeTransport::GetCachedFrameBytes
 */

#ifndef vtkSIDyeCacheUsageProperty_h
#define vtkSIDyeCacheUsageProperty_h

#include "vtkSIDyeCacheTimelineModule.h"
#include "vtkSIProperty.h"

VTK_ABI_NAMESPACE_BEGIN

class VTKSIDYECACHETIMELINE_EXPORT vtkSIDyeCacheUsageProperty : public vtkSIProperty
{
public:
  static vtkSIDyeCacheUsageProperty* New();
  vtkTypeMacro(vtkSIDyeCacheUsageProperty, vtkSIProperty);
  void PrintSelf(ostream& os, vtkIndent indent) override;

protected:
  vtkSIDyeCacheUsageProperty();
  ~vtkSIDyeCacheUsageProperty() override;

  bool Pull(vtkSMMessage* message) override;

private:
  vtkSIDyeCacheUsageProperty(const vtkSIDyeCacheUsageProperty&) = delete;
  void operator=(const vtkSIDyeCacheUsageProperty&) = delete;
};

VTK_ABI_NAMESPACE_END
#endif
