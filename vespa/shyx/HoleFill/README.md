# vtkSHYXHoleFillFilter

菜单 **SHYX Hole Fill (CGAL)**。默认 Apply 补齐所有边界开口，**两个开关都不勾选也会补洞**。

- **Remove selection**：只勾选此项时，删除并填补 Selection 区域，不识别其他洞口，不改变原有开口；空选区不做几何修改。同时勾选 Detect all openings 时，此项负责前置删除，再由列表决定补哪些洞。用户勾选时自动复制当前活动选区，无需额外点击 Copy Active Selection。Reset、面板重建和加载状态保留保存的选区；脚本显式设置 Selection。
- **Detect all openings** 只负责精细控制：关闭且 Remove selection 也关闭时补所有洞口；只勾选 Remove selection 时只修复选区；勾选时立即预览面积排序的列表，Apply 仅补列表勾选的洞口。勾选状态下没有选中任何行时不补洞。关闭列表不丢弃保存的行选择，也不会把默认补全部写入行选择。
- **Fairing Continuity 始终显示**，不依赖两个开关或列表勾选。默认 1；0/1/2 对应 CGAL 的 C0/C1/C2 约束。C0 不保证平面补片。

四种组合：

| Remove selection | Detect all openings | Apply |
|---|---|---|
| 关 | 关 | 补全部洞口 |
| 开 | 关 | 只删除并填补选区，原有开口不变 |
| 关 | 开 | 只补列表勾选洞口 |
| 开 | 开 | 先删选区，再只补列表勾选洞口 |

选区独立模式只构建选区及周围三圈邻域，不生成全局洞口列表；接触原端口的局部边界会临时保护，确保不误封原端口。没有额外的 Fill all holes 开关。

勾选 Detect all openings 即用尚未 Apply 的 Input、Selection 和修复设置，在独立只读探针中识别，无需先 Apply。**Refresh openings** 强制重算，保留几何未变洞口的当前勾选，新洞口默认不勾选。**Select all / Clear all** 批量修改列表。洞口以边界坐标构成的稳定键关联，排序不影响身份。**Zoom to Data** 沿洞口法向定位、设置旋转中心并适配透视/平行相机，不重跑滤镜。

**Area** 是边界有向面积向量的模，单位为输入长度单位的平方；非平面边界不等于最终补片实际面积。**Points** 为边界点数。列表及 `OpeningMetadata` 描述当前输入的全部准备后开口，包括本次将补上的洞口。

输入支持 vtkDataSet，必要时先转为表面。**Repair polygon soup first** 默认开启：对绕序一致的三角面，精确合并完全重合点并验证拓扑；异常拓扑使用与 Mesh Checker 相同的 CGAL orient/repair polygon soup。关闭后不进行精确焊接。补片不进行属性插值。

## 性能

正常三角网格只将待补洞口和周围三圈顶点邻域交给 CGAL，使用相同的三角化、细化与 fairing 算法，再将补片并回其余表面。缓存清理后的几何、边界和点到面的邻接；只改 Fairing 或行勾选时复用，Input、有效 Selection 或修复设置变化时失效。非三角面、重复面、绕序冲突、非流形边和局部构建失败时回退完整 CGAL 流程。默认补全部时仍需为所有原端口生成补片；精细列表可只选择需要修复的小洞。

识别探针使用并行 VTK 边处理，异常拓扑回退 CGAL；只输出元数据。Refresh 始终强制重新识别，不受 Apply 拓扑缓存影响。

内部诊断：`FillExecutionPath`、`LocalFillFaces`、`FillPreparationRuns`。52 万面模型勾选单个小洞的性能和 C0/C1/C2 等价性测试见 `ParaViewPlugin/Testing/HoleFill/README.md`。

Server Manager 键保持 `UseSelection`、`EnableOpeningSelection`，默认都为 0。脚本默认 UpdatePipeline 即补全部；精细控制时设置 `EnableOpeningSelection=1`，更新后读取 OpeningInfo，再设置 OpeningStatus。内部 DetectOpeningsOnly 仅供只读识别。
