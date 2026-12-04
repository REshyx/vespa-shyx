#include "vtkSHYXDyeGpuBackend.h"

#include <algorithm>
#include <atomic>
#include <cstring>
#include <mutex>
#include <vector>

#ifdef _WIN32
#include <windows.h>
#else
#error "The dye GPU backend currently supports Windows only."
#endif

namespace vespa
{
namespace
{
// ---------------------------------------------------------------------------
// Minimal OpenCL 1.2 surface, declared here instead of including the SDK headers:
// the module must build on a machine that has no OpenCL SDK, and everything is
// resolved from the ICD loader at run time anyway.
// ---------------------------------------------------------------------------
using cl_handle = void*;
using cl_int    = int;
using cl_uint   = unsigned int;
using cl_ulong  = unsigned long long;
using cl_bitfield = unsigned long long;

enum : cl_uint
{
  CL_SUCCESS_KEEP = 0,
  CL_DEVICE_TYPE_GPU = 4,
  CL_DEVICE_NAME = 0x102B,
  CL_DEVICE_EXTENSIONS = 0x1030,
  CL_DEVICE_GLOBAL_MEM_SIZE = 0x101F,
  CL_DEVICE_MAX_MEM_ALLOC_SIZE = 0x1010,
  CL_DEVICE_MAX_COMPUTE_UNITS = 0x1002,
  CL_DEVICE_ADDRESS_BITS = 0x100D,
  CL_PLATFORM_NAME = 0x0902,
  CL_PROGRAM_BUILD_LOG = 0x1183,
  CL_MEM_READ_WRITE = 1,
  CL_MEM_READ_ONLY = 4,
  CL_TRUE = 1
};

struct Loader
{
  HMODULE module = nullptr;
  cl_int (*GetPlatformIDs)(cl_uint, cl_handle*, cl_uint*) = nullptr;
  cl_int (*GetPlatformInfo)(cl_handle, cl_uint, size_t, void*, size_t*) = nullptr;
  cl_int (*GetDeviceIDs)(cl_handle, cl_ulong, cl_uint, cl_handle*, cl_uint*) = nullptr;
  cl_int (*GetDeviceInfo)(cl_handle, cl_uint, size_t, void*, size_t*) = nullptr;
  cl_handle (*CreateContext)(const cl_bitfield*, cl_uint, const cl_handle*, void*, void*, cl_int*) =
    nullptr;
  cl_handle (*CreateCommandQueue)(cl_handle, cl_handle, cl_bitfield, cl_int*) = nullptr;
  cl_handle (*CreateProgramWithSource)(cl_handle, cl_uint, const char**, const size_t*, cl_int*) =
    nullptr;
  cl_int (*BuildProgram)(cl_handle, cl_uint, const cl_handle*, const char*, void*, void*) = nullptr;
  cl_int (*GetProgramBuildInfo)(cl_handle, cl_handle, cl_uint, size_t, void*, size_t*) = nullptr;
  cl_handle (*CreateKernel)(cl_handle, const char*, cl_int*) = nullptr;
  cl_handle (*CreateBuffer)(cl_handle, cl_bitfield, size_t, void*, cl_int*) = nullptr;
  cl_int (*EnqueueWriteBuffer)(
    cl_handle, cl_handle, cl_uint, size_t, size_t, const void*, cl_uint, const void*, void*) = nullptr;
  cl_int (*EnqueueReadBuffer)(
    cl_handle, cl_handle, cl_uint, size_t, size_t, void*, cl_uint, const void*, void*) = nullptr;
  cl_int (*SetKernelArg)(cl_handle, cl_uint, size_t, const void*) = nullptr;
  cl_int (*EnqueueNDRangeKernel)(cl_handle, cl_handle, cl_uint, const size_t*, const size_t*,
    const size_t*, cl_uint, const void*, void*) = nullptr;
  cl_int (*Finish)(cl_handle) = nullptr;
  cl_int (*ReleaseMemObject)(cl_handle) = nullptr;
  cl_int (*ReleaseKernel)(cl_handle) = nullptr;
  cl_int (*ReleaseProgram)(cl_handle) = nullptr;
  cl_int (*ReleaseCommandQueue)(cl_handle) = nullptr;
  cl_int (*ReleaseContext)(cl_handle) = nullptr;

