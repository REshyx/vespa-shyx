#include "vtkCGALVesselEndClipper.h"

#include "vtkCGALHelper.h"

#include <CGAL/Polygon_mesh_processing/border.h>
#include <CGAL/Polygon_mesh_processing/triangulate_hole.h>

#include <boost/graph/graph_traits.hpp>
#include <boost/property_map/property_map.hpp>

#include <vtkAppendPolyData.h>
#include <vtkCellArray.h>
#include <vtkCellData.h>
#include <vtkCleanPolyData.h>
#include <vtkClipPolyData.h>
#include <vtkDemandDrivenPipeline.h>
#include <vtkDoubleArray.h>
#include <vtkInformation.h>
#include <vtkInformationVector.h>
#include <vtkIdList.h>
#include <vtkIntArray.h>
#include <vtkNew.h>
#include <vtkObjectFactory.h>
#include <vtkPlane.h>
#include <vtkPointData.h>
#include <vtkPointLocator.h>
#include <vtkPoints.h>
#include <vtkPolyDataConnectivityFilter.h>
#include <vtkPolygon.h>
#include <vtkSmartPointer.h>
#include <vtkTriangleFilter.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <exception>
#include <future>
#include <iterator>
#include <limits>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

vtkStandardNewMacro(vtkCGALVesselEndClipper);

namespace
{
int EndpointIdFromSelectionName(const char* name)
{
    int id = 0;
    if (!name || std::sscanf(name, "Endpoint %d", &id) != 1 || id < 1)
    {
        return -1;
    }
    return id;
}

int ClampTangentDepth(int depth)
{
    if (depth < 1)
    {
        return 1;
    }
    if (depth > 10)
    {
        return 10;
    }
    return depth;
}
}

//------------------------------------------------------------------------------
vtkCGALVesselEndClipper::vtkCGALVesselEndClipper()
{
    this->SetNumberOfInputPorts(2);
    this->SetNumberOfOutputPorts(2);
    this->EndpointSelection = vtkSmartPointer<vtkDataArraySelection>::New();
}

//------------------------------------------------------------------------------
vtkCGALVesselEndClipper::~vtkCGALVesselEndClipper()
{
    this->SetInteractiveCutPackedString(nullptr);
    this->SetOutputMessageNoModified(nullptr);
    this->SetTangentDepthScanResultNoModified(nullptr);
}

//------------------------------------------------------------------------------
int vtkCGALVesselEndClipper::FillOutputPortInformation(int port, vtkInformation* info)
{
    if (port == 0 || port == 1)
    {
        info->Set(vtkDataObject::DATA_TYPE_NAME(), "vtkPolyData");
        return 1;
    }
    return 0;
}

//------------------------------------------------------------------------------
void vtkCGALVesselEndClipper::PrintSelf(ostream& os, vtkIndent indent)
{
    os << indent << "ClipOffset: " << this->ClipOffset << std::endl;
    os << indent << "EndpointClipOffsets:";
    const int nOffsets = this->GetNumberOfEndpointClipOffsets();
    if (nOffsets == 0)
    {
        os << " (none)" << std::endl;
    }
    else
    {
        os << std::endl;
        for (int i = 0; i < nOffsets; ++i)
        {
            os << indent << "  Endpoint "
               << this->EndpointClipOffsetPacked[static_cast<std::size_t>(2 * i)] << " -> "
               << this->EndpointClipOffsetPacked[static_cast<std::size_t>(2 * i + 1)] << std::endl;
        }
    }
    os << indent << "MinBranchLength: " << this->MinBranchLength << std::endl;
    os << indent << "TangentDepth: " << this->TangentDepth << std::endl;
    os << indent << "EndpointTangentDepths:";
    const int nDepths = this->GetNumberOfEndpointTangentDepths();
    if (nDepths == 0)
    {
        os << " (none)" << std::endl;
    }
    else
    {
        os << std::endl;
        for (int i = 0; i < nDepths; ++i)
        {
            os << indent << "  Endpoint " << this->EndpointTangentDepthPacked[static_cast<size_t>(2 * i)]
               << " -> " << this->EndpointTangentDepthPacked[static_cast<size_t>(2 * i + 1)] << std::endl;
        }
    }
    os << indent << "CapEndpoints: " << this->CapEndpoints << std::endl;
    os << indent << "FairingContinuity: " << this->FairingContinuity << std::endl;
    os << indent << "UseInteractiveCutPlanes: " << (this->UseInteractiveCutPlanes ? 1 : 0) << std::endl;
    os << indent << "InteractiveCutPackedString: "
       << (this->InteractiveCutPackedString ? this->InteractiveCutPackedString : "") << std::endl;
    os << indent << "OutputMessage: "
       << (this->OutputMessage ? this->OutputMessage : "") << std::endl;
    os << indent << "UpdateCount: " << this->UpdateCount << std::endl;
    this->Superclass::PrintSelf(os, indent);
}

//------------------------------------------------------------------------------
void vtkCGALVesselEndClipper::SetOutputMessageNoModified(const char* msg)
{
    if ((this->OutputMessage == nullptr && (msg == nullptr || msg[0] == '\0')) ||
        (this->OutputMessage && msg && std::strcmp(this->OutputMessage, msg) == 0))
    {
        return;
    }
    delete[] this->OutputMessage;
    this->OutputMessage = nullptr;
    if (msg && msg[0] != '\0')
    {
        const size_t n = std::strlen(msg) + 1;
        this->OutputMessage = new char[n];
        std::memcpy(this->OutputMessage, msg, n);
    }
}

//------------------------------------------------------------------------------
void vtkCGALVesselEndClipper::SetTangentDepthScanResultNoModified(const char* msg)
{
    if ((this->TangentDepthScanResult == nullptr && (msg == nullptr || msg[0] == '\0')) ||
        (this->TangentDepthScanResult && msg && std::strcmp(this->TangentDepthScanResult, msg) == 0))
    {
        return;
    }
    delete[] this->TangentDepthScanResult;
    this->TangentDepthScanResult = nullptr;
    if (msg && msg[0] != '\0')
    {
        const size_t n = std::strlen(msg) + 1;
        this->TangentDepthScanResult = new char[n];
        std::memcpy(this->TangentDepthScanResult, msg, n);
    }
}

//------------------------------------------------------------------------------
void vtkCGALVesselEndClipper::LogUpdateReasonAtRequestData(
    vtkPolyData* vesselMesh, vtkPolyData* centerline, vtkPolyData* existingOutput)
{
    ++this->UpdateCount;

    const vtkMTimeType filterMTime = this->Superclass::GetMTime();
    const vtkMTimeType filterMTimeWithSelection = this->GetMTime();
    const vtkMTimeType epSelMTime =
        this->EndpointSelection ? this->EndpointSelection->GetMTime() : 0;
    // Selection MTime bumps already absorbed by the previous in-RequestData
    // sync are self-inflicted; only genuine user edits should be reported as a
    // trigger reason here.
    const vtkMTimeType epSelMTimeEffective =
        (epSelMTime > this->AbsorbedSelectionMTime) ? epSelMTime : 0;
    const vtkMTimeType in0MTime = vesselMesh ? vesselMesh->GetMTime() : 0;
    const vtkMTimeType in1MTime = centerline ? centerline->GetMTime() : 0;
    const vtkMTimeType outMTime = existingOutput ? existingOutput->GetMTime() : 0;

    std::ostringstream oss;
    oss << "[SHYXVesselEndClipper] RequestData #" << this->UpdateCount << " | ";

    bool anyReason = false;
    auto appendReason = [&](const char* text) {
        if (anyReason)
        {
            oss << "; ";
        }
        oss << text;
        anyReason = true;
    };

    if (this->UpdateCount == 1)
    {
        appendReason("first execution");
    }

    if (this->UpdateCount > 1)
    {
        if (in0MTime > this->LastLoggedInput0MTime)
        {
            appendReason("input port 0 (vessel mesh) MTime increased");
        }
        if (in1MTime > this->LastLoggedInput1MTime)
        {
            appendReason("input port 1 (centerline) MTime increased");
        }
        if (filterMTime > this->LastLoggedFilterParamsMTime)
        {
            appendReason("filter parameter MTime increased (ClipOffset/EndpointClipOffsets/"
                        "MinBranchLength/TangentDepth/EndpointTangentDepths/CapEndpoints/"
                        "FairingContinuity/InteractiveCut/UpdateAttributes)");
        }
        if (epSelMTimeEffective > this->LastLoggedEndpointSelectionMTime)
        {
            appendReason("EndpointSelection MTime increased (endpoint checkboxes changed)");
        }
        if (in0MTime == this->LastLoggedInput0MTime && in1MTime == this->LastLoggedInput1MTime &&
            filterMTimeWithSelection == this->LastLoggedFilterFullMTime &&
            epSelMTimeEffective == this->LastLoggedEndpointSelectionMTime)
        {
            appendReason(
                "downstream pipeline refresh / forced REQUEST_DATA (inputs & filter unchanged "
                "since last RequestData)");
        }
    }

    if (!existingOutput || existingOutput->GetNumberOfPoints() == 0)
    {
        appendReason("output port 0 empty or missing (initial or invalidated)");
    }

    if (!anyReason)
    {
        oss << "unknown trigger (compare MTimes below)";
    }

    oss << " | MTime filter=" << filterMTime << " filter+selection=" << filterMTimeWithSelection
        << " EndpointSelection=" << epSelMTime << " (absorbed=" << this->AbsorbedSelectionMTime
        << ")" << " in0=" << in0MTime << " in1=" << in1MTime
        << " out0=" << outMTime << " | prev in0=" << this->LastLoggedInput0MTime
        << " prev in1=" << this->LastLoggedInput1MTime
        << " prev filterParams=" << this->LastLoggedFilterParamsMTime
        << " prev filterFull=" << this->LastLoggedFilterFullMTime
        << " prev EndpointSelection=" << this->LastLoggedEndpointSelectionMTime
        << " prev out0=" << this->LastLoggedOutputMTime;

    this->SetOutputMessageNoModified(oss.str().c_str());

    this->LastLoggedInput0MTime = in0MTime;
    this->LastLoggedInput1MTime = in1MTime;
    this->LastLoggedFilterParamsMTime = filterMTime;
    this->LastLoggedFilterFullMTime = filterMTimeWithSelection;
    this->LastLoggedEndpointSelectionMTime = epSelMTimeEffective;
    this->LastLoggedOutputMTime = outMTime;
}

