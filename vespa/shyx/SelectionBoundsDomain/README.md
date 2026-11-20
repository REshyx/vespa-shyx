# vtkSMSHYXSelectionBoundsDomain

ParaView 自定义 Domain（XML 标签 **`SHYXSelectionBoundsDomain`**）。继承 `vtkSMBoundsDomain`，面板上仍有 Scale/Reset；**Reset** 用 `vtkExtractSelection` 结果的 AABB 最长边 × `scale_factor`，不是整张 Input。cell 选择对应选中单元的包围盒；point 选择对应提取点的包围盒，不会像修复滤镜那样扩成所有关联 cell，因此这两种选法的建议尺度可能不同。无有效选区/后备 mask 包围盒时，Domain 保留已有范围。

服务端 `vtkPVSHYXSelectionBoundsInformation` 对 filter 的 port 0 数据集 + port 1 `vtkSelection` 做 `vtkExtractSelection`（无 Selection 时用 `SelectionCellArrayName` cell mask）。仅在 `VESPA_BUILD_PV_PLUGIN=ON` 时编进 `VESPAPlugin`。

当前用法：[`SHYXSelectionFillAlphaReunionFilter.xml`](../SelectionFillAlphaReunion/SHYXSelectionFillAlphaReunionFilter.xml) 的 Alpha / Offset。**Copy Input Selections**（手动或新建滤镜自动拷）也会对带 `function="Selection"` 的 BoundsDomain 属性做一次 `ResetToDomainDefaults`。
