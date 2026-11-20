# 文档审查发现的实现问题：修复与验证

日期：2026-11-19。延续[全仓文档审查](documentation_audit_2026-11-19.md)，主 agent 与 3 个子 agent 并行修复并交叉复核。审查报告列出的实现缺陷和接入/保证缺口均已处理；保留此前文档修订与工作区原有改动，没有创建 commit。

**13 项 CTest 全部通过，另在独立官方 pvpython 进程加载新构建的插件通过数值与接口验证。** 本文区分源码测试、真实文件写读和新 DLL 验证，不将其等同完整 GUI/MPI/仿真回归。

## 修复覆盖

| 原报告问题 | 当前行为 | 针对性证据 |
|---|---|---|
| FTLE 成功返回码误判 | RK2/RK4 以 0 为成功，正确执行正/负时长、缩短末步；数值参数与速度数组校验失败时清空输出。 | 解析线性场 FTLE≈1，正反向均通过。 |
| FTLE Pathline 只有单帧 | 请求积分区间所需的离散 TIME_STEPS，缓存固定网格时间片，在每个 RK 子阶段做时间插值；完成/失败/取消释放状态并恢复时间请求。 | 三组时变解析解、改 StartTime、请求帧集合、错误后同对象重用。 |
| FTLE 无效轨迹与数组输出 | 出界或不完整轨迹/梯度写 NaN、FTLEValid=0；完整结果写 Valid=1；保留原 point/cell/field 数据，起点浮点属性按时间插值。 | 有效/无效掩码、属性保留、输入不被修改、19 个预期错误分支。 |
| Exodus 非四面体面号错误 | 从实际 IOSS 拓扑面连接匹配，支持 tet/hex/wedge/pyramid，包含 writer 的 wedge 节点变换；voxel 先规范化为 hex。 | 10 个真实 Exodus 文件、80 个侧面逐面几何与 GlobalIds 写读核对。 |
| 不支持拓扑可能静默导错 | 新增 RequireExodusCompatibility，默认开启并明确拒绝不支持体拓扑；关闭时保留所有三维单元、写兼容标记 0 并省略不可靠 element_side。 | polyhedron、五/六角棱柱、高阶 tet 的 ON/OFF；支持拓扑显式 OFF 仍保留正确编号。 |
| PDC metadata/Assembly 名称不一致 | Assembly 读取实际体块 metadata 名，包括纯 hex 默认名与自定义名称。 | hexahedra、fluid_region 写读与 Assembly 断言。 |
| WSL 默认 UNC 与导出保护 | XML 默认值与 C++ 一致；目录、写文件、文件传输和进程操作前检查拓扑、兼容标记、GlobalIds 和侧集引用；检查 writer 错误。 | 5 类拒绝路径及 RunScriptOff 本地写读；未启动 WSL。 |
| Convex Hull 纯点默认 Clean 丢点、绝对容差转发错误 | 临时 vertex cells 保留全部点，绝对与相对容差分别转发对应 VTK 属性。 | 纯点四面体凸包、未引用点、绝对/相对模式切换。 |
| Enhanced Ruler 原点 ID 映射与非 PointSet 输入 | 从 vtkDataSet 读取坐标，抽表面保留并精确映射原 ID，支持 ImageData/RectilinearGrid。 | UG 非连续使用点、两种隐式坐标数据集、无表面端点。 |
| Selection Fill 体选区、多输入偏移、零尺度 | 原始数据先解析选区再映射外表面；按 AppendPolyData 的单元类型分组定位；零尺度采用原选区 bounds，与 Copy/Reset 一致。 | 体 cell 选区，混合 verts/lines/polys/strips，孤立选点、mask 与正尺度优先。 |
| Advancing Front 输出混入旧面 | 只装配重建 facets，保留可对应的 point/field 属性。 | 旧实现 5 面、新实现 4 面的红绿对照；纯点仍 4 面。 |
| 原版 SDF Padding 值与坐标错位 | origin 与采样位置统一为 min−Padding×spacing，增加输入有效性校验并纠正实际父类声明。 | Padding 0/+2/−1 共 881 点按输出坐标核对解析 SDF。 |
| Graph 助手接入缺失 | 统一 Display 分类、别名、目录、describe_proxy 与 inspect_view 的 GR_ 当前值查询。 | C++ helper 测试，真实新 DLL Graph 暴露属性检查及调用路径审查。 |
| 助手普通代理 Python 名称不准确 | 按真实 XML label/PropertyLabel 规则给出构造器/属性名，同时保留 SM 键；查询接受清洗后的构造器名，重名时提示 SM-key helper。 | 真实 SM XML fixture 验证特殊字符/数字开头；保留 Display exposed 名，交叉复核查询与属性列举路径。 |
| Density/Clebsch 随机结果依赖 SMP 分块 | Density 使用线程独立 cell 插值并恢复固定候选顺序；Clebsch 按点索引生成随机流，矩阵使用固定槽位/装配顺序。 | 串行、TBB 1/4 线程独立进程输出哈希相同，完整求解波函数有限且归一。 |
| checkpoint 替换存在删旧文件窗口 | 唯一临时文件生成完整状态，再经 QSaveFile 原子替换，关闭直接写入回退；重入保护覆盖整个保存过程。 | 注入读取失败旧文件保持不变，大文件替换完整，无效目标拒绝。 |
| 根 CMake 声明低于实际使用需求 | 最低版本更新为 3.20，与现有构建功能与适配器要求对齐。 | 主插件重新配置/构建成功。 |