//------------------------------------------------------------------------------
int vtkCGALVesselEndClipper::ProcessRequest(
    vtkInformation* request, vtkInformationVector** inputVector, vtkInformationVector* outputVector)
{
    if (request->Has(vtkDemandDrivenPipeline::REQUEST_DATA()))
    {
        vtkPolyData* vesselMesh = vtkPolyData::GetData(inputVector[0], 0);
        vtkPolyData* centerline = vtkPolyData::GetData(inputVector[1], 0);
        vtkPolyData* existingOutput = vtkPolyData::GetData(outputVector, 0);
        this->LogUpdateReasonAtRequestData(vesselMesh, centerline, existingOutput);
    }
    return this->Superclass::ProcessRequest(request, inputVector, outputVector);
}

//------------------------------------------------------------------------------
void vtkCGALVesselEndClipper::SetUseInteractiveCutPlanes(bool flag)
{
    if (this->UseInteractiveCutPlanes == flag)
    {
        return;
    }
    this->UseInteractiveCutPlanes = flag;
    // Intentionally no Modified(): ParaView UI visibility only; must not invalidate the
    // pipeline or re-run clipping when toggling Show interactive cut planes + Apply.
}

//------------------------------------------------------------------------------
void vtkCGALVesselEndClipper::SetCenterlineConnection(vtkAlgorithmOutput* algOutput)
{
    this->SetInputConnection(1, algOutput);
}

//------------------------------------------------------------------------------
void vtkCGALVesselEndClipper::SetNumberOfEndpointTangentDepths(int n)
{
    if (n < 0)
    {
        n = 0;
    }
    const std::size_t want = static_cast<std::size_t>(n) * 2;
    if (this->EndpointTangentDepthPacked.size() == want)
    {
        return;
    }
    this->EndpointTangentDepthPacked.resize(want, 0);
    this->Modified();
}

//------------------------------------------------------------------------------
void vtkCGALVesselEndClipper::SetEndpointTangentDepth(int index, int endpointId, int depth)
{
    if (index < 0 || endpointId < 1)
    {
        return;
    }
    depth = ClampTangentDepth(depth);
    if (index >= this->GetNumberOfEndpointTangentDepths())
    {
        this->SetNumberOfEndpointTangentDepths(index + 1);
    }
    const std::size_t base = static_cast<std::size_t>(index) * 2;
    if (this->EndpointTangentDepthPacked[base] == endpointId &&
        this->EndpointTangentDepthPacked[base + 1] == depth)
    {
        return;
    }
    this->EndpointTangentDepthPacked[base]     = endpointId;
    this->EndpointTangentDepthPacked[base + 1] = depth;
    this->Modified();
}

//------------------------------------------------------------------------------
int vtkCGALVesselEndClipper::GetNumberOfEndpointTangentDepths() const
{
    return static_cast<int>(this->EndpointTangentDepthPacked.size() / 2);
}

//------------------------------------------------------------------------------
int vtkCGALVesselEndClipper::TangentDepthForEndpoint(int endpointId) const
{
    const int n = this->GetNumberOfEndpointTangentDepths();
    for (int i = n - 1; i >= 0; --i)
    {
        if (this->EndpointTangentDepthPacked[static_cast<std::size_t>(2 * i)] == endpointId)
        {
            return ClampTangentDepth(
                this->EndpointTangentDepthPacked[static_cast<std::size_t>(2 * i + 1)]);
        }
    }
    return ClampTangentDepth(this->TangentDepth);
}

//------------------------------------------------------------------------------
void vtkCGALVesselEndClipper::SetNumberOfEndpointClipOffsets(int n)
{
    if (n < 0)
    {
        n = 0;
    }
    const std::size_t want = static_cast<std::size_t>(n) * 2;
    if (this->EndpointClipOffsetPacked.size() == want)
    {
        return;
    }
    this->EndpointClipOffsetPacked.resize(want, 0.0);
    this->Modified();
}

//------------------------------------------------------------------------------
void vtkCGALVesselEndClipper::SetEndpointClipOffset(int index, double endpointId, double offset)
{
    if (index < 0 || !std::isfinite(endpointId) || !std::isfinite(offset))
    {
        return;
    }
    const int id = static_cast<int>(std::lround(endpointId));
    if (id < 1)
    {
        return;
    }
    if (index >= this->GetNumberOfEndpointClipOffsets())
    {
        this->SetNumberOfEndpointClipOffsets(index + 1);
    }
    const std::size_t base = static_cast<std::size_t>(index) * 2;
    if (this->EndpointClipOffsetPacked[base] == static_cast<double>(id) &&
        this->EndpointClipOffsetPacked[base + 1] == offset)
    {
        return;
    }
    this->EndpointClipOffsetPacked[base]     = static_cast<double>(id);
    this->EndpointClipOffsetPacked[base + 1] = offset;
    this->Modified();
}

//------------------------------------------------------------------------------
int vtkCGALVesselEndClipper::GetNumberOfEndpointClipOffsets() const
{
    return static_cast<int>(this->EndpointClipOffsetPacked.size() / 2);
}

//------------------------------------------------------------------------------
double vtkCGALVesselEndClipper::ClipOffsetForEndpoint(int endpointId) const
{
    const int n = this->GetNumberOfEndpointClipOffsets();
    for (int i = n - 1; i >= 0; --i)
    {
        const int id = static_cast<int>(std::lround(
            this->EndpointClipOffsetPacked[static_cast<std::size_t>(2 * i)]));
        if (id == endpointId)
        {
            return this->EndpointClipOffsetPacked[static_cast<std::size_t>(2 * i + 1)];
        }
    }
    return this->ClipOffset;
}

//------------------------------------------------------------------------------
vtkDataArraySelection* vtkCGALVesselEndClipper::GetEndpointSelection()
{
    return this->EndpointSelection;
}

//------------------------------------------------------------------------------
vtkMTimeType vtkCGALVesselEndClipper::GetEndpointSelectionEditMTime()
{
    if (!this->EndpointSelection)
    {
        return 0;
    }
    const vtkMTimeType selTime = this->EndpointSelection->GetMTime();
    // Changes up to the absorbed baseline came from our own endpoint sync.
    return (selTime > this->AbsorbedSelectionMTime) ? selTime : 0;
}

