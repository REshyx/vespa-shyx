# VESPA 文档与注释全仓审查

> 状态更新：下文保留文档审查阶段的范围、旧行为与验证记录；其中列出的实现问题已在后续修复。当前行为、重新构建的 DLL 和针对性测试见[实现修复与验证汇总](implementation_fixes_validation_2026-11-19.md)。Advancing Front 的最初判断已按运行证据更正。

审查日期：2026-11-19；起始提交：`ea777b2`。由主审查与 3 个子 agent 分区核对，并对重要发现交叉复核。

结论：存在大量过时或互相矛盾的说明，集中在算法含义、输入输出、默认值的初始化方式、ParaView/Python 名称、菜单目录和构建依赖。证据明确的文字已修正。另发现若干实现缺陷或接口接入遗漏，单列于下文；本轮没有修改算法、属性默认值、XML 配置、接口或构建逻辑。

最终修订了 **162 个已跟踪文件**（59 个 Markdown、41 个 XML、50 个头文件、7 个 `.cxx`、3 个 Python、根 CMake 与一份 OpenFOAM 示例），并同步 1 份已有的忽略文档；新增 4 份审查报告和 1 份可重跑探针。C++ 实现文件中只有注释或说明字符串变化。

## 覆盖范围

起始 Git 清单共 876 个文件，包括 82 个 Markdown、74 个 Server Manager XML、73 个 `vtk.module`，以及 201 个 `.cxx`、174 个 `.h`。73 个模块中，SHYX 为 67 个、公用层 2 个、原版 VESPA 4 个。另检查了工作区已有、被 `.gitignore` 单独排除的血管流程综述。

“全仓”指对自维护文档、模块接口注释、XML 帮助和工具说明建立完整覆盖清单，再沿实现、条件构建和本机依赖源码核实。第三方 TetGen 的 LICENSE、README、CHANGELOG 按其自有版本与历史记录检查，没有把第三方算法源码的全部注释重新论证一遍。构建产物、缓存、二进制和生成表不作为自维护文档审查对象。

| 分区 | 覆盖 | 详细记录 |
|---|---|---|
| 几何、网格与选区 | 26 个目录、163 个模块文件；32 组文字问题 | [几何组报告](audit_geometry_2026-11-19.md) |
| 血管、图像、公用层、原版 VESPA | 182 个跟踪文件；26 类文字问题；追加 PDC/WSL/CMake 交叉取证 | [血管与图像组报告](audit_vascular_image_2026-11-19.md) |
| 流场、表示、AI 与客户端 | 17 个 SHYX 目录及 `ParaViewPlugin/`；37 组文字问题，含现有 DLL 运行探针 | [流场与客户端组报告](audit_flow_client_2026-11-19.md) |
| 主审查 | 其余 10 个 SHYX 模块、全局文档、开发 skill、构建、OpenFOAM adapter、图标目录、脚本及跨文档同步 | 本报告下文 |

主审查的 10 个模块为：DataSetToPartitionedCollection、EMeshReader、ExtendedFeatureEdgeMesh、PartitionedCollectionBoundaryAssignment、PartitionedCollectionBoundaryFields、PartitionedCollectionToOpenFOAM、PartitionedCollectionWslSimulation、SnappyHexMesh、TetGen、TetMeshRegionPartition。

工作区的 CappedContour、StentImplicitCylinderRepresentation、VascularStentPlacementRepresentation、WslRunScript 为空目录，不是当前跟踪的模块；AI Assistant 只有文档与客户端实现，不是 VTK 模块。

## 优先处理的实现问题

下列问题没有通过修改文字“顺带修复”。P1 表示可能直接影响数值结果或导出数据；P2 表示特定输入、默认配置或工具接入下的错误。静态证据与运行验证分别标明。

