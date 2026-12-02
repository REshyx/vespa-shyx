# 模块清单（单一事实来源）

对照 **目录 / VTK 模块 / C++ 类 / ParaView XML / 菜单 / 图标 / README**。
增删滤镜时先改本表，再改 [`shyx/README.md`](shyx/README.md) 与根目录 [`VESPA_Plugin_功能说明.md`](../VESPA_Plugin_功能说明.md)。

图例：

- **XML**：上游 VESPA 在 [`smxml/VESPAFilters.xml`](../ParaViewPlugin/smxml/VESPAFilters.xml)（仅 `VESPA_BUILT_WITH_CGAL` 时注册）；SHYX 在 `vespa/shyx/<Feature>/` 中按 proxy 提供 XML（同模块可有多份），由该模块 `CMakeLists.txt` 的 `vespa_plugin_xml()` 注册。
- **图标**：`SVG` = 独立的 `SHYX_*.svg` 资源，预览见 [图标一览](../icon/README.md)。
- **GROUPS**（`vtk.module`）：`Core` / `Meshing` / `Vascular` / `Flow` / `PointCloud`；表示层保持 `ParaView`。
- **后端**：模块 `vtk.module` 实际依赖，不是类名里的 `CGAL` 字样。

当前 TetGen 库无条件加入构建；Tet Mesh Region Partition 的模块 CMake 必须找到 GKlib/METIS，路径为开发机约定。

CMake **用户选项**：`VESPA_USE_CGAL`（默认 ON）、`VESPA_USE_VMTK`、`VESPA_USE_SNAPPYHEXMESH`（需 `FOAM_SOURCE_DIR`）、`USE_CERES`（Mesh Smoothing）、`VESPA_BUILD_PV_PLUGIN`、`VESPA_USE_SMP`、`VESPA_USE_MKL`。  
**内部状态**（`CACHE INTERNAL`，由 CGAL 版本 / Ceres 自动 FORCE，不要当 cmake-gui 开关）：`VESPA_ALPHA_WRAPPING`（CGAL ≥ 5.5）、`VESPA_MESH_SMOOTHING`（`USE_CERES`）、`VESPA_ADAPTIVE_REMESHING`（CGAL ≥ 6）。

---

## 公用层（`vespa/Algorithm`、`vespa/Core`）

| 目录 | 模块 NAME | 类 | ParaView | 说明 |
|------|-----------|----|----------|------|
| [`Algorithm/`](Algorithm/) | `vtkCGALAlgorithm` | `vtkCGALPolyDataAlgorithm`, `vtkCGALHelper` | 无 | VTK↔CGAL；仅 CGAL 滤镜 `DEPENDS` |
| [`Core/`](Core/) | `vtkVESPACore` | `vtkVESPAAttributeTransfer`、`vespa::Log` / `LogRun` / `LogScope` | 无 | 纯 VTK 属性传递；Remesh / Opening Centerlines / Clebsch 共用诊断文件接口（`VESPA_LOG_ENABLED`、`VESPA_LOG_DIR`） |

---

## 上游 VESPA（`vespa/vespa/`，Filters → VESPA）

Kitware 原版 CGAL 滤镜，全部需 **`VESPA_USE_CGAL`**，只作保留（对照与测试），本清单不逐条列出。菜单由 [`VESPAFilters.xml`](../ParaViewPlugin/smxml/VESPAFilters.xml) 注册（仅 `VESPA_BUILT_WITH_CGAL`）；Alpha Wrapping、Mesh Smoothing 另有 XML（[`vespa/vespa/PolygonMeshProcessing/`](vespa/PolygonMeshProcessing/)），分别依赖 CGAL ≥ 5.5 与 Ceres。无菜单的 PMP 类 `vtkCGALSignedDistanceFunction` 是规则网格上的封闭表面 SDF，勿与 SHYX 点云 SDF 混淆。日常管线用下方 SHYX。

---

