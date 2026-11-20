# FTLE 实现修复与源码验证（2026-11-19）

本次修复了旧积分循环把 VTK 的成功返回码 0 当成失败的问题，并落实了真实时间序列 Pathline。验证直接编译当前 `vtkFTLEFilter.cxx`，没有使用旧插件 DLL。独立 Release 工程的 CTest 结果为 **182 个断言、0 失败，0.44 秒**。

## 改动

1. RK2 / RK4 仅在 `ComputeNextStep` 返回 0 时接受结果，并验证最终位置仍处于有效速度场内。正确处理负 IntegrationTime、剩余末步和时间片边界。
2. Pathline 通过 VTK `UPDATE_TIME_STEP` / `CONTINUE_EXECUTING` 逐片请求时间区间及端点插值所需的离散 `TIME_STEPS`，深拷贝缓存；每个 RK 子阶段在两个空间速度插值器上求值，再按实际时间线性混合。Streamline 保持当前场景帧冻结，只请求一帧。
3. 时间范围越界、运动/重构网格、时间戳不匹配和仅有连续 TIME_RANGE 的时变源明确失败。无时间步或单帧数据按定常输入处理。
4. 不完整或出界轨迹不再用截短结果除以完整 T：输出 NaN 和 `FTLEValid=0`。有效完整轨迹与可用梯度对应 `FTLEValid=1`。NaN 对相邻空间梯度的影响也会被标为无效。
5. 用归一化后的 `FᵀF` 求特征值，在对数域还原 Jacobian 尺度，减少平方溢出。零/非有限时长、非正/非有限步长、无法在双精度中累计的极小步长、无效速度数组均拒绝。
6. 输出保留 Point / Cell / Field Data，输入数组和其活动标量不被改写。Pathline 的浮点点/单元属性在 StartTime 位于两帧之间时也插值到该起点；标识符、字符串、Field Data 等保留起点前一帧的值。输出时间为 StartTime。
7. 正常完成、错误和取消会释放缓存并恢复上游原 UPDATE_TIME_STEP；错误不会留下旧 FTLE 输出。测试覆盖了时序收集失败后的同对象重用。

发现并处理了一个 VTK 管线细节：`vtkStreamingDemandDrivenPipeline` 可能在 `REQUEST_UPDATE_EXTENT` 准备失败后仍继续 `RequestData`。因此本实现记录准备失败状态，并在 RequestData 硬失败，同时再次校验数值参数；不能仅依赖 UpdateExtent 的返回值，否则负步长仍可能进入无穷循环。

## 数值结果

空间网格为 9×9×9 vtkImageData，范围 [-2,2]³、间距 0.5。比较中心点，避开真实离开有限网格的边界轨迹。RK2 / RK4 主用例最大步长为 0.01。

| 场与设置 | 解析值 | 源码实测 |
| --- | ---: | ---: |
| u=(x,−y,0)，RK2，T=+0.2 | 1 | 0.999983457833350 |
| 同上，RK2，T=−0.2 | 1 | 0.999983457833350 |
| 同上，RK4，T=±0.2 | 1 | 0.999999999917358 |
| 常量平移，RK2/RK4，点速度/单元速度 | 0 | 0 |
| 线性场，RK4，T=0.2、dt=0.03（末步缩短） | 1 | 0.999999993943809 |
| λ(t)=1+t，u=(λx,−λy,0)，Start=.25、T=.5，RK2 | 1.5 | 1.499905915390340 |
| 同上，RK4 | 1.5 | 1.499999999314770 |
| λ(t)=1+t，Start=1、T=.5，RK2 | 2.25 | 2.249756072606570 |
| 同上，RK4 | 2.25 | 2.249999995085760 |
| λ(t)=1+t，Start=1.25、T=−.5，RK2 | 2 | 1.999915634840590 |
| 同上，RK4 | 2 | 1.999999997237270 |
| 同对象改 Start=.1、T=.2，RK4 | 1.2 | 1.199999999788490 |
| Streamline，场景时间=1.5、λ=2.5 | 2.5 | 2.499999992029720 |
| 分段线性 λ：t=0/.5/1 对应 1/2/1，Start=.25、T=.5、RK4、dt=.3 | 1.75 | 1.749547745220940 |

时变场的解析值来自

$$FTLE=\frac{\left|\int_{t_0}^{t_0+T}\lambda(t)\,dt\right|}{|T|}.$$

