#include "vtkCGALSkeletonExtraction.h"
#include "vtkCGALHelper.h"
#include "SkeletonTestMeshes.h"

#include <CGAL/Random.h>
#include <CGAL/Polygon_mesh_processing/connected_components.h>
#include <vtkXMLPolyDataReader.h>
#include <vtkXMLPolyDataWriter.h>

#include <chrono>
#include <iomanip>
#include <iostream>
#include <stdexcept>
#include <string>

int main(int argc, char** argv)
{
  try
  {
    if (argc < 3)
      throw std::runtime_error("usage: TestSkeleton{Baseline,Optimized} case output.vtp [resolution]");
    const std::string name = argv[1];
    const int resolution = argc > 3 ? std::stoi(argv[3]) : 64;
    vtkSmartPointer<vtkPolyData> input;
    if (name == "tube" || name == "bent")
      input = SkeletonTube(resolution, resolution / 2, name == "bent");
    else if (name == "branch")
      input = SkeletonBranch(resolution);
    else
    {
      vtkNew<vtkXMLPolyDataReader> reader;
      reader->SetFileName(argv[1]);
      reader->Update();
      input = reader->GetOutput();
    }
    // Check preconditions outside timing. Never repair/decimate an input here.
    vtkCGALHelper::Vespa_surface surface;
    if (!vtkCGALHelper::toCGAL(input, &surface) || !CGAL::is_closed(surface.surface) ||
        !CGAL::is_triangle_mesh(surface.surface))
      throw std::runtime_error("benchmark input must be a closed triangle mesh");
    auto component = surface.surface.add_property_map<CGAL_Surface::Face_index, std::size_t>("f:component").first;
    if (CGAL::Polygon_mesh_processing::connected_components(surface.surface, component) != 1)
      throw std::runtime_error("benchmark input must have exactly one component");
    // New filter and fixed random state for every process. All parameters retain
    // constructor defaults, including MinEdgeLength=0 and AppendCapEndpoints=false.
    CGAL::get_default_random() = CGAL::Random(1729);
    vtkNew<vtkCGALSkeletonExtraction> filter;
    filter->SetInputData(input);
    std::cout << "BEGIN case=" << name << " points=" << input->GetNumberOfPoints()
              << " faces=" << input->GetNumberOfPolys() << std::endl;
    const auto start = std::chrono::steady_clock::now();
    filter->Update();
    const double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
    auto* output = filter->GetOutput();
    if (output->GetNumberOfPoints() == 0 || output->GetNumberOfLines() == 0)
      throw std::runtime_error("extraction produced no skeleton lines");
    vtkNew<vtkXMLPolyDataWriter> writer;
    writer->SetFileName(argv[2]);
    writer->SetInputData(output);
    writer->SetDataModeToAscii();
    if (!writer->Write())
      throw std::runtime_error("failed to save output");
    std::cout << std::setprecision(17) << "RESULT seconds=" << seconds
              << " points=" << output->GetNumberOfPoints() << " lines=" << output->GetNumberOfLines() << '\n';
    return EXIT_SUCCESS;
  }
  catch (const std::exception& e)
  {
    std::cerr << e.what() << '\n';
    return EXIT_FAILURE;
  }
}
