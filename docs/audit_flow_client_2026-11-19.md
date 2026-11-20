# 流场、表示层与 ParaView 客户端文档审查（2026-11-19）

> 状态更新：这是修复前的文档审查记录。下文六项实现问题已处理，当前结果见[实现修复与验证汇总](implementation_fixes_validation_2026-11-19.md)及[FTLE 专项验证](ftle_fix_validation_2026-11-19.md)；旧 DLL 探针数值仅用于保留回归依据。

本分组确认并修正 **37 组文字问题**。同一说法在 README、XML、头文件和助手说明中的重复位置归为一组，不按替换次数计数。另发现一个已用现有 DLL 复现的 FTLE 实现缺陷；算法与接口保持原样，列入后续处理。

修改了 43 个现有文件：16 个 README、10 个 XML、13 个头文件、4 个 C++ 实现文件（其中 1 个只改注释、3 个只改说明字符串）；另新增本报告及复现脚本，共 45 个文件。

| 分类 | 组数 | 编号 |
| --- | ---: | --- |
| 算法、数据传递与随机性说明 | 14 | F01、F02、F17–F28 |
| Display 表示的时间、公式与默认行为 | 10 | F07–F16 |
| 客户端交互、助手目录与开发注释 | 12 | F04–F06、F29–F37 |
| Python / SM 命名规则 | 1 | F03 |
| 合计 | 37 | F01–F37 |

## 覆盖与边界

检查了以下 17 个 SHYX 目录的全部 README、XML、头文件说明，以及与这些说法对应的实现分支、默认值、输出端口和数据数组：

| 目录 | 重点 | 结果 |
| --- | --- | --- |
| AIAssistant | 面板设置、工具说明、目录与脚本 API | 有修正 |
| AnimatedStreamlineRepresentation | 回退坐标、帧计数、公式、信息属性、随机相位 | 有修正 |
| ArrayCurveMapper | 数组解析、失败分支、点/单元关联、数据范围 | 有修正 |
| ArrayProbabilityPointCull | literal probability、SMP / 非 SMP、属性传递 | 有修正 |
| AutoStreamline | 六步管线、采样模式、随机种子、两个输出 | 有修正 |
| BidirectionalStreamlineMerge | 分支数、拼接顺序、积分/差分、随机偏移 | 有修正 |
| ClebschMapFilter | 默认参数、四面体限制、SMP 初始化、MKL 回退 | 有修正 |
| DensityBasedSampler | 候选晶格、密度概率、点数、SMP 顺序 | 有修正 |
| FTLEFilter | 时间依赖、积分器调用、输出数据、Python 命名 | 有修正；有实现缺陷 |
| GraphRepresentation | XML / 默认值、点/单元标签、助手接入 | 有修正；接入遗漏 |
| HologramRepresentation | 各层与体面、Scan / GroupMesh、默认参数 | 保留行为说明；补充 SM 访问方式 |
| InteractiveStreamTracer | 三种种子、吸附、交互、默认值、Python 示例 | 有修正 |
| PointLabelRepresentation | 默认遮挡、VertexOnly、采样、数组与标签颜色 | 有修正 |
| PulseGlyphRepresentation | 墙钟 / 帧号、包络、数组缩放、默认参数 | 有修正 |
| RadiusNeighborCount | 半径约束、包含自身、SMP、输出数组 | 未发现行为说法冲突；补充 SM 命名说明 |
| VectorFieldTopology | VTK 薄封装、输入类型、五输出端口与参数 | 未发现需要修改的明确冲突 |
| VortexCriteria | 速度选择优先级、输出关联、梯度数组与开关 | 有修正 |

客户端范围为 `ParaViewPlugin/` 的 **145 个受版本控制的文本文件，约 5.24 万行**（`.h/.cxx/.cmake/.xml/.ui/CMakeLists.txt`）。读取了全部头文件说明、XML 帮助、助手 schema / 系统提示 / 使用目录；对实现中的注释做全路径扫描，并对默认、数值、only / always / never、历史实现等重点语句回读相应分支。检查包括 AI 面板、Recovery、表示动画管理器、全部 selection 子目录、属性 widgets、插件注册与 Vascular 菜单顺序。

