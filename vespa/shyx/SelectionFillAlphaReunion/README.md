# vtkSHYXSelectionFillAlphaReunionFilter

菜单 **SHYX Selection: Fill, Alpha Wrap, Union**。需要 CGAL ≥ 5.5（内部 `VESPA_ALPHA_WRAPPING`）。Input 可接多个 `vtkDataSet`（同一 port 0，`AddInputConnection`）；非 PolyData 先抽表面，再以 `vtkAppendPolyData` 合成一张网格。

Selection 与 Input **按连接顺序一一对应**（VTK port 1 可重复，面板使用 Copy 按钮）。每支选区先在**原始 Input**上解析，再按保留的原始 cell id 映射到表面。体积单元只选择其在完整 Input 外表面上的面；没有外表面的内部单元不生成 patch。多个输入的选区映射同时考虑 verts / lines / polys / strips 的 append 顺序，不要求 cell id 在抽表面后保持不变。点选区按原始拓扑扩到关联单元；后续填洞只处理表面面片，点/线单元不会送入 CGAL。

**Copy Input Selections** 按 Input 顺序拷贝每支当前选择；新建滤镜且 Selection 为空时也会自动拷一次，没有选择的 Input 放空占位。Selection 没有选到任何表面 cell 时，可用 `SelectionCellArrayName` 作后备 cell mask（合并后表面上的整数非零或浮点 > 0.5）。

滤镜给选中/未选中两部分补洞，对选中部分做 Alpha Wrap（除非 `SkipAlphaWrapping`），然后 CGAL union。**Alpha / Offset 始终是绝对长度**；值为 **0** 时，每次 Apply 使用**原始选区提取结果** AABB 最长边的 **10%**，与 Copy/Reset 的 `SHYXSelectionBoundsDomain` 建议一致，不受补洞后形状影响。点选区的尺度取选中点的包围盒，而不是扩展后关联面的包围盒；零尺寸选区使用 `0.1`，与 `scaled_extent` 的退化范围回退一致。没有有效原选区包围盒时，mask 后备使用原始 Input 中满足 mask 的 cell 包围盒，保持与 Domain 一致。Copy/Reset 写入正值后，该值不会在每次 Apply 自动按比例重算；Scale 只把当前值 ×0.5 / ×2。

实际执行 Alpha Wrap 时，输出 field data **`SHYXSelectionFillAlpha`** / **`SHYXSelectionFillOffset`** 记录本次实际长度。跳过 Alpha Wrap 时不新增这两项。

`EnableBridgeCleanup` 默认 ON：接缝处可分别勾选局部 isotropic remesh 与 smooth（默认都开）。成功执行两部分 union、启用 cleanup 且生成匹配 mask 时，写入 cell 数组 `SHYXBridgeCleanupMask`（1 = cleanup patch；remesh 后跟踪对应区域）。关闭 cleanup 或选中整网直接返回时不生成该数组。

参数组见同目录 `SHYXSelectionFillAlphaReunionFilter.xml`。
