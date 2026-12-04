#include "vtkSMDyeSubstepDomain.h"

#include "vtkObjectFactory.h"
#include "vtkSMDoubleVectorProperty.h"
#include "vtkSMProperty.h"
#include "vtkSMPropertyHelper.h"
#include "vtkSMProxy.h"

#include <vector>

vtkStandardNewMacro(vtkSMDyeSubstepDomain);

//------------------------------------------------------------------------------
vtkSMDyeSubstepDomain::vtkSMDyeSubstepDomain() = default;

//------------------------------------------------------------------------------
vtkSMDyeSubstepDomain::~vtkSMDyeSubstepDomain() = default;

//------------------------------------------------------------------------------
void vtkSMDyeSubstepDomain::PrintSelf(ostream& os, vtkIndent indent)
{
  this->Superclass::PrintSelf(os, indent);
  os << indent << "CflLimit: " << this->CflLimit << "\n";
}

//------------------------------------------------------------------------------
void vtkSMDyeSubstepDomain::Refresh()
{
  vtkSMProperty* property = this->GetProperty();
  vtkSMProxy*    proxy    = property ? property->GetParent() : nullptr;
  if (!proxy)
  {
    return;
  }

  // The exact whole-mesh minimum, published by vtkSIDyeCflStepProperty. 0 means no
  // flux has been built yet, and the range is left alone in that case.
  auto* info = vtkSMDoubleVectorProperty::SafeDownCast(proxy->GetProperty("CflLimitStep"));
  if (!info || info->GetNumberOfElements() < 1)
  {
    return;
  }
  const double cfl = info->GetElement(0);
  if (!(cfl > 0.0) || cfl == this->CflLimit)
  {
    return;
  }
  this->CflLimit = cfl;

  // 0 is meaningful: it asks for the CFL choice. The domain's job here is the default
  // (SetDefaultValues below), which is the stable step; there is no upper bound because
  // a faster step is a legitimate trade the filter warns about.
  std::vector<vtkEntry> entries;
  entries.emplace_back(0.0, true, 0.0, false);
  this->SetEntries(entries);
}

//------------------------------------------------------------------------------
void vtkSMDyeSubstepDomain::Update(vtkSMProperty*)
{
  this->Refresh();
}

//------------------------------------------------------------------------------
double vtkSMDyeSubstepDomain::GetMinimum(unsigned int idx)
{
  this->Refresh();
  return this->Superclass::GetMinimum(idx);
}

//------------------------------------------------------------------------------
double vtkSMDyeSubstepDomain::GetMaximum(unsigned int idx)
{
  this->Refresh();
  return this->Superclass::GetMaximum(idx);
}

//------------------------------------------------------------------------------
double vtkSMDyeSubstepDomain::GetMinimum(unsigned int idx, int& exists)
{
  this->Refresh();
  return this->Superclass::GetMinimum(idx, exists);
}

//------------------------------------------------------------------------------
double vtkSMDyeSubstepDomain::GetMaximum(unsigned int idx, int& exists)
{
  this->Refresh();
  return this->Superclass::GetMaximum(idx, exists);
}

//------------------------------------------------------------------------------
int vtkSMDyeSubstepDomain::SetDefaultValues(vtkSMProperty* property, bool use_unchecked_values)
{
  this->Refresh();
  if (!property || !(this->CflLimit > 0.0))
  {
    // No flux yet: let the XML default stand.
    return 0;
  }

  vtkSMPropertyHelper helper(property);
  helper.SetUseUnchecked(use_unchecked_values);
  helper.Set(0, this->CflLimit);
  return 1;
}