| 优先级 | 问题与触发条件 | 当前证据与影响 | 详细位置 |
|---|---|---|---|
| P1 | FTLE 把积分成功返回值判为失败 | `ComputeNextStep` 成功返回 0，封装使用 `ret != 1` 退出。现有 DLL 对 `u=(x,-y,0)`、T=0.2 的探针：解析内部 FTLE=1，中心实测 0。二进制与当前源码的对应关系仍受构建时间限制。 | [FTLE 实现](../vespa/shyx/FTLEFilter/vtkFTLEFilter.cxx)，积分返回值判断；[流场报告](audit_flow_client_2026-11-19.md) |
| P1 | 非四面体 Exodus `element_side` 面序错误或未实现 | 六面体写 VTK face index+1，而对应 Exodus side 应映射为 `[4,2,1,3,5,6]`；其它受接收体类型均可能回退为面号 1。本机 IOSS writer 直接写此数组，不会按几何重算。 | [PDC 实现](../vespa/shyx/DataSetToPartitionedCollection/vtkSHYXDataSetToPartitionedCollection.cxx)：208、249、277–299；[交叉复核](audit_vascular_image_2026-11-19.md) |
| P1 | 原版 Advancing Front 把输入旧拓扑混入重建输出 | 初审漏看了 `toVTK` 后追加 facets 的循环，原“重建面没有输出”结论撤回。实际反例为四面体点集带一个旧面，旧输出为 5 面；修后只含 4 个重建面。 | [原版实现](../vespa/vespa/ShapeReconstruction/vtkCGALAdvancingFrontSurfaceReconstruction.cxx)；[勘误与红绿测试](geometry_fix_validation_2026-11-19.md) |
| P1 | 原版 SDF 的 Padding 使值与输出坐标偏移 | 输出 origin 仍为 min，采样却用 `min+(index-Padding)*spacing`；Padding 非零时相差逐轴 `Padding*spacing`。现有测试只检查尺寸。 | [原版 SDF](../vespa/vespa/PolygonMeshProcessing/vtkCGALSignedDistanceFunction.cxx)：123–138；血管组 VI-B02 |
| P2 | Graph 已可显示，助手接入尚未补齐 | Display XML 已有 Graph；助手的 Display 类型识别、说明目录与 `inspect_view` 前缀仍漏 Graph/`GR_`。本轮纠正了过度承诺，没有补路由。 | [助手工具](../ParaViewPlugin/AIAssistant/pqSHYXAIAgentTools.cxx)；[流场报告](audit_flow_client_2026-11-19.md) |
| P2 | WSL WorkDirectory 的 XML 默认 UNC 被双重转义 | XML 的反斜杠 run 为 `[4,2,2,2,2]`，C++ 正常值为 `[2,1,1,1,1]`。ParaView 不做 C 式反转义，解析失败后回退到脚本目录；改脚本路径可能使工作目录随之漂移。 | [WSL XML](../vespa/shyx/PartitionedCollectionWslSimulation/SHYXPartitionedCollectionWslSimulation.xml)：24；[实现](../vespa/shyx/PartitionedCollectionWslSimulation/vtkSHYXPartitionedCollectionWslSimulation.cxx)：134、275；血管组交叉复核 |
| P2 | PDC 的体块 metadata 与 Assembly 叶名不同 | 纯 hex metadata 为 `hexahedra`，默认 Assembly 叶名仍是 `tetrahedra`，按前者选择叶节点会不中。不能据此推断 hex 被导成 tet：IOSS 仍按真实单元类型确定拓扑。 | [PDC 实现](../vespa/shyx/DataSetToPartitionedCollection/vtkSHYXDataSetToPartitionedCollection.cxx)：1729、1904–1913 |
| P2 | Convex Hull 的绝对 Clean 容差没有传到对应属性 | 设置 absolute 标志后仍只调用 `SetTolerance`，没有设置 `AbsoluteTolerance`，实际可能使用 VTK 的绝对默认值。 | [Convex Hull 实现](../vespa/shyx/ConvexHullFilter/vtkSHYXConvexHullFilter.cxx)；几何组实现风险 1 |
| P2 | Enhanced Ruler 非 PolyData 输入的点 ID 映射不可靠 | 抽表面后直接复用原点 ID，没有映射保证。 | [Ruler 实现](../vespa/shyx/EnhancedRuler/vtkSHYXEnhancedRuler.cxx)；几何组实现风险 2 |
| P2 | Selection Fill 对体网格先抽表面再用原选区 | 原始 volume cell ID 与抽出表面的 cell ID 不对应。 | [Selection Fill 实现](../vespa/shyx/SelectionFillAlphaReunion/vtkSHYXSelectionFillAlphaReunionFilter.cxx)；几何组实现风险 3 |
| P2 | Selection Fill 多输入混合 cell 类型的选区偏移错误 | 仅累计总 cell 数构造 offset，`vtkAppendPolyData` 却按 verts/lines/polys 类型重排，导致选错单元。 | 同上；几何组实现风险 4 |

