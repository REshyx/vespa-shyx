#ifndef vtkSMDyeSubstepDomain_h
#define vtkSMDyeSubstepDomain_h

#include "vtkSMBoundsDomain.h"
#include "vtkSMDyeSubstepDomainModule.h"

/**
 * Range for the dye transport's Substep. Its default (what the property's reset button
 * applies) follows the exact CFL step the filter published on its last flux build: the
 * whole-mesh minimum of volume / outflow flux, not a sample.
 *
 * It derives from vtkSMBoundsDomain on purpose: that is the domain class for which
 * ParaView's standard double property widget adds the reset and scale-by buttons, so the
 * panel gets the usual reset icon without a custom widget.
 *
 * XML tag: DyeSubstepDomain. Required properties: CflLimitStep.
 */
class VTKSMDYESUBSTEPDOMAIN_EXPORT vtkSMDyeSubstepDomain : public vtkSMBoundsDomain
{
public:
  static vtkSMDyeSubstepDomain* New();
  vtkTypeMacro(vtkSMDyeSubstepDomain, vtkSMBoundsDomain);
  void PrintSelf(ostream& os, vtkIndent indent) override;

  void Update(vtkSMProperty* requestingProperty) override;

  double GetMinimum(unsigned int idx) override;
  double GetMaximum(unsigned int idx) override;
  double GetMinimum(unsigned int idx, int& exists) override;
  double GetMaximum(unsigned int idx, int& exists) override;

protected:
  vtkSMDyeSubstepDomain();
  ~vtkSMDyeSubstepDomain() override;

  int SetDefaultValues(vtkSMProperty* property, bool use_unchecked_values) override;

private:
  vtkSMDyeSubstepDomain(const vtkSMDyeSubstepDomain&) = delete;
  void operator=(const vtkSMDyeSubstepDomain&) = delete;

  /// Re-read CflLimitStep and refresh the default the reset button applies.
  void Refresh();

  double CflLimit = 0.0;
};

#endif
