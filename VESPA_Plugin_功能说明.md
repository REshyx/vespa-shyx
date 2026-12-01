# VESPA 插件功能说明

本文档说明在 ParaView 中通过 **VESPAPlugin** 暴露的数据源、滤镜与表示（Representation）。

仓库定位是 **VTK / ParaView 插件聚合**：Kitware 原版 VESPA（CGAL 网格）只是其中一块，SHYX 以及其他作者目录各自带 `vtk.module` 与依赖（CGAL / TetGen / VMTK / 纯 VTK 等）。目录约定见 [`vespa/README.md`](vespa/README.md)；**完整对照表**见 [`vespa/INVENTORY.md`](vespa/INVENTORY.md)。ParaView 菜单分为 **VESPA**、**SHYX** 与精选 **Vascular** 工具条。开启 **`VESPA_BUILD_PV_PLUGIN=ON`** 才会生成插件；部分滤镜依赖可选开关（见下文「构建与可选组件」）。

---

Python 调用需区分 **XML/Server Manager 标识**与 Python 名称：构造器和点属性通常按 `label` 清洗生成，不能直接假定等于 XML `name`。对已取得的 proxy，可用 `SetPropertyWithName('SM键', value)` / `GetPropertyValue('SM键')`；Display 的 exposed 属性是例外：`disp.PG_Animate`、`disp.AS_TimeScale` 等暴露名本身可作为 Python 点属性。

## 构建与可选组件

| CMake 选项 | 作用 |
|------------|------|
| **`VESPA_BUILD_PV_PLUGIN`** | 默认 ON；关闭则不构建 ParaView 插件。 |
| **`VESPA_USE_CGAL`** | 为 ON（默认）时才编译依赖 CGAL 的模块，并 `find_package(CGAL)`。OFF 时跳过原版 VESPA 与所有 `DEPENDS vtkCGALAlgorithm` / `CGAL::CGAL` 的 SHYX 滤镜。 |
| **`VESPA_USE_VMTK`** | ON 时编 VMTK 中心线三个滤镜（Centerlines / Opening Centerlines / Centerline Merge），以及 **SHYX Image AntiAlias**（用 VMTK 安装树里的 ITK，不另装一份）。 |
| **`VESPA_USE_SNAPPYHEXMESH`** | ON 时编 SnappyHexMesh（仓库内 `shyx-snappyhex/` adapter + `FOAM_SOURCE_DIR` 官方源码）。 |
| **`USE_CERES`** | 找到 Ceres 且为 ON 时才编 **VESPA Mesh Smoothing**（内部变量 `VESPA_MESH_SMOOTHING`）。 |
| **`VESPA_USE_MKL`** | 构建含 MKL 时，**SHYX Clebsch Map Filter** 中可选用 MKL 直接法求解器。 |
| **`VESPA_USE_SMP`** | 部分滤镜内部并行（Density Sampler、Array Probability Point Cull、Clebsch、Bidirectional Streamline Merge、Disconnected Region Fuse、Tet Mesh Region Partition）。**SHYX Radius Neighbor Count** / **SHYX Surface Thickness** / **SHYX Image Morphology** 使用 VTK 自带的 **vtkSMPTools**，不依赖此开关。 |
| **（CGAL 版本，内部状态）** | CGAL ≥ 5.5 时内部 `VESPA_ALPHA_WRAPPING` 打开（VESPA/SHYX Alpha Wrapping / Selection Fill / Auto Mesh Repair XML）。CGAL ≥ 6.0 时内部 `VESPA_ADAPTIVE_REMESHING` 打开（Adaptive Remesher / Remesh With Endpoint）。二者不是 cmake-gui 用户开关。 |

客户端若使用 Qt 版 ParaView，插件还可注册 **Pulse Glyph** / **Animated Streamline** / **Hologram** 相关的自动启动管理器与自定义面板（如数组曲线映射面板）；表示类型仍可在显示面板中选择。

---

## ParaView 中暴露内容一览

### 数据源（`sources`）

| 名称（界面标签） | 说明 |
|------------------|------|
| **CGAL Point Cloud Reader** | 读取 `.las`、`.off`、`.ply`、`.xyz` 点云。 |
| **SHYX OpenFOAM eMesh Reader** | 读取 ASCII `.eMesh` / `.extendedFeatureEdgeMesh`；File → Open 或 Sources → SHYX。 |
| **SHYX Camera Adjust** | 相机预设表（`vtkSHYXCameraAdjust`，`SHYXCameraAdjust.xml`）。预设保存在节点自己的属性里，不占用全局视图相机；见下文「SHYX Camera Adjust」。 |

### 滤镜（`filters`，按菜单分类）

**Filters → VESPA**（及可选项）：

| 界面标签 |
|----------|
| VESPA Delaunay 2D |
| VESPA Boolean Operation |
| VESPA Isotropic Remesher |
| VESPA Mesh Checker |
| VESPA Mesh Deformation |
| VESPA Mesh Subdivision |
| VESPA Hole Filling |
| VESPA Region Fairing |
| VESPA Shape Smoothing |
| VESPA Poisson Surface Reconstruction Delaunay |
| VESPA Advancing Front Surface Reconstruction |
| VESPA PCA Estimate Normals |
| VESPA Alpha Wrapping（CGAL ≥ 5.5 时自动注册） |
| VESPA Mesh Smoothing（需 `USE_CERES`） |

**Filters → SHYX**（下列均出现在 SHYX 菜单；标 Vascular 的同时进入 Filters → Vascular 工具条，顺序固定）：

| 界面标签 | 备注 |
|----------|------|
| SHYX Mesh Checker | 诊断+修复；优先于 VESPA Mesh Checker |
| SHYX Auto Mesh Repair | 前半段同 Mesh Checker；勾选后默认抽出做 Alpha Wrap，再另一步 union；CGAL ≥ 5.5 |
| SHYX Alpha Wrapping | 与 VESPA Alpha Wrapping 成对；Alpha/Offset 按包围盒自动建议；CGAL ≥ 5.5 |
| SHYX Hole Fill (CGAL) | 与 VESPA Hole Filling 成对 |
| SHYX Repair Degeneracies (CGAL) | |
| SHYX Boolean (CGAL, relaxed) | 不要求封闭；可选合并前 close（fill hole），默认关；与 VESPA Boolean 成对 |
| SHYX Shape Smoothing | 三算法；与 VESPA Shape Smoothing 成对 |
| SHYX Edge Collapse (CGAL) | |
| SHYX Subset Coarsen | 不加新点、存活点不动 |
| SHYX Adaptive Isotropic Remesher | CGAL ≥ 6 |
| SHYX Remesh With Endpoint | CGAL ≥ 6；**Vascular** |
| SHYX Convex Hull | |
| SHYX Stable Surface | 与 Extract Surface 同一张边界；cell 按点号排序，下标可进 state |
| SHYX Resample Lines | 线网 LineMerge / Fuse / Sample 三步可独立开关；LineMerge 二叉树两两合并；短分支保留两端；输出点数组 Degree |
| SHYX Disconnected Region Fuse | |
| SHYX Extrude | Point/Poly + Front/Side/Back；Average Normals 接替 Selection Extrude |
| SHYX Selection Append Patches | 选区 / 管线 / box·sphere 抽出为 PDC patch |
| SHYX Delete Selected Cells / Extract Selection / Flip Selected Cells Winding | Extract 按选区输出 PolyData 或 UnstructuredGrid，不强制 UG；Delete/Extract 均可 Invert Selection。三维视图里按 **Delete** 键会新建 Delete 并 Apply |
| SHYX Selection: Fill, Alpha Wrap, Union | CGAL ≥ 5.5；Alpha/Offset 默认 0 = 选区 AABB 最长边 10% |
| SHYX Mesh Simplification | CGAL 表面简化 |
| SHYX Minimum OBB | |
| SHYX Enhanced Ruler | |
| SHYX Skeleton Extraction | **Vascular** |
| SHYX Vessel End Clipper | **Vascular** |
| SHYX Vessel Smoothing | **Vascular** |
| SHYX Selection Plane Clipper | **Vascular** |
| SHYX Surface to Volume Mesh | CGAL Mesh_3 |
| SHYX TetGen / TetGen Mesh Optimize | **TetGen** 在 Vascular |
| SHYX SnappyHexMesh | 需 `VESPA_USE_SNAPPYHEXMESH`；**Filters → SHYX**；PDC 分块当 STL；网格后可按块写 `0/shyx_BoundaryVariableN` |
| SHYX Extended Feature Edge Mesh | 需 `VESPA_USE_SNAPPYHEXMESH`；OpenFOAM `extendedFeatureEdgeMesh` 分类特征边/点；接到 SnappyHexMesh Feature edges |
| SHYX Tet Mesh Region Partition | |
| SHYX DataSet To Partitioned Collection | **Vascular** |
| SHYX Partitioned Collection Boundary Assignment | **Vascular** |
| SHYX Partitioned Collection Boundary Fields | |
| SHYX Partitioned Collection WSL Simulation | |
| SHYX Partitioned Collection To OpenFOAM | 体网格 PDC → `polyMesh`；**Filters → SHYX** |
| SHYX VMTK Centerlines / Opening Centerlines / Centerline Merge | 需 `VESPA_USE_VMTK` |
| SHYX Vascular Stent Placement / Endpoint Stent Placement | |
| SHYX Density-Based Volume Sampler | 纯 VTK |
| SHYX Array Probability Point Cull | |
| SHYX Radius Neighbor Count | |
| SHYX Point Cloud Surface SDF | 纯 VTK；勿与 PMP 体素 SDF 混淆 |
| SHYX Geodesic Distance / Surface Tip Extractor | |
| SHYX Surface Thickness | 纯 VTK；默认自邻近壁厚，交叉面也可用 |
| SHYX Array Curve Mapper | |
| SHYX Vortex Criteria / FTLE / Clebsch Map | Clebsch 可选 MKL |
| SHYX Vector Field Topology | 包装上游 VTK |
| SHYX Auto Streamline / Bidirectional Streamline Merge | |
| SHYX Interactive Stream Tracer | Line / Sphere / Rectangle（平面）可交互种子；释放时吸附表面顶点（Snap target 下拉可选其它节点的表面，默认父节点）；球在面板或右键拖动调半径 |
| SHYX Image Morphology | 纯 VTK；`vtkImageData` 形态学（胀/蚀/开闭/形态学梯度/顶帽/击中）；勿与 Gradient Magnitude、Median 混淆 |
| SHYX Image AntiAlias | 需 `VESPA_USE_VMTK`；用 VMTK 自带 ITK 的 Whitaker 抗锯齿消体素台阶；输出 float level set，Contour 0 |
| SHYX Image TEASAR Centerlines | 纯 VTK；从 `vtkImageData` 提中心线折线（TEASAR），不是 VMTK 表面中心线 |