## SHYX 滤镜（`vespa/shyx/`，Filters → SHYX；部分兼入 Vascular）

### 网格修复 / 几何

| 界面标签 | 类 | 目录 | XML | 图标 | README | 后端 |
|----------|----|------|-----|------|--------|------|
| SHYX Mesh Checker | `vtkSHYXMeshChecker` | MeshChecker | SHYXMeshChecker.xml | SVG | [有](shyx/MeshChecker/README.md) | CGAL |
| SHYX Auto Mesh Repair | `vtkSHYXAutoMeshRepair` | AutoMeshRepair | SHYXAutoMeshRepair.xml | SVG | [有](shyx/AutoMeshRepair/README.md) | CGAL ≥ 5.5 |
| SHYX Alpha Wrapping | `vtkSHYXAlphaWrapping` | AlphaWrapping | SHYXAlphaWrapping.xml | SVG | [有](shyx/AlphaWrapping/README.md) | CGAL ≥ 5.5 |
| SHYX Hole Fill (CGAL，开口面积排序/定位/勾选补洞) | `vtkSHYXHoleFillFilter` | HoleFill | SHYXHoleFillFilter.xml | SVG | [有](shyx/HoleFill/README.md) | CGAL |
| SHYX Repair Degeneracies (CGAL) | `vtkSHYXRepairDegeneracies` | RepairDegeneracies | SHYXRepairDegeneracies.xml | SVG | [有](shyx/RepairDegeneracies/README.md) | CGAL |
| SHYX Boolean (CGAL, relaxed) | `vtkSHYXBooleanOperationFilter` | BooleanOperation | SHYXBooleanOperationFilter.xml | SVG | [有](shyx/BooleanOperation/README.md) | CGAL |
| SHYX Shape Smoothing | `vtkSHYXShapeSmoothing` | ShapeSmoothing | SHYXShapeSmoothing.xml | SVG | [有](shyx/ShapeSmoothing/README.md) | CGAL |
| SHYX Edge Collapse (CGAL) | `vtkSHYXEdgeCollapse` | EdgeCollapse | SHYXEdgeCollapse.xml | SVG | [有](shyx/EdgeCollapse/README.md) | CGAL |
| SHYX Subset Coarsen | `vtkSHYXSubsetCoarsen` | SubsetCoarsen | SHYXSubsetCoarsen.xml | SVG | [有](shyx/SubsetCoarsen/README.md) | CGAL |
| SHYX Mesh Simplification | `vtkSHYXMeshSimplification` | MeshSimplification | SHYXMeshSimplification.xml | SVG | [有](shyx/MeshSimplification/README.md) | CGAL |
| SHYX Adaptive Isotropic Remesher | `vtkSHYXAdaptiveIsotropicRemesher` | AdaptiveIsotropicRemesher | SHYXAdaptiveIsotropicRemesher.xml | SVG | [有](shyx/AdaptiveIsotropicRemesher/README.md) | CGAL ≥ 6；SMP ICC、后台缓存预览 |
| SHYX Remesh With Endpoint | `vtkSHYXRemeshWithEndpoint` | 同上模块 | SHYXRemeshWithEndpoint.xml | SVG | （同 Remesher README） | CGAL ≥ 6；SMP ICC、独立固定 cap 并行；wall/cap 开关独立，支持固定壁面仅重建 cap |
| SHYX Convex Hull | `vtkSHYXConvexHullFilter` | ConvexHullFilter | SHYXConvexHullFilter.xml | SVG | [有](shyx/ConvexHullFilter/README.md) | VTK |
| SHYX Stable Surface | `vtkSHYXStableSurface` | StableSurface | SHYXStableSurface.xml | 默认 SVG（待设计） | [有](shyx/StableSurface/README.md) | VTK |
| SHYX Resample Lines | `vtkSHYXResampleLines` | ResampleLines | SHYXResampleLines.xml | SVG | [有](shyx/ResampleLines/README.md) | VTK |
| SHYX Disconnected Region Fuse | `vtkSHYXDisconnectedRegionFuse` | DisconnectedRegionFuse | SHYXDisconnectedRegionFuse.xml | SVG | [有](shyx/DisconnectedRegionFuse/README.md) | VTK |
| SHYX Extrude | `vtkSHYXExtrudeFilter` | Extrude | SHYXExtrude.xml | SVG | [有](shyx/Extrude/README.md) | VTK |
| SHYX Selection Append Patches | `vtkSHYXSelectionAppendPatches` | SelectionAppendPatches | SHYXSelectionAppendPatches.xml | SVG | [有](shyx/SelectionAppendPatches/README.md) | VTK |
| SHYX Delete Selected Cells | `vtkSHYXDeleteSelectedCellsFilter` | DeleteSelectedCells | SHYXDeleteSelectedCells.xml | SVG | [有](shyx/DeleteSelectedCells/README.md) | VTK |
| SHYX Extract Selection | `vtkSHYXExtractSelectedCellsFilter` | ExtractSelectedCells | SHYXExtractSelectedCells.xml | SVG | [有](shyx/ExtractSelectedCells/README.md) | VTK |
| SHYX Flip Selected Cells Winding | `vtkSHYXFlipSelectedCellsWindingFilter` | FlipSelectedCellsWinding | SHYXFlipSelectedCellsWinding.xml | SVG | [有](shyx/FlipSelectedCellsWinding/README.md) | VTK |
| SHYX Selection: Fill, Alpha Wrap, Union | `vtkSHYXSelectionFillAlphaReunionFilter` | SelectionFillAlphaReunion | SHYXSelectionFillAlphaReunionFilter.xml | SVG | [有](shyx/SelectionFillAlphaReunion/README.md) | CGAL ≥ 5.5 |
| SHYX Minimum OBB | `vtkSHYXMinimumOBBFilter` | MinimumOBB | SHYXMinimumOBB.xml | SVG | [有](shyx/MinimumOBB/README.md) | CGAL |
| SHYX Enhanced Ruler | `vtkSHYXEnhancedRuler` | EnhancedRuler | SHYXEnhancedRuler.xml | SVG | [有](shyx/EnhancedRuler/README.md) | VTK |
| SHYX Surface Thickness | `vtkSHYXSurfaceThickness` | SurfaceThickness | SHYXSurfaceThickness.xml | SVG | [有](shyx/SurfaceThickness/README.md) | VTK |

