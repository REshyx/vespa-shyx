# 几何实现修复与验证（2026-11-19）

文档审查后获授权的本组实现修复已完成。版本控制内的独立入口已从新目录完成configure/build，**CTest 5/5 通过，0失败，0.59秒**。测试直接编译执行本次生产源码，未加载此前插件 DLL。本分组没有配置或触发主 `build/` 构建；主插件由主 agent 统一构建。

## Advancing Front 审查勘误

此前“facets 没有写到输出”的表述不准确：旧代码已经在 `toVTK` 后逐个 `InsertNextCell` 写入 facets；纯点输入能够输出三角形。真正的问题是**先导出输入旧拓扑，再追加重建 facets**，已有面会混入结果，旧 cell 数组也不能直接对应新的 facets。

已运行旧实现反例：四个非共面点构成四面体，输入带一个已有三角面，旧输出 **5面**，应为 **4面**。修后只构建重建 facets，输出 **4点/4面**，保留 point/field 属性，不直接复制无对应关系的旧 cell 属性。

## 修复内容

| 范围 | 修复后行为 | 源码依据 |
|---|---|---|
| ConvexHull | 全部输入点先建立临时 vertex cells，纯坐标云及未被原单元引用的点均参与凸包；绝对/相对模式分别转发 AbsoluteTolerance/Tolerance，保留点和field属性。 | [vtkSHYXConvexHullFilter.cxx:83](../vespa/shyx/ConvexHullFilter/vtkSHYXConvexHullFilter.cxx#L83) |
| EnhancedRuler | 从任意vtkDataSet获取坐标，支持ImageData/RectilinearGrid；抽表面保留原point id并精确映射端点，不以邻近点冒充缺失ID；内部数组名避免覆盖用户数组。 | [vtkSHYXEnhancedRuler.cxx:85](../vespa/shyx/EnhancedRuler/vtkSHYXEnhancedRuler.cxx#L85) |
| SelectionFill体选区 | 先在原始dataset解析Selection，再按保留的原cell id映射至完整输入的外表面；内部无外表面的体单元不生成patch。 | [vtkSHYXSelectionFillAlphaReunionFilter.cxx:145](../vespa/shyx/SelectionFillAlphaReunion/vtkSHYXSelectionFillAlphaReunionFilter.cxx#L145) |
| SelectionFill多输入 | 依照AppendPolyData的verts/lines/polys/strips分组顺序及各类offset映射选区；点/线噪声在CGAL填洞前移除。 | [vtkSHYXSelectionFillAlphaReunionFilter.cxx:203](../vespa/shyx/SelectionFillAlphaReunion/vtkSHYXSelectionFillAlphaReunionFilter.cxx#L203) |
| SelectionFill零尺度 | 优先使用原始ExtractSelection bounds，与Copy/Reset一致；零尺寸范围回退0.1。没有有效提取bounds时使用原输入masked-cell bounds；正值仍为绝对长度。实际长度写入field data `SHYXSelectionFillAlpha` / `SHYXSelectionFillOffset`。 | [vtkSHYXSelectionFillAlphaReunionFilter.cxx:1369](../vespa/shyx/SelectionFillAlphaReunion/vtkSHYXSelectionFillAlphaReunionFilter.cxx#L1369) |
| AdvancingFront | 输出仅含新重建facets，旧拓扑不混入；UpdateAttributes开启时复制point/field数组，不复制无对应关系的旧cell数组。 | [vtkCGALAdvancingFrontSurfaceReconstruction.cxx:135](../vespa/vespa/ShapeReconstruction/vtkCGALAdvancingFrontSurfaceReconstruction.cxx#L135) |
| SignedDistanceFunction | image origin移动 `-Padding * spacing`，按相同origin/spacing求值；增加无效分辨率/维数/空表面检查，纠正vtkTypeMacro实际父类为vtkDataObjectAlgorithm。Padding=0坐标约定保持。 | [vtkCGALSignedDistanceFunction.cxx:153](../vespa/vespa/PolygonMeshProcessing/vtkCGALSignedDistanceFunction.cxx#L153) |

三个SHYX节点的XML剔除Documentation后，与HEAD的元素/属性/取值完全一致：属性名、命令、枚举、默认值和state接口均未改。README、头文件及参数说明已同步实现。

## 真实回归测试

| 测试 | 验证的输出行为 | 结果 |
|---|---|---|
| [TestSHYXConvexHullPointCloud](../vespa/shyx/ConvexHullFilter/Testing/TestSHYXConvexHullPointCloud.cxx) | 无vertex cells点云输出四面体；未引用apex仍参与；小绝对容差保留、大绝对容差合并为空，切回相对模式恢复几何。 | 通过 |
| [TestSHYXEnhancedRulerDataSets](../vespa/shyx/EnhancedRuler/Testing/TestSHYXEnhancedRulerDataSets.cxx) | UG含未使用point0，原端点1→4路径长4；ImageData/RectilinearGrid边路径长2；原ID保持；不在表面的原点返回-1。 | 通过 |
| [TestSRAdvancingFrontConnectivity](../vespa/vespa/ShapeReconstruction/Testing/TestSRAdvancingFrontConnectivity.cxx) | 纯点与已有旧面两种输入均4点/4面、有限bounds；point标签保持，旧cell数组不污染新面；关闭属性复制后无point数组。 | 通过 |
| [TestPMPSignedDistancePadding](../vespa/vespa/PolygonMeshProcessing/Testing/TestPMPSignedDistancePadding.cxx) | 对偏离原点的闭合盒子，按每个输出GetPoint坐标计算解析SDF；Padding 0/+2/-1共881点，误差≤1e-6；维数、数组长度和类型查询正确。 | 通过 |
| [TestSHYXSelectionFillInputMapping](../vespa/shyx/SelectionFillAlphaReunion/Testing/TestSHYXSelectionFillInputMapping.cxx) | 选第二个体四面体只wrap第二个；后续verts/lines输入不扰乱前序polygons/strips选区；单点、单元、mask、孤立点+mask的零长度匹配原bounds及Reset回退；显式长度优先。 | 通过 |

五个测试均已注册到对应模块的 `Testing/CMakeLists.txt`。本次另用独立工程执行，避免重配主插件。

## 旧实现红测对照

旧源码取自HEAD `ea777b2`，以相同依赖直接编译。以下失败是预期的回归检测结果。

| 旧实现 | 实际失败 |
|---|---|
| ConvexHull | 纯点云默认Clean后输出空，测试退出1。 |
| EnhancedRuler | UG原端点1→4应距4，旧实现返回-1，退出1。 |
| SelectionFill | 选体cell1却wrap到第一个四面体：旧输出128面，x范围 `[-0.150456, 11]`。修后第一个xmin=0，第二个xmax>11.05。 |
| AdvancingFront | 已有1个输入面时输出5面，期待4面，退出1。 |
| SDF Padding | Padding=2时，输出point0元数据坐标 `(2,-1,5)` 位于盒面，数组值却1.73205，解析SDF应0，退出1。 |

## 从全新目录configure/build/CTest

版本控制入口：[Testing/GeometryFixes/CMakeLists.txt](../Testing/GeometryFixes/CMakeLists.txt)。默认在独立build目录生成8份静态导出宏头，**不要求先配置或编译主插件**，也不依赖此前的临时工程。依赖通过标准的 `VTK_DIR`、`CGAL_DIR`、`Boost_DIR`、`Eigen3_DIR`、`TBB_DIR` 或 `CMAKE_PREFIX_PATH` 查找。

| 参数 | 默认与作用 |
|---|---|
| `VESPA_SOURCE_DIR` | 默认由入口位置定位仓库根目录；可指向另一个待测checkout。 |
| `VESPA_GENERATED_HEADERS_DIR` | 默认空，在本次独立build生成导出宏头；可改为现有VESPA build根目录或导出头平铺目录。 |
| `VESPA_TEST_RUNTIME_DIRS` | 可选、分号分隔的额外DLL目录。Windows下CTest已自动加入VTK和TBB目标的运行时目录，通常无需手工修改PATH。 |

以下为本机已验证的完整PowerShell命令，从configure开始。其他环境替换CMake路径及对应依赖安装位置，并选择新的build目录即可：

```powershell
$repoRoot = 'C:/Users/18490/Documents/Github/vespa'
$testBuild = Join-Path (Split-Path $repoRoot -Parent) 'vespa-geometry-fixes-build-20261119'
$cmakeTool = 'C:/Program Files/Microsoft Visual Studio/18/Community/Common7/IDE/CommonExtensions/Microsoft/CMake/CMake/bin/cmake.exe'
$ctestTool = Join-Path (Split-Path $cmakeTool) 'ctest.exe'
$configureArgs = @(
  '-S', "$repoRoot/Testing/GeometryFixes",
  '-B', $testBuild,
  '-G', 'Visual Studio 18 2026', '-A', 'x64',
  '-DVTK_DIR:PATH=C:/SoftWare/ParaView/install-qt6-tbb/lib/cmake/paraview-6.0/vtk',
  '-DCGAL_DIR:PATH=C:/SoftWare/CGAL-6.1.1',
  '-DBoost_DIR:PATH=C:/SoftWare/boost_1_82_0/lib64-msvc-14.2/cmake/Boost-1.82.0',
  '-DEigen3_DIR:PATH=C:/SoftWare/eigen-3.4.0/install/x64-Release/share/eigen3/cmake',
  '-DTBB_DIR:PATH=C:/SoftWare/oneapi-tbb-2021.12.0/lib/cmake/tbb'
)
& $cmakeTool @configureArgs
& $cmakeTool --build $testBuild --config Release --parallel 1
& $ctestTool --test-dir $testBuild -C Release --output-on-failure --timeout 60
```

可选：若要复用已有主build导出头，可在configure参数中加 `-DVESPA_GENERATED_HEADERS_DIR:PATH=C:/Users/18490/Documents/Github/vespa/build`；也支持平铺头目录。两种参数分支均完成configure检查。

新入口验证使用 Visual Studio 18 2026 / MSVC 19.50、Release、C++17、ParaView VTK、CGAL 6.1.1、Boost 1.82 和 Eigen 3.4。其MSVC Release `/O1`只用于独立测试以控制CGAL编译内存，不改变主插件编译选项。

实际新建目录为 `C:/Users/18490/Documents/Github/vespa-geometry-fixes-build-20261119/`：

- configure退出0，默认使用本目录自行生成的导出宏头，`VESPA_GENERATED_HEADERS_DIR`为空。
- `--parallel 1`完整编译生产源码及5个回归程序，构建退出0。
- CTest 5/5通过、0失败、0.59秒。运行前特意从父进程PATH移除已有ParaView/TBB目录，确认入口自身的运行时目录配置有效。
- `configure.log`、`build.log`、`ctest.log`、相应命令/退出码JSON，以及 `header_options_configure.json` 保留在新目录。

此前旧实现红测的证据仍在 `C:/Users/18490/AppData/Local/Temp/vespa-geometry-fix-20261119/` 的 `initial_test_results.json`、`baseline_test_results.json`、`baseline_mapping_retest.json`，它们不是复现新测试入口的前置条件。

另完成本组XML解析、3份SHYX XML非Documentation配置树对比、`git diff --check`、新入口与新增测试的尾随空白和文档链接检查。生产源码、头文件和主build均未因补充该入口而改动。

没有提交commit。主插件构建/安装及GUI重载由主任务另行记录，不能用这5个独立C++测试代替。Ruler同端点仍保留原来的-1约定；不在外表面上的内部点无表面路径。SelectionFill处理完整输入外表面，不构造选中内部体单元的切面，这些范围已写入模块说明。