  bool Load(std::string& reason);
};

bool Loader::Load(std::string& reason)
{
  if (this->module)
  {
    return true;
  }
  this->module = LoadLibraryA("OpenCL.dll");
  if (!this->module)
  {
    reason = "OpenCL.dll is not installed (no GPU driver?); the CPU path is used instead";
    return false;
  }
  auto bind = [this, &reason](const char* name, void** target)
  {
    *target = reinterpret_cast<void*>(GetProcAddress(this->module, name));
    if (!*target)
    {
      reason = std::string("this OpenCL runtime is missing ") + name;
      return false;
    }
    return true;
  };
  bool ok = true;
  ok &= bind("clGetPlatformIDs", reinterpret_cast<void**>(&this->GetPlatformIDs));
  ok &= bind("clGetPlatformInfo", reinterpret_cast<void**>(&this->GetPlatformInfo));
  ok &= bind("clGetDeviceIDs", reinterpret_cast<void**>(&this->GetDeviceIDs));
  ok &= bind("clGetDeviceInfo", reinterpret_cast<void**>(&this->GetDeviceInfo));
  ok &= bind("clCreateContext", reinterpret_cast<void**>(&this->CreateContext));
  ok &= bind("clCreateCommandQueue", reinterpret_cast<void**>(&this->CreateCommandQueue));
  ok &= bind("clCreateProgramWithSource", reinterpret_cast<void**>(&this->CreateProgramWithSource));
  ok &= bind("clBuildProgram", reinterpret_cast<void**>(&this->BuildProgram));
  ok &= bind("clGetProgramBuildInfo", reinterpret_cast<void**>(&this->GetProgramBuildInfo));
  ok &= bind("clCreateKernel", reinterpret_cast<void**>(&this->CreateKernel));
  ok &= bind("clCreateBuffer", reinterpret_cast<void**>(&this->CreateBuffer));
  ok &= bind("clEnqueueWriteBuffer", reinterpret_cast<void**>(&this->EnqueueWriteBuffer));
  ok &= bind("clEnqueueReadBuffer", reinterpret_cast<void**>(&this->EnqueueReadBuffer));
  ok &= bind("clSetKernelArg", reinterpret_cast<void**>(&this->SetKernelArg));
  ok &= bind("clEnqueueNDRangeKernel", reinterpret_cast<void**>(&this->EnqueueNDRangeKernel));
  ok &= bind("clFinish", reinterpret_cast<void**>(&this->Finish));
  ok &= bind("clReleaseMemObject", reinterpret_cast<void**>(&this->ReleaseMemObject));
  ok &= bind("clReleaseKernel", reinterpret_cast<void**>(&this->ReleaseKernel));
  ok &= bind("clReleaseProgram", reinterpret_cast<void**>(&this->ReleaseProgram));
  ok &= bind("clReleaseCommandQueue", reinterpret_cast<void**>(&this->ReleaseCommandQueue));
  ok &= bind("clReleaseContext", reinterpret_cast<void**>(&this->ReleaseContext));
  if (!ok)
  {
    return false;
  }
  return true;
}

/// Result of the one-shot probe: the device every backend instance uses.
struct Device
{
  bool        available = false;
  std::string reason;
  std::string name;
  std::string extensions;
  cl_handle   platform     = nullptr;
  cl_handle   device       = nullptr;
  cl_ulong    globalMemory = 0;
  bool        doubleSupport = false;
};

// A machine typically exposes several ICDs, and the vendor runtimes are third-party
// code that may fault on the very first enumeration call -- the Intel CPU runtime
// does exactly that here, once, only when the host process already has threads.
// A broken ICD is a reason to skip it, not to take ParaView down with it, so the
// probe calls that touch a foreign platform are fenced. These helpers are plain C
// on purpose: __try cannot live in a function that needs C++ unwinding.
cl_int FencedPlatformInfo(cl_int (*fn)(cl_handle, cl_uint, size_t, void*, size_t*),
  cl_handle platform, cl_uint param, size_t size, void* value, size_t* sizeRet)
{
  __try
  {
    return fn(platform, param, size, value, sizeRet);
  }
  __except (EXCEPTION_EXECUTE_HANDLER)
  {
    return -1;
  }
}

cl_int FencedDeviceIDs(cl_int (*fn)(cl_handle, cl_ulong, cl_uint, cl_handle*, cl_uint*),
  cl_handle platform, cl_ulong type, cl_uint max, cl_handle* devices, cl_uint* count)
{
  __try
  {
    return fn(platform, type, max, devices, count);
  }
  __except (EXCEPTION_EXECUTE_HANDLER)
  {
    return -1;
  }
}

cl_int FencedDeviceInfo(cl_int (*fn)(cl_handle, cl_uint, size_t, void*, size_t*),
  cl_handle device, cl_uint param, size_t size, void* value, size_t* sizeRet)
{
  __try
  {
    return fn(device, param, size, value, sizeRet);
  }
  __except (EXCEPTION_EXECUTE_HANDLER)
  {
    return -1;
  }
}

Device& Probe()
{
  static Device  device;
  static std::once_flag once;
  std::call_once(once,
    []()
    {
      Loader loader;
      if (!loader.Load(device.reason))
      {
        return;
      }
      cl_uint  platformCount = 0;
      cl_handle platforms[16] = {};
      if (loader.GetPlatformIDs(16, platforms, &platformCount) != 0 || platformCount == 0)
      {
        device.reason = "no OpenCL platform is installed";
        return;
      }
      bool faulted = false;
      for (cl_uint p = 0; p < platformCount && p < 16; ++p)
      {
        char platformName[256] = {};
        FencedPlatformInfo(loader.GetPlatformInfo, platforms[p], CL_PLATFORM_NAME,
          sizeof(platformName), platformName, nullptr);
        // Desktop drivers usually install a CPU-only ICD beside the GPU one. Asking
        // such a platform for its devices is not free: the Intel CPU runtime here
        // terminates the host process when the call comes from an already threaded
        // parent, and no exception handler can catch ExitProcess. Only runtimes that
        // name themselves as a GPU are worth the call.
        const bool looksLikeGpu = std::strstr(platformName, "NVIDIA") != nullptr ||
          std::strstr(platformName, "AMD") != nullptr ||
          std::strstr(platformName, "Graphics") != nullptr ||
          std::strstr(platformName, "GPU") != nullptr;
        if (!looksLikeGpu)
        {
          continue;
        }
        cl_uint  deviceCount = 0;
        cl_handle devices[16] = {};
        if (FencedDeviceIDs(loader.GetDeviceIDs, platforms[p], CL_DEVICE_TYPE_GPU, 16, devices,
              &deviceCount) != 0)
        {
          continue;
        }
        for (cl_uint d = 0; d < deviceCount && d < 16; ++d)
        {
          cl_ulong memory = 0;
          cl_uint  bits   = 0;
          char     name[256]       = {};
          char     extensions[2048] = {};
          FencedDeviceInfo(loader.GetDeviceInfo, devices[d], CL_DEVICE_GLOBAL_MEM_SIZE,
            sizeof(memory), &memory, nullptr);
          FencedDeviceInfo(loader.GetDeviceInfo, devices[d], CL_DEVICE_ADDRESS_BITS, sizeof(bits),
            &bits, nullptr);
          if (FencedDeviceInfo(loader.GetDeviceInfo, devices[d], CL_DEVICE_NAME, sizeof(name), name,
                nullptr) != 0)
          {
            faulted = true;
            continue;
          }
          FencedDeviceInfo(loader.GetDeviceInfo, devices[d], CL_DEVICE_EXTENSIONS,
            sizeof(extensions), extensions, nullptr);
          // 32-bit address spaces cannot hold a 200M-entry CSR, and a device without a
          // byte-addressable 64-bit allocator cannot hold one buffer per topology array.
          if (bits != 0 && bits < 64 && memory < (static_cast<cl_ulong>(3) << 30))
          {
            continue;
          }
          // Largest memory wins: the arrays are the reason this exists.
          if (!device.available || memory > device.globalMemory)
          {
            device.available     = true;
            device.platform      = platforms[p];
            device.device        = devices[d];
            device.globalMemory  = memory;
            device.name          = name;
            device.extensions    = extensions;
            device.doubleSupport = device.extensions.find("cl_khr_fp64") != std::string::npos;
          }
        }
      }
      if (!device.available)
      {
        device.reason = faulted
          ? "an OpenCL driver on this machine failed to report its devices"
          : "no OpenCL GPU device with enough memory was found";
      }
    });
  return device;
}

const char* ErrorText(cl_int error)
{
  switch (error)
  {
    case 0:
      return "success";
    case -1:
      return "device not found";
    case -2:
      return "device not available";
    case -3:
      return "compiler not available";
    case -4:
      return "mem object allocation failure";
    case -5:
      return "out of resources";
    case -6:
      return "build program failure";
    case -30:
      return "invalid value";
    case -34:
      return "invalid context";
    case -36:
      return "invalid command queue";
    case -38:
      return "invalid memory object";
    case -48:
      return "invalid kernel";
    case -49:
      return "invalid arg index";
    case -50:
      return "invalid arg value";
    case -54:
      return "out of host memory";
    default:
      return "OpenCL error";
  }
}

std::string BuildError(cl_int error)
{
  return std::string(ErrorText(error)) + " (" + std::to_string(error) + ")";
}

/// The kernel source. `REAL` is the storage precision; every accumulator is double,
/// exactly as on the CPU, and contraction is off so both paths round the same way.
std::string KernelSource(bool doublePrecision)
{
  std::string source;
  if (doublePrecision)
  {
    source += "#pragma OPENCL EXTENSION cl_khr_fp64 : enable\n";
  }
  source += "#pragma OPENCL FP_CONTRACT OFF\n";
  source += doublePrecision ? "#define REAL double\n" : "#define REAL float\n";
  source +=
    // One work item per cell, walking that cell's own CSR slice. Nothing is shared
    // between work items, which is the same reason the CPU loop needs no atomics.
    "__kernel void advect(__global REAL* out, __global const REAL* concentration,\n"
    "  __global const REAL* flux, __global const int* neighbour,\n"
    "  __global const int* offset, __global const double* volume,\n"
    "  const double dt, const int cells)\n"
    "{\n"
    "  const int cell = (int)get_global_id(0);\n"
    "  if (cell >= cells) return;\n"
    "  const double c = (double)concentration[cell];\n"
    "  double rhs = 0.0;\n"
    "  const int end = offset[cell + 1];\n"
    "  for (int k = offset[cell]; k < end; ++k)\n"
    "  {\n"
    "    const double outward = (double)flux[k];\n"
    "    const int other = neighbour[k];\n"
    "    const double upwind = outward > 0.0 ? c\n"
    "      : (other >= 0 ? (double)concentration[other] : 0.0);\n"
    "    rhs -= outward * upwind;\n"
    "  }\n"
    "  const double value = c + dt * rhs / volume[cell];\n"
    "  out[cell] = value > 0.0 ? (REAL)value : (REAL)0.0;\n"
    "}\n"
    "__kernel void inject(__global REAL* concentration, __global const int* cells,\n"
    "  const int count, const double increment)\n"
    "{\n"
    "  const int i = (int)get_global_id(0);\n"
    "  if (i >= count) return;\n"
    "  const int cell = cells[i];\n"
    "  concentration[cell] = (REAL)((double)concentration[cell] + increment);\n"
    "}\n"
    // Blends the two bracketing velocity frames into one array, so the flux kernel reads
    // one velocity per face instead of two. It is a sequential pass over 3 * cells
    // values, and it pays for itself twice over: the flux loop is bound by the scattered
    // neighbour-velocity gathers, and that traffic halves.
    "__kernel void blend(__global REAL* blended, __global const REAL* lower,\n"
    "  __global const REAL* upper, const double alpha, const int count)\n"
    "{\n"
    "  const int i = (int)get_global_id(0);\n"
    "  if (i >= count) return;\n"
    "  blended[i] = (REAL)((double)lower[i] + alpha * ((double)upper[i] - (double)lower[i]));\n"
    "}\n"
    // Rebuild of the outward face flux, the part of a time-varying run that used to be
    // host work: one work item per cell, walking that cell's own CSR slice. A face is
    // reached from both of its cells, and both compute the same arithmetic mean of the
    // two velocities in the same order, so the two signed copies of a face flux are
    // exactly equal and opposite -- conservation does not depend on the order.
    "__kernel void flux(__global REAL* entryFlux, __global float* sums,\n"
    "  __global const int* offset, __global const int* neighbour,\n"
    "  __global const int* cellFaces, __global const float* faceArea,\n"
    "  __global const REAL* velocity, const int cells)\n"
    "{\n"
    "  const int cell = (int)get_global_id(0);\n"
    "  if (cell >= cells) return;\n"
    "  const int base = 3 * cell;\n"
    "  const double ux = (double)velocity[base];\n"
    "  const double uy = (double)velocity[base + 1];\n"
    "  const double uz = (double)velocity[base + 2];\n"
    "  double out = 0.0;\n"
    "  double signedSum = 0.0;\n"
    "  double absolute = 0.0;\n"
    "  const int end = offset[cell + 1];\n"
    "  for (int k = offset[cell]; k < end; ++k)\n"
    "  {\n"
    "    const int entry = cellFaces[k];\n"
    "    const int face = entry >= 0 ? entry : -entry - 1;\n"
    "    const int other = neighbour[k];\n"
    "    double fx = ux, fy = uy, fz = uz;\n"
    "    if (other >= 0)\n"
    "    {\n"
    "      const int otherBase = 3 * other;\n"
    "      fx = 0.5 * (fx + (double)velocity[otherBase]);\n"
    "      fy = 0.5 * (fy + (double)velocity[otherBase + 1]);\n"
    "      fz = 0.5 * (fz + (double)velocity[otherBase + 2]);\n"
    "    }\n"
    "    const double face_flux = (double)faceArea[3 * face] * fx\n"
    "      + (double)faceArea[3 * face + 1] * fy + (double)faceArea[3 * face + 2] * fz;\n"
    "    const REAL stored = (REAL)face_flux;\n"
    "    const double outward = entry >= 0 ? (double)stored : -(double)stored;\n"
    "    entryFlux[k] = entry >= 0 ? stored : -stored;\n"
    "    if (outward > 0.0) out += outward;\n"
    "    signedSum += outward;\n"
    "    absolute += fabs((double)stored);\n"
    "  }\n"
    // One buffer holds all three per-cell sums, in three planes, so the host reads them
    // back with one blocking call: every blocking read is a queue round trip, and three
    // of them were most of what was left of the rebuild.
    "  sums[cell] = out;\n"
    "  sums[cells + cell] = signedSum;\n"
    "  sums[2 * cells + cell] = absolute;\n"
    "}\n";
  return source;
}
}

struct DyeGpuBackend::Impl
{
  Loader loader;
  bool   initialised = false;
  bool   doublePrecision = false;
  std::string error;