**Filters → Vascular**（工具条顺序）：Skeleton Extraction → Vessel End Clipper → Vessel Smoothing → Selection Plane Clipper → Remesh With Endpoint → TetGen → DataSet To Partitioned Collection → Boundary Assignment。

上游 VESPA 只作保留、SHYX 一般为升级版，见 [`vespa/INVENTORY.md`](vespa/INVENTORY.md) 末节。

### 表示（`representations`）

在显示面板中作为 **GeometryRepresentation** / **SurfaceRepresentation** 的扩展子类型出现（名称以界面为准）：

| 名称 | 说明 |
|------|------|
| **Pulse Glyphs**（`PulseGlyphRepresentation`） | 基于 `Glyph3DRepresentation` 的脉冲缩放/旋转 glyph，GPU 实例化路径上随时间变化。 |
| **Animated Streamline**（`AnimatedStreamlineRepresentation`） | 基于 `SurfaceRepresentation` 的流线类网格 GPU 动画表示。 |
| **Point Label**（`PointLabelRepresentation`） | 表面表示上叠加点数据文本标签。 |
| **Hologram**（`HologramRepresentation`） | 三角线框 + 菲涅尔鬼面 + 模型坐标流动（跟着物体变换）。体网格拆成全部面（含内部）。 |
| **Graph**（`SHYXGraphRepresentation`） | 顶点圆盘、线、面、体及其标签；Display 与助手参数/当前值查询均已接入。 |

视图工具：球选（Sphere Selection）、多边形选区（Polygon Selection：左键加点、右键撤销上一点、双击闭合；在标题栏按钮上右键可勾选 Select through，默认只选可见表面 cell，勾选后沿视线把挡住的 cell 也选上）、按属性扩张选区（Grow Selection With Similar）、近距断口选区（Proximity Gap Selection，按 ε 选不连通但邻近的接触带）为客户端 Qt，无独立 VTK 模块。复合数据（如 PDC 的 `Part_1`）在 3D 视图右键菜单中有 **Select Block**，会先清除当前选择再选中该 block 的全部 cell。有点或 cell 选择时右键还有 **Select Connected**（选中当前连通的点/线/面/体）、**Delete Selected Cells**（与快捷键 **Delete** 相同：新建 SHYX Delete Selected Cells 并 Apply）、有 cell 选择时还有 **Invert Selection**（反选）、**Select Similar → By Normal**（按法向一次 Grow 完，与标题栏 Grow 共用二面角阈值）和 **Fill Interior**（把被当前选区完全围住的未选面补进选择）。在 3D 视图里**按住 ` 键（中文布局的 · 键）**约 200 ms 就会在光标处弹出**快捷滤镜轮盘**，不需要移动鼠标即可出现：**鼠标移到某个扇区上松开 ` 键就直接执行**（不必再左键点击；左键点击同样可用），在中心孔或环外松开则取消；第一格起始边固定在 9 点钟、之后顺时针排列。这一格是 **Last recent**（琥珀色，滤镜名下标 `(last recent)`），显示上次新建的、带 `Input` 的滤镜（从菜单、轮盘或其它地方新建都会更新；若该滤镜也在勾选里则不重复出现）。其余扇区来自勾选列表（默认不勾选；还没有用过滤镜时轮盘只有 **+**）。最后有一个 **+** 扇区，点开后是带搜索框的勾选列表，分 **SHYX** 与 **ParaView / VESPA built-in** 两节，列出当前构建里所有带 `Input` 的滤镜（SHYX 滤镜、ParaView 自带滤镜如 Contour / Clip / Threshold / Extract Surface，以及上游 VESPA）；需要「Delete 选区」就勾 **SHYX Delete Selected Cells**（会用当前选区，等同 Delete 键），需要抽表面就勾 **Extract Surface**（`DataSetSurfaceFilter`）。勾选结果存在 `QSettings`（组 `SHYX/QuickFilterWheel`，键 `items`），下次启动仍在；轮盘的 **+** 扇区始终保留。松开该键、Esc、点中心孔或轮盘外部即取消，不可用的项灰显。不占用 Ctrl，Ctrl+点击 / Ctrl+拖拽、Ctrl+快捷键都照常。**SHYX AI Assistant** 在 **View** 菜单中作为可勾选停靠窗口（OpenAI 兼容；**Run script** 执行代码框）。

---

## 数据源

### CGAL Point Cloud Reader

**功能**：读取 CGAL 点云数据文件，支持格式 `.las`、`.off`、`.ply`、`.xyz`。

### SHYX Camera Adjust

**功能**：把相机配置存进 pipeline 节点，而不是全局视图或脚本变量。一个 `SHYX Camera Adjust`（Sources → SHYX，源节点，无输入）自带一张 **Cameras** 表，可以给同一条分支保存任意多个命名机位；工程保存 / Load State 时预设跟着节点走。

| 面板操作 | 说明 |
|----------|------|
| **Add (current camera)** | 抓取当前活动 RenderView 的 Position / FocalPoint / ViewUp / ViewAngle / ParallelScale / ParallelProjection，追加一行（默认名 `Camera_N`）。 |
| **Update selected** | 用当前相机覆盖选中的第一行，名字不变。 |
| **Delete selected** | 删除选中的一行或多行（Ctrl / Shift 多选）。 |
| **Apply to view** | 把选中行的机位设回活动 RenderView 并重绘。双击非 Name 单元格等同 Apply。 |

Name 列可双击改名；Position / Focal Point / View Up / Angle / Scale 只读显示（精度足够核对，完整数值存在属性里）。属性本身是换行分隔的文本，便于脚本读写：

| 属性 | 每行内容 |
|------|----------|
| `CameraNames` | 预设名 |
| `CameraPositions` | `x,y,z`，相机位置 |
| `CameraFocalPoints` | `x,y,z`，焦点 |
| `CameraViewUps` | `x,y,z`，上方向 |
| `CameraLens` | `viewAngle,parallelScale,parallelProjection`（0 透视 / 1 平行投影） |

输出是每个预设一个顶点（位置 = `CameraPositions`），点数据 `CameraIndex` / `CameraName`，字段数据 `CameraPositions` / `CameraFocalPoints` / `CameraViewUps` / `CameraLens`；XML 默认用 **Point Gaussian** 显示，所以能在 3D 里看到机位点，也可以切 **Point Label** 用 `CameraName` 标名字。输出本身**不会**移动相机，只有 Apply 才会。

Python：`c = SHYXCameraAdjust(CameraNames='Front\nSide')` 后写 `CameraPositions` 等属性；面板是常规编辑方式。AI 助手里用 `describe_proxy('camera adjust')` 查参数。

---

## 一、VESPA 滤镜

### 1. VESPA Advancing Front Surface Reconstruction

**功能**：基于 CGAL Advancing Front 方法从无组织点云选择三角形的重建滤镜。算法不保证生成封闭曲面；封装只装配新重建的 facets，不把输入已有面混入输出；point/field 属性可复制，旧 cell 属性不直接附到新面。

| 参数 | 类型 | 默认值 | 说明 |
|------|------|--------|------|
| **Perimeter** | double | 0.0 | 周长界（Perimeter bound），用于控制边界边长。 |
| **Radius Ratio Bound** | double | 5.0 | 候选三角形与已接表面三角形半径比的筛选阈值（CGAL beta-wedge 外判定），不是四面体的外接球半径/最短边比。 |

---

### 2. VESPA Alpha Wrapping（可选，CGAL ≥ 5.5 时内部 `VESPA_ALPHA_WRAPPING` 打开）

**功能**：从点云或三角面片汤（triangle soup）生成**严格包住输入的 2-流形网格**。输出保证水密、可定向。输入支持点和三角形；不要求输入已是流形。日常管线请用 **SHYX Alpha Wrapping**（Alpha/Offset 为绝对长度，默认按包围盒最长边刷新）。

| 参数 | 类型 | 默认值 | 说明 |
|------|------|--------|------|
| **Use Absolute Thresholds** | bool | false | 为 false 时，Alpha 和 Offset 为包围盒对角线长度的百分数（乘值/100）；为 true 时为绝对长度。 |
| **Alpha** | double | 5.0 | 控制结果网格中面的最大外接圆半径。越小越能进入凹陷区域，细节越多。 |
| **Offset** | double | 3 | 控制结果相对输入的“膨胀”量。须为正，以保证 2-流形输出。 |
| **Interpolate attributes**（高级） | bool | true | 是否将点属性插值到结果网格。 |

---

### 3. VESPA Boolean Operation

**功能**：对两个**封闭、三角化的网格**做布尔运算，得到封闭网格。需要两个输入：主输入（Input）与第二输入（Source）。

| 参数/输入 | 类型 | 默认值 | 说明 |
|-----------|------|--------|------|
| **Operation Type** | enum | Difference | 运算类型：**Difference**（差集）、**Intersection**（交集）、**Union**（并集）。 |
| **Source 连接** | 第二输入 | — | 第二个 vtkPolyData，与主输入做布尔运算。 |
| **Interpolate attributes** | bool | true | 是否将属性插值到结果网格（高级选项）。 |

---

### 4. VESPA Delaunay 2D

**功能**：对**平面上的**点、边、多边形做 2D Delaunay 三角化。输入须落在某一平面（沿 x、y 或 z 的平面）；边约束可以相交，只要不需要在交点处插入新点。

