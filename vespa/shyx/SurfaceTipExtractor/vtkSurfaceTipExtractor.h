/**
 * @class   vtkSurfaceTipExtractor
 * @brief   Compute a sharpness score for each surface vertex
 *
 * vtkSurfaceTipExtractor identifies tip / sharp points on a polygonal
 * surface by computing, for every vertex, the distance between the vertex
 * and the centroid of candidates inside a Euclidean search sphere that are
 * reachable from the vertex through shared cells within that candidate set.
 * SearchRadius is not a geodesic path-length limit.
 *
 * A large centroid-offset indicates an asymmetric neighborhood. It can highlight
 * tips, but also concavities, boundaries, or uneven sampling; it has no convexity sign.
 *
 * The output is a copy of the input polydata with an additional point data
 * array "TipScore" containing the computed sharpness values.
 */

#ifndef vtkSurfaceTipExtractor_h
#define vtkSurfaceTipExtractor_h

#include "vtkPolyDataAlgorithm.h"
#include "vtkSurfaceTipExtractorModule.h" // for export macro

VTK_ABI_NAMESPACE_BEGIN

class VTKSURFACETIPEXTRACTOR_EXPORT vtkSurfaceTipExtractor : public vtkPolyDataAlgorithm
{
public:
    static vtkSurfaceTipExtractor* New();
    vtkTypeMacro(vtkSurfaceTipExtractor, vtkPolyDataAlgorithm);
    void PrintSelf(ostream& os, vtkIndent indent) override;

    ///@{
    /**
     * Set/Get the search radius used to define each vertex's local
     * neighbourhood. Default is 5.0.
     */
    vtkSetMacro(SearchRadius, double);
    vtkGetMacro(SearchRadius, double);
    ///@}

protected:
    vtkSurfaceTipExtractor();
    ~vtkSurfaceTipExtractor() override;

    int RequestData(vtkInformation*, vtkInformationVector**, vtkInformationVector*) override;

    double SearchRadius;

private:
    vtkSurfaceTipExtractor(const vtkSurfaceTipExtractor&) = delete;
    void operator=(const vtkSurfaceTipExtractor&) = delete;
};

VTK_ABI_NAMESPACE_END
#endif
