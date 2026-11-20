# vtkSHYXPartitionedCollectionWslSimulation

把 Partitioned Dataset Collection 经 **VTK IOSS** 导出到 WSL、跑算、再读回。不在 Vascular 工具条。XML 默认 Work Directory 形如 `\\wsl.localhost\Ubuntu-24.04\home\shyx\Test`（开发机约定，按本机改）。

XML 默认值现与 C++ 构造器一致。在创建目录、写文件或启动任何进程之前，节点校验体拓扑、point/cell GlobalIds 和 side set 的 `element_side` 长度/引用范围。拒绝 `SHYXExodusCompatible=0` 的集合、未经规范化的 voxel、IOSS 不支持的体单元，以及缺失/非法的侧面引用，避免只导出部分体块。可先通过 **SHYX DataSet To Partitioned Collection**（默认开启 Require Exodus Compatibility）完成规范化。

`Run Script` 关闭后，WSL UNC 工作目录仍需 WSL 文件传输；它只关闭脚本执行。纯本地目录配合关闭脚本可做本地 Exodus 写出/读回。回归测试见 `../DataSetToPartitionedCollection/Testing/`，不启动 WSL 或外部仿真。

参数见同目录 `SHYXPartitionedCollectionWslSimulation.xml`。
