# 文档与注释审查：血管、图像、公用层及原版 VESPA

> 状态更新：这是修复前的文档审查记录。实现问题现已处理，见[修复与验证汇总](implementation_fixes_validation_2026-11-19.md)、[几何专项](geometry_fix_validation_2026-11-19.md)及[Exodus 专项](exodus_fix_validation_2026-11-19.md)。VI-B01 已更正最初静态审查的误判，不再保留“facets 没有输出”的错误结论。

审查日期：2026-11-19。以当前仓库的 C++ 实现、Server Manager XML、`vtk.module` 和 CMake 为依据；涉及第三方参数时，进一步对照本机 CGAL 6.1.1、VMTK 安装头文件及 ParaView 所带 VTK 源码。

本组识别并修正 **26 类文档/注释问题**，另记录 **2 项需要实现层修复的既有缺陷线索**。文字修订涉及 32 个既有文件；没有修改算法、属性默认值、接口、枚举、XML Domain 或 Hints。本报告单独新增。

## 覆盖范围与方法

本组责任范围共 182 个 Git 跟踪文件，其中 Markdown 18 个、XML 19 个、C++ 源码/头文件 94 个，其余为模块清单、CMake 和测试脚本等。检查覆盖全部模块 README、XML 帮助/属性声明、头文件接口注释，并沿相关实现核对输入输出、数组位置、数值默认值、单位、条件分支及依赖。测试源码用于核对原有验证实际覆盖什么；没有把静态审查称为运行验证。

| 范围 | 核对重点 | 结果 |
|---|---|---|
| CameraAdjust | Sources 入口、无输入、相机预设五组属性、缺值、输出数组和客户端 Apply | 未发现需修改的明确矛盾 |
| EndpointStentPlacement | 路径/目录规格、半径转直径、法向属性、strict mask、原始坐标测地距离、单位 | 修正 VI-11、VI-14、VI-15 |
| ImageAntiAlias | VMTK 所带 ITK、二值化、重采样、输出 level set、其它数组透传条件 | 未发现需修改的明确矛盾 |
| ImageMorphology | 所有操作分支、离散结构元、二值标签保留、默认值 | 修正 VI-18、VI-19 |
| ImageTeasarCenterline | 26 连通、物理距离、无效化半径、分支/边界开关、输出数组、Python 入口 | 修正 VI-06、VI-26 |
| SkeletonExtraction | MCF 参数、面积收敛、中轴项、端帽追加、默认值 | 修正 VI-01、VI-02 |
| SurfaceTipExtractor | 球形候选、共享单元 BFS、均匀顶点权重、无符号得分 | 修正 VI-10 |
| SurfaceToVolumeMesh | Mesh_3 域、角度/尺寸/误差参数、半径边长比、输入前提 | 修正 VI-03、VI-04、VI-05 |
| VascularStentPlacement | strict 分类、法向求解/后备投影、测地过渡、位移数组 | 修正 VI-11、VI-12、VI-13、VI-14 |
| VesselEndClipper | 每端点参数、交互整包覆盖、扫描、输出端口、封口失败分支 | 修正 VI-25 |
| VesselSmoothing | 截面卷积、面积/质心约束、保护区域、诊断数组、默认值 | 未发现需修改的明确矛盾 |
| VmtkCenterlineMerge | Extract/Merge 依赖、默认开关、缓存键、端点分组、polyball | 修正 VI-07、VI-08 |
| VmtkOpeningCenterlines | 两种中心线、Extra 分组、后处理顺序、端口和数组位置 | 修正 VI-09 |
| VmtkPolyDataCenterlines | 三输入、GlobalIds 解析、容错/报错、默认值、VMTK 依赖 | 未发现需修改的明确矛盾 |
| SelectionPlaneClipper | 选区拟合、交互平面、连通裁剪、补洞和 Vascular 顺序 | 修正 VI-16、VI-17 |
| Core / Algorithm | 属性传递条件、VTK 顶点单元、soup/surface 转换及三角化责任 | 修正 VI-20、VI-21 |
| 原版 Delaunay / PointSetProcessing / PolygonMeshProcessing / ShapeReconstruction | 类注释与默认值、实际 CGAL 调用、输出组装及原有测试 | 修正 VI-22、VI-23、VI-24；记录两个实现问题 |

