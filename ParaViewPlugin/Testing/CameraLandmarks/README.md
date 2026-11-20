# Camera Landmarks 回归验证

独立 Qt/ParaView 程序加载实际 VESPAPlugin DLL，创建 `SHYXCameraLandmarks` 并使用插件注册的真实属性表。

覆盖焦点球面的位置与半径、自动半径、隐藏行不重编号、全隐藏时保留记录、缺失可见性默认显示、首列眼睛和表头显隐、Apply/Reset、行末按钮恢复透视/平行投影及旋转中心、相机应用不重跑管线、更新保留可见性、删除和多选删除后的按钮对应关系、无活动视图、鼠标交互后实际 vtkCamera 的抓取、SM XML 状态保存重载及面板重建，以及旧 Camera Adjust 的顶点输出兼容性。

测试使用 `pqPVApplicationCore`，提供真实属性面板需要的动画管理器。输出 `camera-landmarks-panel.png` 和 `camera-landmarks-view.png` 用于布局与小球渲染检查。

```powershell
$cmakeTool = 'C:/Program Files/Microsoft Visual Studio/18/Community/Common7/IDE/CommonExtensions/Microsoft/CMake/CMake/bin/cmake.exe'
$ctestTool = Join-Path (Split-Path $cmakeTool) 'ctest.exe'
& $cmakeTool --build build --config Release --target VESPAPlugin --parallel 4
& $cmakeTool -S ParaViewPlugin/Testing/CameraLandmarks -B build/camera-landmarks-test `
  -G 'Visual Studio 18 2026' `
  '-DParaView_DIR=C:/SoftWare/ParaView/install-qt6-tbb/lib/cmake/paraview-6.0' `
  '-DQt6_DIR=C:/SoftWare/QT/msvc2022_64/lib/cmake/Qt6' `
  '-DTBB_DIR=C:/SoftWare/oneapi-tbb-2021.12.0/lib/cmake/tbb' `
  "-DVESPA_PLUGIN=$((Get-Location).Path)/build/bin/paraview-6.0/plugins/VESPAPlugin/Release/VESPAPlugin.dll"
& $cmakeTool --build build/camera-landmarks-test --config Release --parallel 4
$env:PATH = 'C:/SoftWare/ParaView/install-qt6-tbb/bin;C:/SoftWare/QT/msvc2022_64/bin;C:/SoftWare/oneapi-tbb-2021.12.0/redist/intel64/vc14;' + $env:PATH
& $ctestTool --test-dir build/camera-landmarks-test -C Release --output-on-failure
```
