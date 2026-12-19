# Xiaomi15-MultiOS

> **容量保护实验** · [补丁说明、验证进度与复现方法](docs/storage-protection.md) · 异步扩容仍在实验阶段，尚未完成整机验证。

在一台小米 15（`dada`）上，让澎湃 OS 4 和 PixelOS 各自启动、各自解锁，按需使用同一块存储的剩余空间。

如果今天在澎湃里装了一个大游戏，明天切到 PixelOS，它应该看到少掉的可用空间，却不应该看到游戏存档。这里共享的是物理容量。两边各有自己的 `/data`、文件系统和用户凭据。

**本仓库提供核心源码，无法直接刷机。** 存储池耗尽仍可能引发 I/O 错误和文件系统损坏。切换模块依赖已经适配好的两套系统，单独安装无法创建双系统。不要在存有唯一一份数据的设备上实验。

[English](README_EN.md) · [研发历程](DEVELOPMENT.md) · [真机实测](VERIFICATION.md) · [架构、环境与致谢](ARCHITECTURE.md) · [复现指南](docs/testing.md) · [后续计划](ROADMAP.md)

## 哪些做过真机验证

| 范围 | 结果 |
| --- | --- |
| 两边互相影响启动 | 早期在真机上两个方向都实际出现过。现有证据不足以把两次失败归为完全相同的原因。 |
| A 为澎湃，B 为 PixelOS | 双安卓验收阶段，真机可以双向切换，两边各自用密码解锁进入桌面。 |
| 共享剩余容量 | 真机验收覆盖容量反馈。可见空间会随共享池变化，显示值无法保证后续写入一定成功。 |
| 写满时安全拒绝、在线扩容及回收 | 仍在研究。未完成真机验收。 |

实验中曾分别重建 A 和 B 的数据环境，最终验收不代表可以无损迁移已有数据。上述记录来自原工程阶段验收。本仓库抽取后只做了主机检查。没有验证其他机型、任意 ROM 版本或 OTA 升级兼容性。

## 从哪里读起

```text
澎湃 OS 4（A） → 独立 F2FS → thin A ─┐
                                      ├─ 共用 dm-thin 池 → 物理存储
PixelOS  （B） → 独立 F2FS → thin B ─┘
```

1. [槽位保护](MultiOS/deployment/stock_ab_reuse_policy.py)处理原厂系统对备用槽的复用。[元数据密钥策略](MultiOS/deployment/metadata_key_policy.py)和 [GateKeeper 适配](MultiOS/deployment/gatekeeper_isolation_policy.py)分别处理全局清理与用户编号冲突，保留正常认证。
2. [启动组件](MultiOS/startup)和[存储核心](MultiOS/storage/native)校验配置、磁盘身份和映射关系，激活当前系统的数据卷。启动就绪信号与挂载顺序有关。
3. [共享容量计算](MultiOS/storage/native/shared_capacity.c)同时考虑文件系统空闲、池数据余量、元数据余量与保留空间。[内核补丁](BuildSystem/build_os4/patches)和 [Android 框架适配](MultiOS/storage/android)负责相应层的可用空间反馈。
4. [KernelSU 切换模块](MultiOS/slot_manager/ksu)检查启动状态、目标槽和 OTA 快照状态，用户确认后经 BootControl 选槽并回读结果。

## 版本和验证

- 双安卓核心代码来自原工程验收节点 `243f967d`，保留目录结构，独立建库。该编号用于溯源，当前仓库不含旧提交历史。
- `main` 同时收录容量保护实验。P16-0006 至 0008 研究分配前的物理空间保证，未纳入上述真机验收。
- [主机验证与外部依赖](docs/testing.md)列出可独立执行的命令、测试边界和源码基线。

## 参与开发

欢迎提交复现用例、改进建议和机型适配记录。请从自己的 Fork 提交 PR，由维护者审核和合并。所有改动均面向 `main`。详见[贡献指南](CONTRIBUTING.md)。

涉及数据泄露、凭据或隔离问题时，请按[安全报告指南](SECURITY.md)私下联系。请勿公开设备标识、原始日志、密钥或镜像。

## 署名与许可

项目发起人及维护者 [@Blue-ISE](https://github.com/Blue-ISE) · [项目主页](https://github.com/Blue-ISE/Xiaomi15-MultiOS) · [署名与联系](AUTHORS.md)

Copyright 2026 Xiaomi15-MultiOS Contributors

原创用户空间代码和工具采用 [Apache-2.0](LICENSE)。Linux 内核补丁及相应 GPL 测试采用 [GPL-2.0-only](LICENSES/GPL-2.0-only.txt)。第三方文件保留原许可。详见 [NOTICE](NOTICE) 和[上游清单](MultiOS/slot_manager/ksu/third_party/NOTICE.md)。

感谢 Linux、Android Open Source Project、KernelSU、PixelOS 及设备适配社区的贡献。