Advancing Front 原审查曾错误声称“facets 没有输出”。复核发现旧代码已追加 facets，真实缺陷是旧拓扑混入；已在原报告与功能说明中更正。详见[几何勘误与验证](geometry_fix_validation_2026-11-19.md)。

## FTLE 数值验证

9×9×9 网格上使用 `u=(x,−y,0)`，解析中心 FTLE=1。RK4、dt=.01、T=±.2 实测 **0.999999999917358**；常量平移为 0。

时变场取 `u=((1+t)x,−(1+t)y,0)`，解析 FTLE 为积分区间内 λ(t)=1+t 的平均值：

| StartTime | IntegrationTime | 解析值 | 源码 RK4 实测 |
|---:|---:|---:|---:|
| .25 | .5 | 1.5 | 1.499999999314770 |
| 1 | .5 | 2.25 | 2.249999995085760 |
| 1.25 | −.5 | 2 | 1.999999997237270 |

共 **182 个断言、0 失败**，涵盖 RK2/RK4、点/单元速度、跨时间片、末步、出界、属性、参数拒绝及错误后恢复。完整结果与从配置开始的命令见[FTLE 专项报告](ftle_fix_validation_2026-11-19.md)。

## Exodus 侧面验证

六面体 VTK face 0–5 对应 Exodus side **[4,2,1,3,5,6]**。实现查询 IOSS 面连接，不用 VTK face index+1。wedge 另对齐 vtkIOSSWriter 的节点次序；voxel 变换点连接后作为 hex8 导出。

真实写出并读回 tet、hex、voxel、wedge、pyramid、混合拓扑、共享面、自定义名称、显式关闭兼容要求的受支持网格及残留侧数组十组文件，合计 **80 个 side faces**。逐个比较侧面几何、体几何、点/单元 GlobalIds，防止“数组看似合法、实际物理面错误”。未支持拓扑明确失败，不再回退 side=1。完整文件清单与 WSL 预检结果见[Exodus 专项报告](exodus_fix_validation_2026-11-19.md)。

## 可重复测试入口与结果

| 独立工程 | CTest | 本机最终结果 | 仓库入口/说明 |
|---|---:|---|---|
| FTLE | 1 | 通过，182 断言 | [Testing/CMakeLists.txt](../vespa/shyx/FTLEFilter/Testing/CMakeLists.txt)、[专项命令](ftle_fix_validation_2026-11-19.md) |
| Exodus/WSL | 2 | 全部通过；标准 VTK 模块测试配置各注册一次 | [Testing/CMakeLists.txt](../vespa/shyx/DataSetToPartitionedCollection/Testing/CMakeLists.txt)、[专项命令](exodus_fix_validation_2026-11-19.md) |
| 几何 | 5 | 全新目录配置、编译后全部通过 | [Testing/GeometryFixes](../Testing/GeometryFixes/CMakeLists.txt)、[专项命令](geometry_fix_validation_2026-11-19.md) |
| 客户端/随机复现 | 5 | 全部通过 | [ImplementationFixes](../ParaViewPlugin/Testing/ImplementationFixes/README.md) |
| 新 DLL 独立进程 | 另计 | PLUGIN_SMOKE_PASS | [test_plugin_smoke.py](../ParaViewPlugin/Testing/ImplementationFixes/test_plugin_smoke.py) |

随机复现测试分别编译真实源码的串行/SMP 版本，并在独立进程中设置线程数，断言实际 `SMP_CONFIG backend=TBB threads=1/4`。不会把同进程内未实际提升线程上限的两次运行当成跨线程验证。有序点坐标与全部波函数分量的结果：