**参数**：无额外参数。只需一个 vtkPolyData 输入（点、线或面，需共面）。

---

### 5. VESPA Hole Filling（Patch Filling）

**功能**：在三角网格上**填充孔洞或补丁**。可配合第二个输入（Selection）指定要移除的三角形或点，再对形成的洞用 CGAL 的三角化+细化+光顺方法填充。也可用于填充“隧道”（选中内部单元后填充）。

| 参数/输入 | 类型 | 默认值 | 说明 |
|-----------|------|--------|------|
| **Selection 连接** | 可选第二输入 | — | vtkSelection：要删除的三角形或点，形成待填充的洞/区域。不设则填充网格上检测到的洞。 |
| **Fairing Continuity** | int | 1 | 边界切向连续性：**0** = C0（平面填充）、**1** = C1、**2** = C2。 |
| **Interpolate attributes** | bool | true | 是否插值属性（高级）。 |

---

### 6. VESPA Isotropic Remesher

**功能**：使用 CGAL 的**各向同性重网格**对三角网格重划分，使边长更均匀，并**保护特征边**（根据角度阈值识别）。

| 参数 | 类型 | 默认值 | 说明 |
|------|------|--------|------|
| **Target Length** | double | 1.0 | 目标边长。 |
| **Protection Angle** | double | 45 | 特征边角度阈值（度）。二面角超过此值的边在重网格时会被保护。 |
| **Number Of Iterations** | int | 1 | CGAL 各向同性重网格的迭代次数。 |
| **Interpolate attributes** | bool | true | 是否插值属性（高级）。 |

---

### 7. VESPA Mesh Checker

**功能**：对网格做**诊断**，检查流形性、自交、水密性等；可选尝试修复非共形网格。

| 参数 | 类型 | 默认值 | 说明 |
|------|------|--------|------|
| **Check Watertight** | bool | true | 是否检查网格封闭且围成体积（水密）。 |
| **Check Intersect** | bool | true | 是否检查自交。 |
| **Attempt Repairing Mesh** | bool | false | 是否尝试修复非共形网格（会触发一次深拷贝）。 |

---

### 8. VESPA Mesh Deformation

**功能**：通过将**控制点**移动到目标位置来**变形表面网格**；可定义 ROI（感兴趣区域），使变形在控制点附近平滑传播。  
三个输入：端口 0 = 待变形网格（点需有唯一 ID）；端口 1 = 控制点目标位置（按 ID 对应）；端口 2 = 可选 ROI 的 vtkSelection。未指定 ROI 时，仅移动控制点，其余网格不变。

| 参数/输入 | 类型 | 默认值 | 说明 |
|-----------|------|--------|------|
| **Source 连接** | 第二输入 | — | vtkPointSet：控制点的目标位置（通过 ID 与网格点对应）。 |
| **Selection 连接** | 第三输入 | — | vtkSelection：ROI；不设则仅移动控制点。 |
| **Deformation mode** | enum | Smooth | **Smooth**：最小化非线性变形；**Enhanced As Rigid As Possible**：尽量保持局部形状（ARAP）。 |
| **Global Point ID Array** | string | "" | 用于 ROI 与控制点的 ID 数组名；空则使用点的 GlobalIds。 |
| **Number Of Iterations** | int | 5 | 变形迭代次数（1–20）。 |
| **Tolerance** | 数值 | 约 1e-4 | 能量收敛容差（XML 中为整型属性存储）；**0** 表示不使用能量准则。 |
| **Copy attributes**（高级） | bool | true | 是否将属性拷贝到结果网格。 |

---

### 9. VESPA Mesh Smoothing（可选，需找到 Ceres 且 `USE_CERES=ON`）

**功能**：对三角网格做**几何平滑**。支持两种模式：**Tangential relaxation**（在顶点局部切平面内做面积拉普拉斯平滑）和 **Angle and area smoothing**（均衡相邻边夹角与三角形面积）。边界顶点被约束不移动。

| 参数 | 类型 | 默认值 | 说明 |
|------|------|--------|------|
| **Smoothing Method** | enum | Tangential relaxation | **Tangential relaxation**：切平面拉普拉斯；**Angle and area smoothing**：角度与面积平滑。 |
| **Number Of Iterations** | int | 10 | 平滑迭代次数（1–25）。 |
| **Use Safety Constraints** | bool | false | 为 false 时允许所有移动；为 true 时启用安全约束。 |
| **Copy attributes**（高级） | bool | true | 是否拷贝属性到结果网格。 |

---

### 10. VESPA Mesh Subdivision

**功能**：对多边形网格做**细分**，通过插入新点细化并平滑网格。支持多种细分规则。

| 参数 | 类型 | 默认值 | 说明 |
|------|------|--------|------|
| **Subdivision Type** | enum | Sqrt3 | 细分方法：**Catmull-Clark**（PQQ）、**Loop**（PTQ）、**Doo-Sabin**（DQQ）、**Sqrt3**。 |
| **Number Of Iterations** | int | 1 | 细分迭代次数（1–10）。 |
| **Interpolate attributes** | bool | true | 是否插值属性（高级）。 |

---

### 11. VESPA PCA Estimate Normals

**功能**：对**无组织点云**按固定邻居数做 PCA 法向估计，并可进行法向定向与删除无法定向的点；当前封装未提供半径邻域模式。

| 参数 | 类型 | 默认值 | 说明 |
|------|------|--------|------|
| **Number of Neighbors** | int | 18 | PCA 估计法向时使用的邻域点数。 |
| **Orient Normals** | bool | true | 是否对法向进行定向（如最小生成树定向）。 |
| **Delete unoriented normals** | bool | true | 是否删除无法定向的法向（及对应点）。 |

---

### 12. VESPA Poisson Surface Reconstruction Delaunay

**功能**：从**带定向法向的点云**做泊松表面重建。先求隐函数，再从中提取等值面得到三角网格。假设输入点云噪声和离群点较少。

| 参数 | 类型 | 默认值 | 说明 |
|------|------|--------|------|
| **Min Triangle Angle** | double | 20.0 | 最小三角形角（度）。 |
| **Max Triangle Size** | double | 2.0 | 最大三角形边长（相对点云平均间距的倍数）。 |
| **Distance** | double | 0.375 | 表面近似误差（相对点云平均间距）。 |
| **Generate Surface Normals** | bool | true | 是否（重新）生成表面法向。 |

---

### 13. VESPA Region Fairing

**功能**：对三角网格上的**指定区域**做光顺（fairing），使用 CGAL 的 `fair` 方法，常用于**盲孔**等区域的光顺。需通过 Selection 指定要光顺的区域。

| 参数/输入 | 类型 | 说明 |
|-----------|------|------|
| **Selection 连接** | 第二输入 | vtkSelection：要光顺的区域（如孔洞边界或区域内的单元）。 |
| **Interpolate attributes** | bool | 默认 true（高级）：是否插值属性。 |

---

### 14. VESPA Shape Smoothing

**功能**：基于**平均曲率**对网格顶点进行移动，平滑整体形状。通过迭代次数和时间步长控制平滑强度；时间步越大，单步变形越大。

| 参数 | 类型 | 默认值 | 说明 |
|------|------|--------|------|
| **Number Of Iterations** | int | 1 | 平滑迭代次数（1–10）。 |
| **Time Step** | double | 1e-4 | 时间步长（平滑速度）。典型范围约 1e-6～1；越大形状变化越快。 |
| **Copy attributes**（高级） | bool | true | 是否拷贝属性到结果网格。 |

---

## 二、SHYX 滤镜

### 15. SHYX Skeleton Extraction

**功能**：对**封闭（水密）、无边界、三角化**的表面网格提取 1D 曲线骨架（Curve Skeleton）。基于 CGAL 的 **Mean Curvature Flow Skeletonization**：先对网格进行平均曲率流收缩，再将收缩后的 meso-skeleton 转换为骨架图，最后输出为一组折线（polyline）。  
输出为 `vtkPolyData`（Points + Lines），可直接在 ParaView 中显示为线框/骨架。

| 参数 | 类型 | 默认值 | 说明 |
|------|------|--------|------|
| **Max Iterations** | int | 500 | 收缩的最大迭代次数。 |
| **Area Threshold** | double | 1e-4 | 收敛阈值。面积变化小于该比例时认为收敛；值越小骨架越细，但更耗时。 |
| **Max Triangle Angle (deg)** | double | 110 | 局部重网格参数，过大的三角形可能被拆分。 |
| **Min Edge Length** | double | **0.001×轴对齐包围盒最长边** | 局部重网格参数，过短边可能被塌缩。自动为包围盒最长边的 **0.001** 倍（ParaView `BoundsDomain` scaled_extent，`scale_factor=0.001`；缩放 + 重置）。属性默认 `0` 表示自动。 |
| **Quality / Speed Tradeoff (w_H)** | double | 0.1 | 收缩速度与质量权衡。值越小收敛更快，骨架质量可能下降。 |
| **Medially Centered** | bool | true | 是否做 medial centering，开启时骨架更接近中轴，但更耗时。 |
| **Medial Centering Tradeoff (w_M)** | double | 0.2 | medial centering 的平滑/靠近中轴权衡。 |
| **Append Cap Endpoints** | bool | false | 后处理：把 cell **EndpointIndex**（可改数组）首分量 > 0 的每个连通端帽片的面积加权中心，用一条线段接到骨架上最近的点；落在边内部则拆边插入顶点。接到的点度数 > 1 时视为新分支（不是续叶端）：该 stub 的 cell **`NewCapBranch`** = 1，并 warning；其余单元为 0。用于已封口网格（如 Vessel End Clipper 之后再提骨架）。数组缺失或没有正值单元时跳过。 |

---

### 16. SHYX Vessel End Clipper

**功能**：在血管表面网格的骨架端点处**平切血管末端**，用于 CFD 入口/出口边界。在骨架的度数为 1 的顶点处放置垂直于中心线的切割平面，得到平整截面。

