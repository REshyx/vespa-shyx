#include "vtkSIDyeCacheTimelineProperty.h"

#include "vtkAlgorithm.h"
#include "vtkInformation.h"
#include "vtkObjectFactory.h"
#include "vtkSHYXDyeTransport.h"
#include "vtkSMMessage.h"

#include <algorithm>
#include <vector>

vtkStandardNewMacro(vtkSIDyeCacheTimelineProperty);

//------------------------------------------------------------------------------
vtkSIDyeCacheTimelineProperty::vtkSIDyeCacheTimelineProperty() = default;

//------------------------------------------------------------------------------
vtkSIDyeCacheTimelineProperty::~vtkSIDyeCacheTimelineProperty() = default;

//------------------------------------------------------------------------------
void vtkSIDyeCacheTimelineProperty::PrintSelf(ostream& os, vtkIndent indent)
{
  this->Superclass::PrintSelf(os, indent);
}

//------------------------------------------------------------------------------
bool vtkSIDyeCacheTimelineProperty::Pull(vtkSMMessage* message)
{
  if (!this->InformationOnly || !message)
  {
    return false;
  }

  // Ask the filter itself rather than reading a vtkInformation key: a key only
  // works when the writer and the reader hold the *same* key object (vtkInformation
  // hashes its entries by key pointer), and the filter and this helper live in two
  // separately compiled modules, each with its own MakeKey() instance. Going
  // through the filter also means the timeline is what the cache holds right now,
  // not what happened to be published on the last execute.
  auto* dye = vtkSHYXDyeTransport::SafeDownCast(vtkAlgorithm::SafeDownCast(this->GetVTKObject()));
  if (!dye)
  {
    return false;
  }

  std::vector<double> times;
  dye->GetCachedFrameTimes(times);

  ProxyState_Property* property = message->AddExtension(ProxyState::property);
  property->set_name(this->GetXMLName());
  Variant* value = property->mutable_value();
  value->set_type(Variant::FLOAT64);
  for (const double time : times)
  {
    value->add_float64(time);
  }

  // An empty cache is not an error: the timeline simply has nothing green yet.
  return true;
}