`CappedContour`、`StentImplicitCylinderRepresentation`、`VascularStentPlacementRepresentation` 在本工作区为空目录，没有 Git 跟踪文件；它们未计为现存模块。实际支架 widget 的代码/XML 位于两个 StentPlacement 模块内部，也已纳入审查。

## 已修问题

### VI-01：骨架 AreaThreshold 的终止条件写错

原 README 与头文件描述“收缩后总面积 / 初始面积小于阈值”。实际传入 `set_area_variation_factor`，判据为**一次迭代的面积变化绝对值 / 输入初始面积**，并受最大迭代数限制。已同步 README、头文件和 XML 帮助。

证据：`vespa/shyx/SkeletonExtraction/vtkCGALSkeletonExtraction.cxx:536`；本机 `CGAL/Mean_curvature_flow_skeletonization.h:445` 的参数说明及 `:799` 附近的 `fabs(last_area - area) / m_original_area`。

### VI-02：中轴约束被描述成“后期排斥力、严格居中”

实际是收缩过程中的**近似中轴吸引项**，不保证精确中轴。已修正 SkeletonExtraction README 与 XML；不改变 `MediallyCentered` 或默认值。

证据：`vtkCGALSkeletonExtraction.cxx:538`；本机 CGAL 同一头文件 `:482` 起说明使用近似中轴及 Voronoi poles 作为 attractors。

### VI-03：Mesh_3 的域与 FacetAngle 说明不符

头文件写 `Polyhedral_mesh_domain_3`，实际使用带特征域 `Polyhedral_mesh_domain_with_features_3`；README、头文件、XML 又把较小的 FacetAngle 解释为更密采样。该参数是面片最小内角下限，**增大代表质量约束更严格**，不是直接的密度控制。已纠正。

证据：`vespa/shyx/SurfaceToVolumeMesh/vtkCGALSurfaceToVolumeMesh.cxx:31`、`:156`；本机 `CGAL/Mesh_facet_criteria_3.h:98`。

### VI-04：FacetSize / FacetDistance 的几何对象写错

README 将 FacetSize 说成“三角形外接圆半径”，实际约束 surface Delaunay ball 半径；二者一般不相等。FacetDistance 是面片外心与对应 surface Delaunay ball 球心的距离，不是到“原始理想平面”的距离。已修正 README，并保持与 XML 中正确的半径含义一致。

证据：`vtkCGALSurfaceToVolumeMesh.cxx:157`、`:158`；本机 `CGAL/Mesh_facet_criteria_3.h:100` 起的 radius/center-center distance 说明。

### VI-05：CellSize 的方向、质量保证与允许范围有误

头文件/XML 声称设置正 CellSize 会得到更粗网格；实际 0 不传该约束，正值是新增四面体外接球半径上限，**更小正值要求更细采样**。README 还将 Mesh_3 判据说成精确保留原三角面、直接约束单元体积/长宽比，并把允许值写成必须“大于 2.01”。已改为实际的近似/细化判据，明确当前 `CellRadiusEdgeRatio` 范围为 `[2.01, 10]`，且该比值不能单独排除所有 sliver。

证据：`vtkCGALSurfaceToVolumeMesh.cxx:149` 至 `:179` 的条件构造；头文件 `vtkSetClampMacro(CellRadiusEdgeRatio, double, 2.01, 10.0)`。

### VI-06：TEASAR Scale 被错误赋予长度单位

原 README 说 `scale` 与 `const` 都采用图像物理单位。实际半径为 `scale * r + const`，所以 Scale 是无量纲倍数，r/ConstRadius/结果半径才是长度。已修 README、XML，并去掉对“1.5 必然留分支、4–10 必然只留主干”的绝对承诺。