| 输入/参数 | 类型 | 默认值 | 说明 |
|-----------|------|--------|------|
| **Input** | vtkPolyData | — | 待裁剪的血管表面网格。 |
| **Centerline** | vtkPolyData | — | 中心线骨架（如 SHYX Skeleton Extraction 输出）。 |
| **Clip Offset** | double | 0.0 | 沿中心线切向平移切割平面的距离。正向外，负向内。 |
| **Tangent Depth** | int | 1 | 估计切向时沿骨架向内走的边数，越大切向越平滑。 |
| **Min Branch Length** | double | 0 | 短于该弧长的端点默认不勾选；0 = 全部勾选。界面 BoundsDomain 建议约 AABB 最长边的 1%。 |
| **Cap Endpoints** | bool | true | 是否在裁剪后的孔洞处用 CGAL `triangulate_refine_and_fair_hole` 封口（可调 Fairing Continuity 0/1/2），不是单纯平面多边形。 |
| **Show Interactive Cut Planes** | bool | — | 交互切平面 widget（`shyx_endclipper_plane_handles`）。 |
| **Endpoints to Clip** | 选择 | — | 选择要裁剪的端点。需先 Apply 以发现端点。 |

**输出**：端口 0 = 裁剪后的网格；端口 1 = 裁剪平面可视化（位置与法向；首次显示默认 **Point Label**）。切面 widget 中心（平面原点）不在这次形成的切面多边形内部时，Output Messages 打一条 warning，并给出平面内到边界的距离；只提示，不改变裁剪。

---

### 17. SHYX Density-Based Volume Sampler

**功能**：在输入 AABB 上生成规则笛卡尔候选晶格，保留封闭 mesh 内部点，再按密度概率筛选。支持体网格或封闭表面；随机性控制保留而非移动候选点。标量按全场范围映射到 0–100%；常数数组使用 50%。

| 参数 | 类型 | 默认值 | 说明 |
|------|------|--------|------|
| **Density Array** | string | (Uniform) | 控制采样密度的标量数组；留空则均匀采样。 |
| **Pre-Sample Count** | int | 100000 | 候选晶格数量目标；三轴取整后实际为 nx×ny×nz，输出再经内部判定与密度筛选。 |
| **Random Seed** | int | 0 | 控制随机保留；恢复固定晶格顺序并使用线程独立插值，串行/SMP与不同线程数的有序点集一致。 |

---

### 17a. SHYX Array Probability Point Cull（数组概率点剔除）

**功能**：对**已有** `vtkDataSet` 的每个点，用**点标量直接当作保留概率**（只做 **clamp 到 [0,1]**，**不做**按数组 min/max 的线性放缩）。例如标量在 **0.1～0.5** 之间，则保留概率在 **10%～50%**；若区间为 **−1～3**，则小于 0 的当作 0、大于 1 的当作 1。对每个点独立伯努利抽样。标量从**点数据**读取；坐标使用 `vtkDataSet::GetPoint`。

| 参数 | 类型 | 默认值 | 说明 |
|------|------|--------|------|
| **Weight Array** | string | (Uniform) | 每点保留概率（标量值 clamp 到 [0,1]）；留空或 (Uniform) 表示保留全部点。 |
| **Random Seed** | int | 0 | 随机种子。 |

**输出**：仅含 **vertex** 的点云及拷贝的点数据（非原始网格拓扑）。

开启工程选项 **VESPA_USE_SMP** 时，筛选与写点使用 **VTK SMP** 并行；加权模式下随机数为由 (Seed, 点索引) 确定的 **SplitMix64**（与未开 SMP 时 VTK 序列不同，固定 Seed 仍可复现）。

**说明**：与 **SHYX Density-Based Volume Sampler** 的密度场逻辑不同——后者会将标量**按全场范围**映射到 0–100%；本滤镜**只用 clamp**。

---

### 18. SHYX Bidirectional Streamline Merge

**功能**：对 **vtkPolyData** 中的流线/迹线（`VTK_LINE` / `VTK_POLY_LINE`）按 **SeedIds** 分组。对同一种子上典型的**双向**两段：保留第一段顺序，将第二段**反转**后拼接，并在点 ID 一致或连接点坐标严格相等时合并共享种子顶点；单段种子原样输出。可选生成逐点索引数组、沿线的梯形积分与后向差分、以及每条线上对某点数据数组施加统一随机偏移。

| 参数 | 类型 | 默认值 | 说明 |
|------|------|--------|------|
| **SeedIds Array** | string | SeedIds | 用于分组的单元数据（默认）或点数据数组名。 |
| **SeedIds on cells** | bool | true | 开：从每个折线单元读 SeedIds；关：用折线第一个点的点数据。 |
| **Generate point ids** | bool | true | 是否用 `vtkGenerateIds` 写入输出点索引数组。 |
| **Point ids array name** | string | PointIds | 上述点索引数组名。 |
| **Along-line integral** | bool | false | 沿合并后折线累加 0.5×(f_i+f_{i+1})（**不乘**几何边长）；矢量取模。 |
| **Integral integrand** | string | — | 积分/差分所用的点数据数组（标量或矢量）。 |
| **Integral output name** | string | StreamlineIntegral | 积分结果标量数组名。 |
| **Along-line integrand delta** | bool | false | 沿顶点顺序的后向差分 f_i−f_{i−1}（首点 NaN）。 |
| **Delta output name** | string | StreamlineIntegrandDelta | 差分输出数组名。 |
| **Per-streamline random offset** | bool | false | 每条合并线对指定点数组加一次 [0, n] 均匀随机偏移。 |
| **Random offset array** | string | — | 被修改的点数据数组（须已存在）。 |
| **Random range max (n)** | double | 1 | 随机偏移上界 n；n≤0 则不加偏移。 |
| **Random offset seed** | int | 0 | 随机种子。 |

---

### 19. SHYX Surface to Volume Mesh

**功能**：从**封闭三角表面网格**生成 tetrahedral 体积网格，使用 CGAL 的 Mesh_3（Delaunay 细化）。输入须水密、流形、仅三角面、无自交。

| 参数 | 类型 | 默认值 | 说明 |
|------|------|--------|------|
| **Facet Angle** | double | 25 | 表面 facet 的最小角下限（度）；增大使角度质量要求更严格，不直接代表目标尺寸。 |
| **Facet Size** | double | 0.15 | 表面 Delaunay 球半径上界。 |
| **Facet Distance** | double | 0.008 | 表面 circumcenter 与 Delaunay 球心距离上界。 |
| **Cell Radius-Edge Ratio** | double | 3 | 四面体外接球半径与最短边之比上界，须 > 2。 |
| **Cell Size** | double | 0 | 四面体外接球半径上界，0 表示由表面准则驱动。 |
| **Detect Features** | bool | true | 是否检测锐特征边/角。 |
| **Feature Angle** | double | 60 | 特征边检测的角度阈值（度）。 |
| **Edge Size** | double | 0 | 特征边上段长度上界，0 表示不显式限制。 |

---

### 20. SHYX TetGen

**功能**：从**封闭三角表面网格**生成 tetrahedral 体积网格，使用 TetGen 库的约束 Delaunay 四面体化。输入须水密、流形、仅三角面。

| 参数 | 类型 | 默认值 | 说明 |
|------|------|--------|------|
| **Interior vertices** | enum | Quality (Steiner) | 内部顶点：质量 Steiner（默认）；指定管线节点上的点（表面 + Interior points 下拉，空则仅表面）。后一档强制保表面且不插 Steiner 点。本滤镜不提取骨架。 |
| **Use max volume / Max Volume** | bool / double | false / 0 | 仅质量模式；只有 `LimitMaxVolume=ON` 且 Max Volume>0 才传 TetGen `-a`。 |
| **Max Radius-Edge Ratio** | double | 1.8 | 质量网格时的半径-边比上界（TetGen -q）。正值小于 1.2 时回退为 1.8；两项质量限制均为 0 但表面 sizing 开时也用 1.8。仅质量模式。 |
| **Min Dihedral Angle** | double | 0 | 质量网格时的最小二面角（度）。>0 启用质量网格；0 表示不限。仅质量模式。 |
| **Preserve Surface** | bool | true | 开启时 TetGen 不在边界上插入 Steiner 点（-Y），保持输入表面不变。与 Use CDT 不兼容。仅质量模式可关；指定管线点模式（可不选节点而仅用表面顶点）强制开启。 |
| **Use CDT** | bool | false | 使用约束 Delaunay 细化（-D）。与 Preserve Surface 不兼容。仅质量模式。 |
| **CDT Refine Level** | int | 7 | TetGen `-D#` 方案位掩码（1 段、2 面、4 体内；7 全开），不是单调细化等级；质量模式下 Use CDT 开且 Preserve Surface 关才生效。 |
| **Check Mesh** | bool | false | 是否检查最终网格一致性（-C）。 |
| **Epsilon** | double | 1e-8 | 共面检测容差（-T）。 |

---

### 21. SHYX Surface Tip Extractor

**功能**：识别多边形表面上的**尖端/尖锐点**。对每个顶点，计算其与欧氏半径候选中、通过共享单元 BFS 可达邻域的等权点重心之间的距离，结果存入点数据数组 **TipScore**。

| 参数 | 类型 | 默认值 | 说明 |
|------|------|--------|------|
| **Search Radius** | double | 5.0 | 定义局部邻域的半径。越大捕获更大尺度特征；越小对细节更敏感。 |

**输出**：输入的副本，增加 TipScore 点数据数组。

---

### 22. SHYX Geodesic Distance

**功能**：计算表面上**所有顶点到指定源顶点的最短测地距离**，使用 Dijkstra 算法。结果存储在点数据数组 **GeodesicDistance**。

| 参数 | 类型 | 默认值 | 说明 |
|------|------|--------|------|
| **Source Vertex ID** | int | 0 | 源顶点 ID，测地距离从此顶点向所有其他顶点计算。 |

---

### 22a. SHYX Radius Neighbor Count