这是静态文档一致性审查，辅以小样本运行。没有对 5.24 万行代码的全部算法进行正确性证明，也没有在 GUI 中逐个执行交互工具。无问题条目表示本轮未发现证据明确的冲突，不表示完整功能认证。

## 已修问题与依据

下表的源码行号按本轮审查后的文件计；`vespa/shyx/` 下面的路径省略此前缀。

| 编号 | 原说法 / 问题 | 现有实现与修正 | 主要证据 |
| --- | --- | --- | --- |
| F01 | FTLE 的 Pathline 被写成真实非定常积分，建议有时间切片时直接选它 | 当前只建立一帧插值器；Pathline 仅改变时间实参。README、XML 与类注释明确未实现时间切片请求与插值 | `FTLEFilter/vtkFTLEFilter.cxx:129,177`；无 RequestUpdateExtent / 时间序列缓存 |
| F02 | FTLE 输出描述未说明原属性消失，容易理解为追加 FTLE | `CopyStructure` 只保留几何拓扑；最终输出只添加 FTLE，内部 FlowMapVectors / Jacobian 不输出。补充说明 | `FTLEFilter/vtkFTLEFilter.cxx:84` 及输出末尾 |
| F03 | 助手直接输出 `XMLName()` 作为构造器，并把普通 SM 属性名等同 Python 点属性 | 构造器和普通属性通常从 label 生成；修改助手说明及本组 README / 示例，建议普通属性用 `SetPropertyWithName` / `GetPropertyValue`。**Display exposed 属性另有规则，PG_/AS_/PL_/HG_/GR_ 可直接作点属性** | 现有 DLL 探针确认 18 组构造器差异；FTLE `VelocityArrayName` 点属性不存在、`VelocityArray` 存在；本机 `servermanager.py` 的 `_createClassProperties` 使用 iterator 的 PropertyLabel |
| F04 | Interactive Stream Tracer 顶层类说明仍写 `LineResolution` 个点、球面采样；32×24 被写成 722 点 | 线种子为 Resolution+1；球默认 Interior，另可选 Surface；32×(24−2)+2=706。更新类说明 | `InteractiveStreamTracer/vtkSHYXInteractiveStreamTracer.cxx` 的 Line / Sphere 分支；头文件 SphereSeedMode 默认值 |
| F05 | XML / widget 头注释仍说中键缩放球半径、矩形 origin / edges；README 还说拖球面 handle | 实际左键平移球，面板或右拖改半径；无独立球面 handle；矩形用 center / normal / width / height | `ParaViewPlugin/widgets/pqSHYXStreamlineSeedWidget.cxx:393` 及球 / 矩形交互分支 |
| F06 | 示例 `Show(tracer, view, 'Seeds')` 把输出端口名当作第三参数；普通点属性名也不匹配 label | 改为 `Show(OutputPort(tracer, 1), view)`；示例按 SM 键设置种子参数，并用当前 Python 输入关键字 FlowField | 本机 `paraview/simple/rendering.py:115` 的第三参数是 representationType；修订示例的核心设置已通过 DLL 小样本，得到 21 个线种子 |
| F07 | Animated Streamline 缺少数组时被写成沿流线弧长回退 | Shader 实际使用 `length(vertexMC.xyz)`，即到模型原点的距离。同步 README、XML 与实现注释 | `AnimatedStreamlineRepresentation/vtkAnimatedStreamlineRepresentation.cxx:305` |
| F08 | FrameCount 可直接定位某一显示帧；切换后每次导出自然从帧 0 相位开始 | 每次 REQUEST_RENDER 先增计数；设置 N 后下一次动画渲染使用 N+1；额外交互渲染也会推进。补充重置与调用序列条件 | 同上 `:195`、SetTimeSource / SetFrameCount / OnUpdateShader |
| F09 | 周期写成 FrameRate / TimeScale，遗漏负速度 | 实现取绝对值，周期为 FrameRate / abs(TimeScale)。同步 XML、README、timing widget 头注释 | 同上 `:172`；`pqSHYXAnimatedStreamlineTimingWidget.cxx:136` |
| F10 | 单周期帧数不是整数就断言“导出序列不会无缝循环” | 多周期仍可闭环，例如 37.5 帧/周期导出 75 帧。改为提示选择覆盖整数周期的导出长度；说明面板不读取实际导出长度 | `pqSHYXAnimatedStreamlineTimingWidget.cxx:155,167` |
| F11 | Pow>1 被说成亮度更快衰减 | `1−pow(c,Pow)` 对 0<c<1 在 Pow>1 时更亮、尾端下降更陡。修正参数效果 | `AnimatedStreamlineRepresentation/vtkAnimatedStreamlineRepresentation.cxx:328` |
| F12 | RandomizeScale≥1 被说成效果相同 / 完全随机 | 实际先乘范围、再取周期小数；改变范围仍会改变图案。改成 1 覆盖一周期、更大值跨多周期 | mapper 的 FillPointArrayAsTextureCoordinates 随机偏移与 Shader fract |
| F13 | FramesPerCycle 因 information_only 就被断言没有 Python 访问器 | 当前 XML 明确可见并 expose；应区分隐藏信息属性和当前可见信息属性。修正为可经 GetPropertyValue / SM 属性读取；推荐按速率现算 | `AnimatedStreamlineRepresentation.xml` 的 FramesPerCycle / exposed 配置；本机 `_createClassProperties` 仅排除面板 never 的信息属性 |
| F14 | Pulse Glyphs 所有模式都被写成 renderFrame×TimeScale | 默认 Shuffle=0 用墙钟秒数；只有 Shuffle+Animate 用帧号。修正 README | `PulseGlyphRepresentation/vtkPulseGlyphRepresentation.cxx:263,293` |
| F15 | 附加缩放 ratio 被写成乘到包络上 | 实际 Overall×(envelope + magnitude×ratio)。修正参数说明 | 同上 `:333` |
| F16 | Point Label XML 总说明仍说默认标签会被几何遮挡 | 默认 OccludeLabels=0，overlay 置顶；属性帮助和头文件原本已正确。统一总说明，并对齐实际 mapper 名 | `PointLabelRepresentation.xml` OccludeLabels 默认值与 ApplyOcclusionMode |
| F17 | Array Curve Mapper 被写成要求非空点；缺数组返回成功保留原样；只遍历顶点 | 实际不要求非空点；仅未选名称/无曲线直接成功，指定数组无效会失败；遍历点或单元数组元组。修正流程 | `ArrayCurveMapper/vtkArrayCurveMapper.cxx:156,165,180` |
| F18 | Probability Cull 被写成继承输入“所有数据属性” | 只复制存活点的 Point Data；不复制 Cell Data / Field Data。修正输出说明 | `ArrayProbabilityPointCull/vtkSHYXArrayProbabilityPointCull.cxx:202` |
| F19 | 概率剔除 XML 种子说明只写 VTK RNG；README 写全局 ID；头文件又把线程数作为复现条件 | SMP 使用 Seed+局部点索引的 SplitMix64，并排序输出；与非 SMP RNG 不同，SMP 结果不依赖线程调度 / 数量。统一三处 | 同上 `:50,172` 及条件编译 RNG 分支 |
| F20 | Density Sampler 被描述成在体内随机生成点的位置 | 实际是规则笛卡尔候选晶格，随机性仅用于拒绝保留；Uniform 保留内部格点，改种子不移动点 | `DensityBasedSampler/vtkSHYXDensityBasedSampler.cxx:209` 至内部点生成与输出分支 |
| F21 | PreSampleCount 被当成精确候选点数 | 按长宽比对三轴分别取整，实际为 nx×ny×nz。同步头文件、XML、README | 同上 `:209` |
| F22 | 密度概率说明只说全局范围映射，遗漏常数数组 | rangeSpan 近零时使用 0.5，补充 50% 特例 | 同上 `:330,340` |
| F23 | 密度采样固定 Seed 就保证每次相同 | SMP 内部格点按线程局部容器合并，候选顺序可变；顺序 RNG 与其配对时结果也可能不同。收紧复现条件 | 同上 `:221,244` 与顺序 nextRand 循环 |
| F24 | AutoStreamline 的 RandomSeed 被保证对所有 MaskPoints 模式复现 | 包装器仅转发；本机 VTK 模式 3–5 使用它，0–2 用 vtkMath::Random / rand 等其它状态。说明此版本边界 | `AutoStreamline/vtkSHYXAutoStreamline.cxx:248`；本机 `VTK/Filters/Core/vtkMaskPoints.cxx:427,615,715` |
| F25 | Clebsch 初始化种子被笼统用于“temporal coherence”，没有并行分块条件 | SMP 每个 range 用 Seed+begin 初始化 RNG，分块变化会改波函数。同步 README / XML 的复现限制 | `ClebschMapFilter/vtkSHYXClebschMapFilter.cxx:280` |
| F26 | UseMKL=true 被说成必用直接求解器 | 需要编入 MKL，且 LLT / LDLT / LU 失败或残差不接受时仍回退 CG。补充真实回退 | 同上 `:133–202` 的直接求解链与 use_cg 分支 |
| F27 | Vortex Criteria 的速度选择被写成只用活动矢量；ComputeVelocity 固定输出 PointData；关闭 ComputeGradient 被理解为无梯度数组 | 实际可退到普通三分量点/单元数组；输出保持关联；任一判据算梯度时内部 Gradients 仍随浅拷贝保留。修正三个参数项 | `VortexCriteria/vtkVortexCriteriaFilter.cxx:222,296,310` 及各 AddArray 分支 |
| F28 | 双向流线头说明只覆盖恰好两条分支，未说明超过两条会丢弃 | 实际至少两条时只合前两条，额外分支警告后丢弃；明确反转第二条后接到第一条前面 | `BidirectionalStreamlineMerge/vtkSHYXBidirectionalStreamlineMerge.cxx:348,355` 与 BuildMergedIds |
| F29 | AI README 声称 Effort“只调推理强度” | 还控制 Agent 工具轮数上限 Low/Medium/High/Max=10/20/30/40 | `pqSHYXAIAssistantPanel.cxx:72` 及 AgentMaxRounds 赋值 |
| F30 | lookup_shyx_docs 的 Vascular 顺序漏 Vessel Smoothing | 实际菜单和客户端硬编码都在 End Clipper 后含 Vessel Smoothing；同步助手目录文字 | `ParaViewPlugin/smxml/VESPAVascularCategory.xml`、VascularCategory AutoStart，与 `pqSHYXAIAgentTools.cxx:2855` |
| F31 | kSystemPrompt 保证 Graph 可经助手完整 describe / inspect，目录却只列四种表示 | Graph 确实是 Display 类型，但助手分类与 GR_ 前缀接入遗漏。保留现有逻辑，纠正 README / 目录 / 系统提示对支持范围的承诺 | `pqSHYXAIAgentTools.cxx:697,1128,1136`；GraphRepresentation.xml |
| F32 | Recovery 被说成原子替换 checkpoint | 实际先写临时文件，再 remove 旧路径、rename 新文件，中间有无目标文件窗口。修正头文件与助手说明 | `ParaViewPlugin/Recovery/pqSHYXCheckpointAutoStart.cxx:208,209` |
| F33 | Sphere Selection 头注释把 radius 与 diameter 的 30% 写在一起 | 实际半径约视口短边 15%、直径 30%，消除歧义 | `pqSHYXSphereSelectionController.cxx:633,634` |
| F34 | PDC BlockNames widget 头注释把 backing 属性称为 hidden | XML 中它是可见 group anchor，自定义表接管原编辑行。修正开发注释 | `SHYXDataSetToPartitionedCollection.xml` BlockNames / PropertyGroup；widget 的组注册 |
| F35 | OpeningScale 表头注释称第一列是 cell id，且只有正 EndpointIndex 行 | 实际是 EndpointIndex 标签，不是 cell index；无标签时可用开口环并显示破折号。修正注释 | `pqSHYXRemeshOpeningScaleTable.cxx:358,432` 与 fallback 状态文案 |
| F36 | Graph 的 VertexArray XML 说支持 cell array；README 将数组/颜色/透明度合写时漏掉颜色默认值 | 顶点抽取只复制 PointData；改为点数组。补全线/面/体 RGB 与 opacity 默认值 | Graph 的 PointsAsVerts / ExtractVertexPoints；GraphRepresentation.xml 默认值 |
| F37 | 快捷轮盘工具说明前面说 keyboard focus 不重要，后面又排除文本框 | 明确只是不要求焦点属于视图，文本编辑器和模态对话框仍会阻止轮盘 | QuickFilterWheel 的 TextInputHasFocus / uiBusy；describeClientTool 文案 |