证据：`vespa/shyx/ImageTeasarCenterline/vtkSHYXImageTeasarCenterline.cxx:431`。

### VI-07：Centerline Merge 的三个步骤并非独立

原头文件/XML 写“three independent steps”，README 写均可单独勾选；实际 Merge 必须同时开启 Extract。默认 Extract、Merge 开，Reconstruct 关。缓存也会在 `SplitBySharedEndpoints` 改变时失效，而原头文件/XML 仅提输入与半径。已同步三处文字。

证据：`vespa/shyx/VmtkCenterlineMerge/vtkSHYXVmtkCenterlineMerge.cxx:628`、`:471` 及头文件初始化。

### VI-08：端点分组被描述成保证识别真实开口

原 README/XML 声称额外路径只会归入“真正共用开口”的组，不会焊接互不相关的入口簇。实际任意一对端点距离不大于两端点半径最大值就 union，且分组具有传递性。端点靠近或桥接路径均可合组。已明确为几何邻近规则及其范围。

证据：`vtkSHYXVmtkCenterlineMerge.cxx:163` 的 `EndpointsNear`、`:228` 起四对端点测试及 `UnionIds`。

### VI-09：VMTK 曲率/挠率数组位置及端口描述含糊

README 的 Curvature/Torsion 标为“Cell / 点列”，易误作逐点数组；已明确为每条 cell 的统计量。头文件在端口 0 说明后紧接“Voronoi shallow-copies input”，又易误以为输出原表面；已明确浅拷贝仅是内部种子解析所用，端口 0 仍为中心线。

证据：`vespa/shyx/VmtkOpeningCenterlines/vtkSHYXVmtkOpeningCenterlines.cxx:830` 起调用 `vtkvmtkCenterlineGeometry`；本机 `vmtk-install/include/vmtk/vtkvmtkCenterlineGeometry.h:25` 起明确四个标量为 cell data、Frenet 三轴为 point data。

### VI-10：TipScore 的邻域和凸凹含义被夸大

原文使用“测地邻域”，并将高分直接解释为凸起尖端。实际先按欧氏半径查候选，再在候选内通过共享单元 BFS；没有累计测地路径长度。分数为顶点到等权顶点重心的无符号距离，凹陷、边界及不均匀采样也可能高分。已同步 README、头文件、XML。

证据：`vespa/shyx/SurfaceTipExtractor/vtkSurfaceTipExtractor.cxx:81`、`:111`、`:134`。

### VI-11：支架 AffectMask 不等于实际是否位移

原 VascularStentPlacement 头文件说“0 为已移动、-1 未动、在每次移动时赋值”。实际 strict 分类先于变形，零法向可能跳过移动，-1 的点随后也可在过渡带移动。已在两个支架模块的 README/XML 及 Vascular 头文件中明确 mask 的分类含义，实际位移应看 displacement 数组。

证据：`vespa/shyx/VascularStentPlacement/vtkSHYXVascularStentPlacement.cxx:1107` 分类，`:1111` 算测地距离，之后才进入移动循环；Endpoint 实现同样在 `:1522` 使用 `origPts`。

### VI-12：支架测地坐标基准和 Lambda 衰减方向有旧说法

同一 XML 的长帮助已写 input surface，但 GeodesicSmoothInfluenceRange 的帮助仍写 strict-deformed mesh，已统一为变形前输入边长。Lambda 帮助还把 λ>1 的陡峭端写成外边界；对于 `S=(1-g/x)^λ`，λ>1 在内部给更小权重，内端更陡、外端更平，λ<1 相反。已修正。

证据：`vtkSHYXVascularStentPlacement.cxx:1111` 传入 `origPts`；`ApplyGeodesicSmoothBand` 中的幂函数。该方向也可直接由导数验证。

### VI-13：轴线加密不等于平滑、StentRadius 也非到单根切线的距离

XML 声称加密轴线“often smoother deformation near bends”，实际 DensifyAxisPolyline 对现有直线段细分，保持折线几何。StentRadius 的单属性帮助仍说到 local tangent 的距离，实际为到 walked stent-axis polyline 的距离。已修 XML；头文件补明法向求解失败时可径向投影、零法向不移动。