  cl_handle context = nullptr;
  cl_handle queue   = nullptr;
  cl_handle program = nullptr;
  cl_handle advectKernel = nullptr;
  cl_handle injectKernel = nullptr;
  /// The device-side flux rebuild. Optional: when the driver refuses the kernel the
  /// backend still advects and the host keeps rebuilding the flux.
  cl_handle fluxKernel = nullptr;

  // Topology mirror. `signature` is what SyncTopology compares to skip a rebuild.
  bool      topologyValid = false;
  std::uint64_t topologySignature = 0;
  std::int64_t cells   = 0;
  std::int64_t entries = 0;
  bool      topologyDouble = false;

  cl_handle offsetBuffer    = nullptr;
  cl_handle neighbourBuffer = nullptr;
  cl_handle volumeBuffer    = nullptr;
  cl_handle fluxBuffer      = nullptr;
  cl_handle current         = nullptr; // concentration this substep reads
  cl_handle next            = nullptr; // concentration this substep writes
  cl_handle sourceBuffer    = nullptr; // injection targets
  std::int64_t sourceCount  = 0;
  std::int64_t fluxEntries  = 0;

  // Inputs of the device-side flux rebuild: the per-entry face id with the owner bit,
  // the face area vectors, and the two velocity frames bracketing the interval.
  cl_handle     cellFaceBuffer  = nullptr;
  cl_handle     areaBuffer      = nullptr;
  cl_handle     velocityLower   = nullptr;
  /// The two frames blended into one, so the flux loop reads one velocity per face.
  cl_handle     velocityBlend   = nullptr;
  cl_handle     blendKernel     = nullptr;
  cl_handle     velocityUpper   = nullptr;
  /// Three planes of per-cell sums (outflow, signed sum, absolute sum), one buffer so
  /// the readback is a single round trip.
  cl_handle     sumsBuffer      = nullptr;
  std::int64_t  faces           = 0;
  std::uint64_t geometrySignature = 0;
  std::uint64_t velocitySignature = 0;
  bool          geometryValid     = false;
  bool          velocityValid     = false;

