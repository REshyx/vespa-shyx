# Dye Source Widget 回归验证

独立 Qt/ParaView 程序加载实际 VESPAPlugin DLL，创建 `SHYXDyeTransport`（输入是一块 4×4×4 六面体块，带单元矢量 `U`），再用 `pqProxyWidget::createWidgetForProperty()` 按属性面板的方式创建注入球控件，最后**用真实鼠标事件**（interactor 上的 press / move / release）拖动小球。

覆盖：拖球只把新球心 / 半径写进 `SourceCenter` / `SourceRadius` 的**待应用值**（勾选值与节点的 client-side algorithm MTime 都不动，即没有 `UpdateVTKObjects()`）；**Apply 才把它推给节点并让它重跑一次**；连续两次拖动都只是暂存；**Reset 丢掉暂存**、球回到上一次 Apply 的位置。

判据用 algorithm 的 MTime：只有属性被推到节点上时它才会变。所以旧行为（松手即 `UpdateVTKObjects()`）会让“松手后 MTime 没变”这条断言直接失败——已确认反向验证过。

```powershell
$cmakeTool = 'C:/Program Files/Microsoft Visual Studio/18/Community/Common7/IDE/CommonExtensions/Microsoft/CMake/CMake/bin/cmake.exe'
$ctestTool = Join-Path (Split-Path $cmakeTool) 'ctest.exe'
& $cmakeTool --build build --config Release --target VESPAPlugin --parallel 4
& $cmakeTool -S ParaViewPlugin/Testing/DyeSource -B build/dye-source-test `
  -G 'Visual Studio 18 2026' `
  '-DParaView_DIR=C:/SoftWare/ParaView/install-qt6-tbb/lib/cmake/paraview-6.0' `
  '-DQt6_DIR=C:/SoftWare/QT/msvc2022_64/lib/cmake/Qt6' `
  '-DTBB_DIR=C:/SoftWare/oneapi-tbb-2021.12.0/lib/cmake/tbb' `
  "-DVESPA_PLUGIN=$((Get-Location).Path)/build/bin/paraview-6.0/plugins/VESPAPlugin/Release/VESPAPlugin.dll"
& $cmakeTool --build build/dye-source-test --config Release --parallel 4
$env:PATH = 'C:/SoftWare/ParaView/install-qt6-tbb/bin;C:/SoftWare/QT/msvc2022_64/bin;C:/SoftWare/oneapi-tbb-2021.12.0/redist/intel64/vc14;' + $env:PATH
& $ctestTool --test-dir build/dye-source-test -C Release --output-on-failure
```

改动注入球控件的暂存/Apply 语义后跑一次；需要桌面会话（要真实 GL 上下文和鼠标事件）。