证据：同一实现中的 `DensifyAxisPolyline`、轴线 locator 查询，以及 `:1142` 的 `FallbackCylinderPoint`。

### VI-14：输入法向按 active attribute 读取，不要求数组名 Normals

两个支架 XML 与 Vascular 头文件说“存在名为 Normals 的点数组就使用”。实际调用 `GetPointData()->GetNormals()`，读取已设为活动法向的属性。一个普通但同名的数组并不充分，别名的活动法向也可使用。已纠正。

证据：`vtkSHYXVascularStentPlacement.cxx:1017`；Endpoint 同类分支。

### VI-15：端点支架目录规格缺少单位前提

规格表以毫米定义，代码直接将数值用于输入坐标，不做转换。原 README/XML 未说明这一点。已明确使用目录规格时血管与中心线应为毫米坐标；自定义尺寸及影响范围直接采用输入长度单位。

证据：`vespa/shyx/EndpointStentPlacement/vtkSHYXCoronaryStentCatalog.h:19`、`:21`；`vtkSHYXEndpointStentPlacement.cxx:1286`、`:1297`。

### VI-16：Selection Plane Clipper 的工具栏顺序过时

README 仍写 Vascular 第 3 步；Vessel Smoothing 插入后实际为第 4 步。已修正。

证据：`ParaViewPlugin/smxml/VESPAVascularCategory.xml` 的菜单顺序。

### VI-17：FillHolesMaximumSize 被错写成最大边长

XML 将其描述为“Maximum boundary edge length”。实际传给 `vtkFillHolesFilter::HoleSize`，表示孔洞近似包围球半径；wheel cap 自定义路径也按环半径筛选。已修帮助，保留自动 0.35 倍包围盒对角线的行为。

证据：`vespa/shyx/SelectionPlaneClipper/vtkSHYXSelectionPlaneClipper.cxx:983`；本机 ParaView `VTK/Filters/Modeling/vtkFillHolesFilter.h:50`。

### VI-18：ImageMorphology 的 Ellipsoid 不与 VTK 采用同一 footprint

原 README 说“对齐 vtkImageDilateErode3D”，XML 也容易让人以为相同 KernelSize 等价。本实现用整数半宽 `KernelSize/2` 归一化偏移，因此 3×3×3 Ellipsoid 只有中心加六个轴向邻点。VTK 的半径为 `size*0.5`，相同 3×3×3 设置不产生相同 footprint。已写明自有离散规则。

证据：`vespa/shyx/ImageMorphology/vtkSHYXImageMorphology.cxx:64`、`:74`；本机 ParaView `VTK/Imaging/Morphological/vtkImageDilateErode3D.cxx:89`。

### VI-19：Equal 模式并非所有操作都保留其它标签

原 README/XML 无条件声称其它标签原样保留。该规则只在 Dilate/Erode 原语及组成的 Open/Close 成立；梯度/顶帽会做数组差，其它标签所在位置可变 0；Hit-or-Miss 直接输出前景/背景。已明确操作范围及标签先转换为输入标量类型的事实。

证据：`vtkSHYXImageMorphology.cxx:284` 的 PassThrough；`:706` 等差值调用；`:381` 的 Hit-or-Miss 输出。

### VI-20：Core 把“只有顶点”错当成“没有单元”

`vtkVESPAAttributeTransfer::Interpolate` 头文件称 vertices-only 时 cell pass 不执行。实际条件是输出 `GetNumberOfCells()>0`，VTK vertex cell 也会参与映射；只有真正没有 cells 才跳过。已修注释。

证据：`vespa/Core/vtkVESPAAttributeTransfer.cxx:152`。

### VI-21：CGAL helper 对 soup、surface 和三角化的保证混淆

原头文件笼统宣称 VTK→CGAL 转换保证方向一致，并把两个容器都称三角网格。实际 soup 原样拷贝坐标和连接；只有 surface 路径跑 `vtkPolyDataNormals`。容器及转换本身不强制把多边形三角化，surface 添加无效面时可返回失败。已澄清各层责任。

