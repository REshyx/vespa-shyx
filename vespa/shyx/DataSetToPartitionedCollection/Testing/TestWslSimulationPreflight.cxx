#include "ExodusTestSupport.h"
#include "vtkSHYXPartitionedCollectionWslSimulation.h"

#include <vtkDummyController.h>
#include <vtkIntArray.h>
#include <vtkMultiProcessController.h>
#include <vtkXMLDataElement.h>
#include <vtkXMLUtilities.h>

#include <cstring>
#include <algorithm>
#include <cctype>
#include <filesystem>
#include <iostream>

namespace
{
void RejectBeforeIO(vtkPartitionedDataSetCollection* input, const std::filesystem::path& directory)
{
  Require(!std::filesystem::exists(directory), "Preflight test path already exists");
  vtkNew<vtkSHYXPartitionedCollectionWslSimulation> simulation;
  simulation->SetInputDataObject(input);
  simulation->SetRunScript(0);
  simulation->SetWorkDirectory(directory.string().c_str());
  ErrorObserver observer;
  observer.Observe(simulation);
  simulation->Update();
  Require(observer.Errors > 0 && observer.LastError.find("preflight") != std::string::npos,
    "Invalid Exodus input was not rejected by preflight");
  Require(
    !std::filesystem::exists(directory), "Preflight created a directory before rejecting input");
}
}

int main(int argc, char** argv)
{
  try
  {
    Require(argc >= 3, "Expected artifact output directory and XML file");
    vtkNew<vtkDummyController> controller;
    vtkMultiProcessController::SetGlobalController(controller);
    const std::filesystem::path directory(argv[1]);
    auto                        good        = Convert(Fixture({ VTK_HEXAHEDRON }));
    auto                        unsupported = Convert(Fixture({ VTK_POLYHEDRON }), false);
    RejectBeforeIO(unsupported, directory / "reject-unsupported");
    // Do not rely solely on the compatibility marker: reject manually composed unsupported cells
    // too.
    unsupported->GetFieldData()->RemoveArray("SHYXExodusCompatible");
    RejectBeforeIO(unsupported, directory / "reject-unsupported-unmarked");
    auto broken = vtkSmartPointer<vtkPartitionedDataSetCollection>::New();
    broken->DeepCopy(good);
    const auto sideIndices = Indices(broken, "side_sets");
    auto*      side =
      vtkDataSet::SafeDownCast(broken->GetPartitionedDataSet(sideIndices[0])->GetPartition(0));
    auto* ids = vtkIntArray::SafeDownCast(side->GetCellData()->GetArray("element_side"));
    ids->SetTypedComponent(0, 1, 99);
    RejectBeforeIO(broken, directory / "reject-side-number");
    ids->SetTypedComponent(0, 1, 1);
    ids->SetTypedComponent(0, 0, 9999);
    RejectBeforeIO(broken, directory / "reject-element-id");
    side->GetCellData()->RemoveArray("element_side");
    RejectBeforeIO(broken, directory / "reject-missing-sides");

    // This path contains no 'wsl' marker, RunScript is off, and result=input: no WSL process is
    // launched.
    vtkNew<vtkSHYXPartitionedCollectionWslSimulation> local;
    ErrorObserver                                     errors;
    errors.Observe(local);
    local->SetInputDataObject(good);
    local->SetRunScript(0);
    const std::string localPath = (directory / "local-roundtrip").string();
    std::string lowerPath = localPath;
    std::transform(lowerPath.begin(), lowerPath.end(), lowerPath.begin(),
      [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    Require(lowerPath.find("wsl") == std::string::npos,
      "Local regression output path must not contain a WSL marker");
    local->SetWorkDirectory(localPath.c_str());
    local->SetResultExoFileName("input.exo");
    local->Update();
    Require(errors.Errors == 0, "Local write/read failed: " + errors.LastError);
    auto* result = vtkPartitionedDataSetCollection::SafeDownCast(local->GetOutputDataObject(0));
    Require(
      result && !Indices(result, "element_blocks").empty() && !Indices(result, "side_sets").empty(),
      "Local write/read omitted elements or side sets");

    vtkSmartPointer<vtkXMLDataElement> xml;
    xml.TakeReference(vtkXMLUtilities::ReadElementFromFile(argv[2]));
    Require(xml != nullptr, "Cannot parse simulation XML");
    auto*       proxy      = xml->GetNestedElement(0)->GetNestedElement(0);
    const char* xmlDefault = nullptr;
    for (int i = 0; i < proxy->GetNumberOfNestedElements(); ++i)
    {
      auto*       property = proxy->GetNestedElement(i);
      const char* name     = property->GetAttribute("name");
      if (name && std::strcmp(name, "WorkDirectory") == 0)
        xmlDefault = property->GetAttribute("default_values");
    }
    vtkNew<vtkSHYXPartitionedCollectionWslSimulation> defaults;
    Require(xmlDefault && std::strcmp(xmlDefault, defaults->GetWorkDirectory()) == 0,
      "XML WorkDirectory does not equal the actual C++ constructor default");
    Require(std::strcmp(xmlDefault, "\\\\wsl.localhost\\Ubuntu-24.04\\home\\shyx\\Test") == 0,
      "UNC default contains extra literal backslashes");
    std::cout << "PASS preflight: unsupported/invalid/missing sides rejected before I/O; "
                 "local Exodus write/read succeeded; VTK-parsed XML default equals C++ default\n";
    vtkMultiProcessController::SetGlobalController(nullptr);
    return EXIT_SUCCESS;
  }
  catch (const std::exception& e)
  {
    std::cerr << "FAIL: " << e.what() << '\n';
    return EXIT_FAILURE;
  }
}
