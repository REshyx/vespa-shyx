# 客户端与随机复现回归测试

自动 checkpoint 会话隔离测试使用 Qt Core，并启动两个子进程验证互不覆盖、活动锁保护及崩溃锁回收。

独立工程直接编译当前 DensityBasedSampler、ClebschMapFilter 源码，并测试客户端实际使用的原子文件替换和 Python 名称映射 helper，不依赖已有插件 DLL。

需要 CMake ≥3.20、C++17、匹配的 ParaView SDK、Qt6 Core/Widgets、Eigen3 和 Python3。以下为本机已验证的 PowerShell 配置；其它环境替换依赖路径与生成器。

```powershell
$cmakeTool = 'C:/Program Files/Microsoft Visual Studio/18/Community/Common7/IDE/CommonExtensions/Microsoft/CMake/CMake/bin/cmake.exe'
$ctestTool = Join-Path (Split-Path $cmakeTool) 'ctest.exe'
& $cmakeTool -S ParaViewPlugin/Testing/ImplementationFixes -B build/audit-fix-client `
  -G 'Visual Studio 18 2026' `
  '-DParaView_DIR=C:/SoftWare/ParaView/install-qt6-tbb/lib/cmake/paraview-6.0' `
  '-DQt6_DIR=C:/SoftWare/QT/msvc2022_64/lib/cmake/Qt6' `
  '-DEigen3_DIR=C:/SoftWare/eigen-3.4.0/install/x64-Release/share/eigen3/cmake' `
  '-DTBB_DIR=C:/SoftWare/oneapi-tbb-2021.12.0/lib/cmake/tbb'
& $cmakeTool --build build/audit-fix-client --config Release --parallel 1
$env:PATH = 'C:/SoftWare/ParaView/install-qt6-tbb/bin;C:/SoftWare/QT/msvc2022_64/bin;C:/SoftWare/oneapi-tbb-2021.12.0/redist/intel64/vc14;' + $env:PATH
& $ctestTool --test-dir build/audit-fix-client -C Release --output-on-failure
```

| CTest | 验证内容 |
|---|---|
| `ClientCheckpointSessions` | 每进程一个文件、节点名后缀更新及旧名移除、中文/非法字符/长度处理、改名失败保留旧文件、Windows 仅大小写改名、多个真实进程隔离、最近 10 个保留、活动进程保护、正常退出删除本会话、崩溃保留及锁回收、自动清理不碰手工文件、Clear 清空所有直属 PVSM 且保留锁/其它文件/子目录。 |
| `ClientCheckpointPlugin`（配置 `VESPA_PLUGIN` 后启用） | 新进程加载指定真实 DLL，创建 Sphere/Cone/Clip 并改用中文自定义节点名，验证自动保存完整 XML、创建/Apply 后的后缀更新、单文件保留、会话文件锁和 Recovery 当前会话标签；验证 Clear 位于 Refresh 后、清除手工及活动状态、取消待保存计时器并刷新列表、后续自动保存、真实 aboutToQuit 删除本会话且不影响其它状态；临时文件和设置均隔离。 |
| `ClientAtomicCheckpointAndProxyNames` | 注入读取失败后保留旧 checkpoint，完整替换大文件，无效目标拒绝；真实 Server Manager XML 的 label/PropertyLabel 映射及 Graph 类型/前缀。 |
| `TestStableRandomSerial` | 未定义 VESPA_USE_SMP 的真实滤镜：概率、常量密度、种子、重复运行、完整 Clebsch 求解及有限/归一化波函数。 |
| `TestStableRandomSMP` | 定义 VESPA_USE_SMP，独立 1 线程进程。 |
| `TestStableRandomSMP4` | 定义 VESPA_USE_SMP，独立 4 线程进程。 |
| `SerialSMPReproducibility` | 重新启动串行、SMP 1/4 线程进程，比对有序采样坐标与全部 Clebsch 波函数分量的哈希。 |

每个随机测试进程只初始化一次线程数，并断言 VTK 报告的并发数等于请求值，打印 `SMP_CONFIG`。这样避免 TBB 在同一进程内从 1 改到 4 时可能仍沿用旧 arena 上限的问题。跨求解器、数学库和平台的浮点逐位相等不属于这些测试的保证。

## 重新构建的插件验证

checkpoint 的 DLL 集成检查：配置时添加 `-DVESPA_PLUGIN=<新编译的 VESPAPlugin.dll 绝对路径>`，构建 `TestCheckpointPlugin`，运行 `ctest --test-dir build/audit-fix-client -C Release -R ClientCheckpointPlugin --output-on-failure`。本次会话隔离修改已通过 `ClientCheckpointSessions`、`ClientAtomicCheckpointAndProxyNames` 和真实 DLL 的 `ClientCheckpointPlugin`。

`test_plugin_smoke.py` 在独立 pvpython 进程加载指定 DLL，检查定常/时变 FTLE 数值、六面体的物理面与 Exodus 编号、纯点凸包、WSL 默认 UNC 和 Graph 暴露属性。不会渲染，也不会启动 WSL 或仿真。

```powershell
& 'C:/Program Files/ParaView 6.0.1/bin/pvpython.exe' `
  ParaViewPlugin/Testing/ImplementationFixes/test_plugin_smoke.py `
  --plugin build/bin/paraview-6.0/plugins/VESPAPlugin/Release/VESPAPlugin.dll
```

成功输出 `PLUGIN_SMOKE_PASS`、被加载 DLL 的 SHA256 及实测数值。完整修复与其它专项测试见[验证汇总](../../../docs/implementation_fixes_validation_2026-11-19.md)。