证据：`vespa/Algorithm/vtkCGALHelper.cxx:10`、`:57`、`:101`。

### VI-22：原版 PCA 文档提及不存在的固定半径模式

头文件提及 Neighborhood、Fixed Radius 和 average spacing，但该包装器只有固定 NumberOfNeighbors，未暴露半径模式。实际 MST 定向在 `OrientNormals || DeleteUnoriented` 时都会执行，不能把 OrientNormals=false 理解为必不定向。已改头文件；跨文档/聚合 XML 同步交由主审查处理。

证据：`vespa/vespa/PointSetProcessing/vtkCGALPCAEstimateNormals.cxx:73`、`:77`，完整类接口中也没有 Neighborhood/Radius。

### VI-23：原版 SDF 的闭合前提缺失

头文件仅要求 manifold/triangulated，实际明确拒绝非闭合表面。已补闭合要求，并说明输出 SDF 内负外正，与 ImageAntiAlias 内正外负的约定区别开。

证据：`vespa/vespa/PolygonMeshProcessing/vtkCGALSignedDistanceFunction.cxx:77`、`:143`。Padding 的另外一个实现问题见下文。

### VI-24：原版 Alpha 文档将参数说成“maximum circumcenter”

头文件把 Alpha 描述为控制“面的最大外心”，几何对象/量纲不成立。已改为传入 alpha_wrap_3 的细节尺度，保留较小值可进入更细凹部的说明。相对值按对角线百分数计算，没有改任何参数语义。

证据：`vespa/vespa/PolygonMeshProcessing/vtkCGALAlphaWrapping.cxx` 中 `alpha *= length / 100.0` 及 `CGAL::alpha_wrap_3` 调用。

### VI-25：VesselEndClipper 的“必水密”承诺超出实现

关闭 CapEndpoints 时保留开口；开启后每次成功裁剪都尝试填充全部当前边界环。输入已有其它孔洞时也会被填，并标作当次端点；某个 fill 失败时只 warning，仍可输出。原核心介绍/头文件容易让人认为启用封口就保证闭合。已补充真实限制，说明封口模式使用裁剪前闭合输入，并检查最终结果。

证据：`vespa/shyx/VesselEndClipper/vtkCGALVesselEndClipper.cxx:1591` 遍历全部 boundary cycles；`:1605` 的 `!holeOk` 分支只 warning。

### VI-26：TEASAR 的 Python 构造器错用了 XML 名

README 写 `SHYXImageTeasarCenterline()`；`paraview.simple` 的构造器由标签清洗生成，当前标签 `SHYX Image TEASAR Centerlines` 对应 `SHYXImageTEASARCenterlines()`。已修，并区分 Server Manager XML 名。CameraAdjust、ImageAntiAlias、ImageMorphology 的现有构造器/示例属性名与各自标签清洗名一致，未改。

证据：`vespa/shyx/ImageTeasarCenterline/SHYXImageTeasarCenterline.xml:5` 的 label；主审查的现有插件运行环境导出名称核对。

## 待实现层确认/修复

### VI-B01（勘误并已修复）：Advancing Front 混入输入旧拓扑

最初审查漏看了 `toVTK` 后逐个 `InsertNextCell` 追加 facets 的循环，因此撤回“计算出的面没有输出、纯点云没有重建面”的判断。纯点输入本来就可以输出重建面。

运行旧源码确认的真实问题是：先导出输入已有拓扑，再追加重建 facets，造成旧面混入输出，旧 cell 数组也不能直接对应新面。四个四面体顶点附带一个旧三角面时，旧输出为 **5 面**，期望仅有重建的 **4 面**。

后续修复只构造重建 facets，按需保留 point/field 数组，不复制无对应关系的旧 cell 数组。纯点与附带旧面输入的回归测试均通过，详见[几何专项报告](geometry_fix_validation_2026-11-19.md)。

### VI-B02（高优先级）：原版 SDF Padding 时数值与输出坐标错位