### 血管 / 体积网格（含 Vascular 工具条）

Vascular 顺序（[`VESPAVascularCategory.xml`](../ParaViewPlugin/smxml/VESPAVascularCategory.xml)）：骨架 → 切端 → 血管平滑 → 平面裁 → 端点重网格 → TetGen → PDC → 边界分配。

| 界面标签 | 类 | 目录 | XML | 图标 | README | 后端 | Vascular |
|----------|----|------|-----|------|--------|------|----------|
| SHYX Skeleton Extraction | `vtkCGALSkeletonExtraction` | SkeletonExtraction | SHYXSkeletonExtraction.xml | SVG | [有](shyx/SkeletonExtraction/README.md) | CGAL | 1 |
| SHYX Vessel End Clipper | `vtkCGALVesselEndClipper` | VesselEndClipper | SHYXVesselEndClipper.xml | SVG | [有](shyx/VesselEndClipper/README.md) | CGAL | 2 |
| SHYX Vessel Smoothing | `vtkSHYXVesselSmoothing` | VesselSmoothing | SHYXVesselSmoothing.xml | SVG | [有](shyx/VesselSmoothing/README.md) | VTK | 3 |
| SHYX Selection Plane Clipper | `vtkSHYXSelectionPlaneClipper` | SelectionPlaneClipper | SHYXSelectionPlaneClipper.xml | SVG | [有](shyx/SelectionPlaneClipper/README.md) | VTK | 4 |
| SHYX Remesh With Endpoint | （见上） | | | SVG | | CGAL ≥ 6 | 5 |
| SHYX Surface to Volume Mesh | `vtkCGALSurfaceToVolumeMesh` | SurfaceToVolumeMesh | SHYXSurfaceToVolumeMesh.xml | SVG | [有](shyx/SurfaceToVolumeMesh/README.md) | CGAL | |
| SHYX TetGen | `vtkSHYXTetGen` | TetGen | SHYXTetGen.xml | SVG | [有](shyx/TetGen/README.md) | TetGen | 6 |
| SHYX TetGen Mesh Optimize | `vtkSHYXTetGenMeshOptimize` | 同上模块 | SHYXTetGenMeshOptimize.xml | SVG | （同 TetGen README） | TetGen | |
| SHYX SnappyHexMesh | `vtkSHYXSnappyHexMesh` | SnappyHexMesh | SHYXSnappyHexMesh.xml | SVG | [有](shyx/SnappyHexMesh/README.md) | 可选 `VESPA_USE_SNAPPYHEXMESH` + `FOAM_SOURCE_DIR` | |
| SHYX Extended Feature Edge Mesh | `vtkSHYXExtendedFeatureEdgeMesh` | ExtendedFeatureEdgeMesh | SHYXExtendedFeatureEdgeMesh.xml | SVG | [有](shyx/ExtendedFeatureEdgeMesh/README.md) | 可选 `VESPA_USE_SNAPPYHEXMESH` + `FOAM_SOURCE_DIR` | |
| SHYX OpenFOAM eMesh Reader | `vtkSHYXEMeshReader` | EMeshReader | SHYXEMeshReader.xml | SVG | [有](shyx/EMeshReader/README.md) | VTK（ASCII FoamFile，无 OpenFOAM 运行时） | |
| SHYX Tet Mesh Region Partition | `vtkSHYXTetMeshRegionPartition` | TetMeshRegionPartition | SHYXTetMeshRegionPartition.xml | SVG | [有](shyx/TetMeshRegionPartition/README.md) | VTK + GKlib/METIS（当前 CMake 必需） | |
| SHYX DataSet To Partitioned Collection | `vtkSHYXDataSetToPartitionedCollection` | DataSetToPartitionedCollection | SHYXDataSetToPartitionedCollection.xml | SVG | [有](shyx/DataSetToPartitionedCollection/README.md) | VTK | 7 |
| SHYX Partitioned Collection Boundary Assignment | `vtkSHYXPartitionedCollectionBoundaryAssignment` | PartitionedCollectionBoundaryAssignment | SHYXPartitionedCollectionBoundaryAssignment.xml | SVG | [有](shyx/PartitionedCollectionBoundaryAssignment/README.md) | VTK | 8 |
| SHYX Partitioned Collection Boundary Fields | `vtkSHYXPartitionedCollectionBoundaryFields` | PartitionedCollectionBoundaryFields | SHYXPartitionedCollectionBoundaryFields.xml | SVG | [有](shyx/PartitionedCollectionBoundaryFields/README.md) | VTK | |
| SHYX Partitioned Collection WSL Simulation | `vtkSHYXPartitionedCollectionWslSimulation` | PartitionedCollectionWslSimulation | SHYXPartitionedCollectionWslSimulation.xml | SVG | [有](shyx/PartitionedCollectionWslSimulation/README.md) | VTK | |
| SHYX Partitioned Collection To OpenFOAM | `vtkSHYXPartitionedCollectionToOpenFOAM` | PartitionedCollectionToOpenFOAM | SHYXPartitionedCollectionToOpenFOAM.xml | SVG | [有](shyx/PartitionedCollectionToOpenFOAM/README.md) | VTK | |
| SHYX VMTK Centerlines | `vtkSHYXVmtkPolyDataCenterlines` | VmtkPolyDataCenterlines | SHYXVmtkPolyDataCenterlines.xml | SVG | [有](shyx/VmtkPolyDataCenterlines/README.md) | VMTK | |
| SHYX VMTK Opening Centerlines | `vtkSHYXVmtkOpeningCenterlines` | VmtkOpeningCenterlines | SHYXVmtkOpeningCenterlines.xml | SVG | [有](shyx/VmtkOpeningCenterlines/README.md) | VMTK；可选 CGAL/TBB | 开口表逐行 Zoom to Data；A/P/B 内部种子路径列表；Delaunay 可选 VTK/Octree 或 CGAL 并行 |
| SHYX VMTK Centerline Merge | `vtkSHYXVmtkCenterlineMerge` | VmtkCenterlineMerge | SHYXVmtkCenterlineMerge.xml | SVG | [有](shyx/VmtkCenterlineMerge/README.md) | VMTK | |
| SHYX Vascular Stent Placement | `vtkSHYXVascularStentPlacement` | VascularStentPlacement | SHYXVascularStentPlacement.xml | SVG | [有](shyx/VascularStentPlacement/README.md) | VTK | |
| SHYX Endpoint Stent Placement | `vtkSHYXEndpointStentPlacement` | EndpointStentPlacement | SHYXEndpointStentPlacement.xml | SVG | [有](shyx/EndpointStentPlacement/README.md) | VTK | |

