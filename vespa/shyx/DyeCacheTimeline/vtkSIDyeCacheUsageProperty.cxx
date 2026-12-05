#include "vtkSIDyeCacheUsageProperty.h"

#include "vtkAlgorithm.h"
#include "vtkObjectFactory.h"
#include "vtkSHYXDyeTransport.h"
#include "vtkSMMessage.h"

vtkStandardNewMacro(vtkSIDyeCacheUsageProperty);

//------------------------------------------------------------------------------
vtkSIDyeCacheUsageProperty::vtkSIDyeCacheUsageProperty() = default;

//------------------------------------------------------------------------------
vtkSIDyeCacheUsageProperty::~vtkSIDyeCacheUsageProperty() = default;

//------------------------------------------------------------------------------
void vtkSIDyeCacheUsageProperty::PrintSelf(ostream& os, vtkIndent indent)
{
  this->Superclass::PrintSelf(os, indent);
}

//------------------------------------------------------------------------------
bool vtkSIDyeCacheUsageProperty::Pull(vtkSMMessage* message)
{
  if (!this->InformationOnly || !message)
  {
    return false;
  }

  auto* dye = vtkSHYXDyeTransport::SafeDownCast(vtkAlgorithm::SafeDownCast(this->GetVTKObject()));
  if (!dye)
  {
    return false;
  }

  // MB, not bytes: CacheBudgetMB next to it is in MB, the widget compares the two
  // directly, and a raw byte count is unreadable at any mesh size worth caching.
  const double megabytes = static_cast<double>(dye->GetCachedFrameBytes()) / (1024.0 * 1024.0);

  ProxyState_Property* property = message->AddExtension(ProxyState::property);
  property->set_name(this->GetXMLName());
  Variant* value = property->mutable_value();
  value->set_type(Variant::FLOAT64);
  value->add_float64(megabytes);

  // An empty or disabled cache reports 0 rather than failing: that is a valid state
  // for the panel to draw, not an error.
  return true;
}
