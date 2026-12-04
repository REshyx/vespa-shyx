/**
 * @class   vespa::DyeGpuBackend
 * @brief   Optional OpenCL backend for the dye transport substep loop.
 *
 * Keeps a device mirror of the CSR face topology, the outward face flux and the
 * two concentration buffers, so a substep costs one kernel launch and no transfer.
 * The filter uploads once per advance and downloads at the end (and at every
 * snapshot it has to keep), which is the only traffic it pays.
 *
 * The library is loaded at run time, so building the module needs no OpenCL SDK and
 * the plugin still loads on a machine without any ICD. Everything the driver
 * compiles is submitted as source: the device-side compiler is part of the driver,
 * which is why this works without a CUDA toolkit while a CUDA path would not.
 *
 * The arithmetic mirrors the CPU kernel exactly -- double accumulators, division by
 * the cell volume, clamping to zero -- with FP contraction disabled, so both paths
 * agree to roundoff rather than bit for bit. That is deliberate and documented: the
 * CPU path remains the reference.
 */

#ifndef vespa_DyeGpuBackend_h
#define vespa_DyeGpuBackend_h

#include <cstdint>
#include <memory>
#include <string>

namespace vespa
{

class DyeGpuBackend
{
public:
  /// True when a usable GPU device was found. The probe runs once and the answer is
  /// cached; `reason` receives why not when it is false.
  static bool        Available(std::string* reason = nullptr);
  /// "OpenCL: NVIDIA GeForce RTX 4090", or "" when there is no usable device.
  static const char* DeviceName();

  DyeGpuBackend();
  ~DyeGpuBackend();

  DyeGpuBackend(const DyeGpuBackend&) = delete;
  DyeGpuBackend& operator=(const DyeGpuBackend&) = delete;

  /// Allocates the device mirror of the topology. Cheap when the signature matches
  /// what is already resident, so it can be called every execute. The signature is
  /// what catches a new mesh with the same cell and entry counts, which a size
  /// comparison cannot see.
  bool SyncTopology(std::uint64_t signature, std::int64_t cells, std::int64_t entries,
    const std::int64_t* offset, const int* neighbour, const double* volume,
    bool doublePrecision);

  /// Per CSR entry, outward from the owning cell. `Real` must match the precision
  /// passed to SyncTopology.
  bool SyncFlux(const void* flux, std::int64_t entries);
  bool SyncConcentration(const void* concentration, std::int64_t cells);
  bool ReadConcentration(void* concentration, std::int64_t cells);
  /// Cells that receive the injected increment.
  bool SyncSource(const int* cells, std::int64_t count);

  /// Face geometry the device needs to rebuild the flux itself: the per-entry face id
  /// with the owner bit (exactly the host's CellFaces), and one area vector per face.
  /// `areaVectors` walks the host's face records with `stride` doubles between one
  /// face's three components and the next face's first. The area vector is narrowed to
  /// float, which puts the flux about 1e-7 relative away from the host build -- the CPU
  /// build stays the reference, and the flux form keeps conservation exact either way
  /// because both cells of a face use the same area vector with opposite signs.
  /// `signature` identifies the mesh, so a rebuild with the same counts still reloads.
  bool SyncFluxGeometry(std::uint64_t signature, std::int64_t faces, std::int64_t entries,
    const int* cellFaces, const double* areaVectors, std::int64_t stride);

  /// The two velocity frames that bracket the current interval, as 3 * cells values of
  /// the current precision. `signature` identifies the pair, so a new sample interval
  /// reloads and a repeated call for the same pair does not.
  bool SyncVelocity(std::uint64_t signature, const void* lower, const void* upper);

  /// Rebuilds the per-entry outward flux on the device from the resident geometry and
  /// velocity, blending the two frames with `alpha`, and reads back the three per-cell
  /// sums the host diagnostics are built from -- as three planes of one buffer, so it
  /// costs a single blocking read. Also writes the device's own flux buffer, so the
  /// substep loop picks it up without an upload. `sums` holds 3 * cells floats
  /// (outflow, signed sum, absolute sum): the host stores the outflow as float anyway
  /// and the transfer, not the precision, is what the readback costs.
  bool RebuildFlux(double alpha, float* sums);

  /// True when the device holds the geometry and velocity and has the flux kernel, so
  /// RebuildFlux can be called instead of the host build.
  bool CanRebuildFlux() const;
  /// True when this device can rebuild the flux at all. False on a driver that refused
  /// the kernel, which is not a reason to give up the substep loop.
  bool SupportsFluxRebuild() const;

  bool Advect(double dt);
  bool Inject(double increment);

  /// Drops the device buffers but keeps the context and the compiled kernels.
  void Release();

  const std::string& LastError() const;

private:
  struct Impl;
  std::unique_ptr<Impl> P;
};

}

#endif