涉及 `vespa/vespa/PolygonMeshProcessing/vtkCGALSignedDistanceFunction.cxx`：`:123` 将输出原点设为 `(xMin,yMin,zMin)`，但 `:130`、`:133`、`:138` 使用 `min + (index-Padding)*spacing` 采样。Padding 非零时，第 0 个数组值对应 `min-Padding*spacing`，而输出第 0 个点仍位于 min，产生逐轴 `Padding*spacing` 的位置偏移。

现有 `Testing/TestPMPSignedDistanceFunction.cxx` 对 Padding 仅检查尺寸增加，没有核对 GetPoint 对应位置的距离值，因而不能覆盖此错误。静态证据明确，运行复现尚未执行。

当前处理：没有修改采样或原点。后续建议用球体、Padding=2，对输出若干点以其实际坐标计算解析距离，与 SDF 数组比较，再修复原点/采样一致性。

## 验证与限制

- 已解析责任范围 19 个 XML；其中 17 个位于 SHYX 模块。新增文字保持 XML 可解析。
- 对已修改 XML 做递归结构比较：删除 Documentation 后，所有 proxy/property/domain/enum/hint 属性及节点结构与 HEAD 一致，数值默认值没有变化。
- 对已修改 C++ 头文件去除注释/空白后与 HEAD 比较，代码 token 一致；没有修改 `.cxx` 算法实现。
- `git diff --check` 对本组全部责任路径通过；32 个既有修改文件为 Markdown 11、头文件 12、XML 9。
- 对 SHYX XML 中可以直接解析为数值/布尔字面量的默认值，与对应类成员初始化做静态交叉检查，未发现不一致。枚举常量、动态 Domain 建议值和客户端初始化仍依靠人工代码审查，未声称脚本证明全部行为。
- 本组没有重新编译/启动 ParaView。原版 VMTK/CGAL 的运行行为、外部版本兼容及两项实现问题仍需相应运行验证；第三方取证以本机可用版本为限。
- 根功能总表、INVENTORY、开发 skill、插件聚合 XML 和全局 README 的对应修改由主审查或客户端组统筹，避免多人同时编辑。

## 补充交叉复核（只读）

以下为主审查追加的交叉确认，不计入前述 26 类已修项目。仅追加取证，未修改这些模块源文件，也没有运行 WSL。

### PDC：接受体单元类型不等于侧集编号完整正确

`DataSetToPartitionedCollection/vtkSHYXDataSetToPartitionedCollection.cxx:208` 的 `IsVolumeCellType` 接受 tetra、hexahedron、voxel、wedge、pyramid、polyhedron、pentagonal prism、hexagonal prism 八类。`:249` 的 `PrepareVolumeBoundarySurfaceForIoss` 将面号先设为 1，三角面只调用 tetra 查找、四边形面只调用 hexahedron 查找；查找函数又检查原体单元类型，因此其它类型均会保留 1，而不是根据真实面求 Exodus side 编号。

该数组确实会影响导出：本机 ParaView/VTK `IO/IOSS/vtkIOSSModel.cxx:1821` 读取数组，`:1838` 直接 `put_field_data("element_side", elementSide)`；同文件 `:345` 起的有效性检查主要看 element id 是否超出 GlobalId 上界，不会通过几何重算 side 编号。

还确认了一个比“非 tet/hex 回退”更直接的六面体问题：当前实现对 `vtkHexahedron::GetFaceArray(face)` 查得的 **VTK face index 直接加 1**。本机 VTK `Common/DataModel/vtkHexahedron.cxx:409` 的 face 表与 IOSS `ThirdParty/ioss/vtkioss/elements/Ioss_Hex8.C:48` 的 face 表顺序不同，按顶点集合匹配得到：

| VTK face index | 当前写入 side | 对应 IOSS/Exodus side |
|---|---|---|
| 0 | 1 | 4 |
| 1 | 2 | 2 |
| 2 | 3 | 1 |
| 3 | 4 | 3 |
| 4 | 5 | 5 |
| 5 | 6 | 6 |