这些结果区分了真实时域积分与冻结某一帧：例如场景时间 1.5 的 Streamline 给出 2.5，而 Start=.25、T=.5 的 Pathline 给出 1.5。

同时验证：

- 通常只请求覆盖区间的 2–3 帧，没有抓取整个 5 帧时间序列；修改 StartTime 后重新请求正确帧。
- Start=.25 的浮点 PointMarker 输出为 .25，对应 x=.5 位置的起点速度为 .625，说明输出属性也在正确起点插值。
- 19 个预期错误用例覆盖 StepSize=0/负/NaN/Inf，IntegrationTime=0/NaN/Inf，缺失/错误分量/错误元组数速度，起点越界/NaN/Inf，无法累计的步长，终点越界、运动网格、时间戳不匹配及连续时间源；错误后清空输出。
- 四种时序失败后重新连接静态输入，均恢复为 FTLE≈1，没有残留 continuation/cache 状态。
- 出界角点 NaN+Valid0；强平移导致全部粒子出界时整个有效掩码为 0；点/单元/字段属性保留，输入未新增 FTLE、未改变原活动标量。

## 可重复入口

源码测试：[TestFTLEFilter.cxx](../vespa/shyx/FTLEFilter/Testing/TestFTLEFilter.cxx)。

构建入口：[Testing/CMakeLists.txt](../vespa/shyx/FTLEFilter/Testing/CMakeLists.txt)，支持独立工程，也通过 vtk.module 的 TEST_DEPENDS 接入标准 VTK 模块测试框架。独立工程在测试构建目录生成最小导出宏头，直接编译模块实现，避免旧 DLL 混入验证。

本机命令（PowerShell）：

```powershell
$ftleCmake = 'C:/Program Files/Microsoft Visual Studio/18/Community/Common7/IDE/CommonExtensions/Microsoft/CMake/CMake/bin/cmake.exe'
$ftleCtest = 'C:/Program Files/Microsoft Visual Studio/18/Community/Common7/IDE/CommonExtensions/Microsoft/CMake/CMake/bin/ctest.exe'
$ftleBuild = "$env:TEMP/vespa-ftle-validation-20261119"

& $ftleCmake -S vespa/shyx/FTLEFilter/Testing -B $ftleBuild `
  -G 'Visual Studio 18 2026' -A x64 `
  '-DVTK_DIR=C:/SoftWare/ParaView/install-qt6-tbb/lib/cmake/paraview-6.0/vtk' `
  '-DTBB_DIR=C:/SoftWare/oneapi-tbb-2021.12.0/lib/cmake/tbb'
& $ftleCmake --build $ftleBuild --config Release --parallel 1
$env:PATH = 'C:/SoftWare/ParaView/install-qt6-tbb/bin;C:/SoftWare/oneapi-tbb-2021.12.0/redist/intel64/vc14;' + $env:PATH
& $ftleCtest --test-dir $ftleBuild -C Release --output-on-failure
```

最终 CTest 输出：

```text
1/1 Test #1: FTLESourceValidation ............. Passed 0.44 sec
100% tests passed, 0 tests failed out of 1
FTLE checks: 182, failures: 0
```

完整本机日志在 `%TEMP%/vespa-ftle-validation-20261119/Testing/Temporary/LastTest.log`。构建出现 MSB8029 临时目录增量构建提示；没有编译错误。独立目录没有配置或修改主 `build/`。

XML 解析及 `git diff --check` 通过。现有 proxy 名、属性名、command、枚举值、默认值和属性范围保持兼容；增加的输出数组为 FTLEValid。旧 C++ 路径曾对负 StepSize 取绝对值，现在按面板已有正数约束明确拒绝；T=0 数学上未定义，也明确拒绝。

## 当前限制

- Pathline 需要固定几何/拓扑及离散时间步；尚不支持动态网格和仅声明连续 TIME_RANGE 的源，都会报错，不静默回退。
- 时间上做分片线性插值，空间梯度与 RK 误差仍受网格分辨率、时间片间隔和 StepSize 影响；无效点可使邻近梯度形成较宽无效带。
- 缓存大小随本次区间覆盖的时间片数增长；没有实施跨进程空间数据交换，未验证 MPI 分区跨界轨迹。
- 这里的验证对应直接编译的当前源码。统一插件构建、新 DLL 加载与 ParaView GUI 验证由主任务单独记录；本报告不把独立测试等同完整 GUI 回归。

旧文档审查报告中的 FTLE 缺陷记录保留为历史证据；本报告记录修复后的行为和验证。
