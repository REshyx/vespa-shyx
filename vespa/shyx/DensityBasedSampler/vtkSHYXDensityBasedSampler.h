/**
 * @class   vtkSHYXDensityBasedSampler
 * @brief   Probabilistically retains interior Cartesian lattice points using a scalar density field.
 *
 * vtkSHYXDensityBasedSampler accepts either a volume mesh (vtkUnstructuredGrid,
 * e.g. .vtu) or a closed surface mesh (vtkPolyData) and generates Cartesian
 * lattice candidates within the enclosed volume. The retention probability of the
 * output point cloud is governed by a user-selected scalar array on the
 * input, linearly mapped from its value range to 0-100% (constant arrays use 50%).
 * Uniform mode retains every interior lattice point without randomizing its position.
 *
 * The output is a vtkPolyData containing only vertices (the sampled point cloud).
 */

#ifndef vtkSHYXDensityBasedSampler_h
#define vtkSHYXDensityBasedSampler_h

#include "vtkPolyDataAlgorithm.h"

#include "vtkSHYXDensityBasedSamplerModule.h" // For export macro
#include <string>

class VTKSHYXDENSITYBASEDSAMPLER_EXPORT vtkSHYXDensityBasedSampler : public vtkPolyDataAlgorithm
{
public:
    static vtkSHYXDensityBasedSampler* New();
    vtkTypeMacro(vtkSHYXDensityBasedSampler, vtkPolyDataAlgorithm);
    void PrintSelf(ostream& os, vtkIndent indent) override;

    ///@{
    /**
     * Target number of pre-sample grid points (Cartesian lattice).
     * Grid resolution is derived from bounding box aspect ratio and rounded per axis;
     * the actual candidate count is nx * ny * nz and may differ from this target.
     * Output count = interior points kept after density filtering.
     */
    vtkGetMacro(PreSampleCount, int);
    vtkSetClampMacro(PreSampleCount, int, 1, 100000000);
    ///@}

    ///@{
    /**
     * Name of the point-data scalar array used as the density weight.
     * Leave empty (or choose "(Uniform)") for uniform sampling.
     */
    vtkGetMacro(DensityArrayName, std::string);
    vtkSetMacro(DensityArrayName, std::string);
    ///@}

    ///@{
    /**
     * Seed for probability filtering. Default is 0; ignored in uniform mode.
     * Candidates are restored to grid order before probability filtering, so
     * serial/SMP builds and thread scheduling use the same seeded sequence.
     */
    vtkGetMacro(Seed, int);
    vtkSetMacro(Seed, int);
    ///@}

protected:
    vtkSHYXDensityBasedSampler();
    ~vtkSHYXDensityBasedSampler() override = default;

    int FillInputPortInformation(int port, vtkInformation* info) override;
    int RequestData(vtkInformation*, vtkInformationVector**, vtkInformationVector*) override;

    int         PreSampleCount   = 100000;
    std::string DensityArrayName;
    int         Seed             = 0;

private:
    vtkSHYXDensityBasedSampler(const vtkSHYXDensityBasedSampler&) = delete;
    void operator=(const vtkSHYXDensityBasedSampler&)              = delete;
};

#endif
