#ifndef vtkSHYXRemeshSizingCache_h
#define vtkSHYXRemeshSizingCache_h

#include "vtkCGALHelper.h"
#include <vtkPolyData.h>
#include <vtkSmartPointer.h>
#include <vtkWeakPointer.h>
#include <array>
#include <memory>
#include <string>
#include <vector>

// One immutable input conversion and one raw ICC result per filter instance.
// Size controls are deliberately absent from the key: they do not change ICC.
// No cache is shared between the pipeline and a background preview worker.
class vtkSHYXRemeshSizingCache
{
public:
  bool Matches(vtkPolyData* input, const std::string& options) const
  {
    return this->Input == input && this->InputTime == input->GetMTime() &&
      this->Options == options && this->Geometry;
  }

  void Store(vtkPolyData* input, const std::string& options,
    const vtkCGALHelper::Vespa_surface& mesh, const std::vector<Graph_Faces>& cellToFace = {})
  {
    this->Input = input;
    this->InputTime = input->GetMTime();
    this->Options = options;
    this->Geometry = std::make_unique<CGAL_Surface>(mesh.surface);
    this->CellToFace = cellToFace;
    this->CurvatureValid = false;
    this->Curvatures.clear();
  }

  void Restore(vtkCGALHelper::Vespa_surface& mesh) const
  {
    mesh.surface = *this->Geometry;
    // Surface_mesh assignment replaces property storage; reacquire the handle.
    mesh.coords = get(CGAL::vertex_point, mesh.surface);
  }

  bool HasCurvatures(int rings, double radius, const std::vector<Graph_Faces>& targets,
    const std::vector<char>& mask) const
  {
    return this->CurvatureValid && this->Rings == rings && this->Radius == radius &&
      this->Targets == targets && this->Mask == mask;
  }

  template <typename Map>
  void StoreCurvatures(const CGAL_Surface& mesh, Map map, int rings, double radius,
    const std::vector<Graph_Faces>& targets, const std::vector<char>& mask)
  {
    this->Curvatures.resize(mesh.num_vertices());
    for (auto v : mesh.vertices())
      this->Curvatures[v.idx()] = get(map, v);
    this->Rings = rings;
    this->Radius = radius;
    this->Targets = targets;
    this->Mask = mask;
    this->CurvatureValid = true;
    ++this->CurvatureBuildCount;
  }

  template <typename Map> void RestoreCurvatures(const CGAL_Surface& mesh, Map map) const
  {
    for (auto v : mesh.vertices())
      put(map, v, this->Curvatures[v.idx()]);
  }

  vtkSmartPointer<vtkPolyData> Patch;
  std::vector<Graph_Faces> CellToFace;
  unsigned long CurvatureBuildCount = 0;

private:
  vtkWeakPointer<vtkPolyData> Input;
  vtkMTimeType InputTime = 0;
  std::string Options;
  std::unique_ptr<CGAL_Surface> Geometry;
  std::vector<std::array<double, 2>> Curvatures;
  bool CurvatureValid = false;
  int Rings = 0;
  double Radius = 0;
  std::vector<Graph_Faces> Targets;
  std::vector<char> Mask;
};
#endif