**功能**：对 **vtkPolyData** 上每个点，统计**欧氏距离不超过给定搜索半径**的输入点个数（闭球，包含边界）。实现仅依赖 VTK：先用 **vtkStaticPointLocator** 建空间索引，再用 **vtkSMPTools** 对查询并行。输出为输入的浅拷贝，并增加点数据数组 **NeighborsInRadius**（`vtkIdTypeArray`）。**每个点的计数包含其自身**（中心点到自身距离为 0，恒在半径内）；若需“仅其它邻点”数量，可在后处理中对数组整体减 1。

| 参数 | 类型 | 默认值 | 说明 |
|------|------|--------|------|
| **Search Radius** | double | 1.0 | 搜索半径，须为有限正数。 |

**输入**：`vtkPolyData`（含顶点即可，不要求面片）。

---

### 22b. SHYX Point Cloud Surface SDF

**功能**：对**第一个输入**中的每个点，计算其到**第二个输入**参考曲面的距离，写入点数据数组 **SDF**（`float`）。默认 `TakeAbsoluteValue=ON` 输出绝对距离；关闭后由曲面伪法向定号。实现为 VTK **`vtkImplicitPolyDataDistance`**（内部对曲面做清理与三角化，使用 **`vtkCellLocator`** 与角加权伪法向定号），**不要求曲面封闭**。与 CGAL 模块中针对**封闭网格**在规则体素上输出 **`vtkImageData`** 的 **`vtkCGALSignedDistanceFunction`** 用途不同。

**输入**（属性面板标签 / 内部属性名）：

| 界面标签 | 内部名（Python / trace） | 说明 |
|----------|--------------------------|------|
| **Point Cloud** | PointCloud | 点云 `vtkDataSet`（PolyData 或其他；采样全部点）。 |
| **Reference Surface** | ReferenceSurface | 参考曲面 `vtkDataSet`；非 PolyData 会先抽表面。面片会被三角化。 |

**输出**：`vtkPolyData`；PolyData 输入保留其结构，其他数据集只复制全部点与点数组并生成 vertex，不保留原单元拓扑。点数据增加（或覆盖）**SDF**。

**并行**：点循环使用 **`vtkSMPTools::For`**；`vtkImplicitPolyDataDistance` 内部使用线程局部对象，多线程调用 `EvaluateFunction` 安全。

---

### 22c. SHYX Surface Thickness

**功能**：对表面 `vtkPolyData` 每个顶点写局部壁厚，几何不变。默认 **Self-proximity**：在 Max Distance 内找欧氏最近邻，排除 `Geodesic Rings` 跳以内的同壁点，可选只要内法向一侧。不打射线，交叉/kissing 仍能得到厚度 0。可选 **Ray along normal** / **Shape diameter（锥内多射线中位数）**，交叉面上不可靠。

输出点数组：**Thickness**（未找到对侧为 -1）、**ThicknessValid**（1 含厚度 0；0 为未找到）、**ThicknessOverEdgeLength**、**LocalEdgeLength**。Field data **SHYXSurfaceThicknessSearchDistance** 为本次实际搜索距离。着色看 **Thickness**；找坍缩支看 **ThicknessOverEdgeLength**（\(\rho \lesssim 2\) 往往已扁）。

| 参数 | 类型 | 默认值 | 说明 |
|------|------|--------|------|
| **Method** | enum | Self-proximity | Self-proximity / Ray along normal / Shape diameter (cone) |
| **Max Distance** | double | 0 | 0 = 包围盒最长边的 5%（BoundsDomain `scaled_extent` 0.05） |
| **Flip Normals** | bool | off | 把绕序当成内法向 |
| **Geodesic Rings** | int | 2 | 仅 Self-proximity；排除同壁 hops |
| **Inward Only** | bool | on | 仅 Self-proximity；只要内半空间（与内法向夹角 &lt; 75°） |
| **Ray Offset** | double | 0 | 仅射线法；0 = 0.25 × 当地平均边长 |
| **Require Opposite Normal** | bool | on | 仅射线法；丢掉与查询点同向的命中 |
| **Number Of Rays** | int | 9 | 仅 Shape diameter |
| **Cone Angle (deg)** | double | 30 | 仅 Shape diameter |

**输入**：带多边形或 triangle strip 的 `vtkPolyData`。并行：`vtkSMPTools`（与 Radius Neighbor Count 相同，不依赖 `VESPA_USE_SMP`）。

---

### 23. SHYX FTLE Filter

**功能**：从速度场计算**有限时间李雅普诺夫指数（FTLE）**场，用于识别流场中的拉格朗日相干结构（LCS）。

| 参数 | 类型 | 默认值 | 说明 |
|------|------|--------|------|
| **Integration Time** | double | 1.0 | 积分时间。 |
| **Step Size** | double | 0.1 | 积分步长。 |
| **Start Time** | double | 0.0 | 积分起始时间。 |
| **Velocity Array** | string | — | 速度矢量数组名。 |
| **Integrator Type** | enum | Runge-Kutta 4 | **Runge-Kutta 2** 或 **Runge-Kutta 4**。 |
| **Advection Mode** | enum | Streamline | Streamline 冻结当前帧；Pathline 请求覆盖积分区间的离散时间片，在每个 RK 子步骤做时间插值。限固定几何/拓扑，出界或无效结果为 NaN、FTLEValid=0。 |

**输出**：保留输入 point/cell/field 数组并添加点数组 `FTLE`、`FTLEValid`。Pathline 起点位于两帧之间时，浮点 point/cell 属性插值到 StartTime；标识符、字符串和 field data 保留起点前一帧的值。

---

### 24. SHYX Vortex Criteria

**功能**：从速度场计算**涡量、速度梯度、应变/旋转张量**及多种涡识别准则：Q-criterion、Lambda2、Swirling Strength、Liutex（Rortex）、Omega 方法、Helicity 等。所有输出均可开关。

| 参数 | 类型 | 默认值 | 说明 |
|------|------|--------|------|
| **Velocity Array** | string | — | 速度矢量数组名。 |
| **Output Velocity** | bool | false | 是否输出速度。 |
| **Output Vorticity** | bool | true | 是否输出涡量。 |
| **Output Velocity Gradient** | bool | false | 是否输出速度梯度。 |
| **Output Strain Rate Tensor** | bool | false | 是否输出应变率张量。 |
| **Output Rotation Tensor** | bool | false | 是否输出旋转张量。 |
| **Output Q-Criterion** | bool | true | 是否输出 Q 准则。 |
| **Output Lambda2** | bool | false | 是否输出 Lambda2。 |
| **Output Swirling Strength** | bool | false | 是否输出 Swirling Strength。 |
| **Output Liutex (Rortex)** | bool | false | 是否输出 Liutex。 |
| **Output Omega Method** | bool | false | 是否输出 Omega 方法。 |
| **Output Helicity** | bool | false | 是否输出 Helicity。 |
| **Epsilon** | double | 1e-10 | Omega 公式中的小量。 |

---

### 26. SHYX Vector Field Topology

**功能**：对**定常矢量场**做矢量场拓扑分析，基于 VTK **`vtkVectorFieldTopology`**。支持 `vtkImageData`、`vtkUnstructuredGrid` 及含均匀网格的复合/AMR 数据。提取临界点、一维分界线、可选的三维中的二维分界曲面，以及可选的边界开关（boundary switch）结构。积分步长单位与 `vtkStreamTracer` 一致（长度或单元长度）。

**多端口输出**（按索引）：**CriticalPoints**、**SeparatingLines**、**SeparatingSurfaces**、**BoundarySwitchPoints**、**BoundarySwitchSeparatrix**。

| 参数 | 类型 | 默认值 | 说明 |
|------|------|--------|------|
| **Vectors** | string | — | 用于拓扑的 3 分量矢量数组。 |
| **Integration Step Unit**（高级） | enum | Cell Length | **Length** 或 **Cell Length**。 |
| **Integration Step Size**（高级） | double | 1.0 | 积分步长（上述单位）。 |
| **Maximum Number of Steps**（高级） | int | 100 | 流线积分最大步数。 |
| **Separatrix Distance**（高级） | double | 1.0 | 从鞍点等种子出发时的偏移（与步长单位一致）。 |
| **UseIterativeSeeding**（高级） | bool | false | 二维分界曲面种子是否用迭代式（更准）而非快速近似。 |
| **ComputeSurfaces** | bool | false | 三维数据是否计算分界曲面。 |
| **ExcludeBoundary**（高级） | bool | false | 是否在分析前去掉贴边界的单元。 |
| **UseBoundarySwitchPoints** | bool | false | 是否从边界开关点/线出发追踪分界线（AMR 上 VTK 可能不支持）。 |
| **Vector Angle Threshold**（高级） | double | 1.0 | 边界开关噪声过滤：两单位矢量点积的绝对值超过阈值则忽略（阈值范围 0–1）。 |
| **Offset Away From Boundary**（高级） | double | 0.001 | 种子相对边界的内移量。 |
| **Epsilon (Critical Point)**（高级） | double | 1e-10 | 由 Jacobian 特征值分类临界点时的容差。 |
| **Interpolator Type**（高级） | enum | Interpolator with Point Locator | 点定位器（较快）或单元定位器（更稳）。 |

---

### 27. SHYX Clebsch Map Filter

**功能**：将速度场映射到 **S³ 上的波函数 ψ**（Clebsch 型表示），用于涡管等结构的可视化；思路参考 *Inside Fluids: Clebsch Maps for visualization*（SIGGRAPH 2017）。输入一般为**四面体网格**及点数据速度矢量（如 `Velocity`），通过隐式梯度下降迭代求解。

| 参数 | 类型 | 默认值 | 说明 |
|------|------|--------|------|
| **Velocity Array** | string | — | 速度矢量数组名。 |
| **Hbar** | double | 0.1 | 量子常数；越小细节越多，混叠风险越高。 |
| **Auto Hbar** | bool | true | 是否根据网格分辨率与速度自动估计 Hbar。 |
| **Delta T** | double | 1.0 | 隐式梯度下降步长。 |
| **Max Iterations** | int | 20 | 单次外层循环内最大迭代次数（1–500）。 |
| **Outer Loops** | int | 5 | 外层循环次数（1–10）。 |
| **Random Seed** | int | 42 | S³ 初值由种子与点索引决定，矩阵按固定顺序装配，不依赖 SMP 分块/调度；不同求解器或数学库仍可能有舍入差异。 |
| **Use MKL** | bool | false | 使用 Intel MKL 直接求解路径（需构建含 MKL）；直接法失败或残差不合格仍回退 CG，关闭时用 CG。 |

