/**
 * @class   vtkCGALPCAEstimateNormals
 * @brief   Normal estimation from an unorganized point set.
 *
 * vtkCGALPCAEstimateNormals estimates point normals through PCA over NumberOfNeighbors
 * nearest neighbors. This wrapper exposes no fixed-radius neighborhood mode.
 * MST orientation runs when OrientNormals or DeleteUnoriented is enabled;
 * DeleteUnoriented also removes points whose normals could not be oriented.
 * Adapted from
 * https://doc.cgal.org/latest/Point_set_processing_3/index.html#Point_set_processing_3NormalEstimation
 */

#ifndef vtkCGALPCAEstimateNormals_h
#define vtkCGALPCAEstimateNormals_h

#include "vtkCGALPolyDataAlgorithm.h"

#include "vtkCGALPSPModule.h" // For export macro

class VTKCGALPSP_EXPORT vtkCGALPCAEstimateNormals : public vtkCGALPolyDataAlgorithm
{
public:
  static vtkCGALPCAEstimateNormals* New();
  vtkTypeMacro(vtkCGALPCAEstimateNormals, vtkCGALPolyDataAlgorithm);
  void PrintSelf(ostream& os, vtkIndent indent) override;

  /**
   * Get/set the number of neighbors for PCA normal estimation and MST orientation.
   * Default is 18.
   **/
  vtkGetMacro(NumberOfNeighbors, unsigned int);
  vtkSetMacro(NumberOfNeighbors, unsigned int);

  /**
   * Get/set if normals will be oriented.
   * Default is true.
   **/
  vtkGetMacro(OrientNormals, bool);
  vtkSetMacro(OrientNormals, bool);

  /**
   * Get/set if unoriented normals wll be deleted.
   * Default is true.
   **/
  vtkGetMacro(DeleteUnoriented, bool);
  vtkSetMacro(DeleteUnoriented, bool);

protected:
  vtkCGALPCAEstimateNormals();
  ~vtkCGALPCAEstimateNormals() override = default;

  int RequestData(vtkInformation*, vtkInformationVector**, vtkInformationVector*) override;

private:
  vtkCGALPCAEstimateNormals(const vtkCGALPCAEstimateNormals&) = delete;
  void operator=(const vtkCGALPCAEstimateNormals&)            = delete;

  unsigned int NumberOfNeighbors;
  bool         OrientNormals;
  bool         DeleteUnoriented;
};

#endif