支架/圆柱 **widget representation** XML：与对应滤镜同目录的 `SHYXImplicitCylinderWidgetRepresentation.xml`、`SHYXEndpointStentWidgetRepresentation.xml`（非 Filters 菜单）。

### 流场

| 界面标签 | 类 | 目录 | XML | 图标 | README | 后端 |
|----------|----|------|-----|------|--------|------|
| SHYX Vortex Criteria | `vtkVortexCriteriaFilter` | VortexCriteria | SHYXVortexCriteria.xml | SVG | [有](shyx/VortexCriteria/README.md) | VTK |
| SHYX FTLE Filter | `vtkFTLEFilter` | FTLEFilter | SHYXFTLEFilter.xml | SVG | [有](shyx/FTLEFilter/README.md) | VTK |
| SHYX Clebsch Map Filter | `vtkSHYXClebschMapFilter` | ClebschMapFilter | SHYXClebschMapFilter.xml | SVG | [有](shyx/ClebschMapFilter/README.md) | VTK（可选 MKL） |
| SHYX Vector Field Topology | `vtkSHYXVectorFieldTopology` | VectorFieldTopology | SHYXVectorFieldTopology.xml | SVG | [有](shyx/VectorFieldTopology/README.md) | VTK（包装 `vtkVectorFieldTopology`） |
| SHYX Auto Streamline | `vtkSHYXAutoStreamline` | AutoStreamline | SHYXAutoStreamline.xml | SVG | [有](shyx/AutoStreamline/README.md) | VTK |
| SHYX Interactive Stream Tracer | `vtkSHYXInteractiveStreamTracer` | InteractiveStreamTracer | SHYXInteractiveStreamTracer.xml | SVG | [有](shyx/InteractiveStreamTracer/README.md) | VTK |
| SHYX Bidirectional Streamline Merge | `vtkSHYXBidirectionalStreamlineMerge` | BidirectionalStreamlineMerge | SHYXBidirectionalStreamlineMerge.xml | SVG | [有](shyx/BidirectionalStreamlineMerge/README.md) | VTK |
| SHYX Dye Transport | `vtkSHYXDyeTransport` | DyeTransport | SHYXDyeTransport.xml | 默认 SVG（待设计） | [有](shyx/DyeTransport/README.md) | VTK（体网格有限体积，自造时间步） |

