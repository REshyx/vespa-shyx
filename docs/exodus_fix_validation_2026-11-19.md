# Exodus 边界编号与 WSL 导出修复验证

日期：2026-11-19。

已修复 PDC 转换节点的 Exodus 面编号、voxel 规范化、不支持拓扑的处理、Assembly 名称一致性及 WSL XML 默认 UNC 值。独立测试工程编译了本次修改的两个模块源码；真实写出并读回 **10 个 Exodus 文件、80 个 side faces**，全部通过几何与 GlobalIds 核对。另一个测试覆盖 WSL 节点的导出前拒绝分支和本地写读路径，没有启动 WSL 或外部仿真。

## 实现变化

### 1. 使用 IOSS 面连接关系匹配，而不是 VTK face index 加 1

`DataSetToPartitionedCollection/vtkSHYXDataSetToPartitionedCollection.cxx:184` 查询已链接 IOSS 的 `ElementTopology`，支持当前管线的一阶 `tet4`、`hex8`、`wedge6`、`pyramid5`。`:266` 起将表面面的原体网格顶点集合，与 IOSS 每个面的顶点集合比较，得到从 1 起的 Exodus side 编号。

楔体同时应用当前 `vtkIOSSWriter` 的节点排列转换（IOSS 节点顺序对应 VTK 的 `3,4,5,0,1,2`）。六面体的 VTK face 0–5 因此正确对应 Exodus side `4,2,1,3,5,6`；实现不硬编码这张面序表，而从 IOSS 连接关系取得。

找不到对应面的情况明确失败；不再产生“找不到就写 side=1”的伪造数组。输入残留的 `element_side` 会先移除，再按当前几何重新生成。增加 `VTK::ioss` 私有模块依赖，不引入 CGAL。

### 2. voxel 转成等价 hex，保留数据

`:218` 起将 voxel 的点连接顺序转换为 hex 的 `0,1,3,2,4,5,7,6`。保留原点坐标、点数组、单元数组、field data 和单元次序，再统一生成 GlobalIds。混有多面体时也保留多面体完整 face stream。

### 3. 新增 Require Exodus Compatibility，默认开启

C++ 属性为 `bool RequireExodusCompatibility=true`；XML `IntVectorProperty` 使用 `BooleanDomain`、`default_values="1"`，命令为 `SetRequireExodusCompatibility`。菜单中的完整标签为 **Require Exodus Compatibility**。参数用于区分 Exodus 导出与支持其它体拓扑的下游用途。

| 属性状态 | 输入体单元 | 结果 | 集合 FieldData | `element_side` |
|---|---|---|---|---|
| 默认 ON | tet / hex / voxel / wedge / pyramid | 成功，voxel 规范化为 hex | `SHYXExodusCompatible=1` | 生成真实 Exodus 面编号 |
| 显式 OFF | 上述受支持单元 | 同样成功，仍保持完整 Exodus 编号 | `SHYXExodusCompatible=1` | 仍生成，不因关闭要求而退化 |
| 默认 ON | 含不支持的体拓扑 | 明确报错并清空输出，包括前次有效结果 | 无有效输出 | 不生成 |
| 显式 OFF | 含不支持的体拓扑 | 保留全部体单元并 warning，供支持这些拓扑的下游使用 | `SHYXExodusCompatible=0` | 整份集合省略，不伪造部分侧集 |

多面体、五/六角棱柱及本管线尚未实现的高阶体单元均按后两行处理。输入扫描现按 3D 单元维度收集，避免混合网格中未列入旧白名单的体单元被静默跳过。关闭兼容要求不会使内置 IOSS Writer 获得新的拓扑支持；这些输出用于对应的其它导出器，WSL 仿真节点会强制拒绝。

### 4. Assembly 复用实际 volume metadata 名称

`BuildIossAssembly` 从已经建立的体块 metadata 读取名称。纯四面体为 `tetrahedra`，纯 hex/voxel 为 `hexahedra`，其它混合块为 `volume`，自定义 `BlockNames[0]` 同时用于 metadata 与 Assembly。修复了 hex 默认 metadata 为 hexahedra、Assembly 叶名却为 tetrahedra 的矛盾。

### 5. WSL 节点在任何目录/进程操作前预检

`PartitionedCollectionWslSimulation/vtkSHYXPartitionedCollectionWslSimulation.cxx:356` 起校验：