  ~Impl()
  {
    this->ReleaseBuffers();
    if (this->advectKernel)
    {
      this->loader.ReleaseKernel(this->advectKernel);
    }
    if (this->injectKernel)
    {
      this->loader.ReleaseKernel(this->injectKernel);
    }
    if (this->fluxKernel)
    {
      this->loader.ReleaseKernel(this->fluxKernel);
    }
    if (this->blendKernel)
    {
      this->loader.ReleaseKernel(this->blendKernel);
    }
    if (this->program)
    {
      this->loader.ReleaseProgram(this->program);
    }
    if (this->queue)
    {
      this->loader.ReleaseCommandQueue(this->queue);
    }
    if (this->context)
    {
      this->loader.ReleaseContext(this->context);
    }
  }

  bool Fail(const std::string& message)
  {
    this->error = message;
    return false;
  }

  bool Check(cl_int status, const char* what)
  {
    if (status == 0)
    {
      return true;
    }
    return this->Fail(std::string(what) + ": " + BuildError(status));
  }

  bool Initialise(bool wantDouble)
  {
    if (this->initialised)
    {
      return true;
    }
    const Device& device = Probe();
    if (!device.available)
    {
      return this->Fail(device.reason);
    }
    if (!this->loader.Load(this->error))
    {
      return false;
    }
    if (wantDouble && !device.doubleSupport)
    {
      return this->Fail(
        "this OpenCL device has no double precision support (cl_khr_fp64); Precision "
        "Double needs the CPU path");
    }
    cl_int error = 0;
    this->context = this->loader.CreateContext(nullptr, 1, &device.device, nullptr, nullptr, &error);
    if (!this->context)
    {
      return this->Fail("clCreateContext: " + BuildError(error));
    }
    this->queue = this->loader.CreateCommandQueue(this->context, device.device, 0, &error);
    if (!this->queue)
    {
      return this->Fail("clCreateCommandQueue: " + BuildError(error));
    }
    const std::string source = KernelSource(wantDouble);
    const char*       text   = source.c_str();
    this->program = this->loader.CreateProgramWithSource(this->context, 1, &text, nullptr, &error);
    if (!this->program)
    {
      return this->Fail("clCreateProgramWithSource: " + BuildError(error));
    }
    if (this->loader.BuildProgram(this->program, 1, &device.device, "", nullptr, nullptr) != 0)
    {
      char log[8192] = {};
      this->loader.GetProgramBuildInfo(this->program, device.device, CL_PROGRAM_BUILD_LOG,
        sizeof(log), log, nullptr);
      this->loader.ReleaseProgram(this->program);
      this->program = nullptr;
      return this->Fail(std::string("the device could not compile the advect kernel: ") + log);
    }
    this->advectKernel = this->loader.CreateKernel(this->program, "advect", &error);
    this->injectKernel = this->loader.CreateKernel(this->program, "inject", &error);
    if (!this->advectKernel || !this->injectKernel)
    {
      return this->Fail("clCreateKernel: " + BuildError(error));
    }
    // Soft: the flux rebuild on the device is an optimisation, and a driver that
    // refuses this entry point still advects -- the host build stays available.
    error             = 0;
    this->fluxKernel  = this->loader.CreateKernel(this->program, "flux", &error);
    this->blendKernel = this->loader.CreateKernel(this->program, "blend", &error);
    this->initialised    = true;
    this->doublePrecision = wantDouble;
    return true;
  }

