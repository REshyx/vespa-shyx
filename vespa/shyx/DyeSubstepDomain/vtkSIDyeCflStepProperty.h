/**
 * @class   vtkSIDyeCflStepProperty
 * @brief   Publish the dye transport's exact CFL step to the client.
 *
 * vtkSIProperty has no generic way to read a value from the algorithm: only si_class
 * subclasses do. This one copies vtkSHYXDyeTransport::GetCflLimitStep -- the smallest
 * cell step (volume / outflow flux) of the last flux build, over the whole mesh -- into
 * an information-only double property, so vtkSMDyeSubstepDomain can offer it as the
 * reference for the Substep property.
 *
 * @sa vtkSMDyeSubstepDomain
 */

#ifndef vtkSIDyeCflStepProperty_h
#define vtkSIDyeCflStepProperty_h

#include "vtkSMDyeSubstepDomainModule.h"
#include "vtkSIProperty.h"

VTK_ABI_NAMESPACE_BEGIN

class VTKSMDYESUBSTEPDOMAIN_EXPORT vtkSIDyeCflStepProperty : public vtkSIProperty
{
public:
  static vtkSIDyeCflStepProperty* New();
  vtkTypeMacro(vtkSIDyeCflStepProperty, vtkSIProperty);
  void PrintSelf(ostream& os, vtkIndent indent) override;

protected:
  vtkSIDyeCflStepProperty();
  ~vtkSIDyeCflStepProperty() override;

  bool Pull(vtkSMMessage* message) override;

private:
  vtkSIDyeCflStepProperty(const vtkSIDyeCflStepProperty&) = delete;
  void operator=(const vtkSIDyeCflStepProperty&) = delete;
};

VTK_ABI_NAMESPACE_END
#endif
