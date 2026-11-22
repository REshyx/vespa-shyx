# Opening Centerlines 列表定位回归

独立 Qt 测试程序加载指定的实际 VESPAPlugin DLL，创建两个朝向、大小不同的端口，通过 `pqProxyWidget` 找到插件的真实开口表并点击行末按钮。

同时检查 Area 面积（4、16，几何刷新后 36）、只读列、实际点击 Seed point / Area 表头的数值升降序，以及排序后的 Inlet/Extra 角色、Zoom 按钮和 Refresh/Extra 列增删。测试需要 Qt6 Widgets 和 Test。

检查未 Apply 新节点创建后自动识别、Refresh 强制检测且不执行实际滤镜（即使 Calculate centerline 已打开）、保留 Inlet/Remove/Extra、待应用阈值与空结果清理、几何变化后定位信息刷新、换阈值后一次 Apply 保留新入口、Reset 和面板重建，以及端口朝向、相机焦点和旋转中心、透视/平行投影、Extra 列增删后的按钮对应关系、已 Remove 开口定位，以及空阈值清除定位信息。每次点击也检查输出修改时间未改变，确认定位不重跑管线。测试目录下生成 `opening-table.png` 供检查面板布局。

本机 PowerShell 构建和运行方式（先重新构建 VESPAPlugin）：

```powershell
$cmakeTool = 'C:/Program Files/Microsoft Visual Studio/18/Community/Common7/IDE/CommonExtensions/Microsoft/CMake/CMake/bin/cmake.exe'
$ctestTool = Join-Path (Split-Path $cmakeTool) 'ctest.exe'
& $cmakeTool -S ParaViewPlugin/Testing/OpeningTable -B build/opening-camera-test `
  -G 'Visual Studio 18 2026' `
  '-DParaView_DIR=C:/SoftWare/ParaView/install-qt6-tbb/lib/cmake/paraview-6.0' `
  '-DQt6_DIR=C:/SoftWare/QT/msvc2022_64/lib/cmake/Qt6' `
  '-DTBB_DIR=C:/SoftWare/oneapi-tbb-2021.12.0/lib/cmake/tbb' `
  "-DVESPA_PLUGIN=$((Get-Location).Path)/build/bin/paraview-6.0/plugins/VESPAPlugin/Release/VESPAPlugin.dll"
& $cmakeTool --build build/opening-camera-test --config Release --parallel 4
$env:PATH = 'C:/SoftWare/ParaView/install-qt6-tbb/bin;C:/SoftWare/QT/msvc2022_64/bin;C:/SoftWare/oneapi-tbb-2021.12.0/redist/intel64/vc14;' + $env:PATH
& $ctestTool --test-dir build/opening-camera-test -C Release --output-on-failure
```

依赖需与被测 DLL 使用的 ParaView/Qt 版本匹配。测试在独立进程运行，不操作已打开的 ParaView 会话。
