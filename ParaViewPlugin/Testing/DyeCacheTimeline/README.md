# DyeCacheTimeline：帧缓存刻度条的画面回归

独立 Qt/ParaView 程序，加载实际 `VESPAPlugin` DLL，创建 `SHYXDyeTransport`（输入是一块 4×4×4 六面体块，带单元矢量 `U`），跑几帧让缓存里有东西，再用 `pqProxyWidget::createWidgetForProperty()` 按属性面板的方式创建 `CachedFrameTimes` 上的 `shyx_dye_cache_timeline` 控件，最后把控件渲染成 PNG。

它守的是这条链路的每一段：

1. **控件在面板里存在**——XML 的 `panel_widget` 与插件注册的 `TYPE` 对得上，否则 `createWidgetForProperty` 返回空。
2. **两个 information-only 属性都能拉到值**——`CachedFrameTimes` 给绿块，`CachedFrameMB` 给"已用 / 预算 MB"的分子；后者由 `vtkSIDyeCacheUsageProperty` 调 `vtkSHYXDyeTransport::GetCachedFrameBytes()` 填充。两者在同一次 `UpdatePropertyInformation()` 里刷新，所以不会一新一旧。
3. **数字自洽**——帧数 > 0、已用 MB > 0、已用 < 预算。
4. **画得出来**——`grab()` 出的图存盘，供人工看标签排版：刻度条上方一行，左侧 `已缓存 / 总帧数`，右侧 `已用 / 预算 MB`。

预算改成 0 时清空已缓存帧的语义由 `vespa/shyx/DyeTransport/Testing/TestDyeTransport.cxx` 覆盖（那里不需要 Qt），这里只测画面。

```powershell
$cmakeTool = 'C:/Program Files/Microsoft Visual Studio/18/Community/Common7/IDE/CommonExtensions/Microsoft/CMake/CMake/bin/cmake.exe'
$ctestTool = Join-Path (Split-Path $cmakeTool) 'ctest.exe'
& $cmakeTool --build build --config Release --target VESPAPlugin --parallel 4
& $cmakeTool -S ParaViewPlugin/Testing/DyeCacheTimeline -B build/dye-cache-timeline-test `
  -G 'Visual Studio 18 2026' `
  '-DParaView_DIR=C:/SoftWare/ParaView/install-qt6-tbb/lib/cmake/paraview-6.0' `
  '-DQt6_DIR=C:/SoftWare/QT/msvc2022_64/lib/cmake/Qt6' `
  '-DTBB_DIR=C:/SoftWare/oneapi-tbb-2021.12.0/lib/cmake/tbb' `
  "-DVESPA_PLUGIN=$((Get-Location).Path)/build/bin/paraview-6.0/plugins/VESPAPlugin/Release/VESPAPlugin.dll"
& $cmakeTool --build build/dye-cache-timeline-test --config Release --parallel 4
$env:PATH = 'C:/SoftWare/ParaView/install-qt6-tbb/bin;C:/SoftWare/QT/msvc2022_64/bin;C:/SoftWare/oneapi-tbb-2021.12.0/redist/intel64/vc14;' + $env:PATH
& $ctestTool --test-dir build/dye-cache-timeline-test -C Release --output-on-failure
```

成功时 ctest 命中 `DYE_CACHE_TIMELINE_PASS:`，并把图写到 `build/dye-cache-timeline-test/dye-cache-timeline.png`；也可以直接跑 exe：

```powershell
build/dye-cache-timeline-test/Release/TestDyeCacheTimelineWidget.exe `
  build/bin/paraview-6.0/plugins/VESPAPlugin/Release/VESPAPlugin.dll `
  build/dye-cache-timeline-test/dye-cache-timeline.png
```

第三个参数（可选）是块的每边单元数，默认 4（ctest 用的就是它）。想看真实量级的标签时给个大值，例如 `46`（约 9.7 万单元、每帧约 0.8 MB，刻度条上会写 `已用 / 4096 MB` 而不是 `<0.01 / 4096 MB`）。

改刻度条的标签、字号或布局后跑一次；需要桌面会话（Qt 要建真实 widget 才能 `grab()`）。