---

### 28. SHYX Array Curve Mapper

**功能**：将点或单元数组（标量或矢量）通过**可编辑的分段线性曲线**映射到新的标量范围。矢量数组使用其模长。默认同名覆盖原数组并设为 Active Scalars；勾选 **Create Mapped Array** 后写入新数组（默认 `MappedArray`）并激活该数组。

| 参数 | 类型 | 默认值 | 说明 |
|------|------|--------|------|
| **Input Array** | string | — | 要映射的点或单元数据数组。 |
| **Create Mapped Array** | bool | false | 关：覆盖原数组并激活它。开：写入 **Output Array Name** 并激活新数组。 |
| **Output Array Name** | string | MappedArray | 仅 Create Mapped Array 打开时可见。 |
| **Input Range Min/Max** | double | 0.0 / 1.0 | 输入值范围。 |
| **Output Range Min/Max** | double | 0.0 / 1.0 | 输出映射后的值范围。 |
| **Transfer Curve** | PiecewiseFunction | — | 通过拖拽控制点编辑映射曲线，X 为归一化输入 [0,1]，Y 为归一化输出 [0,1]。 |

---

### 29. SHYX Disconnected Region Fuse

**功能**：在阈值范围内连接不连通片；默认按最近距离，Compliance Weight>0 时按距离与顺应性的组合代价选点。**Fuse Method**：Average（合点中点）、Snap small to large（小域贴大域）、Construct primitives（不删点；线加一段，面用两侧邻边拆成两个三角形）。勾选 **Fuse Within Input**（默认开）时，一路里的断片按连通域分域。

| 参数 | 类型 | 默认值 | 说明 |
|------|------|--------|------|
| **Input** | vtkPolyData（可多路） | — | 可再 Add 其它管线节点。 |
| **Fuse Threshold** | double | 0.01 | 允许桥接的最大缝宽。两域只接最近（或顺应性加权）顶点对。 |
| **Compliance Weight** | double | 0 | 0=纯距离，1=阈值内纯顺应性（线末端、面切向）。 |
| **Fuse Within Input** | bool | 开 | 开：单路里的断片按连通域融合。关：单路内部不合，只缝多路输入。 |
| **Fuse Method** | enum | Average | Average：两点中点。Snap small to large：小域贴大域。Construct primitives：不删点，加线或两个三角形。 |
| **Fuse Verts** | bool | 开 | 把 vertex / polyvertex 映射到融合后的点并保留。 |
| **Fuse Lines** | bool | 开 | 把 line / polyline 写入输出；Construct 时断线之间加新线。 |
| **Fuse Polys** | bool | 开 | 把多边形写入输出；Construct 时用两个三角形桥接最近邻边。 |

输出 CellData **`SHYXFuseMark`**：`0` 未改，`1` 原单元碰到合点，`2` 新加的桥接线/三角形。Apply 后默认按此数组上色。

---

### 29a. SHYX Selection Append Patches（`vtkSHYXSelectionAppendPatches`）

**功能**：把几何 patch 收入 **`vtkPartitionedDataSetCollection`**。四种来源（输出里不区分，都是 PDC 分块，可供 SnappyHexMesh Region 按名引用）：

- **Add from selection**：在父网格的 3D 视图里选单元（**不需要** Copy Active Selection）。
- **Add from Celldata**：选 Input 上的一个 CellData 数组，按唯一值自动拆成多行（Name = 该值；向量用第一分量）。整数/字符串标签最合适。
- **Add from pipeline**：下拉选择管线里其它几何节点。
- **Add from shape**：下拉 **Box** / **Sphere**，视口里有可交互 widget（初始化方式与 Sphere Selection 相同：视口中心贴表面，半径约短边 15%）。Box 支持左键旋转，姿态会随 Apply 保存。

表里只改 **Name**（默认 `geo_0`…，任意字符串即可）；**表中同名行保持多条，不合并**。**Apply** 时才按名称把同名合成一块并沿用第一次的标记，按表中首次出现顺序给唯一名称打 `0, 1, 2, …`。

**输出**：端口 0 **Added patches** 为已 Add 的 **`vtkPartitionedDataSetCollection`**；端口 1 **Remaining cells** 为 **Input 减去所有 selection 行的 cell**（pipeline / box / sphere 不从端口 1 扣除）。勾选 **Apply on Add**（默认开）时，每次 **Add** 或 **Remove** 都会立刻 Apply。表行前方的眼睛控制该 patch 在当前视图中的显示（与右键 Hide Block 共用 BlockSelectors；同名行联动）。未选中的父网格单元不会自动进端口 0；不写 GlobalIds。常数 Mark 写入该块全部单元的 `PatchMark`。

与 **DataSet To Partitioned Collection** 不同：那条是 IOSS/Exodus 装配；本滤镜只做选区与自定义几何 append。

---

### 30. SHYX DataSet To Partitioned Collection（`vtkSHYXDataSetToPartitionedCollection`）

**功能**：将 **`vtkDataSet`** 转为 **`vtkPartitionedDataSetCollection`**，便于配合 **vtkIOSSWriter** 等写出带 **IOSS 装配（assembly）** 的 Exodus/IOSS 结构：体网格块、按**表面点标量阈值分区**（或回退：特征角 + 连通域）得到的 **side / node** 集合元数据。

**管线概要**：

1. 输入为 `vtkUnstructuredGrid` 时，将三维单元收集为一个体块，再按兼容要求核验拓扑，避免静默丢弃不支持的体单元。点/单元 `GlobalIds` 重编为 1…N。纯四面体元数据名 `tetrahedra`，纯六面体/voxel 为 `hexahedra`，其它为 `volume`，Assembly 使用同一名称。
2. 对提取的体块做 `vtkDataSetSurfaceFilter`，保留体点/单元 ID 并生成 `element_side`。按 IOSS 拓扑面连接匹配真实 Exodus 面号，支持 tet/hex/wedge/pyramid，voxel 先转 hex。`RequireExodusCompatibility` 默认开：其它体类型明确失败；关闭后保留供其它导出器使用，并省略不可靠的 element_side、写 SHYXExodusCompatible=0。
3. 在边界 **`vtkPolyData`** 的 **`vtkPointData`** 上（**Partition Point Array Name**，默认 `EndpointIndex`）：**`vtkThreshold`**（**`THRESHOLD_BETWEEN`**，端点**包含**；**`SetAllScalars(0)`**，即**任意角点**满足区间即可）取首分量 **(-∞, 0]**，**`vtkGeometryFilter` + 连通域 + `vtkAppendPolyData`** 合并为 **1 片**（若有单元）；再 **`vtkThreshold`** 取首分量 **[1, +∞)**（同样任意角点），在该子网格上 **`vtkPolyDataConnectivityFilter`** 拆成 **n 片**；若单元**各角点**均严格在 **(0, 1)** 内则可能**两侧都不进**。输出顺序：**≤0 的合并片**（若有）在前，其后为 **n 个 ≥1 的连通片**，共 **至多 n+1 对** **`node_side{i}` / `side{i}`**；再经 **Sort By Area**（若开启）作用于**整张列表**。若点数组无效或两步阈后皆空，则回退为整张表面 **`vtkPolyDataNormals`（Feature angle）+ `vtkPolyDataConnectivityFilter`**。表面点 **GlobalIds** 与体网格节点 ID 对齐（有体块时）。

**无体块路径**：`vtkPolyData` 作为表面继续参与阈值/连通分片，并非原样放成一个块；其它非 UG 数据集先取表面。UG 没有受支持体单元时，当前实现不会自动抽取它的二维单元作为回退表面。

| 参数 | 类型 | 默认值 | 说明 |
|------|------|--------|------|
| **Partition Point Array Name** | string | EndpointIndex | 点标量名：驱动「首分量 ≤0 合并 + ≥1 连通拆分」；清空则始终走特征角路径。 |
| **Feature angle (deg)** | double | 70.0 | 回退路径：`vtkPolyDataNormals` 二面角阈值。**较大**时更多光滑邻域被合并；**较小**时在尖棱/折边处切分更细。 |

**输出**：只有端口 0，类型为 **`vtkPartitionedDataSetCollection`**。块顺序为体块（若有）、全部 node sets、全部 side sets；面板顺序为体块、side sets、node sets。默认命名 `side{i}` 与 `node_side{i}`。块元数据会设置 **NAME** 及与 **vtkIOSSReader** 的 **ENTITY_ID** 等兼容字段（以当前实现为准）。**Partitioned block names** 表每行前方的眼睛控制该 block 在当前视图中的显示（与右键 Hide Block 共用表示层 BlockSelectors）；Side / Node 成对联动。

---

### 31. SHYX Adaptive Isotropic Remesher（`vtkSHYXAdaptiveIsotropicRemesher`，CGAL ≥ 6.0）

**功能**：CGAL 6 `isotropic_remeshing` + 仓库自定义 **FeatureAwareAdaptiveSizingField**（ICC；**不是** CGAL 自带 `Adaptive_sizing_field`）。边长限制在 **[Min, Max]**；可选 Selection / 标量范围只重网格一部分。输入须为三角 **`vtkPolyData`**。

**输出**：端口 0 为 remeshed `vtkPolyData`。端口 1 为 `vtkMultiBlockDataSet`，三个具名 block：Sharp features、Mask patch、Sizing ICC preview（对应旧端口 1/2/3）。

面板标签与 `vespa/shyx/AdaptiveIsotropicRemesher/SHYXAdaptiveIsotropicRemesher.xml` 一致：

