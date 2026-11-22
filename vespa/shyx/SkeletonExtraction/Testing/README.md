# Skeleton 收缩优化验证

优化仅包含每轮中轴吸引点的内外判定去重，以及原始顶点 ID 到求解行号的直接索引。基线使用系统安装的原始 CGAL 6.1.1；优化版使用模块内适配类，两者保留全部默认参数。没有降低输入网格分辨率、关闭中轴吸引或更换求解器。

## 编译与精确回归

独立工程需要 C++17、匹配的 VTK/ParaView SDK、CGAL 6.1.1 和 Eigen3。以下从仓库根目录执行，依赖路径按本机修改：

```powershell
$cmakeTool = 'C:/Program Files/Microsoft Visual Studio/18/Community/Common7/IDE/CommonExtensions/Microsoft/CMake/CMake/bin/cmake.exe'
$ctestTool = Join-Path (Split-Path $cmakeTool) 'ctest.exe'
& $cmakeTool -S vespa/shyx/SkeletonExtraction/Testing -B build/skeleton-performance `
  -G 'Visual Studio 18 2026' -A x64 `
  '-DVTK_DIR=C:/SoftWare/ParaView/install-qt6-tbb/lib/cmake/paraview-6.0/vtk' `
  '-DCGAL_DIR=C:/SoftWare/CGAL-6.1.1' `
  '-DEigen3_DIR=C:/SoftWare/eigen-3.4.0/install/x64-Release/share/eigen3/cmake' `
  '-DBoost_DIR=C:/SoftWare/boost_1_82_0/lib64-msvc-14.2/cmake/Boost-1.82.0' `
  '-DTBB_DIR=C:/SoftWare/oneapi-tbb-2021.12.0/lib/cmake/tbb'
& $cmakeTool --build build/skeleton-performance --config Release --parallel 2
$env:PATH = 'C:/SoftWare/ParaView/install-qt6-tbb/bin;C:/SoftWare/oneapi-tbb-2021.12.0/redist/intel64/vc14;' + $env:PATH
& $ctestTool --test-dir build/skeleton-performance -C Release --output-on-failure
```

`SkeletonContractionExact` 在同一可执行程序中运行原始与优化算法，逐字节比较每轮压缩 LHS 矩阵的维度、索引与数值，以及三个 RHS 向量；同时比较最终双精度骨架坐标、有序边连接和原始顶点对应关系。测试包括直管、弯管、Y 分叉、中轴吸引关闭、固定顶点五组，每组断言实际发生拆边与折边，覆盖递增 ID、删除空位和退化固定顶点。比较在 VTK 输出点转换为 float 之前进行。

正常仓库构建启用 `BUILD_TESTING` 时也会注册该模块的 C++ 回归。适配仅针对 CGAL 6.1.1 启用，精确回归要求此版本，避免把其它版本的原始算法回退误当成优化通过。

## 端到端计时与输出比较

`TestSkeletonBaseline` 和 `TestSkeletonOptimized` 分别编译同一份真实滤镜及 VTK↔CGAL 转换源码。只有基线目标定义 `VESPA_SKELETON_BASELINE`；正式插件始终选用适配类。

```powershell
python vespa/shyx/SkeletonExtraction/Testing/benchmark_skeleton.py `
  --bin build/skeleton-performance/Release `
  --output build/skeleton-performance/results --repeats 5
python vespa/shyx/SkeletonExtraction/Testing/benchmark_skeleton.py `
  --bin build/skeleton-performance/Release `
  --output build/skeleton-performance/hand-results --repeats 3 `
  --input Data/Testing/hand.vtp
```

每个样例先运行一对预热进程，再交替执行基线和优化版本。每次创建新进程、新滤镜并固定 CGAL 随机状态；不复用骨架结果。读取/构造输入、检查闭合与单连通分量、写输出均不计时，记录真实滤镜 `Update()` 的墙钟耗时，并取中位数。每个进程的所有 VTK 输出数组及点/单元数量都必须与参考结果逐元素完全相等，否则脚本立即失败。原始日志、输出 VTP、每轮 CSV 和汇总 JSON 保存在 `--output` 指定目录。

## 插件集成

完成主工程 `VESPAPlugin` 的 Release 构建后，在新 pvpython 进程运行：

```powershell
& 'C:/Program Files/ParaView 6.0.1/bin/pvpython.exe' `
  vespa/shyx/SkeletonExtraction/Testing/smoke_skeleton_plugin.py `
  --plugin build/bin/paraview-6.0/plugins/VESPAPlugin/Release/VESPAPlugin.dll `
  --output build/skeleton-performance/plugin-smoke
```

测试加载真实 DLL、创建 `SHYXSkeletonExtraction` 代理、核对默认参数，并从拉长球面提取非空骨架。

本次 Release 插件已通过该测试，8 个默认参数均保持不变。另将测试保存的 `input.vtp` 送入 `TestSkeletonBaseline`，确认真实插件输出与原始 CGAL 输出的全部数组完全一致（23 个点、22 条边）。运行记录位于 `build/skeleton-performance/plugin-smoke/`，主插件构建日志为 `build/skeleton-performance/plugin-build.log`。

## 2026-11-20 实测

环境：Intel Core i9-13900KF，Windows x64，MSVC 19.50 Release `/O2`，CGAL 6.1.1，Eigen 3.4.0，ParaView 6.0 VTK SDK。以下为端到端 `Update()` 中位耗时；构造样例各 5 轮，真实手部网格 3 轮，另有一对不计入的预热进程。

| 输入 | 顶点 / 三角面 | 原始 CGAL | 优化后 | 耗时减少 |
|---|---:|---:|---:|---:|
| 直管 | 2,114 / 4,224 | 0.296 s | 0.284 s | 3.9% |
| 弯管 | 8,322 / 16,640 | 2.090 s | 1.667 s | 20.2% |
| Y 分叉 | 4,776 / 9,548 | 0.726 s | 0.656 s | 9.7% |
| 仓库 hand.vtp | 61,082 / 122,160 | 33.029 s | 25.132 s | 23.9% |

四组样例的每一次 VTK 输出数组及点/单元数量均与基线完全一致。真实手部网格输出为 1,032 个骨架点和 1,031 条边；五组核心回归的每轮 LHS/RHS 字节、最终双精度坐标、边连接和输入顶点对应关系均完全一致。

完整每轮计时见 [benchmark_2026-11-20.json](benchmark_2026-11-20.json)。这些结果仅代表上述样例和本机环境，收益随网格及迭代过程变化；小直管的改善较小。