//------------------------------------------------------------------------------
vtkMTimeType vtkCGALVesselEndClipper::GetMTime()
{
    vtkMTimeType mTime = this->Superclass::GetMTime();
    // Ignore MTime bumps produced by our own endpoint sync inside RequestData
    // (see AbsorbedSelectionMTime). Real user toggles happen after that sync,
    // so they always land above the baseline.
    const vtkMTimeType selTime = this->GetEndpointSelectionEditMTime();
    if (selTime > 0)
    {
        mTime = std::max(mTime, selTime);
    }
    return mTime;
}

//------------------------------------------------------------------------------
// Arc length along the skeleton from |leafId| to the nearest node with degree != 2
// (bifurcation or opposite leaf on a branch without junctions).
static double ComputeBranchLengthFromLeaf(
    vtkIdType leafId, vtkPolyData* centerline, const std::vector<std::vector<vtkIdType>>& adjacency)
{
    if (!centerline || leafId < 0 || static_cast<size_t>(leafId) >= adjacency.size())
    {
        return 0.0;
    }
    if (adjacency[leafId].size() != 1)
    {
        return 0.0;
    }

    double      length  = 0.0;
    vtkIdType   current = leafId;
    vtkIdType   prev    = -1;
    double      pCurrent[3];
    centerline->GetPoint(current, pCurrent);

    while (true)
    {
        vtkIdType next = -1;
        for (vtkIdType neighbor : adjacency[current])
        {
            if (neighbor != prev)
            {
                next = neighbor;
                break;
            }
        }
        if (next < 0)
        {
            break;
        }

        double pNext[3];
        centerline->GetPoint(next, pNext);
        const double dx = pNext[0] - pCurrent[0];
        const double dy = pNext[1] - pCurrent[1];
        const double dz = pNext[2] - pCurrent[2];
        length += std::sqrt(dx * dx + dy * dy + dz * dz);

        const size_t degNext = adjacency[next].size();
        if (degNext != 2)
        {
            break;
        }

        prev    = current;
        current = next;
        pCurrent[0] = pNext[0];
        pCurrent[1] = pNext[1];
        pCurrent[2] = pNext[2];
    }

    return length;
}

//------------------------------------------------------------------------------
static bool ParseInteractivePacked(const char* s, std::vector<double>& out)
{
    out.clear();
    if (!s || !*s)
    {
        return false;
    }
    std::istringstream iss(s);
    double             v = 0.0;
    while (iss >> v)
    {
        out.push_back(v);
    }
    return !out.empty() && (out.size() % 6u) == 0u;
}

//------------------------------------------------------------------------------
static vtkSmartPointer<vtkPolyData> clipOneSide(
    vtkPolyData* input, vtkPlane* plane, bool keepPositive)
{
    vtkSmartPointer<vtkClipPolyData> clipper = vtkSmartPointer<vtkClipPolyData>::New();
    clipper->SetInputData(input);
    clipper->SetClipFunction(plane);
    clipper->SetValue(0.0);
    if (!keepPositive)
        clipper->InsideOutOn();
    clipper->Update();
    return clipper->GetOutput();
}

//------------------------------------------------------------------------------
static vtkSmartPointer<vtkPolyData> extractClosestComponent(
    vtkPolyData* input, const double pt[3])
{
    if (!input || input->GetNumberOfPoints() == 0)
        return nullptr;

    vtkSmartPointer<vtkPolyDataConnectivityFilter> conn =
        vtkSmartPointer<vtkPolyDataConnectivityFilter>::New();
    conn->SetInputData(input);
    conn->SetExtractionModeToClosestPointRegion();
    conn->SetClosestPoint(pt[0], pt[1], pt[2]);
    conn->Update();
    return conn->GetOutput();
}

//------------------------------------------------------------------------------
// Remove the connected component closest to |endPt| from |side|.
// Returns everything else (may be empty if there was only one component).
static vtkSmartPointer<vtkPolyData> removeClosestComponent(
    vtkPolyData* side, const double endPt[3])
{
    if (!side || side->GetNumberOfPoints() == 0)
        return vtkSmartPointer<vtkPolyData>::New();

    vtkSmartPointer<vtkPolyDataConnectivityFilter> allRegions =
        vtkSmartPointer<vtkPolyDataConnectivityFilter>::New();
    allRegions->SetInputData(side);
    allRegions->SetExtractionModeToAllRegions();
    allRegions->ColorRegionsOn();
    allRegions->Update();

    int nRegions = allRegions->GetNumberOfExtractedRegions();
    if (nRegions <= 1)
        return vtkSmartPointer<vtkPolyData>::New();

    // Identify which region is closest to the endpoint
    vtkSmartPointer<vtkPolyData> closestComp = extractClosestComponent(side, endPt);
    if (!closestComp || closestComp->GetNumberOfPoints() == 0)
        return vtkSmartPointer<vtkPolyData>::New();

    double probePt[3];
    closestComp->GetPoint(0, probePt);

    vtkSmartPointer<vtkPointLocator> locator = vtkSmartPointer<vtkPointLocator>::New();
    locator->SetDataSet(allRegions->GetOutput());
    locator->BuildLocator();
    vtkIdType ptId = locator->FindClosestPoint(probePt);

    vtkDataArray* regionIds =
        allRegions->GetOutput()->GetPointData()->GetArray("RegionId");
    if (!regionIds)
        return vtkSmartPointer<vtkPolyData>::New();

    int tipRegionId = static_cast<int>(regionIds->GetTuple1(ptId));

    vtkSmartPointer<vtkPolyDataConnectivityFilter> keep =
        vtkSmartPointer<vtkPolyDataConnectivityFilter>::New();
    keep->SetInputData(side);
    keep->SetExtractionModeToSpecifiedRegions();
    for (int r = 0; r < nRegions; ++r)
    {
        if (r != tipRegionId)
            keep->AddSpecifiedRegion(r);
    }
    keep->Update();
    return keep->GetOutput();
}

//------------------------------------------------------------------------------
struct OneTipClip
{
    vtkSmartPointer<vtkPolyData> mesh;
    vtkIdType tipPoints = 0;
    bool clipped = false;
};

// Remove only the connected tip nearest |endPt|. Other fragments on the tip
// side of the infinite plane are merged back. Does not cap.
static OneTipClip clipAwayLocalTip(
    vtkPolyData* mesh, const double origin[3], const double normal[3], const double endPt[3])
{
    OneTipClip result;
    if (!mesh)
    {
        return result;
    }

    vtkNew<vtkPlane> plane;
    plane->SetOrigin(origin[0], origin[1], origin[2]);
    plane->SetNormal(normal[0], normal[1], normal[2]);

    vtkSmartPointer<vtkPolyData> sidePos = clipOneSide(mesh, plane, true);
    vtkSmartPointer<vtkPolyData> sideNeg = clipOneSide(mesh, plane, false);
    if ((!sidePos || sidePos->GetNumberOfPoints() == 0) &&
        (!sideNeg || sideNeg->GetNumberOfPoints() == 0))
    {
        return result;
    }

    vtkSmartPointer<vtkPolyData> closestPos = extractClosestComponent(sidePos, endPt);
    vtkSmartPointer<vtkPolyData> closestNeg = extractClosestComponent(sideNeg, endPt);
    const vtkIdType nClosestPos = closestPos ? closestPos->GetNumberOfPoints() : 0;
    const vtkIdType nClosestNeg = closestNeg ? closestNeg->GetNumberOfPoints() : 0;
    if (nClosestPos == 0 && nClosestNeg == 0)
    {
        return result;
    }

    bool tipOnPositive;
    if (nClosestPos == 0)
    {
        tipOnPositive = false;
    }
    else if (nClosestNeg == 0)
    {
        tipOnPositive = true;
    }
    else
    {
        tipOnPositive = (nClosestPos <= nClosestNeg);
    }

    vtkPolyData* tipSide = tipOnPositive ? sidePos.GetPointer() : sideNeg.GetPointer();
    vtkPolyData* bodySide = tipOnPositive ? sideNeg.GetPointer() : sidePos.GetPointer();
    result.tipPoints = tipOnPositive ? nClosestPos : nClosestNeg;

    vtkSmartPointer<vtkPolyData> keptFromTipSide = removeClosestComponent(tipSide, endPt);
    const bool hasKept = (keptFromTipSide && keptFromTipSide->GetNumberOfCells() > 0);

    result.mesh = vtkSmartPointer<vtkPolyData>::New();
    if (!hasKept)
    {
        if (bodySide)
        {
            result.mesh->DeepCopy(bodySide);
        }
    }
    else
    {
        vtkNew<vtkAppendPolyData> merger;
        merger->AddInputData(bodySide);
        merger->AddInputData(keptFromTipSide);
        merger->Update();

        vtkNew<vtkCleanPolyData> cleaner;
        cleaner->SetInputData(merger->GetOutput());
        cleaner->Update();
        result.mesh->DeepCopy(cleaner->GetOutput());
    }
    result.clipped = true;
    return result;
}