另外，FTLE 的 Pathline 当前只使用输入单帧，尚未实现非定常时间切片积分；Convex Hull 默认 Clean 对没有 vertex cells 的纯点输入有限制；Selection Fill 的零 Alpha/Offset 使用补洞后的选区 bounds，与面板 Reset 的原选区 bounds 可能不同。这些限制已写清，不再承诺尚未成立的行为。

流场组还记录了 Density/Clebsch 的 SMP 随机复现边界、checkpoint 替换不具原子保证、助手尚未输出普通代理真实 Python 名称映射等能力与保证缺口，详见该组报告。

## 主审查修正的文档与注释

以下按问题分类，同一事实可能需要在多处同步。分类与分组报告可能重合，不能简单相加作为独立缺陷总数。

| 编号 | 原说法 | 核实后的行为与修订 | 主要依据 |
|---|---|---|---|
| G01 | 根构建通过 `vtk_module_find_modules` 发现模块 | 实际为 `file(GLOB_RECURSE ... CONFIGURE_DEPENDS)`，之后 `vtk_module_scan` / build；同步根目录说明、vespa README 和开发 skill | [CMakeLists](../CMakeLists.txt)：164 |
| G02 | 新 proxy 应注册进 `ParaViewPlugin/` | 每模块 XML 与源码同目录，通过 `vespa_plugin_xml(...)` 汇总；一个模块可有多份 XML | [XML 注册函数](../CMake/VespaPluginXml.cmake) |
| G03 | TetGen 和 METIS 都是可选后端 | 当前 TetGen 无条件 add_subdirectory；Tet Mesh Region Partition 必须找 GKlib/METIS，且路径硬编码。修正构建说明与清单，并纠正 tet export 注释误指 vtkCGALPMP | [根构建](../CMakeLists.txt)：96；[分区构建](../vespa/shyx/TetMeshRegionPartition/CMakeLists.txt)：5–16 |
| G04 | 通用安装步骤、旧 VTK/ParaView 最低版本可直接涵盖所有 SHYX | 当前根 CMake 设置开发机普通变量，会覆盖同名 cache；现有 Qt6/ParaView 6 集成未经全量旧版验证。分别说明主构建与 Snappy adapter 版本要求 | [README](../README.md)；血管组 CMake 交叉取证 |
| G05 | 整棵树可概括为 BSD，链接 CGAL 后为 GPL | 改为链接本仓库 License 与第三方自有条款，不忽略 TetGen 双许可和 OpenFOAM adapter 的许可文件，不据此作二进制法律结论 | [License](../License.txt)、[TetGen LICENSE](../TetGen-1.6.0/LICENSE)、[adapter COPYING](../shyx-snappyhex/COPYING) |
| G06 | 表示总览只有 4 种，模块总览漏条目 | 补 Graph；补 SHYX 总览遗漏的 Mesh Simplification、Vessel Smoothing；区分 Graph UI 已有和助手接入未完 | [INVENTORY](../vespa/INVENTORY.md)、[SHYX 总览](../vespa/shyx/README.md) |
| G07 | Vascular 流程只有 7 步，Plane Clipper 第 3、Endpoint Remesh 第 4 | 实际 8 步，Vessel Smoothing 位于第 3；Plane Clipper 第 4、Endpoint Remesh 第 5 | [菜单 XML](../ParaViewPlugin/smxml/VESPAVascularCategory.xml) |
| G08 | eMesh Reader 列为普通 filter，Python 用 `SHYXEMeshReader()` | XML group 为 sources；Python label 生成名为 `SHYXOpenFOAMeMeshReader`；修正总览与示例 | [reader XML](../vespa/shyx/EMeshReader/SHYXEMeshReader.xml) |
| G09 | `VESPA_ALPHA_WRAPPING` / `VESPA_MESH_SMOOTHING` 是用户开关 | 它们是内部状态；由版本、Ceres 和 `USE_CERES` 决定 | [根构建](../CMakeLists.txt)、[PMP 构建](../vespa/vespa/PolygonMeshProcessing/CMakeLists.txt) |
| G10 | BoundsDomain 只提建议，必须手动 Scale/Reset 才能写值 | 新建 ParaView proxy 会对未显式设置的属性 ResetToDomainDefaults；已有用户值不因 Domain 更新就重置。直接 C++ 对象仍需显式设 Min/Max | 开发 skill §8.7；几何组本机 ParaView 源码取证 |
| G11 | Endpoint Remesh 只输出负值壁面，需手工拼回端帽 | 默认同时重网格壁面与重填端帽，单输出为重组结果；阈值实际为闭区间 `[-1e200,-1e-9]`，并有整网回退 | [Endpoint 实现](../vespa/shyx/AdaptiveIsotropicRemesher/vtkSHYXRemeshWithEndpoint.cxx) |
| G12 | EndpointIndex 始终是离散 cell ID；支架测地在变形后算 | TetGen 默认二值化、cell-to-point、probe，分区读 point 标量；支架测地使用变形前坐标。流程综述已同步 | [流程综述](血管管腔网格化至Exodus导出流程综述.md)、TetGen 与支架实现 |
| G13 | PDC 只提四面体，有边界 port 1，默认 node0；PolyData 原样放成一块 | 实际接收八种体单元类型，只有 port 0；默认 `side{i}` / `node_side{i}`；表面仍参与分片；PDC 块顺序与面板顺序不同 | [PDC 实现](../vespa/shyx/DataSetToPartitionedCollection/vtkSHYXDataSetToPartitionedCollection.cxx)：1765、1853、2065 |
| G14 | 接收某体类型就可保证 Exodus side 编号 | 明确记录 hex 面序与其它体类型回退限制；两次 any-corner 阈值也可能产生重叠 patch | 同上：208、249、1437 |
| G15 | OpenFOAM writer 遇到失配 side 就整块跳过；patch 名完全不变；边界值总取 owner | 实际逐面跳过，保留匹配面；名称合法化并去重；边界优先面顶点 PointData 平均，缺值转 0；输出前缀为 `shyx_` | [OpenFOAM writer](../vespa/shyx/PartitionedCollectionToOpenFOAM/vtkSHYXPartitionedCollectionToOpenFOAM.cxx)：1081、1691、1730–1760 |
| G16 | Boundary Fields 重复写入只是相加，且仅用于四面体 | 重复写入会警告并取平均；接受对应的 volume element block。同步 README/头文件/XML | [Boundary Fields](../vespa/shyx/PartitionedCollectionBoundaryFields/vtkSHYXPartitionedCollectionBoundaryFields.cxx)，平均与体块分支 |
| G17 | 径向值注释称边界为 1 | 实际边界明确赋 0，中心为 1，通常为 `1-x^a`；纠正实现旁注 | [PDC 径向计算](../vespa/shyx/DataSetToPartitionedCollection/vtkSHYXDataSetToPartitionedCollection.cxx)：617、757、797 |
| G18 | TetGen `CDTRefine` 1–7 是越大越密的等级 | 是位掩码：1 段、2 面、4 体内，7 全开；并非单调等级 | 本地 TetGen：27127、27961、29553；[TetGen README](../vespa/shyx/TetGen/README.md) |
| G19 | TetGen 比值设 0 就无约束，mask 原地改输入；只要几何合法就成功 | sizing 开且两质量项都为 0 时会回退比值 1.8；mask 在深拷贝上处理；默认 mask 选数组缺失会使后处理失败；质量不作绝对保证 | [TetGen 实现](../vespa/shyx/TetGen/vtkSHYXTetGen.cxx)：668–686、760–766 |
| G20 | TetGen Mesh Optimize 永远不加新顶点 | 仅默认 `OptIterations=0` 的翻转路径如此，增大可能进入可插 Steiner 点的改善循环 | [优化器](../vespa/shyx/TetGen/vtkSHYXTetGenMeshOptimize.h)、XML 帮助 |
| G21 | METIS 用 CONTIG 保证连通，百万网格固定秒数完成 | CONTIG 刻意禁用；小任务用递归二分，其余 k-way；返回后拆不连通区，区域数可超目标；删除无依据的固定耗时/全局最优承诺 | [分区实现](../vespa/shyx/TetMeshRegionPartition/vtkSHYXTetMeshRegionPartition.cxx)：713、788、1172 |
| G22 | OpenFOAM 的所有行为分叉只在 adapter；改版本宏即可兼容新源码 | 还会读仓外 `SHYX_FOAM_PATCH_DIR` 的 TU/overlay，并可独立链接 TBB；换版本需验证这些替换，宏本身不是兼容保证 | [adapter CMake](../shyx-snappyhex/CMakeLists.txt)：105–138、333–347 |
| G23 | Snappy 示例完全匹配默认值 | 示例关闭 addLayers，而滤镜默认开启；只改示例注释与说明，不改配置 | [示例](../vespa/shyx/SnappyHexMesh/example/snappyHexMeshDict)、[头文件](../vespa/shyx/SnappyHexMesh/vtkSHYXSnappyHexMesh.h) |
| G24 | eMesh 不支持 gzip 因“官方 ParaView 没有某 DLL” | 收窄为本读取器未接入解压，不将局部实现限制泛化到所有发行版；C API 也区分开口 patch 与 inside/outside 的封闭要求 | [eMesh README](../vespa/shyx/EMeshReader/README.md)、[C API](../shyx-snappyhex/include/shyx_snappy.h) |
| G25 | XML name 等于 Python 构造器、普通属性 SM 键等于点属性 | 18 个构造器在现有 DLL 上有差异；普通属性需核对 label 生成名。Display exposed 属性可直接点访问，不能与普通属性混淆；同步 skill/总览/助手说明 | [可重跑探针](audit_flow_client_probe_2026-11-19.py)、流场组报告 |
| G26 | 脚本把输出写在目录旁；哈希复制意味着目录不区分大小写 | 实际输出写入目录；哈希文件名解决路径冲突，目录 case 属性与 quote include 的作用分别说明 | [批处理脚本](../scripts/batch_antigradient_remesh.py)、[复制辅助](../shyx-snappyhex/cmake/parse_make_files.py)、[lnInclude 辅助](../shyx-snappyhex/cmake/make_lninclude.py) |