### 点云 / 采样 / 映射

| 界面标签 | 类 | 目录 | XML | 图标 | README | 后端 |
|----------|----|------|-----|------|--------|------|
| SHYX Density-Based Volume Sampler | `vtkSHYXDensityBasedSampler` | DensityBasedSampler | SHYXDensityBasedVolumeSampler.xml | SVG | [有](shyx/DensityBasedSampler/README.md) | VTK |
| SHYX Array Probability Point Cull | `vtkSHYXArrayProbabilityPointCull` | ArrayProbabilityPointCull | SHYXArrayProbabilityPointCull.xml | SVG | [有](shyx/ArrayProbabilityPointCull/README.md) | VTK |
| SHYX Radius Neighbor Count | `vtkSHYXRadiusNeighborCount` | RadiusNeighborCount | SHYXRadiusNeighborCount.xml | SVG | [有](shyx/RadiusNeighborCount/README.md) | VTK |
| SHYX Point Cloud Surface SDF | `vtkSHYXPointCloudSurfaceSignedDistance` | PointCloudSurfaceSDF | SHYXPointCloudSurfaceSDF.xml | SVG | [有](shyx/PointCloudSurfaceSDF/README.md) | **VTK only** |
| SHYX Geodesic Distance | `vtkGeodesicDistanceFilter` | GeodesicDistance | SHYXGeodesicDistance.xml | SVG | [有](shyx/GeodesicDistance/README.md) | VTK |
| SHYX Surface Tip Extractor | `vtkSurfaceTipExtractor` | SurfaceTipExtractor | SHYXSurfaceTipExtractor.xml | SVG | [有](shyx/SurfaceTipExtractor/README.md) | VTK |
| SHYX Array Curve Mapper | `vtkArrayCurveMapper` | ArrayCurveMapper | SHYXArrayCurveMapper.xml | SVG | [有](shyx/ArrayCurveMapper/README.md) | VTK |