//------------------------------------------------------------------------------
// Area of the boundary loop whose centroid is nearest |endPt|.
// A watertight input gains one opening when a single tip is removed.
static double nearestBoundaryLoopArea(vtkPolyData* pd, const double endPt[3])
{
    if (!pd || pd->GetNumberOfPoints() == 0 || pd->GetNumberOfCells() == 0)
    {
        return std::numeric_limits<double>::quiet_NaN();
    }

    pd->BuildLinks();
    std::map<vtkIdType, vtkIdType> nextPoint;
    vtkNew<vtkIdList> cellPts;
    vtkNew<vtkIdList> neighbors;
    const vtkIdType nCells = pd->GetNumberOfCells();
    for (vtkIdType cellId = 0; cellId < nCells; ++cellId)
    {
        pd->GetCellPoints(cellId, cellPts);
        const vtkIdType npts = cellPts->GetNumberOfIds();
        if (npts < 2)
        {
            continue;
        }
        for (vtkIdType i = 0; i < npts; ++i)
        {
            const vtkIdType a = cellPts->GetId(i);
            const vtkIdType b = cellPts->GetId((i + 1) % npts);
            neighbors->Reset();
            pd->GetCellEdgeNeighbors(cellId, a, b, neighbors);
            if (neighbors->GetNumberOfIds() == 0)
            {
                nextPoint[a] = b;
            }
        }
    }
    if (nextPoint.empty())
    {
        return std::numeric_limits<double>::quiet_NaN();
    }

    std::set<vtkIdType> unused;
    for (const auto& edge : nextPoint)
    {
        unused.insert(edge.first);
    }

    double bestDist2 = std::numeric_limits<double>::infinity();
    double bestArea = std::numeric_limits<double>::quiet_NaN();
    const int guardLimit = static_cast<int>(nextPoint.size()) + 2;
    while (!unused.empty())
    {
        const vtkIdType start = *unused.begin();
        std::vector<vtkIdType> loop;
        vtkIdType current = start;
        for (int guard = 0; guard < guardLimit; ++guard)
        {
            if (unused.find(current) == unused.end() && current != start)
            {
                break;
            }
            loop.push_back(current);
            unused.erase(current);
            const auto next = nextPoint.find(current);
            if (next == nextPoint.end())
            {
                break;
            }
            current = next->second;
            if (current == start)
            {
                break;
            }
        }
        if (loop.size() < 3)
        {
            continue;
        }

        double nx = 0.0;
        double ny = 0.0;
        double nz = 0.0;
        double cx = 0.0;
        double cy = 0.0;
        double cz = 0.0;
        for (size_t i = 0; i < loop.size(); ++i)
        {
            double p[3];
            double q[3];
            pd->GetPoint(loop[i], p);
            pd->GetPoint(loop[(i + 1) % loop.size()], q);
            nx += (p[1] - q[1]) * (p[2] + q[2]);
            ny += (p[2] - q[2]) * (p[0] + q[0]);
            nz += (p[0] - q[0]) * (p[1] + q[1]);
            cx += p[0];
            cy += p[1];
            cz += p[2];
        }
        const double area = 0.5 * std::sqrt(nx * nx + ny * ny + nz * nz);
        if (!(area > 0.0))
        {
            continue;
        }
        const double inv = 1.0 / static_cast<double>(loop.size());
        cx *= inv;
        cy *= inv;
        cz *= inv;
        const double dx = cx - endPt[0];
        const double dy = cy - endPt[1];
        const double dz = cz - endPt[2];
        const double dist2 = dx * dx + dy * dy + dz * dz;
        if (dist2 < bestDist2)
        {
            bestDist2 = dist2;
            bestArea = area;
        }
    }
    return bestArea;
}

//------------------------------------------------------------------------------
// In-plane distance from |x| to the finite segment |a|--|b|. |normal| is a unit
// vector of the cutting plane; the out-of-plane component is removed.
static double inPlaneDistanceToSegment(
    const double x[3], const double a[3], const double b[3], const double normal[3])
{
    const double ab[3] = { b[0] - a[0], b[1] - a[1], b[2] - a[2] };
    const double ab2 = ab[0] * ab[0] + ab[1] * ab[1] + ab[2] * ab[2];
    double t = 0.0;
    if (ab2 > 0.0)
    {
        t = ((x[0] - a[0]) * ab[0] + (x[1] - a[1]) * ab[1] + (x[2] - a[2]) * ab[2]) / ab2;
        if (t < 0.0)
        {
            t = 0.0;
        }
        else if (t > 1.0)
        {
            t = 1.0;
        }
    }
    double d[3] = { x[0] - (a[0] + t * ab[0]), x[1] - (a[1] + t * ab[1]),
        x[2] - (a[2] + t * ab[2]) };
    const double along = d[0] * normal[0] + d[1] * normal[1] + d[2] * normal[2];
    d[0] -= along * normal[0];
    d[1] -= along * normal[1];
    d[2] -= along * normal[2];
    return std::sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
}

//------------------------------------------------------------------------------
// Whether the cut-widget center (|origin|, on the cutting plane) lies inside
// the opening polygon this clip just formed. The rim counts as inside.
// The opening is the boundary loop that lies on the plane and whose centroid
// is nearest |endPt|. Unknown when no such loop exists. Does not modify geometry
// beyond building cell links.
struct CutWidgetCenterCheck
{
    bool known = false;
    bool inside = false;
    double inPlaneDistance = 0.0;
};