  cl_handle CreateBuffer(size_t bytes, cl_bitfield flags, const char* what)
  {
    cl_int    error  = 0;
    cl_handle buffer = this->loader.CreateBuffer(this->context, flags, bytes, nullptr, &error);
    if (!buffer)
    {
      this->Fail(std::string("clCreateBuffer for ") + what + " (" + std::to_string(bytes >> 20) +
        " MB): " + BuildError(error) + "; the device is out of memory for this mesh");
    }
    return buffer;
  }

  void ReleaseBuffers()
  {
    auto release = [this](cl_handle& buffer)
    {
      if (buffer)
      {
        this->loader.ReleaseMemObject(buffer);
        buffer = nullptr;
      }
    };
    release(this->offsetBuffer);
    release(this->neighbourBuffer);
    release(this->volumeBuffer);
    release(this->fluxBuffer);
    release(this->current);
    release(this->next);
    release(this->sourceBuffer);
    release(this->cellFaceBuffer);
    release(this->areaBuffer);
    release(this->velocityLower);
    release(this->velocityUpper);
    release(this->velocityBlend);
    release(this->sumsBuffer);
    this->topologyValid = false;
    this->topologySignature = 0;
    this->geometryValid = false;
    this->velocityValid = false;
    this->sourceCount   = 0;
    this->fluxEntries   = 0;
    this->cells         = 0;
    this->entries       = 0;
    this->faces         = 0;
  }