- 拒绝 `SHYXExodusCompatible=0`；即使去掉该标记，也会独立核对实际体拓扑。
- 体块必须具有长度正确的 point/cell GlobalIds；体单元 ID 必须为正且跨块唯一。
- 拒绝没有转换的 voxel 或本管线不支持的体拓扑，避免 IOSS 只导出部分块。
- side set 必须带长度正确的双分量 `vtkIntArray element_side`；引用的 element ID 和 side 编号必须在体网格的有效范围内。
- side set 的 point GlobalIds 必须能在体块中找到。

`RequestData` 在 `:721` 调用预检，失败时先清空输出再报错；这发生在 `EnsureDirectory`、Windows staging、writer、文件传输和脚本执行之前。写出函数使用 `SetAssemblyName("Assembly")` 选择实际 DataAssembly，并检查 writer 返回值、ErrorEvent 和 ErrorCode。

### 6. XML UNC 默认值按原始 XML 字符串修正

WorkDirectory 现在是两条前导反斜杠、每层一条分隔符：

```text
\\wsl.localhost\Ubuntu-24.04\home\shyx\Test
```

测试使用 VTK 的 XML 解析器读取该属性，再与**实际编译出的 C++ 对象构造器默认值**逐字节比较，确认相同。不是只比较文本显示形式或手写转义表。

## 实际运行的测试

测试源码位于 `vespa/shyx/DataSetToPartitionedCollection/Testing/`，独立构建目录为 `build/audit-fix-exodus`。主工程未由本组重新配置或构建；最终插件统一构建由主任务负责。

环境：MSVC 19.50、Visual Studio 18、CMake 4.2，VTK/IOSS 来自匹配的 ParaView 6.0 SDK：`C:/SoftWare/ParaView/install-qt6-tbb`。每次独立编译均使用 `--parallel 1`。

### TestExodusRoundTrip：真实文件的几何闭环

每个案例执行当前转换器、`vtkIOSSWriter`、`vtkIOSSReader`。比较写出前后的每个 side set 的实际顶点坐标集合，而不是比较硬编码 side 表；同时比较体单元几何、cell GlobalId→几何映射、point GlobalId→坐标映射，以及 side/node sets 中的 GlobalIds 是否仍指向正确体节点。对于单个标准单元，还逐面检查源单元全部面恰好覆盖一次。

现有 patch 提取路径部分使用 float 坐标，因此几何比较按 `1e-5` 输入单位量化；测试模型不同面的间距远大于该容差。GlobalIds 本身精确比较。

| 文件 / 案例 | 体单元数 | 实际写读的 side faces | 验证重点 | 结果 |
|---|---:|---:|---|---|
| `tet.exo` | 1 | 4 | 四面体全部面 | PASS |
| `hex.exo` | 1 | 6 | 六面体全部面，尤其旧错误面序 | PASS |
| `voxel.exo` | 1 | 6 | 转 hex 后几何、数组和面编号 | PASS |
| `wedge.exo` | 1 | 5 | 三角/四边形面及 writer 节点转换 | PASS |
| `pyramid.exo` | 1 | 5 | 三角侧面和四边形底面 | PASS |
| `mixed.exo` | 5 | 26 | 五种输入类型合一体块，IOSS 分拓扑后 GlobalIds 与侧集仍正确 | PASS |
| `connected_hex_voxel.exo` | 2 | 10 | 共享四边形内部面被排除、共享节点 ID 正确 | PASS |
| `custom_name.exo` | 1 | 6 | 自定义 fluid_region 名称与 Assembly/metadata 一致 | PASS |
| `permissive_supported.exo` | 1 | 6 | 显式 OFF 对可导出网格仍生成正确面编号，兼容标记仍为 1 | PASS |
| `stale_side_array.exo` | 1 | 6 | 输入残留 `(999,999)` 被替换，真实读回几何正确 | PASS |

另外四种不受支持的体类型（polyhedron、pentagonal prism、hexagonal prism、quadratic tetra）分别验证默认拒绝、清空先前有效输出、显式 OFF 保留原拓扑、兼容标记为 0、所有 side set 均无伪 `element_side`。还验证 voxel 与 polyhedron 混合时，voxel 转 hex 后多面体的六个显式面仍保留。

### TestWslSimulationPreflight：拒绝边界与本地成功路径

以下五类输入均捕获到预期的 preflight ErrorEvent，并确认其指定输出目录**没有被创建**：

1. 带 `SHYXExodusCompatible=0` 的多面体集合。
2. 删除兼容标记后，仍实际包含多面体的集合。
3. side 编号改为 99。
4. 引用 element GlobalId 9999。
5. side set 缺少 `element_side` 数组。