static CutWidgetCenterCheck cutWidgetCenterInFormedFace(
    vtkPolyData* pd, const double origin[3], const double normal[3], const double endPt[3])
{
    CutWidgetCenterCheck result;
    if (!pd || pd->GetNumberOfPoints() == 0 || pd->GetNumberOfCells() == 0)
    {
        return result;
    }

    double bounds[6];
    pd->GetBounds(bounds);
    const double diag = std::sqrt((bounds[1] - bounds[0]) * (bounds[1] - bounds[0]) +
        (bounds[3] - bounds[2]) * (bounds[3] - bounds[2]) +
        (bounds[5] - bounds[4]) * (bounds[5] - bounds[4]));
    const double onPlane = std::max(diag * 1e-5, 1e-9);

    pd->BuildLinks();
    std::map<vtkIdType, vtkIdType> nextPoint;
    vtkNew<vtkIdList> cellPts;
    vtkNew<vtkIdList> neighbors;
    const vtkIdType nCells = pd->GetNumberOfCells();
    for (vtkIdType cellId = 0; cellId < nCells; ++cellId)
    {
        pd->GetCellPoints(cellId, cellPts);
        const vtkIdType npts = cellPts->GetNumberOfIds();
        if (npts < 2)
        {
            continue;
        }
        for (vtkIdType i = 0; i < npts; ++i)
        {
            const vtkIdType a = cellPts->GetId(i);
            const vtkIdType b = cellPts->GetId((i + 1) % npts);
            neighbors->Reset();
            pd->GetCellEdgeNeighbors(cellId, a, b, neighbors);
            if (neighbors->GetNumberOfIds() == 0)
            {
                nextPoint[a] = b;
            }
        }
    }
    if (nextPoint.empty())
    {
        return result;
    }

    std::set<vtkIdType> unused;
    for (const auto& edge : nextPoint)
    {
        unused.insert(edge.first);
    }

    double bestDist2 = std::numeric_limits<double>::infinity();
    std::vector<double> bestFlat;
    const int guardLimit = static_cast<int>(nextPoint.size()) + 2;
    while (!unused.empty())
    {
        const vtkIdType start = *unused.begin();
        std::vector<vtkIdType> loop;
        vtkIdType current = start;
        for (int guard = 0; guard < guardLimit; ++guard)
        {
            if (unused.find(current) == unused.end() && current != start)
            {
                break;
            }
            loop.push_back(current);
            unused.erase(current);
            const auto next = nextPoint.find(current);
            if (next == nextPoint.end())
            {
                break;
            }
            current = next->second;
            if (current == start)
            {
                break;
            }
        }
        if (loop.size() < 3)
        {
            continue;
        }

        bool planar = true;
        std::vector<double> flat;
        flat.reserve(loop.size() * 3);
        double cx = 0.0;
        double cy = 0.0;
        double cz = 0.0;
        for (vtkIdType id : loop)
        {
            double p[3];
            pd->GetPoint(id, p);
            const double signedDistance = (p[0] - origin[0]) * normal[0] +
                (p[1] - origin[1]) * normal[1] + (p[2] - origin[2]) * normal[2];
            if (std::fabs(signedDistance) > onPlane)
            {
                planar = false;
                break;
            }
            flat.push_back(p[0]);
            flat.push_back(p[1]);
            flat.push_back(p[2]);
            cx += p[0];
            cy += p[1];
            cz += p[2];
        }
        if (!planar || flat.size() < 9)
        {
            continue;
        }
        const double inv = 3.0 / static_cast<double>(flat.size());
        cx *= inv;
        cy *= inv;
        cz *= inv;
        const double dx = cx - endPt[0];
        const double dy = cy - endPt[1];
        const double dz = cz - endPt[2];
        const double dist2 = dx * dx + dy * dy + dz * dz;
        if (dist2 < bestDist2)
        {
            bestDist2 = dist2;
            bestFlat.swap(flat);
        }
    }
    if (bestFlat.size() < 9)
    {
        return result;
    }

    const int nPts = static_cast<int>(bestFlat.size() / 3);
    double polyBounds[6] = { bestFlat[0], bestFlat[0], bestFlat[1], bestFlat[1], bestFlat[2],
        bestFlat[2] };
    for (int i = 1; i < nPts; ++i)
    {
        const double* p = bestFlat.data() + 3 * i;
        polyBounds[0] = std::min(polyBounds[0], p[0]);
        polyBounds[1] = std::max(polyBounds[1], p[0]);
        polyBounds[2] = std::min(polyBounds[2], p[1]);
        polyBounds[3] = std::max(polyBounds[3], p[1]);
        polyBounds[4] = std::min(polyBounds[4], p[2]);
        polyBounds[5] = std::max(polyBounds[5], p[2]);
    }

    double query[3] = { origin[0], origin[1], origin[2] };
    double planeNormal[3] = { normal[0], normal[1], normal[2] };
    const int hit = vtkPolygon::PointInPolygon(query, nPts, bestFlat.data(), polyBounds, planeNormal);
    if (hit < 0)
    {
        return result;
    }

    result.known = true;
    if (hit == 1)
    {
        result.inside = true;
        return result;
    }

    double minDist = std::numeric_limits<double>::infinity();
    for (int i = 0; i < nPts; ++i)
    {
        const double* a = bestFlat.data() + 3 * i;
        const double* b = bestFlat.data() + 3 * ((i + 1) % nPts);
        minDist = std::min(minDist, inPlaneDistanceToSegment(origin, a, b, normal));
    }
    if (!(minDist > onPlane))
    {
        result.inside = true;
        return result;
    }
    result.inside = false;
    result.inPlaneDistance = minDist;
    return result;
}

//------------------------------------------------------------------------------
static bool ChoosePlateauDepth(const std::vector<double>& areas, int* depthOut, int* stuckOut)
{
    double amin = std::numeric_limits<double>::infinity();
    for (double area : areas)
    {
        if (std::isfinite(area) && area > 0.0)
        {
            amin = std::min(amin, area);
        }
    }
    if (!std::isfinite(amin))
    {
        return false;
    }

    const double limit = 1.005 * amin;
    int best = -1;
    for (int i = 0; i < static_cast<int>(areas.size()); ++i)
    {
        const double area = areas[static_cast<size_t>(i)];
        if (std::isfinite(area) && area > 0.0 && area <= limit)
        {
            best = i;
            break;
        }
    }
    if (best < 0)
    {
        return false;
    }

    int stuck = 0;
    if (best == static_cast<int>(areas.size()) - 1 && best > 0)
    {
        const double previous = areas[static_cast<size_t>(best - 1)];
        const double last = areas[static_cast<size_t>(best)];
        if (std::isfinite(previous) && std::isfinite(last) && last < previous)
        {
            stuck = 1;
        }
    }
    *depthOut = best + 1;
    *stuckOut = stuck;
    return true;
}

//------------------------------------------------------------------------------
static void EnsureCellEndpointIndexArray(vtkPolyData* pd, int fillValue = -1)
{
    if (!pd)
        return;
    const vtkIdType nCells = pd->GetNumberOfCells();
    vtkIntArray* existing = vtkIntArray::SafeDownCast(pd->GetCellData()->GetArray("EndpointIndex"));
    if (existing && existing->GetNumberOfTuples() == nCells)
    {
        return;
    }
    vtkNew<vtkIntArray> arr;
    arr->SetName("EndpointIndex");
    arr->SetNumberOfTuples(nCells);
    arr->Fill(fillValue);
    pd->GetCellData()->RemoveArray("EndpointIndex");
    pd->GetCellData()->AddArray(arr);
}

//------------------------------------------------------------------------------
template <typename FaceEndpointMap>
static void ExportVespaSurfaceToVTK(
    vtkCGALHelper::Vespa_surface const* cgalMesh, FaceEndpointMap const& endpointIndexByFace, vtkPolyData* vtkMesh)
{
    vtkNew<vtkPoints> pts;
    const vtkIdType outNPts = num_vertices(cgalMesh->surface);
    pts->Allocate(outNPts);
    std::vector<vtkIdType> vmap(outNPts);

    for (auto vertex : vertices(cgalMesh->surface))
    {
        const auto& p = get(cgalMesh->coords, vertex);
        vtkIdType   id =
            pts->InsertNextPoint(CGAL::to_double(p.x()), CGAL::to_double(p.y()), CGAL::to_double(p.z()));
        vmap[vertex] = id;
    }
    pts->Squeeze();

    vtkNew<vtkCellArray> cells;
    cells->AllocateEstimate(num_faces(cgalMesh->surface), 3);

    vtkNew<vtkIntArray> epCell;
    epCell->SetName("EndpointIndex");
    epCell->SetNumberOfComponents(1);

    for (auto face : faces(cgalMesh->surface))
    {
        vtkNew<vtkIdList> ids;
        ids->Allocate(3);
        for (auto edge : halfedges_around_face(halfedge(face, cgalMesh->surface), cgalMesh->surface))
        {
            ids->InsertNextId(vmap[source(edge, cgalMesh->surface)]);
        }
        cells->InsertNextCell(ids);
        epCell->InsertNextValue(get(endpointIndexByFace, face));
    }
    cells->Squeeze();

    vtkMesh->Reset();
    vtkMesh->SetPoints(pts);
    vtkMesh->SetPolys(cells);
    vtkMesh->GetCellData()->AddArray(epCell);
}

