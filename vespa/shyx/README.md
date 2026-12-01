# SHYX 模块总览

SHYX 是本仓库里 **一个作者命名空间**（[`vespa/shyx/`](.)），不是整个工程的中心。仓库布局见 [`../README.md`](../README.md)。**模块 ↔ 类 ↔ XML ↔ 菜单 ↔ 图标** 的完整对照以 [`../INVENTORY.md`](../INVENTORY.md) 为准。

每个子目录通常是独立 VTK 模块（自有 `vtk.module` / `DEPENDS` / **`SHYX*.xml`**，由 `vespa_plugin_xml()` 注册）。例外：[**AI Assistant**](./AIAssistant/README.md) 的**用户界面**是 View dock（`ParaViewPlugin/AIAssistant/pqSHYXAI*`），本目录只有文档，没有 VTK 模块或 SM XML；不要 `SHYXAIAssistant()`。需要 CGAL 的才依赖 `vtkCGALAlgorithm`；TetGen / VMTK / 纯 VTK 不要走 CGAL 基类。纯 VTK 的 Density Sampler / 点云 SDF 类名是 `vtkSHYX*`。骨架、切端、Surface-to-Volume 的 **vtk.module NAME** 是 `vtkSHYX*`，**C++ / XML `class=`** 仍是 `vtkCGAL*`。

`vtk.module` 的 **GROUPS**：`Core` / `Meshing` / `Vascular` / `Flow` / `PointCloud`（表示层为 `ParaView`）。

## 网格修复 / 几何

* [**Adaptive Isotropic Remesher**](./AdaptiveIsotropicRemesher/README.md) — 曲率自适应各向同性重网格（CGAL ≥ 6）；同模块含 **Remesh With Endpoint**
* [**Mesh Checker**](./MeshChecker/README.md) — 汤边 / 边界环 / 自交诊断，可选修复
* [**Auto Mesh Repair**](./AutoMeshRepair/README.md) — 前半段同 Mesh Checker；勾选后默认先抽出做 Alpha Wrap（port 2），再另一步 union 回去（CGAL ≥ 5.5）
* [**Alpha Wrapping**](./AlphaWrapping/README.md) — 点云/三角汤 → 水密 2-流形；Alpha/Offset 默认按包围盒最长边刷新（CGAL ≥ 5.5）
* [**Hole Fill**](./HoleFill/README.md) / [**Repair Degeneracies**](./RepairDegeneracies/README.md) / [**Edge Collapse**](./EdgeCollapse/README.md) / [**Subset Coarsen**](./SubsetCoarsen/README.md) / [**Boolean (relaxed)**](./BooleanOperation/README.md) / [**Shape Smoothing**](./ShapeSmoothing/README.md) — CGAL PMP
* [**Convex Hull**](./ConvexHullFilter/README.md)
* [**Stable Surface**](./StableSurface/README.md) — 与 Extract Surface 同一张边界，cell 按点号排序，下标跨执行不变
* [**Resample Lines**](./ResampleLines/README.md) — 线网 LineMerge / Fuse / Sample 三步可独立开关；LineMerge 二叉树两两合并；短分支保留两端；输出点数组 Degree
* [**Disconnected Region Fuse**](./DisconnectedRegionFuse/README.md)
* [**Extrude**](./Extrude/README.md) / [**Selection Append Patches**](./SelectionAppendPatches/README.md) / [**Delete Selected Cells**](./DeleteSelectedCells/README.md) / [**Extract Selection**](./ExtractSelectedCells/README.md) / [**Flip Selected Cells Winding**](./FlipSelectedCellsWinding/README.md)
* [**Selection: Fill, Alpha Wrap, Union**](./SelectionFillAlphaReunion/README.md) — CGAL ≥ 5.5；Alpha/Offset 默认 0 = 选区 AABB 最长边的 10%；Reset 按选区（[`SelectionBoundsDomain`](./SelectionBoundsDomain/README.md)）
* [**Mesh Simplification**](./MeshSimplification/README.md) — 子集约束、端点可移/不可移的多种简化策略
* [**Minimum OBB**](./MinimumOBB/README.md)
* [**Enhanced Ruler**](./EnhancedRuler/README.md)
* [**Surface Thickness**](./SurfaceThickness/README.md) — 顶点壁厚（默认自邻近，交叉面也可用；可选法向射线 / Shape Diameter）