```text
density_count=5248
density_hash=2749499992810532194
constant_hash=11339872177612364819
psi_hash=15052657909783125174
```

这些测试验证当前依赖/数学库与 CG 路径，不保证 MKL、其它数学库或平台之间的浮点逐位相等。

本机日志：FTLE 在 `%TEMP%/vespa-ftle-validation-20261119/Testing/Temporary/LastTest.log`；Exodus 与客户端分别在 `build/audit-fix-exodus/Testing/Temporary/LastTest.log`、`build/audit-fix-client/Testing/Temporary/LastTest.log`；几何在仓库同级 `vespa-geometry-fixes-build-20261119/ctest.log`。每个独立入口直接编译本次源码，几何默认自行生成导出头，不依赖主 build。

## 新插件构建与加载

使用本机 MSVC 19.50、Visual Studio 18、CMake 4.2、ParaView 6.0 SDK、Qt6、CGAL 6.1.1，执行：

```powershell
& 'C:/Program Files/Microsoft Visual Studio/18/Community/Common7/IDE/CommonExtensions/Microsoft/CMake/CMake/bin/cmake.exe' `
  --build build --config Release --target VESPAPlugin --parallel 2
```

本轮构建退出码 0，日志为 `build/implementation-fixes-final-build.log`，DLL 为 `build/bin/paraview-6.0/plugins/VESPAPlugin/Release/VESPAPlugin.dll`。本轮首次验证版本的 SHA256 为 `59cca88e170f1788011b83ef7bf4fd8c0c854ac91f5de6bd3d949690f3e7716a`。

共享工作区的其它模块随后有并行更新及构建，因此又对当前路径下的最终 DLL 重新验证。测试前后哈希相同：

```text
SHA256 0e58d464ebc2393d6859769c98751c0adc459287396f828afa3e479131ef8b42
```

在全新的官方 ParaView 6.0.1 pvpython 进程加载该 DLL，实测：

```text
steady_forward = steady_backward = 0.9999999999173579
pathline_start_025 = 1.4999999993147661
pathline_start_1 = 2.2499999950857594
hex physical faces -> correct Exodus sides 1..6
pure_point_hull_faces = 4
wsl_default = normal UNC
graph_exposed = true
PLUGIN_SMOKE_PASS
```

首次日志为 `build/implementation-fixes-plugin-smoke.log`；最终路径版本日志为 `build/implementation-fixes-plugin-smoke-current.log`，前后哈希与退出码记录在 `build/implementation-fixes-plugin-smoke-current.json`。加载时仍有现存 OpenFOAM runtime table 重复项输出，进程和断言均成功。

本轮构建没有关闭用户应用；构建时被占用的旧 DLL 由既有构建流程移到旁路文件名，再生成新 DLL。**此前已打开的 ParaView 会话需要重启，才能加载修复后的插件。**

## 文档同步与验证边界

模块 README/XML/头文件与全局功能说明、INVENTORY、SHYX 总览、助手说明及开发 skill 已同步；四份原审查报告明确标为修复前记录并链接本文。最终检查通过：74 份源 XML 可解析、6 份改动/新增 Python 语法正确、92 份 Markdown 中 487 个本地链接/图片目标存在、40 份新增文本无尾随空白，`git diff --check` 退出 0。记录为 `build/implementation-fixes-static-validation.json`。

收尾又移除了 PDC 的手工 `add_subdirectory(Testing)`，由 VTK 模块系统自动接入，避免 `BUILD_TESTING=ON` 下重复定义目标；隔离工程通过标准 `vtk_module_scan(ENABLE_TESTS ON)` / `vtk_module_build` 配置生成，两项测试各注册一次。

本轮实现已编入所测 DLL。随后仅补充 PDC 头文件的“全部三维单元收集/兼容开关”说明，删除注释后的代码比较完全一致，记录为 `build/implementation-fixes-comment-only.json`。共享工作区另有 Adaptive Remesh 的后续改动，它们单独记录为其它并行任务，不把该 DLL 声称为这些后续改动的构建结果。

Pathline 当前支持固定几何/拓扑、离散 TIME_STEPS；运动网格或仅声明连续 TIME_RANGE 的时变源会报错。没有验证 MPI 跨分区轨迹、GUI 全交互、真实 WSL/求解器执行或其它 VTK/IOSS 版本。Ruler 内部点无表面路径、同端点返回 −1；Selection Fill 使用完整输入外表面，不构造被选内部体单元的切面。这些边界已写入对应模块文档。
