# SHYX Vessel Smoothing

输入原始血管表面和管线已有中心线。Vascular 菜单及工具栏中位于 Vessel End Clipper 后。

沿每个中心线分支建立平行运输截面，对均匀角度采样的 `r²` 做周向周期高斯卷积和轴向高斯卷积。轴向距离使用中心线弧长，周向距离使用等效圆弧长。两个 sigma 默认分别为局部等效半径的 0.5 和 0.3 倍。关闭 **Scale kernel widths by local radius** 后，sigma 使用输入坐标单位。sigma 为零会关闭对应方向滤波。截面间距和角采样数在高级属性中。

顶点沿原始中心线对应截面的径向移动。原始点数、单元连接和数据数组保留，法向数组清除以便下游重新生成。输出坐标使用 double。轴向与周向卷积以及截面测量使用 `vtkSMPTools` 按截面并行。面积与质心约束根据实际三角网格截交点的位移导数组装稀疏 Jacobian，通过耦合投影校正相邻截面共享顶点的影响。

开口环顶点精确固定，沿表面距离渐变过渡。中心线度数大于 2 的节点附近、VMTK `Blanking` 段、缺失或无法径向单值表达的截面受到保护。分叉冻结距离参考相连分支中较大的半径估计，覆盖粗主干与细支的交接。中心线精确重复点和重复边会合并；已经以不同采样位置重叠的中心线可先接现有 Centerline Merge。无需链接 VMTK 或 CGAL。

端口 0 为平滑表面，附加 `VesselSmoothingWeight` 和有符号 `VesselRadialDisplacement`。端口 1 为截面诊断点，可在 Spreadsheet View 查看 `OriginalArea`、`SmoothedArea`、`AreaRelativeChange`、`OriginalCentroid`、`SmoothedCentroid`、`CentroidShiftOverRadius`、`SectionValid` 和 `ConstraintSatisfied`。默认约束容差为 0.0001，分别按截面面积和等效半径归一化。未收敛时输出警告及实测残差。

逐截面原始面积约束会保留整圈一起变粗变细的轴向面积变化。截面间距会参考轴向网格分辨率，避免把粗三角片内部的面积起伏也锁定为约束。核宽仍按物理弧长控制。当前模式用于平滑管壁形状，并固定采样截面的面积与质心。截面之间及未处理的病理截面应结合实际输出检查。
