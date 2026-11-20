# 几何、网格与选区模块文档注释审查（2026-11-19）

> 状态更新：这是修复前的文档审查记录。下文四项实现风险及补充发现已处理，当前行为与红绿测试见[几何实现修复与验证](geometry_fix_validation_2026-11-19.md)；统一构建结果见[修复汇总](implementation_fixes_validation_2026-11-19.md)。

本分组覆盖 **26 个目录、163 个模块文件**，包括 26 份 README、26 份 Server Manager XML、头文件、实现、CMake 与 vtk.module。检查围绕输入/输出、默认值、参数单位、空选区行为、后备分支、诊断数组及文档中的算法说法，对照实际执行路径。共记录 **32 组确定的文字问题**，已修正 **52 个文件、21 个目录**中的文案或注释；没有修改算法、默认值、属性名、XML配置行为。另保留 4 项需要单独处理的实现风险。

## 覆盖清单

| 目录 | 核对重点 | 结果 |
|---|---|---|
| [AdaptiveIsotropicRemesher](../vespa/shyx/AdaptiveIsotropicRemesher/README.md) | 两种remesher、ICC/特征/选区、默认尺度、端帽标记、多轮更新 | 已修正文案 |
| [AlphaWrapping](../vespa/shyx/AlphaWrapping/README.md) | 绝对Alpha/Offset、0回退比例、field data、后端与属性传递 | 本轮未发现确定的文案矛盾 |
| [AutoMeshRepair](../vespa/shyx/AutoMeshRepair/README.md) | 三阶段、端口、RepairSelfIntersections总开关、CGAL soup说明 | 已修正文案 |
| [BooleanOperation](../vespa/shyx/BooleanOperation/README.md) | 两个输入、操作枚举、填洞/自交/定向默认与失败分支 | 本轮未发现确定的文案矛盾 |
| [ConvexHullFilter](../vespa/shyx/ConvexHullFilter/README.md) | Clean/Delaunay链、退化输入、绝对容差转发 | 已修正文案 |
| [DeleteSelectedCells](../vespa/shyx/DeleteSelectedCells/README.md) | 类型保持、删除/blank/ghost、反选及mask后备 | 已修正文案 |
| [DisconnectedRegionFuse](../vespa/shyx/DisconnectedRegionFuse/README.md) | 候选代价、Kruskal、位置/属性、透传与strips | 已修正文案 |
| [EdgeCollapse](../vespa/shyx/EdgeCollapse/README.md) | 三种cost/placement、严格比例停止、输入三角要求 | 本轮未发现确定的文案矛盾 |
| [EnhancedRuler](../vespa/shyx/EnhancedRuler/README.md) | 点id/坐标优先级、表面转换、Dijkstra与无路径返回 | 已修正文案 |
| [ExtractSelectedCells](../vespa/shyx/ExtractSelectedCells/README.md) | 输出PolyData/UG决策、点选择关联cell、mask与反选 | 已修正文案 |
| [Extrude](../vespa/shyx/Extrude/README.md) | Point/Poly、平均法线/避交、交集mask、Front/Side/Back与属性 | 本轮未发现确定的文案矛盾 |
| [FlipSelectedCellsWinding](../vespa/shyx/FlipSelectedCellsWinding/README.md) | 空选区全翻、mask后备、normal数组保留 | 已修正文案 |
| [GeodesicDistance](../vespa/shyx/GeodesicDistance/README.md) | Dijkstra图路径、三角化、源点合法性与不可达值 | 已修正文案 |
| [HoleFill](../vespa/shyx/HoleFill/README.md) | soup repair、Selection挖补、fair连续性、属性不插值 | 已修正文案 |
| [MeshChecker](../vespa/shyx/MeshChecker/README.md) | 诊断reason、修复顺序、CGAL版本、自交修复与日志 | 已修正文案 |
| [MeshSimplification](../vespa/shyx/MeshSimplification/README.md) | 算法/停止条件、约束端点、默认值、warning条件 | 已修正文案 |
| [MinimumOBB](../vespa/shyx/MinimumOBB/README.md) | 三种拟合、fallback、PRS、raw field data、共享点策略 | 已修正文案 |
| [PointCloudSurfaceSDF](../vespa/shyx/PointCloudSurfaceSDF/README.md) | 默认绝对值、参考面转换、符号条件、多线程与输出类型 | 已修正文案 |
| [RepairDegeneracies](../vespa/shyx/RepairDegeneracies/README.md) | diagnostic时间点、reason编码、cap/needle阈值、失败残余 | 已修正文案 |
| [ResampleLines](../vespa/shyx/ResampleLines/README.md) | 二叉合并、Fuse/Sample、Degree、关闭路径与短分支 | 已修正文案 |
| [SelectionAppendPatches](../vespa/shyx/SelectionAppendPatches/README.md) | 表行、同名追加、标记、实时选区后备、剩余端口 | 已修正文案 |
| [SelectionBoundsDomain](../vespa/shyx/SelectionBoundsDomain/README.md) | ExtractSelection bounds、point/cell差别、无效bounds与Reset | 已修正文案 |
| [SelectionFillAlphaReunion](../vespa/shyx/SelectionFillAlphaReunion/README.md) | 多输入转换/offset、mask、Alpha/Offset、cleanup数组 | 已修正文案 |
| [ShapeSmoothing](../vespa/shyx/ShapeSmoothing/README.md) | 三种算法、选区约束、Ceres降级、属性保留 | 已修正文案 |
| [SubsetCoarsen](../vespa/shyx/SubsetCoarsen/README.md) | 原端点子集、不挪点、边界/锐边约束、停止比 | 本轮未发现确定的文案矛盾 |
| [SurfaceThickness](../vespa/shyx/SurfaceThickness/README.md) | 顶点邻近/射线、环跳、法向回退、offset、输出有效性 | 已修正文案 |