## 需要另行处理的实现问题

本轮没有改变这些行为；文字已如实收紧。

1. **P1：FTLE 积分器成功返回码判断错误。** `vtkFTLEFilter.cxx:190` 调用 ComputeNextStep，`:192` 用 `ret != 1` 中断；本机配套 `vtkRungeKutta2.cxx:86` / `vtkRungeKutta4.cxx:142` 成功返回 0。成功步骤因此未被写入 x。现有 DLL 的最小线性流场实验也显示错误 FTLE（下节）。应单独修复返回码并加有解析解的回归测试；本轮未改算法。
2. **P2：Graph 助手接入不完整。** 需要补 isShyxDisplayRepresentation、representationDisplayName、kShyxExtra 及 GR_ 当前值过滤；目前 describe 会错归内部表示，inspect_view 漏参数。仅修改字符串不能让它完整可用。
3. **能力缺口：FTLE 尚无真实非定常 Pathline。** 若需该能力，应增加时间切片请求、缓存 / 插值与时间相关速度场；已撤掉文档中现成可用的承诺。
4. **复现限制：Density / Clebsch 的 SMP 随机结果依赖并行组织。** 若产品要求跨线程数精确复现，需要改成按稳定候选点/顶点索引生成随机数；本轮只纠正文案。
5. **保证缺口：checkpoint 不是原子替换。** 若要求替换过程中目标路径始终有效，需要采用真正的原子替换机制；没有改文件写入逻辑。
6. **助手 schema 不输出普通代理的实际 Python label 派生名。** 本轮已取消 XML名/SM键必等于 Python 标识的承诺，给出按 SM 键访问的方法；若需助手直接生成准确点属性/构造器，还应进一步实现名称映射。