### 图像 / 体素

| 界面标签 | 类 | 目录 | XML | 图标 | README | 后端 |
|----------|----|------|-----|------|--------|------|
| SHYX Image Morphology | `vtkSHYXImageMorphology` | ImageMorphology | SHYXImageMorphology.xml | SVG | [有](shyx/ImageMorphology/README.md) | VTK |
| SHYX Image AntiAlias | `vtkSHYXImageAntiAlias` | ImageAntiAlias | SHYXImageAntiAlias.xml | SVG | [有](shyx/ImageAntiAlias/README.md) | VMTK（其安装树中的 ITK） |
| SHYX Image TEASAR Centerlines | `vtkSHYXImageTeasarCenterline` | ImageTeasarCenterline | SHYXImageTeasarCenterline.xml | SVG | [有](shyx/ImageTeasarCenterline/README.md) | VTK |

### 工具

| 界面标签 | 类 | 目录 | XML | 图标 | README | 后端 |
|----------|----|------|-----|------|--------|------|
| SHYX Camera Adjust | `vtkSHYXCameraAdjust` | CameraAdjust | SHYXCameraAdjust.xml（`sources`，非 `filters`） | （无） | [有](shyx/CameraAdjust/README.md) | VTK（source，无输入）；预设存在节点属性里，Cameras 表 Add / Update / Delete / Apply |
| SHYX Camera Landmarks | `vtkSHYXCameraLandmarks` | CameraAdjust | SHYXCameraLandmarks.xml（`sources`） | 默认 SVG（待设计） | [有](shyx/CameraAdjust/CameraLandmarks.md) | VTK（source，无输入）；焦点小球、首列眼睛显隐、逐行恢复相机；状态保存 |
| SHYX AI Assistant | `pqSHYXAIAssistantPanel` | AIAssistant | —（View dock，`ParaViewPlugin/AIAssistant/`） | — | [有](shyx/AIAssistant/README.md) | 客户端 Qt（OpenAI 兼容 HTTP）。勾选 Web search 后多 `web_search` / `open_url` 两个工具，走 DeepSeek Search / Fetch API（`{Base URL}/v1/tools/search`、`/fetch`，按成功请求计费）。同一套工具另以本机 MCP 暴露（默认 `http://127.0.0.1:8765/mcp`）。Memory 为 `%APPDATA%/SHYX/AIAssistant/memory` 下的 Agent.md 与 skills，不进注册表、不进 state。无 SM XML / 无 VTK 模块；不要 `SHYXAIAssistant()` |