//------------------------------------------------------------------------------
int vtkCGALVesselEndClipper::RequestData(
    vtkInformation*, vtkInformationVector** inputVector, vtkInformationVector* outputVector)
{
    vtkPolyData* vesselMesh = vtkPolyData::GetData(inputVector[0]);
    vtkPolyData* centerline = vtkPolyData::GetData(inputVector[1]);
    vtkPolyData* output     = vtkPolyData::GetData(outputVector, 0);
    vtkPolyData* vizOutput  = vtkPolyData::GetData(outputVector, 1);

    if (!vesselMesh || !centerline)
    {
        vtkErrorMacro("Missing vessel mesh or centerline input.");
        return 0;
    }

    if (vesselMesh->GetNumberOfCells() == 0)
    {
        vtkErrorMacro("Vessel mesh is empty.");
        return 0;
    }

    if (centerline->GetNumberOfLines() == 0)
    {
        vtkErrorMacro("Centerline contains no line cells.");
        return 0;
    }

    // ---------------------------------------------------------------
    // 1. Build adjacency graph from centerline line cells
    // ---------------------------------------------------------------
    vtkIdType nPts = centerline->GetNumberOfPoints();
    std::vector<std::vector<vtkIdType>> adjacency(nPts);

    vtkCellArray* lines = centerline->GetLines();
    if (!lines)
    {
        vtkErrorMacro("Centerline contains no line cells.");
        return 0;
    }

    lines->InitTraversal();
    vtkIdType        nCellPts;
    const vtkIdType* cellPts;
    while (lines->GetNextCell(nCellPts, cellPts))
    {
        if (nCellPts == 2)
        {
            adjacency[cellPts[0]].push_back(cellPts[1]);
            adjacency[cellPts[1]].push_back(cellPts[0]);
        }
    }

    // ---------------------------------------------------------------
    // 2. Identify degree-1 vertices and compute clipping planes.
    // ---------------------------------------------------------------
    struct ClipInfo
    {
        double      origin[3];
        double      normal[3];
        double      endPt[3];
        double      branchLength = 0.0;
        std::string name;
    };
    std::vector<ClipInfo> clips;

    int nextEndpointId = 1;

    for (vtkIdType i = 0; i < nPts; ++i)
    {
        if (adjacency[i].size() != 1)
            continue;

        // Id matches "Endpoint NNNNN" assigned below, including when a degenerate
        // leaf is skipped and does not consume an id.
        const int tangentDepth = this->TangentDepthForEndpoint(nextEndpointId);
        const double clipOffset = this->ClipOffsetForEndpoint(nextEndpointId);

        double leafPt[3];
        centerline->GetPoint(i, leafPt);

        vtkIdType current = i;
        vtkIdType prev    = -1;
        for (int step = 0; step < tangentDepth; ++step)
        {
            vtkIdType next = -1;
            for (vtkIdType neighbor : adjacency[current])
            {
                if (neighbor != prev)
                {
                    next = neighbor;
                    break;
                }
            }
            if (next < 0)
                break;
            prev    = current;
            current = next;
        }

        double deepPt[3];
        centerline->GetPoint(current, deepPt);

        double tx  = leafPt[0] - deepPt[0];
        double ty  = leafPt[1] - deepPt[1];
        double tz  = leafPt[2] - deepPt[2];
        double len = std::sqrt(tx * tx + ty * ty + tz * tz);

        if (len < 1e-15)
            continue;

        tx /= len;
        ty /= len;
        tz /= len;

        ClipInfo ci;
        ci.origin[0] = leafPt[0] + clipOffset * tx;
        ci.origin[1] = leafPt[1] + clipOffset * ty;
        ci.origin[2] = leafPt[2] + clipOffset * tz;
        ci.normal[0] = tx;
        ci.normal[1] = ty;
        ci.normal[2] = tz;
        ci.endPt[0]  = leafPt[0];
        ci.endPt[1]  = leafPt[1];
        ci.endPt[2]  = leafPt[2];
        ci.branchLength = ComputeBranchLengthFromLeaf(i, centerline, adjacency);

        clips.push_back(ci);
        ++nextEndpointId;
    }

    // Fixed 5-digit zero padding so UI string sort matches numeric order.
    {
        const int nClips = static_cast<int>(clips.size());
        for (int e = 0; e < nClips; ++e)
        {
            char buf[128];
            std::snprintf(buf, sizeof(buf), "Endpoint %05d (%.2f, %.2f, %.2f)", e + 1,
                clips[e].endPt[0], clips[e].endPt[1], clips[e].endPt[2]);
            clips[e].name = buf;
        }
    }

    // ---------------------------------------------------------------
    // 2a. Interactive plane overrides (ParaView custom widget). When packed
    // state parses, it always drives clip planes; UseInteractiveCutPlanes only
    // controls 3D widget visibility on the client (see vtkSHYXSelectionPlaneClipper).
    // ---------------------------------------------------------------
    {
        std::vector<double> packed;
        if (ParseInteractivePacked(this->InteractiveCutPackedString, packed) &&
            packed.size() == 6u * clips.size())
        {
            for (size_t i = 0; i < clips.size(); ++i)
            {
                const double* o = &packed[6 * i];
                const double* d = &packed[6 * i + 3];
                double        nx = d[0] - o[0];
                double        ny = d[1] - o[1];
                double        nz = d[2] - o[2];
                const double  nn = std::sqrt(nx * nx + ny * ny + nz * nz);
                if (nn > 1e-15)
                {
                    clips[i].origin[0] = o[0];
                    clips[i].origin[1] = o[1];
                    clips[i].origin[2] = o[2];
                    clips[i].normal[0] = nx / nn;
                    clips[i].normal[1] = ny / nn;
                    clips[i].normal[2] = nz / nn;
                }
            }
        }
    }

    // ---------------------------------------------------------------
    // 2b. Sync the vtkDataArraySelection with the discovered endpoints.
    // Names include coordinates ("Endpoint 00001 (x, y, z)"), so a .pvsm
    // restore or a tiny skeleton change would miss an exact-name match.
    // Keep the previous enable flag when the Endpoint NNNNN id is the same.
    // ---------------------------------------------------------------
    const vtkMTimeType epSelMTimeBeforeSync =
        this->EndpointSelection ? this->EndpointSelection->GetMTime() : 0;

    std::map<int, int> previousEnabledById;
    for (int j = 0; j < this->EndpointSelection->GetNumberOfArrays(); ++j)
    {
        const char* existing = this->EndpointSelection->GetArrayName(j);
        const int   id       = EndpointIdFromSelectionName(existing);
        if (id > 0)
        {
            previousEnabledById[id] = this->EndpointSelection->ArrayIsEnabled(existing) ? 1 : 0;
        }
    }

    std::set<std::string> currentNames;
    for (const auto& ci : clips)
        currentNames.insert(ci.name);

    for (int j = this->EndpointSelection->GetNumberOfArrays() - 1; j >= 0; --j)
    {
        const char* existing = this->EndpointSelection->GetArrayName(j);
        if (currentNames.find(existing) == currentNames.end())
            this->EndpointSelection->RemoveArrayByName(existing);
    }

    const double minBranchLen = this->MinBranchLength;
    for (const auto& ci : clips)
    {
        if (this->EndpointSelection->ArrayExists(ci.name.c_str()))
        {
            continue;
        }
        const int id = EndpointIdFromSelectionName(ci.name.c_str());
        auto      it = previousEnabledById.find(id);
        const bool enabled = (it != previousEnabledById.end())
            ? (it->second != 0)
            : ((minBranchLen <= 0.0) || (ci.branchLength >= minBranchLen));
        if (enabled)
        {
            this->EndpointSelection->EnableArray(ci.name.c_str());
        }
        else
        {
            this->EndpointSelection->DisableArray(ci.name.c_str());
        }
    }

    if (this->EndpointSelection)
    {
        const vtkMTimeType epSelMTimeAfterSync = this->EndpointSelection->GetMTime();
        // Absorb the MTime bump caused by the sync above: it is our own change,
        // not a user edit, so it must not make this filter look dirty (that
        // would trigger an extra pipeline pass on the next update).
        this->AbsorbedSelectionMTime = epSelMTimeAfterSync;

        vtkDebugMacro(<< "[SHYXVesselEndClipper] EndpointSelection synced during RequestData "
                      << "(add/remove/enable/disable). MTime " << epSelMTimeBeforeSync << " -> "
                      << epSelMTimeAfterSync << " absorbed (no extra pipeline pass expected).");
    }

    // ---------------------------------------------------------------
    // 2c. Build visualization output (port 1): a line segment at
    //     each endpoint showing the clip plane normal direction,
    //     plus point-data arrays for downstream Glyph / coloring.
    // ---------------------------------------------------------------
    {
        double bbox[6];
        vesselMesh->GetBounds(bbox);
        double diag = std::sqrt(
            (bbox[1] - bbox[0]) * (bbox[1] - bbox[0]) +
            (bbox[3] - bbox[2]) * (bbox[3] - bbox[2]) +
            (bbox[5] - bbox[4]) * (bbox[5] - bbox[4]));
        double arrowLen = diag * 0.04;

        vtkSmartPointer<vtkPoints>    vizPts   = vtkSmartPointer<vtkPoints>::New();
        vtkSmartPointer<vtkCellArray> vizLines = vtkSmartPointer<vtkCellArray>::New();
        vtkSmartPointer<vtkCellArray> vizVerts = vtkSmartPointer<vtkCellArray>::New();

        vtkSmartPointer<vtkDoubleArray> arrNormals = vtkSmartPointer<vtkDoubleArray>::New();
        arrNormals->SetName("ClipNormal");
        arrNormals->SetNumberOfComponents(3);

        vtkSmartPointer<vtkIntArray> arrEnabled = vtkSmartPointer<vtkIntArray>::New();
        arrEnabled->SetName("Enabled");
        arrEnabled->SetNumberOfComponents(1);

        vtkSmartPointer<vtkIntArray> arrIndex = vtkSmartPointer<vtkIntArray>::New();
        arrIndex->SetName("EndpointIndex");
        arrIndex->SetNumberOfComponents(1);

        for (size_t i = 0; i < clips.size(); ++i)
        {
            const double* o = clips[i].origin;
            const double* n = clips[i].normal;
            bool enabled = this->EndpointSelection->ArrayIsEnabled(clips[i].name.c_str());

            vtkIdType ptA = vizPts->InsertNextPoint(o[0], o[1], o[2]);
            vtkIdType ptB = vizPts->InsertNextPoint(
                o[0] + arrowLen * n[0],
                o[1] + arrowLen * n[1],
                o[2] + arrowLen * n[2]);

            vizLines->InsertNextCell(2);
            vizLines->InsertCellPoint(ptA);
            vizLines->InsertCellPoint(ptB);

            vizVerts->InsertNextCell(1);
            vizVerts->InsertCellPoint(ptA);

            for (int p = 0; p < 2; ++p)
            {
                arrNormals->InsertNextTuple3(n[0], n[1], n[2]);
                arrEnabled->InsertNextValue(enabled ? 1 : 0);
                arrIndex->InsertNextValue(static_cast<int>(i + 1));
            }
        }

        vtkSmartPointer<vtkPolyData> viz = vtkSmartPointer<vtkPolyData>::New();
        viz->SetPoints(vizPts);
        viz->SetLines(vizLines);
        viz->SetVerts(vizVerts);
        viz->GetPointData()->AddArray(arrNormals);
        viz->GetPointData()->AddArray(arrEnabled);
        viz->GetPointData()->AddArray(arrIndex);
        // Default scalar coloring / Point Label "active array" follows EndpointIndex on port 1.
        viz->GetPointData()->SetActiveScalars("EndpointIndex");

        if (vizOutput)
            vizOutput->ShallowCopy(viz);
    }

    if (clips.empty())
    {
        vtkWarningMacro("No degree-1 endpoints found in centerline. Passing through input.");
        output->DeepCopy(vesselMesh);
        EnsureCellEndpointIndexArray(output, -1);
        return 1;
    }

    // ---------------------------------------------------------------
    // 3. For each ENABLED endpoint, clip with an infinite plane,
    //    then use CONNECTIVITY ANALYSIS to identify and remove
    //    ONLY the local tip component nearest to the endpoint.
    //    Distant parts that happen to be on the same side of the
    //    plane are topologically separate components — they are
    //    detected and merged back automatically.
    // ---------------------------------------------------------------
    vtkSmartPointer<vtkPolyData> currentMesh = vtkSmartPointer<vtkPolyData>::New();
    currentMesh->DeepCopy(vesselMesh);
    EnsureCellEndpointIndexArray(currentMesh, -1);

    int clippedCount = 0;
    int skippedCount = 0;

    for (size_t i = 0; i < clips.size(); ++i)
    {
        if (!this->EndpointSelection->ArrayIsEnabled(clips[i].name.c_str()))
            continue;

        OneTipClip clipped =
            clipAwayLocalTip(currentMesh, clips[i].origin, clips[i].normal, clips[i].endPt);
        if (!clipped.clipped || !clipped.mesh)
        {
            ++skippedCount;
            continue;
        }

        // Informational warning for large tips (but still proceed)
        if (clipped.tipPoints > currentMesh->GetNumberOfPoints() / 5)
        {
            vtkWarningMacro("Tip at endpoint " << (i + 1) << " is large ("
                << clipped.tipPoints << " / " << currentMesh->GetNumberOfPoints()
                << " pts). Uncheck this endpoint if the result is wrong.");
        }

        // Informational only: the widget center is the plane origin. Outside the
        // opening polygon does not change this clip.
        {
            const CutWidgetCenterCheck center = cutWidgetCenterInFormedFace(
                clipped.mesh, clips[i].origin, clips[i].normal, clips[i].endPt);
            if (center.known && !center.inside)
            {
                vtkWarningMacro("Endpoint " << (i + 1)
                    << ": cut widget center is outside the formed cut face (in-plane distance "
                    << center.inPlaneDistance << ").");
            }
        }

        currentMesh->DeepCopy(clipped.mesh);

        if (this->CapEndpoints)
        {
            namespace pmp = CGAL::Polygon_mesh_processing;
            using Graph_halfedge = boost::graph_traits<CGAL_Surface>::halfedge_descriptor;

            EnsureCellEndpointIndexArray(currentMesh, -1);

            vtkSmartPointer<vtkTriangleFilter> tri = vtkSmartPointer<vtkTriangleFilter>::New();
            tri->SetInputData(currentMesh);
            tri->Update();
            vtkPolyData* triMesh = tri->GetOutput();

            std::vector<Graph_Faces> vtkCellToCgalFace;
            std::unique_ptr<vtkCGALHelper::Vespa_surface> cgalMesh =
                std::make_unique<vtkCGALHelper::Vespa_surface>();
            if (!vtkCGALHelper::toCGAL(triMesh, cgalMesh.get(), &vtkCellToCgalFace))
            {
                vtkErrorMacro("CGAL endpoint capping at endpoint " << (i + 1)
                    << ": mesh could not be converted to a CGAL surface mesh. "
                       "Try CapEndpoints off or repair non-manifold geometry.");
                return 0;
            }

            auto epmap = cgalMesh->surface.add_property_map<Graph_Faces, int>("f:epidx", -1).first;

            vtkIntArray* epFromVtk =
                vtkIntArray::SafeDownCast(triMesh->GetCellData()->GetArray("EndpointIndex"));
            const vtkIdType nTriCells = triMesh->GetNumberOfCells();
            if (epFromVtk && epFromVtk->GetNumberOfTuples() == nTriCells &&
                static_cast<vtkIdType>(vtkCellToCgalFace.size()) == nTriCells)
            {
                for (vtkIdType cid = 0; cid < nTriCells; ++cid)
                {
                    put(epmap, vtkCellToCgalFace[static_cast<size_t>(cid)], epFromVtk->GetValue(cid));
                }
            }

            std::vector<Graph_Verts> patch_vertices;
            std::vector<Graph_Faces> patch_facets;
            bool holeOk = true;
            try
            {
                std::vector<Graph_halfedge> borderCycles;
                pmp::extract_boundary_cycles(cgalMesh->surface, std::back_inserter(borderCycles));
                if (borderCycles.size() > 1u)
                {
                    vtkWarningMacro("Endpoint " << (i + 1) << ": mesh has " << borderCycles.size()
                        << " boundary cycles; all new cap triangles are tagged with EndpointIndex == "
                        << (i + 1) << ".");
                }
                for (Graph_halfedge h : borderCycles)
                {
                    holeOk &= std::get<0>(pmp::triangulate_refine_and_fair_hole(cgalMesh->surface, h,
                        pmp::parameters::fairing_continuity(this->FairingContinuity)
                            .face_output_iterator(std::back_inserter(patch_facets))
                            .vertex_output_iterator(std::back_inserter(patch_vertices))));
                }
            }
            catch (std::exception& e)
            {
                vtkErrorMacro("CGAL endpoint capping at endpoint " << (i + 1) << ": " << e.what());
                return 0;
            }

            if (!holeOk)
            {
                vtkWarningMacro("CGAL endpoint capping at endpoint " << (i + 1)
                    << ": one or more boundary cycles could not be filled cleanly.");
            }

            for (Graph_Faces pf : patch_facets)
            {
                put(epmap, pf, static_cast<int>(i + 1));
            }

            vtkSmartPointer<vtkPolyData> capped = vtkSmartPointer<vtkPolyData>::New();
            ExportVespaSurfaceToVTK(cgalMesh.get(), epmap, capped);
            currentMesh->DeepCopy(capped);
        }

        ++clippedCount;
    }

    if (clippedCount == 0)
    {
        vtkWarningMacro("No endpoints were successfully clipped. Passing through input.");
        output->DeepCopy(vesselMesh);
        EnsureCellEndpointIndexArray(output, -1);
        return 1;
    }

    if (skippedCount > 0)
    {
        vtkWarningMacro("Skipped " << skippedCount << " of " << clips.size()
            << " endpoint clips.");
    }

    if (this->CapEndpoints)
    {
        output->ShallowCopy(currentMesh);
    }
    else
    {
        vtkSmartPointer<vtkCleanPolyData> finalClean = vtkSmartPointer<vtkCleanPolyData>::New();
        finalClean->SetInputData(currentMesh);
        finalClean->Update();
        vtkPolyData* cleaned = finalClean->GetOutput();
        cleaned->GetCellData()->RemoveArray("EndpointIndex");
        EnsureCellEndpointIndexArray(cleaned, -1);
        output->ShallowCopy(cleaned);
    }

    return 1;
}

