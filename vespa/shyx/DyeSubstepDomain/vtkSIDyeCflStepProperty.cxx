#include "vtkSIDyeCflStepProperty.h"

#include "vtkAlgorithm.h"
#include "vtkObjectFactory.h"
#include "vtkSHYXDyeTransport.h"
#include "vtkSMMessage.h"

vtkStandardNewMacro(vtkSIDyeCflStepProperty);

//------------------------------------------------------------------------------
vtkSIDyeCflStepProperty::vtkSIDyeCflStepProperty() = default;

//------------------------------------------------------------------------------
vtkSIDyeCflStepProperty::~vtkSIDyeCflStepProperty() = default;

//------------------------------------------------------------------------------
void vtkSIDyeCflStepProperty::PrintSelf(ostream& os, vtkIndent indent)
{
  this->Superclass::PrintSelf(os, indent);
}

//------------------------------------------------------------------------------
bool vtkSIDyeCflStepProperty::Pull(vtkSMMessage* message)
{
  if (!this->InformationOnly || !message)
  {
    return false;
  }

  // Ask the filter rather than reading a vtkInformation key: entries are hashed by key
  // pointer, and the filter and this helper live in separately compiled modules.
  auto* dye = vtkSHYXDyeTransport::SafeDownCast(vtkAlgorithm::SafeDownCast(this->GetVTKObject()));
  if (!dye)
  {
    return false;
  }

  ProxyState_Property* property = message->AddExtension(ProxyState::property);
  property->set_name(this->GetXMLName());
  Variant* value = property->mutable_value();
  value->set_type(Variant::FLOAT64);
  value->add_float64(dye->GetCflLimitStep());

  // 0 means no flux has been built yet; the domain treats that as "no reference".
  return true;
}