## 已修问题与源码依据

P2 表示可能影响参数选择、结果解读或操作步骤；P3 表示术语、范围限定或维护说明错误。以下行号对应本次审查后的工作区。

| 编号 | 级别 | 原说法 | 对照结果与修正 | 实现证据 |
|---|---|---|---|---|
| G01 | P2 | Adaptive README 说 ParaView 的尺度建议必须手动点 Scale/Reset 才写入。 | 区分 VTK 类初始0、普通 ParaView 代理的 Domain 初始化、已有用户值以及 Reset/Scale。创建代理时未显式设置的属性可自动采用 Domain 默认。 | [AdaptiveIsotropicRemesher/SHYXAdaptiveIsotropicRemesher.xml:212](../vespa/shyx/AdaptiveIsotropicRemesher/SHYXAdaptiveIsotropicRemesher.xml#L212) |
| G02 | P2 | 头文件把 Min/MaxEdgeLength 描述为输出边长硬上下限。 | 改为 ICC 目标场在后续调整前的上下限；SizingFieldScale、约束和 remesh 本身不保证最终实际边长落在该区间。 | [AdaptiveIsotropicRemesher/vtkSHYXFeatureAwareAdaptiveSizingField.h:979](../vespa/shyx/AdaptiveIsotropicRemesher/vtkSHYXFeatureAwareAdaptiveSizingField.h#L979) |
| G03 | P3 | EnableRemesh 关闭时“原样输出、不跑CGAL”，且迭代次数总必须≥1。 | 关闭时仍做 VTK↔CGAL 转换及 ICC 计算，只跳过 isotropic_remeshing；迭代检查只在实际 remesh 路径执行。 | [AdaptiveIsotropicRemesher/vtkSHYXAdaptiveIsotropicRemesher.cxx:355](../vespa/shyx/AdaptiveIsotropicRemesher/vtkSHYXAdaptiveIsotropicRemesher.cxx#L355) |
| G04 | P3 | 历史多轮 remesh 对比表把两种滤镜当前法向刷新都说成 plain compute_vertex_normals。 | 保留故障历史，同时写清当前 Adaptive Remesher 重建法向并更新当前选区尺寸，Endpoint 版本走 recompute_curvature。 | [AdaptiveIsotropicRemesher/vtkSHYXAdaptiveIsotropicRemesher.cxx:621](../vespa/shyx/AdaptiveIsotropicRemesher/vtkSHYXAdaptiveIsotropicRemesher.cxx#L621) |
| G05 | P3 | Sizing field 注释说唯一非平凡成员是 property-map handle。 | 当前已含边界采样等容器；改为设置/采样被复制，property-map handle 继续引用同一网格。 | [AdaptiveIsotropicRemesher/vtkSHYXFeatureAwareAdaptiveSizingField.h:133](../vespa/shyx/AdaptiveIsotropicRemesher/vtkSHYXFeatureAwareAdaptiveSizingField.h#L133) |
| G06 | P2 | Endpoint 只写“所有严格负值”；局部 XML 又写开区间；只说数组缺失才回退整网。 | 实际 vtkThreshold 为闭区间 [-1e200,-1e-9]；空提取也回退整张输入。同步摘要、属性说明及头文件。 | [AdaptiveIsotropicRemesher/vtkSHYXRemeshWithEndpoint.cxx:576](../vespa/shyx/AdaptiveIsotropicRemesher/vtkSHYXRemeshWithEndpoint.cxx#L576) |
| G07 | P2 | Endpoint 最大区域被描述为 triangle-connected。 | 实际 vtkPolyDataConnectivityFilter 按共享点连通，改为 point-connected；默认只留最大区域。 | [AdaptiveIsotropicRemesher/vtkSHYXRemeshWithEndpoint.cxx:605](../vespa/shyx/AdaptiveIsotropicRemesher/vtkSHYXRemeshWithEndpoint.cxx#L605) |
| G08 | P2 | Endpoint 头文件说输出标记可能沿用输入 picker 名，并保证壁面总为-1。 | 输出固定名 EndpointIndex；已有/插值壁面值保留，缺失时才初始化为-1，新填端帽覆写为1..n。 | [AdaptiveIsotropicRemesher/vtkSHYXRemeshWithEndpoint.cxx:1850](../vespa/shyx/AdaptiveIsotropicRemesher/vtkSHYXRemeshWithEndpoint.cxx#L1850) |
| G09 | P2 | MeshChecker/AutoMeshRepair 把拆分非流形顶点归给 repair_polygon_soup。 | 纠正为 orient_polygon_soup 的顶点复制；repair_polygon_soup 处理精确重复点、pinched/无效/重复多边形及孤立点。 | [MeshChecker/vtkSHYXMeshChecker.cxx:490](../vespa/shyx/MeshChecker/vtkSHYXMeshChecker.cxx#L490) |
| G10 | P2 | HoleFill 注释把 soup repair 当成 near-duplicate 容差焊接，并把 C0 写成 planar-style。 | 仅精确重合点会被合并；没有近邻容差焊接。C0 无切向连续约束，不保证补片平面。 | [HoleFill/vtkSHYXHoleFillFilter.cxx:111](../vespa/shyx/HoleFill/vtkSHYXHoleFillFilter.cxx#L111) |
| G11 | P2 | DisconnectedRegionFuse 宣称每对域总在欧氏最近顶点连接。 | 实际每点保留最低组合代价异域候选，再按域对归并，最后 Kruskal 跳过已连通域；顺应性非0时不一定选欧氏最近。 | [DisconnectedRegionFuse/vtkSHYXDisconnectedRegionFuse.cxx:744](../vespa/shyx/DisconnectedRegionFuse/vtkSHYXDisconnectedRegionFuse.cxx#L744) |
| G12 | P2 | Fuse README/XML/源码注释保证调大阈值不会移动旧焊点。 | 阈值本身参与顺应性代价，候选与接受连接可变；新增连接还可能扩展合并集合，旧焊点坐标不保证不动。 | [DisconnectedRegionFuse/vtkSHYXDisconnectedRegionFuse.cxx:361](../vespa/shyx/DisconnectedRegionFuse/vtkSHYXDisconnectedRegionFuse.cxx#L361) |
| G13 | P2 | Fuse Average 统一描述成“两点中点”。 | 实际对合并等价类中所有原点求算术平均；只有两点集合才是中点。 | [DisconnectedRegionFuse/vtkSHYXDisconnectedRegionFuse.cxx:866](../vespa/shyx/DisconnectedRegionFuse/vtkSHYXDisconnectedRegionFuse.cxx#L866) |
| G14 | P3 | Fuse 文档不区分重建/透传 strips，且认为 Construct 一定连接端点。 | 单输入单域、类型开关全开时浅拷贝保留 strips 且不新写标记；重建路径才丢 strips。Construct 用接受的候选顶点，顺应性只偏好端点；不共享两侧顶点。 | [DisconnectedRegionFuse/vtkSHYXDisconnectedRegionFuse.cxx:617](../vespa/shyx/DisconnectedRegionFuse/vtkSHYXDisconnectedRegionFuse.cxx#L617) |
| G15 | P2 | PointCloudSurfaceSDF 功能段只说输出有符号、内负外正，夸大非流形符号可靠性。 | 明确默认 TakeAbsoluteValue=1 输出无符号；内外解释需要闭合/朝外法向。并更正角度伪法线、空单元检查与有效参考面要求。 | [PointCloudSurfaceSDF/vtkSHYXPointCloudSurfaceSignedDistance.cxx:176](../vespa/shyx/PointCloudSurfaceSDF/vtkSHYXPointCloudSurfaceSignedDistance.cxx#L176) |
| G16 | P2 | GeodesicDistance 将 Dijkstra 写成广度优先，并让读者误以为是连续曲面测地线。 | 改为按累计边长优先扩展的图最短路；路径沿网格边，不穿三角形内部；滤镜不自动三角化。 | [GeodesicDistance/vtkGeodesicDistanceFilter.cxx:75](../vespa/shyx/GeodesicDistance/vtkGeodesicDistanceFilter.cxx#L75) |
| G17 | P3 | ResampleLines 首段说顺序逐条合并，与后段二叉树描述冲突；全关闭说“原样”。 | 统一为二叉树两两合并；全关闭仍新增/更新 Degree 数组。 | [ResampleLines/vtkSHYXResampleLines.cxx:1252](../vespa/shyx/ResampleLines/vtkSHYXResampleLines.cxx#L1252) |
| G18 | P2 | SurfaceThickness InwardOnly XML 说不可用法向会自动关闭。 | 实际零累计法向回退外向+Z，方向筛选仍开；只有合格重合点在方向检查前直接记0。 | [SurfaceThickness/vtkSHYXSurfaceThickness.cxx:138](../vespa/shyx/SurfaceThickness/vtkSHYXSurfaceThickness.cxx#L138) |
| G19 | P2 | SurfaceThickness 将 crossing 保证为0/近0、GeodesicRings 统称边跳、MaxDistance 当结果上限。 | 近邻模式只测顶点；环按共cell跳，非三角形与边跳不同。射线从偏移后的起点走 MaxDistance，返回距离包含 offset，可能大于 MaxDistance。 | [SurfaceThickness/vtkSHYXSurfaceThickness.cxx:263](../vespa/shyx/SurfaceThickness/vtkSHYXSurfaceThickness.cxx#L263) |
| G20 | P2 | SelectionAppendPatches 头文件说同名patch为“union of meshes/cell ids”，标记按任意首次行。 | 几何实际 vtkAppendPolyData 追加，重叠面片不去重/不布尔并；标记按首次有效几何出现顺序。 | [SelectionAppendPatches/vtkSHYXSelectionAppendPatches.cxx:584](../vespa/shyx/SelectionAppendPatches/vtkSHYXSelectionAppendPatches.cxx#L584) |
| G21 | P3 | SelectionAppendPatches 说仅空表时使用实时 Selection。 | 实际条件 patches.empty()，无效/空行导致无有效patch时也会回退为 geo_0。 | [SelectionAppendPatches/vtkSHYXSelectionAppendPatches.cxx:875](../vespa/shyx/SelectionAppendPatches/vtkSHYXSelectionAppendPatches.cxx#L875) |
| G22 | P2 | SelectionFillAlphaReunion 保证 Selection i 对原始 Input i 的本地cell id；mask仅在没接 Selection 时生效。 | 明确先转换表面再应用选区，建议上游抽表面/三角化后选区。mask 在选区未选到任何cell时即可后备生效；Delete/Extract XML 同步此条件。 | [SelectionFillAlphaReunion/vtkSHYXSelectionFillAlphaReunionFilter.cxx:140](../vespa/shyx/SelectionFillAlphaReunion/vtkSHYXSelectionFillAlphaReunionFilter.cxx#L140) |
| G23 | P2 | SelectionFillAlphaReunion 说0尺度与 Copy/Reset 的选区 AABB 建议完全一致。 | 0在Apply按补洞后选中部分bounds求值；Copy/Reset按原始选区bounds；补洞可能改变包围盒，正值也不会每次Apply按比例重算。 | [SelectionFillAlphaReunion/vtkSHYXSelectionFillAlphaReunionFilter.cxx:1275](../vespa/shyx/SelectionFillAlphaReunion/vtkSHYXSelectionFillAlphaReunionFilter.cxx#L1275) |
| G24 | P2 | SelectionFillAlphaReunion README 说总会写 SHYXBridgeCleanupMask。 | 仅执行两部分 union 且启用 cleanup 形成匹配mask时写；关闭cleanup、整网选中提前返回时不生成。 | [SelectionFillAlphaReunion/vtkSHYXSelectionFillAlphaReunionFilter.cxx:1431](../vespa/shyx/SelectionFillAlphaReunion/vtkSHYXSelectionFillAlphaReunionFilter.cxx#L1431) |
| G25 | P3 | ShapeSmoothing 说无Ceres由CGAL警告禁用area；Copy attributes控制所有模式。 | wrapper编译分支先关area，仅无有效算法时自身警告；Selected Cells 始终保留原数组，开关只影响Whole Mesh。 | [ShapeSmoothing/vtkSHYXShapeSmoothing.cxx:861](../vespa/shyx/ShapeSmoothing/vtkSHYXShapeSmoothing.cxx#L861) |
| G26 | P3 | MeshSimplification README 说约束会使“停止条件提前达到”而warning。 | 实际是算法可能在目标尚未达到时停下；改正因果方向。 | [MeshSimplification/vtkSHYXMeshSimplification.cxx:627](../vespa/shyx/MeshSimplification/vtkSHYXMeshSimplification.cxx#L627) |
| G27 | P3 | RepairDegeneracies 端口1被叫作“被处理的三角形”，易理解为成功移除结果。 | 诊断记录修复前识别的目标，CGAL可返回false仍有残余；明确不保证全部移除。 | [RepairDegeneracies/vtkSHYXRepairDegeneracies.cxx:196](../vespa/shyx/RepairDegeneracies/vtkSHYXRepairDegeneracies.cxx#L196) |
| G28 | P2 | EnhancedRuler 将任意vtkDataSet描述为均可计算，-1只解释不可达。 | 入口虽接受vtkDataSet，实现要求vtkPointSet；ImageData/RectilinearGrid不算路径。同端点也返回-1；有效id优先于world位置。 | [EnhancedRuler/vtkSHYXEnhancedRuler.cxx:284](../vespa/shyx/EnhancedRuler/vtkSHYXEnhancedRuler.cxx#L284) |
| G29 | P2 | MinimumOBB XML 将PRS说成绕OBB.Center的增量变换，未区分raw fit field data。 | Translate为参考角点的世界位置，Rotate为绝对姿态；几何相对拟合baseline变换。OBB.* field arrays仍描述原拟合盒，不随交互变换更新。 | [MinimumOBB/vtkSHYXMinimumOBBFilter.cxx:453](../vespa/shyx/MinimumOBB/vtkSHYXMinimumOBBFilter.cxx#L453) |
| G30 | P2 | FlipSelectedCellsWinding 头文件“flip winding / face normal”未区分几何法线与数组。 | 明确只反转顶点顺序；已存point/cell normal数组原值复制，需要下游重算法线。 | [FlipSelectedCellsWinding/vtkSHYXFlipSelectedCellsWindingFilter.cxx:226](../vespa/shyx/FlipSelectedCellsWinding/vtkSHYXFlipSelectedCellsWindingFilter.cxx#L226) |
| G31 | P2 | ConvexHull 宣称输入点位置直接构建，遗漏默认Clean会删无cell纯点云。 | 注明至少4个非共面点，纯坐标点云应先建vertex cells或关闭CleanInputPoints。 | [ConvexHullFilter/vtkSHYXConvexHullFilter.cxx:76](../vespa/shyx/ConvexHullFilter/vtkSHYXConvexHullFilter.cxx#L76) |
| G32 | P2 | SelectionBoundsDomain 把所有情况说成选中cell AABB。 | 实际取vtkExtractSelection结果bounds：point选区只取点，不扩到关联cell；无有效bounds时保留已有Domain范围。 | [SelectionBoundsDomain/vtkPVSHYXSelectionBoundsInformation.cxx:164](../vespa/shyx/SelectionBoundsDomain/vtkPVSHYXSelectionBoundsInformation.cxx#L164) |

G01 还对照了开发机 ParaView 上游源码：`C:/SoftWare/ParaView/Remoting/ServerManager/vtkSMParaViewPipelineController.cxx:1177` 的 `PostInitializeProxy` 对未显式设置且无 `NoDefault` 的属性执行 `ResetToDomainDefaults`；`vtkSMBoundsDomain.cxx:253` 的 scaled_extent 计算最长边比例，`:385` 默认取 MAX。已有用户值不会仅因 Domain Update 自动重置。这些是本机版本行为，不是对所有历史 ParaView 版本的无条件保证。

G09/G10 对照 CGAL 6.1.1 的 `Polygon_mesh_processing/repair_polygon_soup.h:1089` 和 `orient_polygon_soup.h:540`；G16 对照本机 VTK `vtkDijkstraGraphGeodesicPath::BuildAdjacency`。外部依赖源码仅用于核实，没有修改。

## 保留的实现风险（未改算法）

1. **[P2] ConvexHull 的绝对清洗容差没有转发。** [ConvexHullFilter/vtkSHYXConvexHullFilter.cxx:77](../vespa/shyx/ConvexHullFilter/vtkSHYXConvexHullFilter.cxx#L77) 随后只调用 `SetTolerance(CleanInputTolerance)`；`vtkCleanPolyData` 在绝对模式使用独立的 `AbsoluteTolerance`，本机 VTK 默认为 1.0。因而勾选 Absolute 后，面板 Clean Tolerance 不控制实际绝对容差。需要单独改转发并测试相对/绝对两条路径，不能只调整文案来使控件兑现预期。

2. **[P2] EnhancedRuler 的非 PolyData 输入点 id 未做表面重编号映射。** [EnhancedRuler/vtkSHYXEnhancedRuler.cxx:350](../vespa/shyx/EnhancedRuler/vtkSHYXEnhancedRuler.cxx#L350) 将输入 vtkPointSet 的 id 直接送进 GeometryFilter 输出；表面转换可以删除/重排点。举例：UG中point0未被cell引用、tet使用point1..4，表面输出通常重编号为0..3，原末点id4便越界。当前README建议上游先抽表面；是否修接口应另立实现变更。这是源码支持的边界风险，未在当前DLL上完成该构型的运行复现。

3. **[P2] SelectionFillAlphaReunion 的体网格选区 id 与表面 id 没有映射。** [SelectionFillAlphaReunion/vtkSHYXSelectionFillAlphaReunionFilter.cxx:129](../vespa/shyx/SelectionFillAlphaReunion/vtkSHYXSelectionFillAlphaReunionFilter.cxx#L129) 先取表面，再对pd应用原始Selection。输入原体cell id并不等价于其边界face id；文案现明确建议上游转换/三角化并在结果上选区。若要承诺直接支持体cell选择，需要实现显式映射或明确选择原始体后取表面的语义。

4. **[P2] SelectionFillAlphaReunion 的多输入cell偏移未考虑混合类型排序。** [SelectionFillAlphaReunion/vtkSHYXSelectionFillAlphaReunionFilter.cxx:150](../vespa/shyx/SelectionFillAlphaReunion/vtkSHYXSelectionFillAlphaReunionFilter.cxx#L150) 使用此前输入总cell数。`vtkAppendPolyData` 输出按 verts/lines/polys/strips 分组，并非按整个输入逐块拼接（本机上游 `vtkAppendPolyData.cxx:396` 明确有各类型独立offset）。例：A只有triangle、B只有line，append的cell0是B线、cell1是A面，但A选中id0仍被记为全局0。纯三角表面输入不触发该错位；需要单独修映射并运行混合类型用例。

上述4项没有混入文字修正；它们需要算法/接口语义变更及专门测试，不能作为“文档检查已修复实现”的结论。

## 验证与边界

- 对本分组所有XML均完成解析；对改动XML删除 `Documentation` 节点后，比较HEAD与工作区完整元素/属性树，配置行为一致。
- 对改动`.h`/`.cxx`移除注释再比较词法内容，非注释代码一致。
- 检查所有26份README以及对应XML的端口、枚举、初始值和主要运行分支；同模块包含多个类时分别核对，避免把Endpoint的0.02/2误判成Adaptive的0.01/1默认漂移。
- `git diff --check` 在本组路径通过。
- 本次没有重新编译插件或运行几何算法回归；纯文案改动以XML配置树和C++词法等价性作为变更边界。运行表现、数值精度和性能不在此次静态文档审查的验证结论之内。

## 修改文件

- [vespa/shyx/AdaptiveIsotropicRemesher/README.md](../vespa/shyx/AdaptiveIsotropicRemesher/README.md)
- [vespa/shyx/AdaptiveIsotropicRemesher/SHYXRemeshWithEndpoint.xml](../vespa/shyx/AdaptiveIsotropicRemesher/SHYXRemeshWithEndpoint.xml)
- [vespa/shyx/AdaptiveIsotropicRemesher/vtkSHYXAdaptiveIsotropicRemesher.h](../vespa/shyx/AdaptiveIsotropicRemesher/vtkSHYXAdaptiveIsotropicRemesher.h)
- [vespa/shyx/AdaptiveIsotropicRemesher/vtkSHYXFeatureAwareAdaptiveSizingField.h](../vespa/shyx/AdaptiveIsotropicRemesher/vtkSHYXFeatureAwareAdaptiveSizingField.h)
- [vespa/shyx/AdaptiveIsotropicRemesher/vtkSHYXRemeshWithEndpoint.cxx](../vespa/shyx/AdaptiveIsotropicRemesher/vtkSHYXRemeshWithEndpoint.cxx)
- [vespa/shyx/AdaptiveIsotropicRemesher/vtkSHYXRemeshWithEndpoint.h](../vespa/shyx/AdaptiveIsotropicRemesher/vtkSHYXRemeshWithEndpoint.h)
- [vespa/shyx/AutoMeshRepair/SHYXAutoMeshRepair.xml](../vespa/shyx/AutoMeshRepair/SHYXAutoMeshRepair.xml)
- [vespa/shyx/ConvexHullFilter/README.md](../vespa/shyx/ConvexHullFilter/README.md)
- [vespa/shyx/ConvexHullFilter/SHYXConvexHullFilter.xml](../vespa/shyx/ConvexHullFilter/SHYXConvexHullFilter.xml)
- [vespa/shyx/DeleteSelectedCells/SHYXDeleteSelectedCells.xml](../vespa/shyx/DeleteSelectedCells/SHYXDeleteSelectedCells.xml)
- [vespa/shyx/DisconnectedRegionFuse/README.md](../vespa/shyx/DisconnectedRegionFuse/README.md)
- [vespa/shyx/DisconnectedRegionFuse/SHYXDisconnectedRegionFuse.xml](../vespa/shyx/DisconnectedRegionFuse/SHYXDisconnectedRegionFuse.xml)
- [vespa/shyx/DisconnectedRegionFuse/vtkSHYXDisconnectedRegionFuse.cxx](../vespa/shyx/DisconnectedRegionFuse/vtkSHYXDisconnectedRegionFuse.cxx)
- [vespa/shyx/DisconnectedRegionFuse/vtkSHYXDisconnectedRegionFuse.h](../vespa/shyx/DisconnectedRegionFuse/vtkSHYXDisconnectedRegionFuse.h)
- [vespa/shyx/EnhancedRuler/README.md](../vespa/shyx/EnhancedRuler/README.md)
- [vespa/shyx/EnhancedRuler/SHYXEnhancedRuler.xml](../vespa/shyx/EnhancedRuler/SHYXEnhancedRuler.xml)
- [vespa/shyx/EnhancedRuler/vtkSHYXEnhancedRuler.h](../vespa/shyx/EnhancedRuler/vtkSHYXEnhancedRuler.h)
- [vespa/shyx/ExtractSelectedCells/SHYXExtractSelectedCells.xml](../vespa/shyx/ExtractSelectedCells/SHYXExtractSelectedCells.xml)
- [vespa/shyx/FlipSelectedCellsWinding/README.md](../vespa/shyx/FlipSelectedCellsWinding/README.md)
- [vespa/shyx/FlipSelectedCellsWinding/vtkSHYXFlipSelectedCellsWindingFilter.h](../vespa/shyx/FlipSelectedCellsWinding/vtkSHYXFlipSelectedCellsWindingFilter.h)
- [vespa/shyx/GeodesicDistance/README.md](../vespa/shyx/GeodesicDistance/README.md)
- [vespa/shyx/GeodesicDistance/SHYXGeodesicDistance.xml](../vespa/shyx/GeodesicDistance/SHYXGeodesicDistance.xml)
- [vespa/shyx/GeodesicDistance/vtkGeodesicDistanceFilter.h](../vespa/shyx/GeodesicDistance/vtkGeodesicDistanceFilter.h)
- [vespa/shyx/HoleFill/SHYXHoleFillFilter.xml](../vespa/shyx/HoleFill/SHYXHoleFillFilter.xml)
- [vespa/shyx/HoleFill/vtkSHYXHoleFillFilter.h](../vespa/shyx/HoleFill/vtkSHYXHoleFillFilter.h)
- [vespa/shyx/MeshChecker/SHYXMeshChecker.xml](../vespa/shyx/MeshChecker/SHYXMeshChecker.xml)
- [vespa/shyx/MeshChecker/vtkSHYXMeshChecker.h](../vespa/shyx/MeshChecker/vtkSHYXMeshChecker.h)
- [vespa/shyx/MeshSimplification/README.md](../vespa/shyx/MeshSimplification/README.md)
- [vespa/shyx/MinimumOBB/README.md](../vespa/shyx/MinimumOBB/README.md)
- [vespa/shyx/MinimumOBB/SHYXMinimumOBB.xml](../vespa/shyx/MinimumOBB/SHYXMinimumOBB.xml)
- [vespa/shyx/MinimumOBB/vtkSHYXMinimumOBBFilter.h](../vespa/shyx/MinimumOBB/vtkSHYXMinimumOBBFilter.h)
- [vespa/shyx/PointCloudSurfaceSDF/README.md](../vespa/shyx/PointCloudSurfaceSDF/README.md)
- [vespa/shyx/PointCloudSurfaceSDF/SHYXPointCloudSurfaceSDF.xml](../vespa/shyx/PointCloudSurfaceSDF/SHYXPointCloudSurfaceSDF.xml)
- [vespa/shyx/PointCloudSurfaceSDF/vtkSHYXPointCloudSurfaceSignedDistance.h](../vespa/shyx/PointCloudSurfaceSDF/vtkSHYXPointCloudSurfaceSignedDistance.h)
- [vespa/shyx/RepairDegeneracies/README.md](../vespa/shyx/RepairDegeneracies/README.md)
- [vespa/shyx/ResampleLines/README.md](../vespa/shyx/ResampleLines/README.md)
- [vespa/shyx/ResampleLines/SHYXResampleLines.xml](../vespa/shyx/ResampleLines/SHYXResampleLines.xml)
- [vespa/shyx/ResampleLines/vtkSHYXResampleLines.h](../vespa/shyx/ResampleLines/vtkSHYXResampleLines.h)
- [vespa/shyx/SelectionAppendPatches/README.md](../vespa/shyx/SelectionAppendPatches/README.md)
- [vespa/shyx/SelectionAppendPatches/SHYXSelectionAppendPatches.xml](../vespa/shyx/SelectionAppendPatches/SHYXSelectionAppendPatches.xml)
- [vespa/shyx/SelectionAppendPatches/vtkSHYXSelectionAppendPatches.h](../vespa/shyx/SelectionAppendPatches/vtkSHYXSelectionAppendPatches.h)
- [vespa/shyx/SelectionBoundsDomain/README.md](../vespa/shyx/SelectionBoundsDomain/README.md)
- [vespa/shyx/SelectionBoundsDomain/vtkPVSHYXSelectionBoundsInformation.h](../vespa/shyx/SelectionBoundsDomain/vtkPVSHYXSelectionBoundsInformation.h)
- [vespa/shyx/SelectionBoundsDomain/vtkSMSHYXSelectionBoundsDomain.h](../vespa/shyx/SelectionBoundsDomain/vtkSMSHYXSelectionBoundsDomain.h)
- [vespa/shyx/SelectionFillAlphaReunion/README.md](../vespa/shyx/SelectionFillAlphaReunion/README.md)
- [vespa/shyx/SelectionFillAlphaReunion/SHYXSelectionFillAlphaReunionFilter.xml](../vespa/shyx/SelectionFillAlphaReunion/SHYXSelectionFillAlphaReunionFilter.xml)
- [vespa/shyx/SelectionFillAlphaReunion/vtkSHYXSelectionFillAlphaReunionFilter.h](../vespa/shyx/SelectionFillAlphaReunion/vtkSHYXSelectionFillAlphaReunionFilter.h)
- [vespa/shyx/ShapeSmoothing/README.md](../vespa/shyx/ShapeSmoothing/README.md)
- [vespa/shyx/ShapeSmoothing/SHYXShapeSmoothing.xml](../vespa/shyx/ShapeSmoothing/SHYXShapeSmoothing.xml)
- [vespa/shyx/SurfaceThickness/README.md](../vespa/shyx/SurfaceThickness/README.md)
- [vespa/shyx/SurfaceThickness/SHYXSurfaceThickness.xml](../vespa/shyx/SurfaceThickness/SHYXSurfaceThickness.xml)
- [vespa/shyx/SurfaceThickness/vtkSHYXSurfaceThickness.h](../vespa/shyx/SurfaceThickness/vtkSHYXSurfaceThickness.h)