//------------------------------------------------------------------------------
void vtkCGALVesselEndClipper::ScanCheckedTangentDepths()
{
    auto setResult = [this](const std::string& text) {
        this->SetTangentDepthScanResultNoModified(text.c_str());
    };

    vtkAlgorithm* meshSource = this->GetInputAlgorithm(0, 0);
    vtkAlgorithm* centerlineSource = this->GetInputAlgorithm(1, 0);
    if (!meshSource || !centerlineSource)
    {
        setResult("nodata");
        return;
    }
    meshSource->Update();
    centerlineSource->Update();

    vtkPolyData* vesselMesh = vtkPolyData::SafeDownCast(this->GetInputDataObject(0, 0));
    vtkPolyData* centerline = vtkPolyData::SafeDownCast(this->GetInputDataObject(1, 0));
    if (!vesselMesh || vesselMesh->GetNumberOfCells() == 0 || !centerline ||
        centerline->GetNumberOfLines() == 0 || !centerline->GetLines())
    {
        setResult("nodata");
        return;
    }

    const vtkIdType nPts = centerline->GetNumberOfPoints();
    std::vector<std::vector<vtkIdType>> adjacency(static_cast<size_t>(nPts));
    vtkCellArray* lines = centerline->GetLines();
    lines->InitTraversal();
    vtkIdType nCellPts = 0;
    const vtkIdType* cellPts = nullptr;
    while (lines->GetNextCell(nCellPts, cellPts))
    {
        if (nCellPts == 2)
        {
            adjacency[static_cast<size_t>(cellPts[0])].push_back(cellPts[1]);
            adjacency[static_cast<size_t>(cellPts[1])].push_back(cellPts[0]);
        }
    }

    struct LeafScan
    {
        int id = 0;
        double leaf[3] = { 0.0, 0.0, 0.0 };
        std::string name;
        std::vector<std::array<double, 3>> inward;
    };

    std::vector<LeafScan> leaves;
    int nextEndpointId = 1;
    for (vtkIdType i = 0; i < nPts; ++i)
    {
        if (adjacency[static_cast<size_t>(i)].size() != 1)
        {
            continue;
        }

        const int tangentDepth = this->TangentDepthForEndpoint(nextEndpointId);
        double leafPt[3];
        centerline->GetPoint(i, leafPt);

        vtkIdType current = i;
        vtkIdType prev = -1;
        for (int step = 0; step < tangentDepth; ++step)
        {
            vtkIdType next = -1;
            for (vtkIdType neighbor : adjacency[static_cast<size_t>(current)])
            {
                if (neighbor != prev)
                {
                    next = neighbor;
                    break;
                }
            }
            if (next < 0)
            {
                break;
            }
            prev = current;
            current = next;
        }

        double deepPt[3];
        centerline->GetPoint(current, deepPt);
        const double dx = leafPt[0] - deepPt[0];
        const double dy = leafPt[1] - deepPt[1];
        const double dz = leafPt[2] - deepPt[2];
        if (std::sqrt(dx * dx + dy * dy + dz * dz) < 1e-15)
        {
            continue;
        }

        LeafScan leaf;
        leaf.id = nextEndpointId;
        leaf.leaf[0] = leafPt[0];
        leaf.leaf[1] = leafPt[1];
        leaf.leaf[2] = leafPt[2];
        char buf[128];
        std::snprintf(buf, sizeof(buf), "Endpoint %05d (%.2f, %.2f, %.2f)", nextEndpointId,
            leafPt[0], leafPt[1], leafPt[2]);
        leaf.name = buf;

        current = i;
        prev = -1;
        for (int step = 0; step < 10; ++step)
        {
            vtkIdType next = -1;
            for (vtkIdType neighbor : adjacency[static_cast<size_t>(current)])
            {
                if (neighbor != prev)
                {
                    next = neighbor;
                    break;
                }
            }
            if (next < 0)
            {
                break;
            }
            double sample[3];
            centerline->GetPoint(next, sample);
            leaf.inward.push_back(std::array<double, 3>{ sample[0], sample[1], sample[2] });
            if (adjacency[static_cast<size_t>(next)].size() != 2)
            {
                break;
            }
            prev = current;
            current = next;
        }

        leaves.push_back(std::move(leaf));
        ++nextEndpointId;
    }

    std::vector<double> packedPlanes;
    if (ParseInteractivePacked(this->InteractiveCutPackedString, packedPlanes) &&
        packedPlanes.size() == 6u * leaves.size())
    {
        setResult("packed");
        return;
    }

    std::vector<LeafScan> checked;
    for (const LeafScan& leaf : leaves)
    {
        if (this->EndpointSelection &&
            this->EndpointSelection->ArrayIsEnabled(leaf.name.c_str()) && !leaf.inward.empty())
        {
            checked.push_back(leaf);
        }
    }
    if (checked.empty())
    {
        setResult("none");
        return;
    }

    struct ScanHit
    {
        int id = 0;
        int depth = 0;
        int stuck = 0;
    };
    std::vector<ScanHit> hits(checked.size());
    std::mutex copyMutex;
    std::atomic<size_t> nextJob{ 0 };
    const auto scanEndpoints = [&]() {
        for (size_t job = nextJob.fetch_add(1, std::memory_order_relaxed); job < checked.size();
             job = nextJob.fetch_add(1, std::memory_order_relaxed))
        {
            hits[job].id = checked[job].id;
            try
            {
                vtkSmartPointer<vtkPolyData> local = vtkSmartPointer<vtkPolyData>::New();
                {
                    std::lock_guard<std::mutex> lock(copyMutex);
                    local->DeepCopy(vesselMesh);
                }

                std::vector<double> areas;
                areas.reserve(checked[job].inward.size());
                for (const std::array<double, 3>& deep : checked[job].inward)
                {
                    double normal[3] = { checked[job].leaf[0] - deep[0], checked[job].leaf[1] - deep[1],
                        checked[job].leaf[2] - deep[2] };
                    const double len =
                        std::sqrt(normal[0] * normal[0] + normal[1] * normal[1] + normal[2] * normal[2]);
                    if (len < 1e-15)
                    {
                        areas.push_back(std::numeric_limits<double>::quiet_NaN());
                        continue;
                    }
                    normal[0] /= len;
                    normal[1] /= len;
                    normal[2] /= len;
                    OneTipClip clipped =
                        clipAwayLocalTip(local, checked[job].leaf, normal, checked[job].leaf);
                    if (!clipped.clipped || !clipped.mesh)
                    {
                        areas.push_back(std::numeric_limits<double>::quiet_NaN());
                        continue;
                    }
                    areas.push_back(nearestBoundaryLoopArea(clipped.mesh, checked[job].leaf));
                }

                int depth = 0;
                int stuck = 0;
                if (ChoosePlateauDepth(areas, &depth, &stuck))
                {
                    hits[job].depth = depth;
                    hits[job].stuck = stuck;
                }
            }
            catch (...)
            {
                hits[job].depth = 0;
                hits[job].stuck = 0;
            }
        }
    };

    // Include the caller, even when the hardware thread count is unknown.
    const size_t workerCount = std::min<size_t>(
        checked.size(), std::max(1u, std::thread::hardware_concurrency()));
    std::vector<std::future<void>> workers;
    workers.reserve(workerCount - 1);
    for (size_t worker = 1; worker < workerCount; ++worker)
    {
        try
        {
            workers.emplace_back(std::async(std::launch::async, scanEndpoints));
        }
        catch (const std::exception&)
        {
            // The caller and any workers that started will finish the queue.
            break;
        }
    }
    scanEndpoints();
    for (auto& worker : workers)
    {
        worker.get();
    }

    std::ostringstream result;
    for (const ScanHit& hit : hits)
    {
        if (!result.str().empty())
        {
            result << ' ';
        }
        result << hit.id << ' ' << hit.depth << ' ' << hit.stuck;
    }
    setResult(result.str().empty() ? "none" : result.str());
}