## 血管与体积网格

**Vascular 工具条**（`ParaViewPlugin/smxml/VESPAVascularCategory.xml`，顺序固定）：骨架 → 切端 → 平面裁 → 端点重网格 → TetGen → PDC → 边界分配。下列其余项只在 **Filters → SHYX**。

* [**Skeleton Extraction**](./SkeletonExtraction/README.md) — **Vascular**
* [**Vessel End Clipper**](./VesselEndClipper/README.md) — **Vascular**
* [**Vessel Smoothing**](./VesselSmoothing/README.md) — **Vascular**
* [**Selection Plane Clipper**](./SelectionPlaneClipper/README.md) — **Vascular**
* [**TetGen**](./TetGen/README.md) — **Vascular**；同模块含 **TetGen Mesh Optimize**
* [**DataSet To Partitioned Collection**](./DataSetToPartitionedCollection/README.md) — **Vascular**
* [**Partitioned Collection Boundary Assignment**](./PartitionedCollectionBoundaryAssignment/README.md) — **Vascular**
* [**Surface To Volume Mesh**](./SurfaceToVolumeMesh/README.md) — SHYX only（CGAL Mesh_3）
* [**SnappyHexMesh**](./SnappyHexMesh/README.md) — 需 `VESPA_USE_SNAPPYHEXMESH`；PDC 分块当 STL patch；网格成功后可按块写 `0/shyx_BoundaryVariableN`；SHYX only
* [**Extended Feature Edge Mesh**](./ExtendedFeatureEdgeMesh/README.md) — 需 `VESPA_USE_SNAPPYHEXMESH`；OpenFOAM `extendedFeatureEdgeMesh` 分类特征边/点；接到 SnappyHexMesh Feature edges
* [**OpenFOAM eMesh Reader**](./EMeshReader/README.md) — File → Open / Sources；读 `.eMesh` 与 `extendedFeatureEdgeMesh` ASCII（不支持 gzip）；不依赖 OpenFOAM 运行时
* [**Tet Mesh Region Partition**](./TetMeshRegionPartition/README.md)
* [**Partitioned Collection Boundary Fields**](./PartitionedCollectionBoundaryFields/README.md)
* [**Partitioned Collection WSL Simulation**](./PartitionedCollectionWslSimulation/README.md)
* [**Partitioned Collection To OpenFOAM**](./PartitionedCollectionToOpenFOAM/README.md) — 体网格 PDC → `polyMesh`；SHYX only
* [**VMTK Centerlines**](./VmtkPolyDataCenterlines/README.md) / [**Opening Centerlines**](./VmtkOpeningCenterlines/README.md) / [**Centerline Merge**](./VmtkCenterlineMerge/README.md) — 需 `VESPA_USE_VMTK`
* [**Vascular Stent Placement**](./VascularStentPlacement/README.md) / [**Endpoint Stent Placement**](./EndpointStentPlacement/README.md)

## 流场

* [**Vortex Criteria**](./VortexCriteria/README.md)
* [**FTLE Filter**](./FTLEFilter/README.md) — Streamline 冻结当前帧；Pathline 对固定网格离散时间片做时域插值，输出 FTLE/FTLEValid
* [**Clebsch Map Filter**](./ClebschMapFilter/README.md) — 可选 MKL
* [**Vector Field Topology**](./VectorFieldTopology/README.md) — 包装 VTK `vtkVectorFieldTopology`
* [**Auto Streamline**](./AutoStreamline/README.md)
* [**Interactive Stream Tracer**](./InteractiveStreamTracer/README.md) — Line / Sphere / Rectangle（平面）种子；端点 / 球心 / 矩形中心释放时吸附表面顶点（Snap target 可选其它节点，默认父节点）；球在面板或右键拖动调半径
* [**Bidirectional Streamline Merge**](./BidirectionalStreamlineMerge/README.md)

## 点云 / 采样 / 映射

* [**Density-Based Sampler**](./DensityBasedSampler/README.md) — 纯 VTK
* [**Array Probability Point Cull**](./ArrayProbabilityPointCull/README.md)
* [**Radius Neighbor Count**](./RadiusNeighborCount/README.md)
* [**Point Cloud Surface SDF**](./PointCloudSurfaceSDF/README.md) — 纯 VTK；勿与 PMP 体素 SDF 混淆
* [**Geodesic Distance**](./GeodesicDistance/README.md)
* [**Surface Tip Extractor**](./SurfaceTipExtractor/README.md)
* [**Array Curve Mapper**](./ArrayCurveMapper/README.md)

