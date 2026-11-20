#include "vtkSHYXClebschMapFilter.h"
#include "vtkSHYXDensityBasedSampler.h"

#include <vtkDataArray.h>
#include <vtkDataSetTriangleFilter.h>
#include <vtkDoubleArray.h>
#include <vtkImageData.h>
#include <vtkNew.h>
#include <vtkPointData.h>
#include <vtkPolyData.h>
#include <vtkSMPTools.h>
#include <vtkSmartPointer.h>
#include <vtkUnstructuredGrid.h>

#include <cmath>
#include <cstdint>
#include <cstring>
#include <cstdlib>
#include <iostream>

namespace
{
vtkSmartPointer<vtkUnstructuredGrid> Mesh()
{
  vtkNew<vtkImageData> image;
  image->SetDimensions(6, 6, 6);
  image->SetSpacing(0.2, 0.2, 0.2);
  vtkNew<vtkDoubleArray> density;
  density->SetName("Density");
  density->SetNumberOfTuples(image->GetNumberOfPoints());
  density->Fill(0.5);
  image->GetPointData()->AddArray(density);
  vtkNew<vtkDoubleArray> velocity;
  velocity->SetName("Velocity");
  velocity->SetNumberOfComponents(3);
  velocity->SetNumberOfTuples(image->GetNumberOfPoints());
  for (vtkIdType i = 0; i < image->GetNumberOfPoints(); ++i)
  {
    double p[3];
    image->GetPoint(i, p);
    density->SetValue(i, p[0]);
    velocity->SetTuple3(i, 0.1 + p[1] * 0.1, -p[0] * 0.1, 0.05);
  }
  image->GetPointData()->SetVectors(velocity);
  vtkNew<vtkDataSetTriangleFilter> triangulate;
  triangulate->SetInputData(image);
  triangulate->Update();
  auto result = vtkSmartPointer<vtkUnstructuredGrid>::New();
  result->DeepCopy(triangulate->GetOutput());
  return result;
}

std::uint64_t HashDouble(std::uint64_t h, double value)
{
  std::uint64_t bits;
  std::memcpy(&bits, &value, sizeof(bits));
  for (int i = 0; i < 8; ++i)
  {
    h = (h ^ ((bits >> (i * 8)) & 255)) * UINT64_C(1099511628211);
  }
  return h;
}

std::uint64_t PointHash(vtkPolyData* data)
{
  std::uint64_t h = UINT64_C(1469598103934665603);
  for (vtkIdType i = 0; i < data->GetNumberOfPoints(); ++i)
  {
    double p[3];
    data->GetPoint(i, p);
    for (double value : p) h = HashDouble(h, value);
  }
  return h;
}

std::uint64_t ArrayHash(vtkDataArray* data)
{
  std::uint64_t h = UINT64_C(1469598103934665603);
  for (vtkIdType i = 0; i < data->GetNumberOfTuples(); ++i)
    for (int c = 0; c < data->GetNumberOfComponents(); ++c)
      h = HashDouble(h, data->GetComponent(i, c));
  return h;
}

vtkSmartPointer<vtkPolyData> Sample(vtkUnstructuredGrid* mesh, int seed, bool uniform)
{
  vtkNew<vtkSHYXDensityBasedSampler> sampler;
  sampler->SetInputData(mesh);
  sampler->SetPreSampleCount(12000);
  sampler->SetDensityArrayName(uniform ? "(Uniform)" : "Density");
  sampler->SetSeed(seed);
  sampler->Update();
  auto result = vtkSmartPointer<vtkPolyData>::New();
  result->DeepCopy(sampler->GetOutput());
  return result;
}

vtkSmartPointer<vtkDoubleArray> Clebsch(vtkUnstructuredGrid* mesh, int seed)
{
  vtkNew<vtkSHYXClebschMapFilter> filter;
  filter->SetInputData(mesh);
  filter->SetAutoHbar(false);
  filter->SetHbar(0.5);
  filter->SetDeltaT(0.1);
  filter->SetMaxIterations(2);
  filter->SetOuterLoops(2);
  filter->SetRandomSeed(seed);
  filter->SetUseMKL(false);
  filter->Update();
  auto* array = filter->GetOutput()->GetPointData()->GetArray("Clebsch_Psi_S3");
  if (!array) return nullptr;
  auto result = vtkSmartPointer<vtkDoubleArray>::New();
  result->DeepCopy(array);
  return result;
}
}

int main(int argc, char** argv)
{
  const int threads = argc > 1 ? std::atoi(argv[1]) : 1;
  vtkSMPTools::Initialize(threads);
  if (vtkSMPTools::GetEstimatedNumberOfThreads() != threads)
  {
    std::cerr << "Requested SMP thread count was not applied: " << threads << '\n';
    return 1;
  }
  std::cout << "SMP_CONFIG backend=" << vtkSMPTools::GetBackend()
            << " threads=" << vtkSMPTools::GetEstimatedNumberOfThreads() << '\n';
  auto mesh = Mesh();
  auto uniform = Sample(mesh, 17, true);
  auto sampled1 = Sample(mesh, 17, false);
  auto sampledRepeat = Sample(mesh, 17, false);
  auto different = Sample(mesh, 18, false);
  const auto n = sampled1->GetNumberOfPoints();
  if (n < uniform->GetNumberOfPoints() * 0.35 || n > uniform->GetNumberOfPoints() * 0.65 ||
      n != sampledRepeat->GetNumberOfPoints() || PointHash(sampled1) != PointHash(sampledRepeat) ||
      PointHash(sampled1) == PointHash(different))
  {
    std::cerr << "Density sample probability, seed, or thread-count regression\n";
    return 1;
  }
  vtkNew<vtkUnstructuredGrid> constantMesh;
  constantMesh->DeepCopy(mesh);
  constantMesh->GetPointData()->GetArray("Density")->FillComponent(0, 0.5);
  auto constant1 = Sample(constantMesh, 17, false);
  auto constantRepeat = Sample(constantMesh, 17, false);
  if (constant1->GetNumberOfPoints() < uniform->GetNumberOfPoints() * 0.35 ||
      constant1->GetNumberOfPoints() > uniform->GetNumberOfPoints() * 0.65 ||
      PointHash(constant1) != PointHash(constantRepeat))
  {
    std::cerr << "Constant-density probability or ordering regression\n";
    return 1;
  }
  auto psi1 = Clebsch(mesh, -7);
  auto psiRepeat = Clebsch(mesh, -7);
  auto otherPsi = Clebsch(mesh, 5);
  if (!psi1 || !psiRepeat || !otherPsi || ArrayHash(psi1) != ArrayHash(psiRepeat) ||
      ArrayHash(psi1) == ArrayHash(otherPsi))
  {
    std::cerr << "Clebsch seed or thread-count regression\n";
    return 1;
  }
  for (vtkIdType i = 0; i < psi1->GetNumberOfTuples(); ++i)
  {
    double norm = 0;
    for (int c = 0; c < 4; ++c)
    {
      const double value = psi1->GetComponent(i, c);
      if (!std::isfinite(value)) return 1;
      norm += value * value;
    }
    if (std::abs(norm - 1.0) > 1e-12) return 1;
  }
  if (mesh->GetPointData()->GetArray("Clebsch_Psi_S3")) return 1;
  std::cout << "RESULT density_count=" << n << " density_hash=" << PointHash(sampled1)
            << " constant_hash=" << PointHash(constant1) << " psi_hash=" << ArrayHash(psi1) << '\n';
  return 0;
}