成功路径使用本地 `artifacts/local-roundtrip`、`RunScript=0`、空 OptionFilePath，并将 ResultExoFileName 设置为刚写出的 `input.exo`。实际完成写出与读回，确认体块和 side sets 存在。测试还显式禁止本地测试路径中出现不区分大小写的 `wsl` 标记，防止误走 UNC staging/传输路径。

无外部副作用的边界由参数及代码路径共同约束：失败用例在任何目录操作前返回；成功用例的本地目录不会进入 WSL staging，关闭脚本且没有 option 文件，不会进入任何 WSL 命令分支。测试只在独立构建的 artifacts 目录写入 Exodus 文件，没有启动发行版、脚本或求解器。真实 WSL 文件传输及外部仿真不在本次运行范围。

### 最终运行结果

```text
SHYX_TestExodusRoundTrip .......... Passed
SHYX_TestWslSimulationPreflight ... Passed
100% tests passed, 0 tests failed out of 2
Total Test time (real) = 0.67 sec
```

负面案例故意使 VTK 算法返回失败；测试捕获并断言这些 ErrorEvent。其伴随的 `vtkExecutive` failure 日志是预期的拒绝行为，不是未处理的测试失败。

运行证据：`build/audit-fix-exodus/Testing/Temporary/LastTest.log`；真实 Exodus 文件位于 `build/audit-fix-exodus/artifacts/`。两份修改后的 Server Manager XML 均可解析，责任范围的 `git diff --check` 通过。

## 复现命令

配置时仅以模块 Testing 目录为入口：

```powershell
& 'C:/Program Files/Microsoft Visual Studio/18/Community/Common7/IDE/CommonExtensions/Microsoft/CMake/CMake/bin/cmake.exe' `
  -S 'vespa/shyx/DataSetToPartitionedCollection/Testing' `
  -B 'build/audit-fix-exodus' -G 'Visual Studio 18 2026' -A x64 `
  '-DVTK_DIR=C:/SoftWare/ParaView/install-qt6-tbb/lib/cmake/paraview-6.0/vtk' `
  '-DTBB_DIR=C:/SoftWare/oneapi-tbb-2021.12.0/lib/cmake/tbb'

& 'C:/Program Files/Microsoft Visual Studio/18/Community/Common7/IDE/CommonExtensions/Microsoft/CMake/CMake/bin/cmake.exe' `
  --build 'build/audit-fix-exodus' --config Release --parallel 1

$env:PATH = 'C:/SoftWare/ParaView/install-qt6-tbb/bin;C:/SoftWare/oneapi-tbb-2021.12.0/redist/intel64/vc14;' + $env:PATH
& 'C:/Program Files/Microsoft Visual Studio/18/Community/Common7/IDE/CommonExtensions/Microsoft/CMake/CMake/bin/ctest.exe' `
  --test-dir 'build/audit-fix-exodus' -C Release --output-on-failure
```

本次运行验证针对上述 SDK 与 Windows 工具链。其它 VTK/IOSS 版本若改变 wedge 的 writer 节点约定，需要运行相同的真实写读测试确认；本轮未声称验证其它平台或版本。

## 标准 VTK 测试接入复核

移除了模块 `CMakeLists.txt` 中手工 `if(BUILD_TESTING) add_subdirectory(Testing)`。SDK 的 `vtk_module_build` 在测试启用且 TEST_DEPENDS 齐备时会自动添加模块的 Testing 目录，手工再添加会导致 helper 和测试 executable 重复定义。Testing 自身的独立工程入口保留。

另建只用于配置验证的隔离工程：源码入口为 `build/audit-exodus-registration-source`，输出为 `build/audit-exodus-registration`。它加载 PDC 与 WSL 两个真实 `vtk.module`，调用标准 `vtk_module_scan(ENABLE_TESTS ON)` 与 `vtk_module_build`，没有重新配置当前主构建。

配置及生成均通过，并递归检查已注册测试，结果为：

```text
Verified SHYX_TestExodusRoundTrip: exactly one standard vtk_module registration
Verified SHYX_TestWslSimulationPreflight: exactly one standard vtk_module registration
Verified targets: one helper and two test executables; ENABLE_TESTS=ON
Configuring done
Generating done
```

此项验证只检查标准 VTK 的测试注册路径，不编译另一份插件，也不改生产算法。该隔离目录可用相同 SDK 参数再次运行 CMake 配置进行复核。
