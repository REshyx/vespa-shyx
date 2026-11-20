# vtkSHYXShapeSmoothing

菜单 **SHYX Shape Smoothing**。CGAL 形状平滑，三种算法可切换：Mean Curvature Flow / Angle & Area / Fair。需要多算法或 Fair 时用本滤镜，不要用上游单一 MCF 的 VESPA Shape Smoothing。

顶层 `SmoothingMethod` 默认 0（Shape MCF）；`NumberOfIterations` 默认 1（Fair 忽略该参数）。`DetectFeatureEdges` 默认关（不做 `detect_sharp_edges` / Feature mask 约束，端口 1 为空）。端口 0：平滑后表面；端口 1：特征边诊断（线 + 约束顶点）。

`Smoothing Region` 默认 `Whole Mesh`。先在输入表面选择 cell，再将其切换为 `Selected Cells`，面板会自动执行 **Copy Active Selection** 并填入选区；后续可以点击该按钮更新选区。自动复制仅由手动选择模式触发，重置参数、重开面板或载入状态时保留已保存的选区。三种算法均支持选区平滑，选区边界、网格开口和选区外顶点保持固定；空选区直接透传输入。Selected Cells 模式始终保留原有数组，`Copy attributes` 开关只控制 Whole Mesh 路径。

详见同目录 `SHYXShapeSmoothing.xml`。