---

## 表示（Display 面板，非 Filters 菜单）

| 界面名 | 类 | 目录 | XML | README |
|--------|----|------|-----|--------|
| Pulse Glyphs | `vtkPulseGlyphRepresentation` | PulseGlyphRepresentation | PulseGlyphRepresentation.xml | [有](shyx/PulseGlyphRepresentation/README.md) |
| Animated Streamline | `vtkAnimatedStreamlineRepresentation` | AnimatedStreamlineRepresentation | AnimatedStreamlineRepresentation.xml | [有](shyx/AnimatedStreamlineRepresentation/README.md) |
| Point Label | `vtkPointLabelRepresentation` | PointLabelRepresentation | PointLabelRepresentation.xml | [有](shyx/PointLabelRepresentation/README.md) |
| Hologram | `vtkHologramRepresentation` | HologramRepresentation | HologramRepresentation.xml | [有](shyx/HologramRepresentation/README.md) |
| Graph | `vtkSHYXGraphRepresentation` | GraphRepresentation | GraphRepresentation.xml | [有](shyx/GraphRepresentation/README.md) |

Graph 已注册到 Display；助手支持 `describe_proxy('Graph')` 与 `inspect_view` 的 `GR_` 当前值，详见 [Graph README](shyx/GraphRepresentation/README.md)。

自定义 SM Domain（无菜单项）：`vtkSMSHYXSelectionBoundsDomain`（[`SelectionBoundsDomain/`](shyx/SelectionBoundsDomain/)），XML 标签 `SHYXSelectionBoundsDomain`。给 Alpha/Offset 的 Reset 按**选区** AABB 刷新（`SHYXSelectionFillAlphaReunionFilter`）；**Copy Input Selections** 也会对同一 Domain 做一次 Reset。无 ParaView 插件构建时与 Representation 一并排除。

---

## 仅客户端 Qt（无 VTK 模块）

