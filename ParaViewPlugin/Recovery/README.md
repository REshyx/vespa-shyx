# SHYX Recovery / 自动 checkpoint

`File → Recovery` 按修改时间从新到旧列出系统临时目录中的 `.pvsm`，点击即可载入；可用 **Auto-save checkpoint** 开关控制自动保存。

**Refresh** 后面的 **Clear** 一键删除该临时目录直属的全部 `.pvsm` 并刷新列表，包括手工状态文件和其它活动会话的 checkpoint。保留会话锁，不影响其它类型文件和子目录；删除失败的文件会在状态栏提示。Clear 取消本进程尚未执行的延迟保存，但不关闭自动保存，下一次管线改动仍会生成新 checkpoint。

每个 ParaView 进程只维护一个文件：`shyx_checkpoint_<UTC时间>_<PID>_<UUID>_<节点名>.pvsm`，例如 `shyx_checkpoint_20261120_083000_123_12345_<UUID>_Clip1.pvsm`。后缀取最近触发保存的管线节点在 Pipeline Browser 中的名字，支持中文、自定义名称；空格和文件名非法字符替换为 `_`，最多保留 64 个字符。载入状态后保存使用 `LoadedState` 后缀。后缀只是操作线索，文件仍包含整个管线、视图和已 Apply 的参数。

同一进程保存时更新节点后缀；先完整写好新文件，再移除旧名称，不创建历史快照。会话锁使用固定的时间/PID/UUID 身份，不随节点后缀变化；多开或重新启动的进程使用不同文件。菜单将当前进程的文件标为 **Current session checkpoint**。旧版无节点后缀的文件及 `shyx_checkpoint.pvsm` 仍可载入，并计入清理数量。

保存触发时机保持不变：管线源首次进入 MODIFIED、GUI 创建 source/filter/reader、Apply 成功后、载入状态后。状态保存的是已 Apply 的 checked 值。先生成完整临时文件，再通过禁止直接写入回退的 `QSaveFile` 原子替换；保存失败保留上一次文件。

**正常关闭 ParaView 时删除本进程的 checkpoint**，删除时仍持有会话锁；退出后不再触发自动保存。崩溃或强制结束时保留 checkpoint，供下次恢复。正常退出不会删除其它会话或手工保存的状态。

成功保存和正常退出时，还会按修改时间删除最旧的非活动自动 checkpoint，使总数最多为 **10**。每个活动进程持有自己的文件锁，自动清理不会删除其它运行中实例的 checkpoint；同时运行超过 10 个实例时允许暂时超过上限，实例退出后继续清理。崩溃遗留锁可被识别并清理。自动清理只处理符合自动命名规则的文件（包括旧版固定文件名）；手动 Clear 则清除目录中的全部 `.pvsm`。

这是纯客户端 Qt 工具，没有 Server Manager XML、Python 构造器或 VTK 模块。实现入口为 `pqSHYXCheckpointAutoStart` 与 `pqSHYXRecoveryAutoStart`；会话命名、文件锁和清理逻辑在 `pqSHYXCheckpointStore.h`。回归测试见 `../Testing/ImplementationFixes/README.md` 的 `ClientCheckpointSessions`。