## 图像 / 体素

* [**Image Morphology**](./ImageMorphology/README.md) — `vtkImageData` 点标量：膨胀/侵蚀/开闭、形态学梯度、顶帽、击中-击不中（Box / Cross / Ellipsoid）
* [**Image AntiAlias**](./ImageAntiAlias/README.md) — 二值体素消台阶（Whitaker / ITK `AntiAliasBinaryImageFilter`，ITK 来自 `VMTK_DIR`）；可选 Resample Factor 加密/减粗；需 `VESPA_USE_VMTK`
* [**Image TEASAR Centerlines**](./ImageTeasarCenterline/README.md) — 从 `vtkImageData` 掩膜/标签提中心线折线（TEASAR），不经过表面，不依赖 VMTK

## 工具

* [**Camera Landmarks**](./CameraAdjust/CameraLandmarks.md) — **Sources → SHYX**：记录相机并用小球标记焦点；首列眼睛逐行或统一显隐，行末按钮快速恢复视角和旋转中心，预设随工程保存
* [**Camera Adjust**](./CameraAdjust/README.md) — **Sources → SHYX**（源节点，无输入）：命名相机预设存在节点自己的属性里，不占用全局视图相机；Cameras 表 **Add**（抓当前 RenderView）/ **Update** / **Delete** / **Apply**。输出每个预设一个点（Point Gaussian），点数组 `CameraIndex` / `CameraName`
* [**AI Assistant**](./AIAssistant/README.md) — **View → SHYX AI Assistant** 可勾选停靠窗口；Send / Run script 跑 ParaView Python（需 ParaView 开启 Python）
* **Proximity Gap Selection** — RenderView 标题栏：按 ε 选出不同连通域（含封闭壳体）的近距接触带。按钮为开关：打开后才计算；打开时在按钮上滚轮改 ε。默认 **Single nearest region**。可选 **Toward opposite center**（默认关）。结果可交给 [**Selection: Fill, Alpha Wrap, Union**](./SelectionFillAlphaReunion/README.md)。`ParaViewPlugin/selection/ProximityGapSelection/`
* **Select Block** — 3D 视图右键复合 block（如 `Part_1`）先清当前选择再全选该块 cell；`ParaViewPlugin/selection/SelectBlock/`
* **Select Similar** — 有 cell 选择时右键 **Select Similar → By Normal**，按法向一次 Grow 完；`ParaViewPlugin/selection/SelectSimilar/`（阈值与标题栏 Grow 共用）
* **Fill Interior** — 有 cell 选择时右键 **Fill Interior**，把被当前选区完全围住的未选面补进选择（开放网格上仍连到开口的区域不填）
* **Select Connected** — 有点或 cell 选择时右键 **Select Connected**，选中当前选区所在连通区域（点沿网格、线共顶点、面共边、体共面；不相接的其它连通域不选）
* **Invert Selection** — 有 cell 选择时右键 **Invert Selection**，反选当前数据集上的 cell

## 表示

* [**Graph Representation**](./GraphRepresentation/README.md) — Display `Graph`，绘制顶点/线/面/体及标签；助手支持 Display 参数与当前值查询

* [**Pulse Glyph Representation**](./PulseGlyphRepresentation/README.md) — 动画管理器在 `ParaViewPlugin/Representations/pqPulseGlyphAnimationManager`
* [**Animated Streamline Representation**](./AnimatedStreamlineRepresentation/README.md) — 动画管理器在 `ParaViewPlugin/Representations/pqAnimatedStreamlineAnimationManager`
* [**Point Label Representation**](./PointLabelRepresentation/README.md) — Display 面板点标签
* [**Hologram Representation**](./HologramRepresentation/README.md) — 三角线框 + 菲涅尔鬼面 + 三种 flow（Foam / Turbulence warp / Maelstrom）。体网格拆成全部面（含内部）。动画管理器在 `ParaViewPlugin/Representations/pqHologramAnimationManager`

---

构建选项、成对滤镜说明、以及插件菜单总表：根目录 [**VESPA_Plugin_功能说明.md**](../../VESPA_Plugin_功能说明.md)。