全局功能说明还同步了分组确认的 PCA 幻影半径模式、Alpha Wrapping 相对值的百分数单位、Mesh_3 FacetAngle 方向、点云 SDF 默认绝对值和非 PolyData 拓扑、FTLE 单帧限制、Centerline Merge 对 Extract 的依赖、TEASAR Scale 无量纲、Pulse 的墙钟/帧号计时、Recovery 非原子替换等说法。

## 验证

- 所有 74 份源 XML 均可解析。改动 XML 删除 `Documentation` 后，与起始提交的元素、属性、Domain、Hints、默认值等结构逐项比较，保持一致。
- 对改动 C++ 头文件与实现做去注释词法比较；例外仅为 AI 说明/提示字符串和 Animated Streamline 面板提示文字，另行人工检查。没有新增算法或控制分支。
- 对改动 Python 既有脚本比较 AST 时忽略 docstring，确认执行语句不变；Snappy 示例只改注释；根 CMake 只改注释。
- 检查 Markdown 的本地链接及图片目标、Qt 资源文件路径。历史外链与远程项目页面没有作为联网可用性审查对象。
- 现有 DLL 上完成 FTLE 数值探针、普通属性/构造器命名探针及 Display wrapper 实测。探针脚本随报告保存；没有重编译，也没有运行 WSL 仿真、批处理真实数据或 GUI 交互回归。
- 文字修正完成后运行 `git diff --check`。分组报告提供各自的文件与检查清单。

最终汇总检查：41 份改动 XML 配置等价；57 份 C++ 文件完成词法核对，其中 3 份说明字符串例外已人工审阅；3 份 Python 既有脚本 AST 等价；根 CMake 与 OpenFOAM 示例均仅改注释。87 份 Markdown（含本轮报告与已有忽略文档）的 526 个本地引用目标全部存在，136 个 Qt 资源目标全部存在；`git diff --check` 无错误。

## 工作区说明

本轮未创建 commit。`docs/血管管腔网格化至Exodus导出流程综述.md` 是仓库已有的忽略文件：已在本地同步，但它的修改不会出现在普通 `git diff` 中；`.gitignore` 没有改变。新增审查报告与探针位于 `docs/`，不受该单文件忽略规则影响。

报告中的“本轮未发现明确矛盾”只表示所列文档与已查实现之间未发现确定冲突，不是对算法正确性、全部输入或所有依赖版本兼容性的证明。