  bool Launch(cl_handle kernel, size_t items, const char* what)
  {
    const size_t global = items;
    const cl_int status =
      this->loader.EnqueueNDRangeKernel(this->queue, kernel, 1, nullptr, &global, nullptr, 0,
        nullptr, nullptr);
    return this->Check(status, what);
  }
};

DyeGpuBackend::DyeGpuBackend()
  : P(new Impl)
{
}

DyeGpuBackend::~DyeGpuBackend() = default;

bool DyeGpuBackend::Available(std::string* reason)
{
  const Device& device = Probe();
  if (reason)
  {
    *reason = device.available ? std::string() : device.reason;
  }
  return device.available;
}

const char* DyeGpuBackend::DeviceName()
{
  const Device& device = Probe();
  return device.available ? device.name.c_str() : "";
}

bool DyeGpuBackend::SyncTopology(std::uint64_t signature, std::int64_t cells, std::int64_t entries,
  const std::int64_t* offset, const int* neighbour, const double* volume, bool doublePrecision)
{
  if (cells <= 0 || entries <= 0 || !offset || !neighbour || !volume)
  {
    return P->Fail("the topology handed to the GPU backend is empty");
  }
  // The device addresses the CSR with int: a 2G-entry mesh has to stay on the CPU.
  if (cells > 2147483647LL || entries > 2147483647LL)
  {
    return P->Fail("the mesh is too large for the GPU path (more than 2^31 cells or CSR "
                   "entries); the CPU path is used instead");
  }
  if (!P->Initialise(doublePrecision))
  {
    return false;
  }
  if (doublePrecision != P->doublePrecision)
  {
    return P->Fail("the GPU backend was initialised for another precision");
  }
  if (P->topologyValid && P->topologySignature == signature && P->cells == cells &&
    P->entries == entries && P->topologyDouble == doublePrecision && P->offsetBuffer &&
    P->neighbourBuffer && P->volumeBuffer && P->current && P->next)
  {
    return true;
  }
  P->ReleaseBuffers();
  P->cells             = cells;
  P->entries           = entries;
  P->topologySignature = signature;
  P->topologyDouble    = doublePrecision;

  // The host keeps the offsets as vtkIdType; the device wants them narrow.
  std::vector<int> narrow(static_cast<size_t>(cells) + 1);
  for (std::size_t i = 0; i < narrow.size(); ++i)
  {
    narrow[i] = static_cast<int>(offset[i]);
  }
  const size_t elementSize = doublePrecision ? sizeof(double) : sizeof(float);
  P->offsetBuffer = P->CreateBuffer(narrow.size() * sizeof(int), CL_MEM_READ_ONLY, "the CSR offsets");
  P->neighbourBuffer =
    P->CreateBuffer(static_cast<size_t>(entries) * sizeof(int), CL_MEM_READ_ONLY, "the neighbours");
  P->volumeBuffer =
    P->CreateBuffer(static_cast<size_t>(cells) * sizeof(double), CL_MEM_READ_ONLY, "the volumes");
  P->fluxBuffer =
    P->CreateBuffer(static_cast<size_t>(entries) * elementSize, CL_MEM_READ_WRITE, "the face fluxes");
  P->current = P->CreateBuffer(static_cast<size_t>(cells) * elementSize, CL_MEM_READ_WRITE,
    "the concentration");
  P->next = P->CreateBuffer(static_cast<size_t>(cells) * elementSize, CL_MEM_READ_WRITE,
    "the concentration scratch");
  // Per-cell sums of the device-side flux rebuild: three planes, one buffer, so the host
  // gets them with one blocking read.
  P->sumsBuffer = P->CreateBuffer(static_cast<size_t>(cells) * 3 * sizeof(float),
    CL_MEM_READ_WRITE, "the per-cell flux sums");
  P->velocityBlend = P->CreateBuffer(static_cast<size_t>(cells) * 3 * elementSize,
    CL_MEM_READ_WRITE, "the blended velocity");
  if (!P->offsetBuffer || !P->neighbourBuffer || !P->volumeBuffer || !P->fluxBuffer ||
    !P->current || !P->next || !P->sumsBuffer || !P->velocityBlend)
  {
    P->ReleaseBuffers();
    return false;
  }
  if (!P->Check(P->loader.EnqueueWriteBuffer(P->queue, P->offsetBuffer, CL_TRUE, 0,
                 narrow.size() * sizeof(int), narrow.data(), 0, nullptr, nullptr),
        "uploading the CSR offsets") ||
    !P->Check(P->loader.EnqueueWriteBuffer(P->queue, P->neighbourBuffer, CL_TRUE, 0,
               static_cast<size_t>(entries) * sizeof(int), neighbour, 0, nullptr, nullptr),
      "uploading the neighbours") ||
    !P->Check(P->loader.EnqueueWriteBuffer(P->queue, P->volumeBuffer, CL_TRUE, 0,
               static_cast<size_t>(cells) * sizeof(double), volume, 0, nullptr, nullptr),
      "uploading the volumes"))
  {
    P->ReleaseBuffers();
    return false;
  }
  P->topologyValid = true;
  P->fluxEntries   = 0; // the caller has to push the flux before Advect
  return true;
}

bool DyeGpuBackend::SyncFlux(const void* flux, std::int64_t entries)
{
  if (!P->topologyValid || !P->fluxBuffer || entries != P->entries || !flux)
  {
    return P->Fail("the flux cannot be uploaded before the topology");
  }
  const size_t elementSize = P->doublePrecision ? sizeof(double) : sizeof(float);
  if (!P->Check(P->loader.EnqueueWriteBuffer(P->queue, P->fluxBuffer, CL_TRUE, 0,
                 static_cast<size_t>(entries) * elementSize, flux, 0, nullptr, nullptr),
        "uploading the face fluxes"))
  {
    return false;
  }
  P->fluxEntries = entries;
  return true;
}

bool DyeGpuBackend::SyncConcentration(const void* concentration, std::int64_t cells)
{
  if (!P->topologyValid || !P->current || cells != P->cells || !concentration)
  {
    return P->Fail("the concentration cannot be uploaded before the topology");
  }
  const size_t elementSize = P->doublePrecision ? sizeof(double) : sizeof(float);
  return P->Check(P->loader.EnqueueWriteBuffer(P->queue, P->current, CL_TRUE, 0,
                    static_cast<size_t>(cells) * elementSize, concentration, 0, nullptr, nullptr),
    "uploading the concentration");
}

bool DyeGpuBackend::ReadConcentration(void* concentration, std::int64_t cells)
{
  if (!P->topologyValid || !P->current || cells != P->cells || !concentration)
  {
    return P->Fail("the concentration cannot be read back before the topology");
  }
  // Every launch so far was asynchronous; this is where a device side failure shows
  // up, so it has to be reported rather than read past.
  if (!P->Check(P->loader.Finish(P->queue), "waiting for the substeps"))
  {
    return false;
  }
  const size_t elementSize = P->doublePrecision ? sizeof(double) : sizeof(float);
  return P->Check(P->loader.EnqueueReadBuffer(P->queue, P->current, CL_TRUE, 0,
                    static_cast<size_t>(cells) * elementSize, concentration, 0, nullptr, nullptr),
    "reading back the concentration");
}

bool DyeGpuBackend::SyncSource(const int* cells, std::int64_t count)
{
  if (!P->topologyValid)
  {
    return P->Fail("the source region cannot be uploaded before the topology");
  }
  if (count <= 0 || !cells)
  {
    if (P->sourceBuffer)
    {
      P->loader.ReleaseMemObject(P->sourceBuffer);
      P->sourceBuffer = nullptr;
    }
    P->sourceCount = 0;
    return true;
  }
  // The same sphere can move onto a different set of cells without changing the
  // count, so the contents are always written; the caller only calls this when the
  // region actually changed.
  if (!P->sourceBuffer || P->sourceCount != count)
  {
    if (P->sourceBuffer)
    {
      P->loader.ReleaseMemObject(P->sourceBuffer);
      P->sourceBuffer = nullptr;
    }
    P->sourceBuffer = P->CreateBuffer(static_cast<size_t>(count) * sizeof(int), CL_MEM_READ_ONLY,
      "the source cells");
    if (!P->sourceBuffer)
    {
      P->sourceCount = 0;
      return false;
    }
  }
  if (!P->Check(P->loader.EnqueueWriteBuffer(P->queue, P->sourceBuffer, CL_TRUE, 0,
                 static_cast<size_t>(count) * sizeof(int), cells, 0, nullptr, nullptr),
        "uploading the source cells"))
  {
    return false;
  }
  P->sourceCount = count;
  return true;
}

bool DyeGpuBackend::SyncFluxGeometry(std::uint64_t signature, std::int64_t faces,
  std::int64_t entries, const int* cellFaces, const double* areaVectors, std::int64_t stride)
{
  if (!P->topologyValid || !P->fluxKernel)
  {
    return P->Fail("the device cannot rebuild the flux here");
  }
  if (faces <= 0 || entries != P->entries || !cellFaces || !areaVectors || stride < 3)
  {
    return P->Fail("the face geometry handed to the GPU backend does not match the topology");
  }
  if (P->geometryValid && P->geometrySignature == signature && P->faces == faces &&
    P->cellFaceBuffer && P->areaBuffer)
  {
    return true;
  }
  auto release = [this](cl_handle& buffer)
  {
    if (buffer)
    {
      P->loader.ReleaseMemObject(buffer);
      buffer = nullptr;
    }
  };
  release(P->cellFaceBuffer);
  release(P->areaBuffer);
  P->geometryValid = false;
  P->cellFaceBuffer =
    P->CreateBuffer(static_cast<size_t>(entries) * sizeof(int), CL_MEM_READ_ONLY, "the cell faces");
  P->areaBuffer = P->CreateBuffer(static_cast<size_t>(faces) * 3 * sizeof(float),
    CL_MEM_READ_ONLY, "the face area vectors");
  if (!P->cellFaceBuffer || !P->areaBuffer)
  {
    release(P->cellFaceBuffer);
    release(P->areaBuffer);
    return false;
  }
  // The area vectors are stored one record apart on the host, so they are gathered
  // into the flat float array the kernel indexes by face id.
  std::vector<float> narrowed(static_cast<size_t>(faces) * 3);
  for (std::int64_t face = 0; face < faces; ++face)
  {
    const double* source = areaVectors + face * stride;
    for (int k = 0; k < 3; ++k)
    {
      narrowed[static_cast<size_t>(3 * face + k)] = static_cast<float>(source[k]);
    }
  }
  if (!P->Check(P->loader.EnqueueWriteBuffer(P->queue, P->cellFaceBuffer, CL_TRUE, 0,
                 static_cast<size_t>(entries) * sizeof(int), cellFaces, 0, nullptr, nullptr),
        "uploading the cell faces") ||
    !P->Check(P->loader.EnqueueWriteBuffer(P->queue, P->areaBuffer, CL_TRUE, 0,
               narrowed.size() * sizeof(float), narrowed.data(), 0, nullptr, nullptr),
      "uploading the face area vectors"))
  {
    release(P->cellFaceBuffer);
    release(P->areaBuffer);
    return false;
  }
  P->faces             = faces;
  P->geometrySignature = signature;
  P->geometryValid     = true;
  return true;
}

bool DyeGpuBackend::SyncVelocity(
  std::uint64_t signature, const void* lower, const void* upper)
{
  if (!P->topologyValid || !P->fluxKernel || !lower || !upper)
  {
    return P->Fail("the device cannot rebuild the flux here");
  }
  if (P->velocityValid && P->velocitySignature == signature && P->velocityLower &&
    P->velocityUpper)
  {
    return true;
  }
  auto release = [this](cl_handle& buffer)
  {
    if (buffer)
    {
      P->loader.ReleaseMemObject(buffer);
      buffer = nullptr;
    }
  };
  release(P->velocityLower);
  release(P->velocityUpper);
  P->velocityValid = false;
  const size_t bytes  = static_cast<size_t>(P->cells) * 3 *
    (P->doublePrecision ? sizeof(double) : sizeof(float));
  P->velocityLower = P->CreateBuffer(bytes, CL_MEM_READ_ONLY, "the lower velocity frame");
  P->velocityUpper = P->CreateBuffer(bytes, CL_MEM_READ_ONLY, "the upper velocity frame");
  if (!P->velocityLower || !P->velocityUpper)
  {
    release(P->velocityLower);
    release(P->velocityUpper);
    return false;
  }
  if (!P->Check(P->loader.EnqueueWriteBuffer(P->queue, P->velocityLower, CL_TRUE, 0, bytes, lower, 0,
                 nullptr, nullptr),
        "uploading the lower velocity frame") ||
    !P->Check(P->loader.EnqueueWriteBuffer(P->queue, P->velocityUpper, CL_TRUE, 0, bytes, upper, 0,
               nullptr, nullptr),
      "uploading the upper velocity frame"))
  {
    release(P->velocityLower);
    release(P->velocityUpper);
    return false;
  }
  P->velocitySignature = signature;
  P->velocityValid     = true;
  return true;
}

bool DyeGpuBackend::CanRebuildFlux() const
{
  return P->topologyValid && P->fluxKernel && P->blendKernel && P->geometryValid &&
    P->velocityValid && P->cellFaceBuffer && P->areaBuffer && P->velocityLower &&
    P->velocityUpper && P->velocityBlend && P->sumsBuffer;
}

bool DyeGpuBackend::SupportsFluxRebuild() const
{
  return P->initialised && P->fluxKernel != nullptr && P->topologyValid;
}

bool DyeGpuBackend::RebuildFlux(double alpha, float* sums)
{
  if (!this->CanRebuildFlux() || !sums)
  {
    return P->Fail("the device is not ready to rebuild the flux");
  }
  const int cells = static_cast<int>(P->cells);
  // Blend the two frames first: one sequential pass, in exchange for halving the
  // scattered velocity gathers the flux loop would otherwise do (two per face).
  const int values = 3 * cells;
  P->loader.SetKernelArg(P->blendKernel, 0, sizeof(cl_handle), &P->velocityBlend);
  P->loader.SetKernelArg(P->blendKernel, 1, sizeof(cl_handle), &P->velocityLower);
  P->loader.SetKernelArg(P->blendKernel, 2, sizeof(cl_handle), &P->velocityUpper);
  P->loader.SetKernelArg(P->blendKernel, 3, sizeof(double), &alpha);
  P->loader.SetKernelArg(P->blendKernel, 4, sizeof(int), &values);
  if (!P->Launch(P->blendKernel, static_cast<size_t>(values), "launching the blend kernel"))
  {
    return false;
  }
  P->loader.SetKernelArg(P->fluxKernel, 0, sizeof(cl_handle), &P->fluxBuffer);
  P->loader.SetKernelArg(P->fluxKernel, 1, sizeof(cl_handle), &P->sumsBuffer);
  P->loader.SetKernelArg(P->fluxKernel, 2, sizeof(cl_handle), &P->offsetBuffer);
  P->loader.SetKernelArg(P->fluxKernel, 3, sizeof(cl_handle), &P->neighbourBuffer);
  P->loader.SetKernelArg(P->fluxKernel, 4, sizeof(cl_handle), &P->cellFaceBuffer);
  P->loader.SetKernelArg(P->fluxKernel, 5, sizeof(cl_handle), &P->areaBuffer);
  P->loader.SetKernelArg(P->fluxKernel, 6, sizeof(cl_handle), &P->velocityBlend);
  P->loader.SetKernelArg(P->fluxKernel, 7, sizeof(int), &cells);
  if (!P->Launch(P->fluxKernel, static_cast<size_t>(cells), "launching the flux kernel"))
  {
    return false;
  }
  // One blocking read for all three planes: the per-entry flux stays resident, which is
  // what makes this cheaper than uploading a host-built one, and the sums are all the
  // host needs back.
  // One blocking read for all three planes, in float: the host stores the outflow as
  // float anyway (that is what the Courant step and the advection loop use), and the two
  // sums only feed the divergence report, so there is nothing to gain from doubles --
  // while the transfer is the dominant cost of the whole rebuild.
  if (!P->Check(P->loader.EnqueueReadBuffer(P->queue, P->sumsBuffer, CL_TRUE, 0,
                 static_cast<size_t>(cells) * 3 * sizeof(float), sums, 0, nullptr, nullptr),
        "reading back the per-cell flux sums"))
  {
    return false;
  }
  // Advect refuses to run until a flux has been uploaded; the kernel just wrote it.
  P->fluxEntries = P->entries;
  return true;
}

bool DyeGpuBackend::Advect(double dt)
{
  if (!P->topologyValid || !P->advectKernel || P->fluxEntries != P->entries || !P->current ||
    !P->next)
  {
    return P->Fail("the flux has not been uploaded for this topology");
  }
  const int cells = static_cast<int>(P->cells);
  P->loader.SetKernelArg(P->advectKernel, 0, sizeof(cl_handle), &P->next);
  P->loader.SetKernelArg(P->advectKernel, 1, sizeof(cl_handle), &P->current);
  P->loader.SetKernelArg(P->advectKernel, 2, sizeof(cl_handle), &P->fluxBuffer);
  P->loader.SetKernelArg(P->advectKernel, 3, sizeof(cl_handle), &P->neighbourBuffer);
  P->loader.SetKernelArg(P->advectKernel, 4, sizeof(cl_handle), &P->offsetBuffer);
  P->loader.SetKernelArg(P->advectKernel, 5, sizeof(cl_handle), &P->volumeBuffer);
  P->loader.SetKernelArg(P->advectKernel, 6, sizeof(double), &dt);
  P->loader.SetKernelArg(P->advectKernel, 7, sizeof(int), &cells);
  if (!P->Launch(P->advectKernel, static_cast<size_t>(cells), "launching the advect kernel"))
  {
    return false;
  }
  // The launch captured the handles, so swapping them here only changes what the
  // next substep reads: the queue stays busy and no finish is needed.
  std::swap(P->current, P->next);
  return true;
}

bool DyeGpuBackend::Inject(double increment)
{
  if (!P->injectKernel)
  {
    return P->Fail("the injection kernel is not initialised");
  }
  if (!P->sourceBuffer || P->sourceCount <= 0)
  {
    return true;
  }
  const int count = static_cast<int>(P->sourceCount);
  P->loader.SetKernelArg(P->injectKernel, 0, sizeof(cl_handle), &P->current);
  P->loader.SetKernelArg(P->injectKernel, 1, sizeof(cl_handle), &P->sourceBuffer);
  P->loader.SetKernelArg(P->injectKernel, 2, sizeof(int), &count);
  P->loader.SetKernelArg(P->injectKernel, 3, sizeof(double), &increment);
  return P->Launch(P->injectKernel, static_cast<size_t>(count), "launching the inject kernel");
}

void DyeGpuBackend::Release()
{
  P->ReleaseBuffers();
}

const std::string& DyeGpuBackend::LastError() const
{
  return P->error;
}

}