`inspect_view` 对 PG_/AS_/PL_/HG_ 用 C++ SM property iterator / helper 读取，不经过 Python getattr，**不受普通 Python label 命名差异影响**；Graph 的 GR_ 是前缀白名单遗漏。

## 小样本运行与复现

可重跑脚本：[audit_flow_client_probe_2026-11-19.py](audit_flow_client_probe_2026-11-19.py)。它在单独 pvpython 进程中建立并删除临时内存管线，不编译、不渲染、不导出数据、不保存 ParaView state。可用 `--plugin` 指定其它 DLL，`--repo` 指定源码树。

```powershell
& 'C:/Program Files/ParaView 6.0.1/bin/pvpython.exe' docs/audit_flow_client_probe_2026-11-19.py
```

本次使用官方 ParaView 6.0.1 的 pvpython 与现有 `build/bin/paraview-6.0/plugins/VESPAPlugin/Release/VESPAPlugin.dll`；DLL 修改时间为 **2026-11-19 04:47:39（UTC+8）**。**没有重编译，因此运行结果只直接证明该 DLL 的行为；当前源码的结论另由上述源码分支与配套 VTK API 证据支持。**

关键输出（最终可重跑脚本退出码 0）：

```text
constructor_name: 18 cases with xml_callable=false, python_callable=true
display_sm_key: raw_dot_class_property=true, value=0.625
ftle_linear_field: points=125, expected_center=1.0, actual_center=0.0
                  range=[0.0, 0.057302123402266966]
                  raw_velocity_dot_attribute=false
                  generated_velocity_dot_attribute=true
interactive_line_seeds: expected=21, actual=21
```

