# Hole Fill 开口交互回归

独立 Qt 进程加载实际 VESPAPlugin DLL。验证两个开关默认关闭也补全部洞口；只开 Remove selection 时仅删除并填补选区、保留原端口且不发布全局洞口列表；两项都开时先删除再按列表勾选；Fairing Continuity 始终可见并保留取值。覆盖四种开关组合、自动复制选区、Reset/重建/空选区、默认补全部不覆盖保存的列表选择、面积排序、Locate、立即预览、强制 Refresh、一次 Apply、重复点修复、几何变化后的行身份和元数据检测等价性。输出默认、选区和列表面板截图供检查。

本机 PowerShell（先构建插件）：

```powershell
$cmakeTool = 'C:/Program Files/Microsoft Visual Studio/18/Community/Common7/IDE/CommonExtensions/Microsoft/CMake/CMake/bin/cmake.exe'
$ctestTool = Join-Path (Split-Path $cmakeTool) 'ctest.exe'
& $cmakeTool -S ParaViewPlugin/Testing/HoleFill -B build/hole-fill-test `
  '-DParaView_DIR=C:/SoftWare/ParaView/install-qt6-tbb/lib/cmake/paraview-6.0' `
  '-DQt6_DIR=C:/SoftWare/QT/msvc2022_64/lib/cmake/Qt6' `
  '-DTBB_DIR=C:/SoftWare/oneapi-tbb-2021.12.0/lib/cmake/tbb' `
  "-DVESPA_PLUGIN=$((Get-Location).Path)/build/bin/paraview-6.0/plugins/VESPAPlugin/Release/VESPAPlugin.dll"
& $cmakeTool --build build/hole-fill-test --config Release --parallel 4
$env:PATH = 'C:/SoftWare/ParaView/install-qt6-tbb/bin;C:/SoftWare/QT/msvc2022_64/bin;C:/SoftWare/oneapi-tbb-2021.12.0/redist/intel64/vc14;' + $env:PATH
& $ctestTool --test-dir build/hole-fill-test -C Release --output-on-failure
```

## 性能与检测等价性

回归覆盖元数据预览与原 CGAL 路径的洞口标识、面积、中心、法向和半径等价性，包括 32 位 connectivity、原始表面、重复顶点、绕序冲突、重复面、四边形、封闭面和仅相距 1e-8 的独立三角形。异常拓扑验证 CGAL 回退，元数据探针不导出表面。

`TestHoleFillOpeningPerformance.exe <VESPAPlugin.dll绝对路径> 512` 生成 523406 个三角面、442 个开口，测量首次展开、重复展开、强制刷新。通过 `OpeningDetectionRuns` 验证重复展开复用缓存、Refresh 确实重新执行一次，以及输入修改后普通展开自动使缓存失效；不以不稳定的时间阈值判断通过。

## 小洞补片与 Fairing

`TestHoleFillApplyPerformance.exe <VESPAPlugin.dll绝对路径> 1024` 生成 524288 三角面、两个各 1024 边的原端口，只删除并填补一个三角面。先仅启用 Remove selection 测量选区补片的首次 C0、缓存后的 C1，再开启 Detect all openings 并只勾选小洞测量 C2；确认端口仍开放，`LocalFillFaces` 有界（不超过 500），修改 Fairing/勾选不增加 `FillPreparationRuns`，修改输入使缓存失效。测试不使用运行时间阈值。

CTest 的 `HoleFillSmallPatch` 使用 64 边圆管；`HoleFillFairedPatch` 另外删除 3×3 网格的 18 个面，验证 C0/C1/C2 局部 fairing。在远处加入重复面以强制完整 CGAL 回退，对两种模式逐一比对局部路径与原路径的面数、点数和点坐标（误差不超过 1e-5），选区独立和列表两种模式均检查两个原端口保持开放；两个开关都关闭时由交互测试检查全部洞口关闭。

本机大模型修改前约 2205 / 2194 / 2546 ms，局部计算后约 81 / 18 / 13 ms（小洞首次 C0 / 缓存 C1 / 缓存 C2）。