本机 `vtkIOSSModel::NeedsIdsTransformation` 对线性 `VTK_HEXAHEDRON` 没有节点重排，而数组写出时也没有 side 重排，所以这不是由另一层转换自动抵消的表象。应将当前 hex 的 side 编号也列为实现待修；本轮不改算法。

### PDC：Assembly 名称不一致，但不能据此说 hex 被导出成 tet

同模块 `:1908` 至 `:1913` 将纯 hex/voxel 的块 metadata 默认命名为 `hexahedra`；`:1728` 的 `BuildIossAssembly` 在 `BlockNames` 未指定时仍使用 `tetrahedra` 作为叶节点名/label，二者确定不一致。显式设置 `BlockNames[0]` 可使两者使用同一自定义名。

本机 `vtkIOSSModel.cxx:2121` 从 PDC metadata 的 `vtkCompositeDataSet::NAME()` 取得导出块名，`:1259` 起按真实 VTK cell type 取得拓扑。Assembly 在这里用于选择数据索引/实体分组。因此确定影响为 Assembly 路径、显示名称和按叶名选择的一致性；默认组级导出仍可采用 hex8 拓扑和 metadata 的 hexahedra 名，不能仅由叶名 tetrahedra 推断体单元被转换成四面体。

### WSL：XML 默认 UNC 过度转义，确会走脚本目录回退

`PartitionedCollectionWslSimulation/SHYXPartitionedCollectionWslSimulation.xml:24` 的字符串解析后，连续反斜杠长度为 `[4,2,2,2,2]`；C++ 构造器 `:453` 的字符串字面量求值后为 `[2,1,1,1,1]`。这是字节值不同，不是 Markdown 或日志显示的转义差异。

本机 ParaView `vtkSMStringVectorProperty.cxx:316` 读取 `default_values`，`:342` 起直接 `SetElement(0,tmp)` 并保存默认字符串；`vtkPVXMLElement.cxx:163` 至 `:181` 同样只是复制解析后的属性，不做 C 式反斜杠反转义。普通 XML 属性中的反斜杠也没有这类转义语义。

模块实现 `vtkSHYXPartitionedCollectionWslSimulation.cxx:132` 至 `:136` 查找 distro 时，会遇到 marker 后紧跟的第二个反斜杠，令 `distroEnd == distroStart`，返回无效。`:278` 至 `:285` 的 `ResolveLinuxWorkDir` 看到字符串仍含 wsl 后，回退到默认发行版和 `UnixDirname(RunScriptWslPath)`。默认脚本恰好仍在 `/home/shyx/Test`，会掩盖问题；只改脚本为 `/other/run.sh` 而保留默认 WorkDirectory 时，实际 Linux 工作目录会变成 `/other`。

验证仅使用标准 XML 解析和逐语句翻译的纯字符串函数，无 WSL 调用、无仿真运行、无外部目录读写。

### CMake：3.8 声明不能作为当前完整功能的兼容保证

顶层 `CMakeLists.txt:1` 声明 3.8，但 `:163` 至 `:166` 使用 CMake 3.12 新增的 `CONFIGURE_DEPENDS`；本机 ParaView 6 和 VTK 包配置也明确拒绝小于 3.12。这里不能武断宣称旧版一定在该 file 命令报错：旧版可能把未知参数当作 glob 模式，实际缺少自动重新配置语义。

`shyx-snappyhex/CMakeLists.txt:1` 独立要求 3.20；它通过 `shyx-snappyhex/scripts/vespa-ep.ps1:12` 配置的 VS CMake 运行，不一定与父项目采用同一份 CMake。因此准确的版本说明应区分：当前主工程声明较旧；模块自动重配置及本机 VTK/ParaView 使用至少 3.12；内置 Snappy 适配器所用 CMake 至少 3.20；所选依赖包仍可能提出更高要求。使用统一工具链时可建议 3.20 或更高，但不应把 adapter 的版本直接说成所有关闭 Snappy 构建路径的硬下限。