| 功能 | 代码 | 图标 |
|------|------|------|
| Sphere Selection | `ParaViewPlugin/selection/SphereSelection/` | `SHYX_Sphere_Selection.svg` |
| Polygon Selection（左键加点、右键撤销、双击闭合；按钮右键 Select through） | `ParaViewPlugin/selection/PolygonSelection/` | `SHYX_Polygon_Selection.svg` |
| Grow Selection With Similar | `ParaViewPlugin/selection/GrowSelectionWithSimilar/` | `SHYX_Grow_Selection_With_Similar.svg` |
| Proximity Gap Selection | `ParaViewPlugin/selection/ProximityGapSelection/` | `SHYX_Proximity_Gap_Selection.svg` |
| Select Block（3D 视图 block 右键） | `ParaViewPlugin/selection/SelectBlock/` | ParaView `pqSelectBlock.svg` |
| Pick Center（3D 视图右键：用右键按下的位置设旋转中心，不再等左键） | `ParaViewPlugin/selection/PickCenter/` | ParaView `pqPickCenter.svg` |
| Select Similar（选择右键，By Normal 一次 Grow 完） | `ParaViewPlugin/selection/SelectSimilar/` | 复用 Grow 图标 |
| Fill Interior（选择右键，填充被选区围住的未选面） | `ParaViewPlugin/selection/SelectSimilar/` + Grow controller | （无独立图标） |
| Select Connected（选择右键，选中当前连通点/线/面/体） | `ParaViewPlugin/selection/SelectSimilar/` + Grow controller | （无独立图标） |
| Delete Selected Cells 快捷键（RenderView 里按 Delete 键：新建 SHYX Delete 并 Apply） | `ParaViewPlugin/selection/DeleteSelectionShortcut/` | （无独立图标） |
| Quick filter wheel（3D 视图里按住 ` / · 键约 200ms 即在光标处弹出轮盘；**鼠标移到扇区上松开该键即执行**，也可左键点击；在中心孔/环外松开、Esc 或点环外取消；第一格起始边固定在 9 点钟、之后顺时针；这一格是 **Last recent**（琥珀色，滤镜名下标 `(last recent)`）：上次新建的、带 `Input` 的滤镜（菜单、轮盘或其它创建都会更新；存在 `QSettings` 的 `SHYX/QuickFilterWheel/lastRecent`，还没有这条时用 ParaView Filters → Recent 里第一个仍带 `Input` 的；若它也在勾选里则不重复）；其余扇区由 **+** 的勾选列表决定，默认全不勾（还没有用过滤镜时只有 **+**）；列表分 SHYX 与 ParaView / VESPA built-in 两节，列出任意带 `Input` 的滤镜（含 SHYX Delete Selected Cells、Extract Surface、Contour、Clip 等）；选择存 `QSettings`（`SHYX/QuickFilterWheel/items`）；不可用的项灰显；不占用 Ctrl，Ctrl+点击/拖拽照常） | `ParaViewPlugin/selection/QuickFilterWheel/`（`pqSHYXQuickFilterWheelConfigDialog.*` 是勾选对话框） | （无独立图标） |
| Invert Selection（选择右键，反选） | `ParaViewPlugin/selection/SelectSimilar/` + Grow controller | （无独立图标） |
| Status notices（状态栏左侧 SHYX 提示） | `ParaViewPlugin/widgets/pqSHYXStatusNotifier.*` | （无） |
| File → Recovery（temp 文件夹里的 `.pvsm` 下拉，一键载入；`shyx_checkpoint_<UTC时间>_<PID>_<UUID>_<节点名>.pvsm`（后缀为最近触发保存的 Pipeline Browser 节点名，载入状态后为 `LoadedState`；支持中文、自定义名称，非法字符替换为下划线，最多 64 字符）每个 ParaView 进程独立维护——源进入 `MODIFIED`（每轮 Apply 的第一个待提交改动）、GUI 创建 source/filter/reader、Apply 成功（源变为 `UNMODIFIED`）、载入状态后覆盖写入（完整状态先写唯一临时文件，再通过 QSaveFile 原子替换；禁用直接写入回退，失败保留旧文件；每进程仅保留自己的单文件，正常关闭时删除本进程 checkpoint、崩溃时保留供恢复，更新后缀时先完成新文件再移除旧名称，会话锁不随名称变化，成功保存及退出时清理最旧非活动文件，最多 10 个，运行中实例受锁保护（超过 10 个运行实例时临时超限）；存的是已 apply 的 checked 值；每次写成功在状态栏 **SHYX Information** 弹一条提示）；菜单顶部可取消 **Auto-save checkpoint**，**Refresh** 后的 **Clear** 一键删除临时目录直属的全部 `.pvsm`（含手工状态和活动会话），取消本进程待执行的延迟保存并刷新列表，下次管线改动继续自动保存） | `ParaViewPlugin/Recovery/` | （无） |
| Vascular 菜单/工具条 | `ParaViewPlugin/VascularCategory/` + [`smxml/VESPAVascularCategory.xml`](../ParaViewPlugin/smxml/VESPAVascularCategory.xml) | 各滤镜的 SVG |

---

## 上游 VESPA 与 SHYX

**Filters → VESPA** 是 Kitware 原版滤镜，只作保留（对照上游行为与测试）；同类任务一般用 **SHYX**，多为升级版（诊断更细、开放网格布尔、多算法平滑、曲率自适应重网格、Alpha Wrap 按包围盒给 Alpha/Offset 等）。体积网格、流场、点云、选择工具等只有 SHYX。血管 CFD 主路径走 **Filters → Vascular**。