| 参数（界面标签） | XML `name` | 类型 | 默认值 | 说明 |
|------------------|------------|------|--------|------|
| **Min edge length** | `MinEdgeLength` | double | 静态 0；ParaView 按 Domain 初始化 | `RequestData` 要求 **0 < Min < Max**。正常新建 ParaView 代理时，对未显式设置的属性采用 BoundsDomain 默认值，Min 约 AABB 最长边的 **0.1%**；之后可 Scale/Reset。直接构造 VTK 算子需显式设值。 |
| **Max edge length** | `MaxEdgeLength` | double | 静态 0；ParaView 按 Domain 初始化 | 同上；Domain 默认约最长边的 **10%**（`scale_factor=0.1`）。 |
| **Adaptive tolerance** | `AdaptiveTolerance` | double | **0.01** | Vespa ICC sizing 容差；更小往往更细。 |
| **ICC neighborhood** | `IccNeighborhoodMode` | int | **0** | `0` Mesh rings；`1` Euclidean ball。二者互斥。 |
| **Mesh rings** | `IccNeighborhoodRings` | int | **1** | 网格 hop 层数（仅 Mesh rings）。`1` = 一环邻面。 |
| **ICC ball radius** | `IccBallRadius` | double | **-1** | 仅 Euclidean ball。`< 0` 一环邻面；`0` 极小 epsilon；`> 0` 欧氏球半径（模型单位）。 |
| **Expansion ratio** | `AdaptiveSizingNeighborMaxRatio` | double | **1.6** | 限制相邻顶点 ICC 目标边长跳变；`≤ 1` 关闭。 |
| **Scale to range** | `ScaleToRange` | bool | false | ON 时把 ICC 目标线性拉到 [Min, Max]。 |
| **ICC size histogram** | （面板 widget） | — | — | Apply 前的 ICC 目标边长直方图（Min/Max clamp 后）；与 Remesh With Endpoint 同一控件。**Live refresh** 默认勾选，改 Tolerance / neighborhood / Min / Max 会刷新；取消后保持上次结果，用 **Refresh** 手动更新。 |
| **Remesh iterations** | `NumberOfIterations` | int | 3 | CGAL `isotropic_remeshing` 迭代次数。 |
| **Relaxation steps** | `NumberOfRelaxationSteps` | int | 3 | 每轮切向松弛步数。 |
| **Detect feature edges** | `DetectFeatureEdges` | bool | false | 默认关。打开后才跑 CGAL `detect_sharp_edges` / Feature mask 约束。 |
| **Protection angle** | `ProtectAngle` | double | **70** | 特征边二面角阈值（度）；依赖 **Detect feature edges**。 |
| **Interpolate attributes** | `UseUpdateAttributes` | bool | true | 是否将点/单元数据插值到新网格。 |

**说明**：CGAL 低于 6.0 时该滤镜不会出现（内部 `VESPA_ADAPTIVE_REMESHING`）。与 **VESPA Isotropic Remesher**（固定目标边长）相比，本滤镜为曲率自适应且通过 Min/Max 约束边长范围。

---

### 32. 其余 SHYX 滤镜（参数以 XML 为准）

下列滤镜的面板字段以对应模块目录里的 `SHYX*.xml`（`vespa/shyx/<Feature>/`）为准；此处只记用途，避免与 INVENTORY 重复维护长表。

| 滤镜 | 要点 |
|------|------|
| **SHYX Mesh Checker** | 汤边 / 边界环 / 自交；port 1 诊断几何；可选 autorefine |
| **SHYX Auto Mesh Repair** | 前半段同 Mesh Checker；默认不修交叉面；勾选后默认 extract + Alpha Wrap（port 0 remainder、port 2 wrapped），再另一步 union + 可选 remesh/smooth；one-shot 仍可选用；CGAL ≥ 5.5 |
| **SHYX Alpha Wrapping** | CGAL ≥ 5.5；点云/三角汤 → 水密 2-流形。Alpha/Offset 默认 0 = 包围盒最长边的 5%/3%（BoundsDomain）；与 VESPA Alpha Wrapping 成对 |
| **SHYX Hole Fill** | CGAL 补洞；与 VESPA Hole Filling 成对 |
| **SHYX Repair Degeneracies** | CGAL 退化单元修复 |
| **SHYX Boolean (relaxed)** | 不要求封闭；可选合并前 close（fill hole），默认关 |
| **SHYX Shape Smoothing** | MCF / Angle&Area / Fair 三算法 |
| **SHYX Edge Collapse** | CGAL 边塌缩（存活点会移动） |
| **SHYX Subset Coarsen** | 子集粗化：折叠到原端点，不加新点、存活点坐标不变；Cost Strategy：QEM / 最小角 |
| **SHYX Remesh With Endpoint** | Vascular 第 5 步；CGAL ≥ 6；与 Adaptive Remesher 同模块。**Anchor boundary size** 且 Protect 关时按 cell **EndpointIndex** 列出每个开口和各自的 Scale（第一列是开口编号），不再共用一个 Boundary size scale |
| **SHYX Convex Hull** | 纯 VTK 凸包 |
| **SHYX Stable Surface** | 并行提取边界后按点号排序 cell；给会把 cell 下标写入 state 的后续滤镜用 |
| **SHYX Resample Lines** | LineMerge / Fuse / Sample 三步独立开关（默认都开）；LineMerge 二叉树两两合并，把落在已有线上（容差 1e-4×包围盒最长边）的点并上去；Fuse 容差 1e-6×最长边；Sample Distance 默认 0.01×最长边；度≠2 为特征点；短于间距的分支只留两端；结束后写点数组 Degree |
| **SHYX Extrude** | Point / Poly；Front/Side/Back；Average Normals（原 Selection Extrude 的整片平均法线）；Use Selection 默认关；与 Threshold 独立（同时开则交集） |
| **SHYX Selection Append Patches** | 选区 / 管线几何 / box·sphere 进 PDC；不收未选父网格单元 |
| **SHYX Delete / Flip Selected Cells** | 删单元 / 翻转绕向 |
| **SHYX Selection: Fill, Alpha Wrap, Union** | CGAL ≥ 5.5；Alpha/Offset 默认 0 = 选区 AABB 最长边的 10%；Reset 按选区（`SHYXSelectionBoundsDomain`） |
| **SHYX Minimum OBB** | 最小体积 OBB / PCA / AABB；交互 box |
| **SHYX Enhanced Ruler** | 交互测距 |
| **SHYX Selection Plane Clipper** | Vascular 第 4 步 |
| **SHYX TetGen Mesh Optimize** | 与 TetGen 同模块 |
| **SHYX SnappyHexMesh** | 需 `VESPA_USE_SNAPPYHEXMESH`；PDC 分块当 STL patch；网格后可按块写 `0/shyx_BoundaryVariableN` |
| **SHYX Extended Feature Edge Mesh** | 需 `VESPA_USE_SNAPPYHEXMESH`；`extendedFeatureEdgeMesh` 分类边/点；接到 SnappyHexMesh Feature edges |
| **SHYX OpenFOAM eMesh Reader** | File → Open；读 `.eMesh` / `extendedFeatureEdgeMesh` ASCII；可接到 SnappyHexMesh Feature edges |
| **SHYX Tet Mesh Region Partition** | 体网格分区 |
| **SHYX Boundary Assignment / Fields / WSL Simulation** | PDC 管线 |
| **SHYX Partitioned Collection To OpenFOAM** | 体网格 PDC → OpenFOAM `polyMesh` |
| **SHYX VMTK Centerlines / Opening Centerlines / Centerline Merge** | 需 `VESPA_USE_VMTK`。Opening Centerlines 端口 0 数组含义见 [`vespa/shyx/VmtkOpeningCenterlines/README.md`](vespa/shyx/VmtkOpeningCenterlines/README.md)。Centerline Merge：单端口；Merge 依赖 Extract，Reconstruct 可独立；Append 多组中心线时默认按共用端点分组再各自 Extract/Merge（[`vespa/shyx/VmtkCenterlineMerge/README.md`](vespa/shyx/VmtkCenterlineMerge/README.md)） |
| **SHYX Vascular / Endpoint Stent Placement** | 交互圆柱/端点支架 |
| **SHYX Auto Streamline** | 自动布种流线 |
| **SHYX Interactive Stream Tracer** | 交互 Line / Sphere / Rectangle 种子，释放吸附表面顶点（Snap target 下拉可选其它节点，默认父节点 Input）；球在面板或右键拖动调半径；端口 1 输出种子几何 |
| **SHYX Image Morphology** | `vtkImageData` 点标量形态学。Binary Match 默认 **Threshold**（`>= 0.5` 为前景，结果 1/0），也可两值严格相等。结构元 Box/Cross/Ellipsoid，`KernelSize` 默认 3 3 3 |
| **SHYX Image AntiAlias** | 需 `VESPA_USE_VMTK`。可选 **Resample Factor**（&gt;1 加密 / &lt;1 减粗 / 1 原网格）再跑 ITK `AntiAliasBinaryImageFilter`。输出 float level set（内正外负），抽表面 Contour 0 |
| **SHYX Image TEASAR Centerlines** | 从 `vtkImageData` 提中心线折线（TEASAR）。点数组 `MaximumInscribedSphereRadius`。不是 VMTK 表面中心线 |

完整对照（类名 / XML / 图标 / README）见 [`vespa/INVENTORY.md`](vespa/INVENTORY.md)。

---

## 三、表示（Representations）

以下项不在 **Filters** 菜单中，而在管线对象的 **Display / 表示** 中选择（具体条目名称以 ParaView 版本界面为准）。

### Pulse Glyphs（`PulseGlyphRepresentation`）

**功能**：在 **Glyph 3D** 表示基础上，为缩放与（可选）旋转提供与时间相关的**脉冲包络**（trunc / pow 等），支持用点数据数组调制缩放。默认动画随墙钟时间推进；开启 **Shuffle** 时使用帧号派生的伪随机时间与 **TimeScale**。继承 Glyph 的 glyph 类型、朝向等常规设置。

**常用参数（节选）**：**Animate**、**Integration Scale**、**Time Scale**、**Trunc**、**Pow**、**Overall scale**、**Animation coordinate**（默认常用 `IntegrationTime`）、**Array affects scale** / **Extra scale by array**、**Pulse affects scale** / **Pulse affects rotation**、**Shuffle**、**Rotation sweep XYZ**。

