# vtkSHYXImageMorphology

`vtkImageData` 点标量上的形态学：膨胀 / 侵蚀 / 开 / 闭、形态学梯度（胀−蚀，不是 ParaView **Gradient Magnitude**）、内外梯度、白/黑顶帽、二值击中-击不中。纯 VTK，不依赖 CGAL。

**输入**：1 分量点标量。**输出**：同尺寸图像，替换所选数组，其余数组透传。

**结构元**：`KernelSize`（奇数体素，默认 `3 3 3`）；形状 Box / Cross / **Ellipsoid**（默认）。Ellipsoid 以各轴整数半宽 `KernelSize / 2` 判断归一化偏移平方和是否 ≤ 1；默认 `3 3 3` 包含中心与六个轴向邻点。它与 `vtkImageDilateErode3D` 使用的半径约定不同，不能假定相同 KernelSize 会得到相同 footprint。2D（单层 Z）自动只使用一层 Z 结构元。

**Value Mode**：Binary 先判定前景/背景再做形态学；Grayscale 为邻域 max/min。击中-击不中始终按二值。

**Binary Match**（Binary 时，紧跟 Value Mode）：

- **Threshold**（默认）：一个数，`值 >= Threshold`（默认 `0.5`）为前景，否则背景；结果写成 1 / 0。
- **Equal**：与 `Foreground` / `Background` 两个标签严格匹配（标签先转换成输入标量类型）。Dilate / Erode / Open / Close 保留其它标签；梯度和顶帽输出差值，其它标签所在位置可能变成 0；Hit-or-Miss 输出匹配的前景/背景标签，不保留其它标签。

Python：`SHYXImageMorphology()`。面板字段见同目录 `SHYXImageMorphology.xml`。