FTLE 输入为 5×5×5、原点 (-1,-1,-1)、间距 0.5 的 vtkImageData，速度 `u=(x,-y,0)`，T=0.2、dt=0.01。内部解析流图的 Jacobian 为 diag(exp(T),exp(-T),1)，中心 FTLE 应为 1，现有 DLL 得到 0。

18 组构造器实际差异：

| SM XML 名 | 当前 Python 构造器 |
| --- | --- |
| SHYXBooleanOperationFilter | SHYXBooleanCGALrelaxed |
| SHYXConvexHullFilter | SHYXConvexHull |
| SHYXDeleteSelectedCellsFilter | SHYXDeleteSelectedCells |
| SHYXEdgeCollapse | SHYXEdgeCollapseCGAL |
| SHYXEMeshReader | SHYXOpenFOAMeMeshReader |
| SHYXExtractSelectedCellsFilter | SHYXExtractSelection |
| SHYXExtrudeFilter | SHYXExtrude |
| SHYXFlipSelectedCellsWindingFilter | SHYXFlipSelectedCellsWinding |
| SHYXHoleFillFilter | SHYXHoleFillCGAL |
| SHYXImageTeasarCenterline | SHYXImageTEASARCenterlines |
| SHYXMinimumOBBFilter | SHYXMinimumOBB |
| SHYXPartitionedCollectionWslSimulation | SHYXPartitionedCollectionWSLSimulation |
| SHYXRepairDegeneracies | SHYXRepairDegeneraciesCGAL |
| SHYXSelectionFillAlphaReunionFilter | SHYXSelectionFillAlphaWrapUnion |
| SHYXSurfaceToVolumeMesh | SHYXSurfacetoVolumeMesh |
| SHYXVmtkCenterlineMerge | SHYXVMTKCenterlineMerge |
| SHYXVmtkOpeningCenterlines | SHYXVMTKOpeningCenterlines |
| SHYXVmtkPolyDataCenterlines | SHYXVMTKCenterlines |

这些名称差异也涉及其它分组，已交给主审查者同步全局与模块文档。表示层的 raw GetXMLLabel 不等于 Python property iterator 使用的 exposed label；本报告的结论以实际 wrapper 和 iterator 规则为准，不把简单清洗 GetXMLLabel 的推断当作运行结论。

## 验证与改动范围

- 所有变更为 README、XML Documentation、注释、助手目录 / schema / 系统提示及一条 timing widget 提示文本；没有修改算法、XML 属性键 / command / 默认值、路由条件或交互控制逻辑。
- `git diff --check` 对本分组目录通过。
- 主审查者的全仓 XML 检查已通过：与 HEAD 去掉 Documentation 后的结构比较，确认功能性属性与节点不变。
- 最终探针退出码 0，验证了普通构造器命名差异、FTLE 错误结果、SM-key 访问、Display exposed 点属性存在及 21 个线种子。
- 本轮没有重新编译 DLL，也没有运行 GUI 交互回归；运行证据与当前源码证据分开列明。