### Hologram（`HologramRepresentation`）

**功能**：全息线框。表面网格按原样画。体网格（四面体、六面体、体素，以及三维 Image / Structured）把每个体单元拆成全部面，内部的面也画；四边形保持为四边形，对角线不当线。**Lattice** 保持三角线框，流动经过时把面点亮。**Ghost**（默认）用菲涅尔让三角面时隐时现：默认掠射反光（Rim），也可改成正对相机才出现（Facing camera）。**HG_FresnelMode = Uniform** 时不看法线，噪声或扫带把所有面一起变亮。**HG_Flow** 的 Foam、Turbulence warp、Maelstrom 按模型包围盒取样，Display 里平移旋转时图案跟着物体走，噪声本身没有轴向。**Scan** 是单独一档，不再采噪声，只沿 **HG_ScanAxis** 的 X/Y/Z 或视线深度扫一条带；Ghost 里带经过的面会直接填上。**HG_GroupMesh** 对噪声和 Scan 都有效：打开后按体单元中心取样，同一颗单元的所有面同一个亮度。Scan 的速度、条数和带宽与关掉时相同，带内的体单元整颗亮、离开带宽就灭，类似 crinkle slice，已经扫过的面不会留在亮处。颜色跟随 Solid Color / 标量着色，线宽用 Line Width。

**常用参数**：**HG_Animate**、**HG_Style**、**HG_Flow**、**HG_WireOpacity**、**HG_FaceOpacity**、**HG_FresnelPower**、**HG_FresnelMode**、**HG_ScanStrength**、**HG_ScanSpeed**、**HG_ScanAxis**、**HG_ScanWidth**、**HG_BandCount**、**HG_NoiseScale**、**HG_NoisePower**、**HG_GroupMesh**。Python：`GetDisplayProperties().Representation = 'Hologram'`。

### Animated Streamline（`AnimatedStreamlineRepresentation`）

**功能**：针对类流线网格，在 GPU 上用自定义 shader uniform 做**逐帧动画**（透明度脉冲等），**Animation coordinate** 数组驱动纹理坐标与混合。

**常用参数（节选）**：**Animate**、**Time Source**（`0` Real time 墙钟；`1` Render frames 按渲染帧数驱动：每帧固定推进 `1/Frame rate` 秒，导出序列图片上下帧连续可复现，切到该模式时计数器归 0）、**Frame rate**、**Lock to frame rate**（默认开，仅 Render frames 模式：把交互刷新锁到 `Frame rate` 帧/秒，预览速度 = 最终导出序列的播放速度，不再「机器越快跑得越快」，也顺带省 GPU；关掉则跑满机器帧率）、**Frame count**（渲染帧计数器，可设 0 重新起算）、**Frames per cycle**（只读信息行，客户端现算 `Frame rate / Time scale` = 一个脉冲周期多少帧；`Time scale=0` 无周期，选了 Y 数组时改为逐点提示；导出 N 帧要无缝循环取 `Time scale = Frame rate × k / N`）、**Integration Scale**（Domain 建议 `100/(L_max×V_max)`，可 Scale/Reset）、**Time Scale**、**Opacity Scale**、**Trunc**、**Pow**、**Randomize** / **Randomize Scale**（种子点排成线/面时逐流线随机相位，消除层叠同步推进）、**Animation coordinate X**、可选 **Animation coordinate Y**（作为 mix 公式中的除数或均匀 1）。

---

## 使用建议

- 多数网格滤镜要求输入为**三角化**的 `vtkPolyData`，建议先 **Tetrahedralize** + **Extract Surface**，必要时再用 **SHYX Alpha Wrapping** 得到水密 2-流形。
- 布尔运算、重网格、细分等要求输入为**封闭、流形**网格时效果更稳定；可先用 **VESPA Mesh Checker** 检查或修复。
- **SHYX Skeleton Extraction**、**SHYX Surface to Volume Mesh**、**SHYX TetGen** 的输入必须是**水密闭合**网格；若模型有洞，建议先用 **SHYX Hole Fill** 或 **SHYX Alpha Wrapping** 处理。
- 血管建模流程示例（与 **Filters → Vascular** 工具条一致）：封闭表面 → **SHYX Skeleton Extraction** → **SHYX Vessel End Clipper** → **SHYX Vessel Smoothing** → **SHYX Selection Plane Clipper** → **SHYX Remesh With Endpoint** → **SHYX TetGen**（或 Surface to Volume Mesh；hex 用 **Filters → SHYX SnappyHexMesh**）→ **SHYX DataSet To Partitioned Collection** → **SHYX Partitioned Collection Boundary Assignment**。
- 从点云重建时，一般顺序：点云 → **VESPA PCA Estimate Normals** → **VESPA Poisson** 或 **Advancing Front**；若点云较乱可考虑先 **SHYX Alpha Wrapping** 再后续处理。
- **SHYX TetGen** 与 **SHYX Surface to Volume Mesh** 均可从表面生成体积网格：TetGen 基于 TetGen 库，参数更直观；后者基于 CGAL Mesh_3，可精细控制表面与体积质量。
- **SHYX Bidirectional Streamline Merge** 适用于 **Stream Tracer** 等产生的双向折线，需正确设置 **SeedIds** 数组（单元或点数据）。
- **SHYX Resample Lines** 用于骨架/中心线等多分支折线：**LineMerge**、**Fuse** 与 **Sample** 是三步独立开关（默认都开）。LineMerge 按二叉树两两合并（先并成对，再并结果），重叠主干尽早收掉；点落在已有折线上或距离小于 **Line Merge Tolerance**（默认 1e-4×包围盒最长边）则并到前面的线上（重叠内点丢掉，分叉处可在前线上插点）；只开 Fuse 则近点合并后输出（容差 1e-6×包围盒最长边）；只开 Sample 则不合并、按 **Sample Distance** 在各分支上等距重采样；三步都关则原样输出。分叉与端点（线度数 ≠ 2）保留；短于间距的分支只留两端，不会被删。处理结束后写点数组 **Degree**（最终无向线度数）。
- **SHYX Vector Field Topology**、**SHYX Vortex Criteria**、**SHYX FTLE**、**SHYX Clebsch Map** 等流场工具对数据类型与数组名要求不同，请以各节说明与 ParaView 属性面板为准。
- **SHYX Disconnected Region Fuse** 默认按最近距离连接不连通域，Compliance Weight>0 时按组合代价选择连接点。**Fuse Method** 可选合点中点、小域贴大域、或不删点而加线/两个桥接三角形。默认 **Fuse Within Input** 开。
- **SHYX Image Morphology** 作用于 **`vtkImageData` 点标量**（体素），不是网格面环 DilateLayers，也不是 **Gradient Magnitude**（有限差分）或 **Median**。形态学梯度 = 膨胀 − 侵蚀；核大小是 **Kernel Size**（默认 3 3 3，椭圆核）。Binary 下 **Binary Match** 默认 **Threshold**（`>= 0.5` 为前景，输出 1/0），也可两值严格相等。
- **SHYX Image AntiAlias** 用于二值体**消台阶**（Whitaker 占用约束曲率流）。ITK 与 VMTK 中心线共用 `VMTK_DIR`，不是独立 ITK。输出是 float level set，抽表面用 **Contour 0**。**Resample Factor** &gt;1 先加密再抗锯齿（半个体素锁在更细网格上，世界空间里更圆）；&lt;1 减粗。多标签请先 Threshold；开/闭请用 Image Morphology。
- **SHYX Image TEASAR Centerlines** 从体素掩膜或整数标签直接出中心线折线，不经过 Marching Cubes / VMTK。`Scale` 为无量纲半径倍数，增大通常剪去更多分支，但不保证只留主干；`Const` 与 spacing 同一物理单位，默认 0。点半径数组名与 VMTK 相同：`MaximumInscribedSphereRadius`。环会被拆成树。空洞先用 Image Morphology Close。
- **SHYX Point Cloud Surface SDF** 在**点云**上写 **SDF**；若要在**规则体素网格**上对**封闭**三角网格求有符号距离场（`vtkImageData`），应使用 CGAL 管线中的 **`vtkCGALSignedDistanceFunction`**（见 CGAL / PMP 模块文档或源码），二者勿混淆。
- **SHYX Radius Neighbor Count** 用于点云或网格顶点上的**局部密度/邻域规模**分析；半径需与点间距尺度匹配。并行行为由 VTK SMP 后端决定（如与 ParaView 一同构建的 TBB 等）。
- **SHYX Surface Thickness** 在表面顶点上写壁厚。交叉/kissing 用默认 **Self-proximity**，不要用射线法；找扁掉的小血管看 **ThicknessOverEdgeLength**，不要看绝对 Thickness。
- **SHYX DataSet To Partitioned Collection** 面向 **IOSS/Exodus** 写出：从体网格提取体块与边界表面分区，按 IOSS 面连接维护 **GlobalIds** / **element_side**（支持的拓扑与兼容开关见第30节）；若仅需可视化拆分表面，也可在普通网格上试用，但设计目标是 Writer 侧装配与集合语义。OpenFOAM 体网格出口用 **SHYX Partitioned Collection To OpenFOAM**（必须有体块；side → patch；node 忽略；Selection Append Patches 不能写 polyMesh）。
- **SHYX Adaptive Isotropic Remesher**（CGAL ≥ 6.0）适合需要在**曲率大处加密**、同时用 Min/Max 控制尺度的情况；均匀尺度需求可继续用 **VESPA Isotropic Remesher**。网格诊断优先 **SHYX Mesh Checker**；开放网格布尔用 **SHYX Boolean (relaxed)**。完整对照见 [`vespa/INVENTORY.md`](vespa/INVENTORY.md)。

以上参数与行为基于当前源码与各模块 `vespa/shyx/<Feature>/SHYX*.xml`（上游 VESPA 见 `ParaViewPlugin/smxml/` 与 `vespa/vespa/`）整理，界面标签以 XML `label` 为准；更底层算法说明见 [CGAL 文档](https://doc.cgal.org/) 与对应 VTK 类文档。
