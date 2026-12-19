# 架构、硬件与源码基线

[首页](README.md) · [研发历程](DEVELOPMENT.md) · [实测](VERIFICATION.md) · [主机测试](docs/testing.md) · [后续工作](ROADMAP.md)

## 从一次开机看数据如何到达应用

```text
       A 槽 · NexusHyper OS4                  B 槽 · PixelOS
       metadata / 用户凭据 A                 metadata2 / 用户凭据 B
                   │                                    │
       独立 /data · F2FS                    独立 /data · F2FS
       文件加密 + 元数据加密                  文件加密 + 元数据加密
                   │                                    │
         multios-data-a                       multios-data-b
         thin ID 1 · 440 GiB                  thin ID 2 · 440 GiB
                   └──────────────┬─────────────────────┘
                        同一个 dm-thin 池
                 440 GiB 物理数据区 + 1 GiB 映射元数据
```

图中是交替启动的两条路径。选中的系统使用自己的数据卷。两个逻辑地址空间合计 880 GiB，背后可分配的数据区只有 440 GiB。普通应用通过各自的文件系统访问数据。此设计没有证明两个具有底层写权限的系统可以互相抵抗恶意操作。

**三种元数据要分开看。** A 的 Android metadata 和 B 的 metadata2 各自服务于对应系统，dm-thin 元数据则记录两个逻辑卷到物理块的映射。池中发生新的写入之后，旧映射快照可能与现有数据不匹配。仅有映射备份无法恢复文件内容。

## 实测硬件与几何

| 项目 | 双安卓验收使用的配置 |
| --- | --- |
| 真机数量 | 1 台国行 Xiaomi 15，代号 dada，Qualcomm SM8750，ARM64，512 GB 存储档 |
| 系统 A | NexusHyper 4.1.2，基于 HyperOS 4，包标签 OS4.0.0.22.XOCCNXM，Android 17 |
| 系统 B | Fastboot_PixelOS_dada-17.0-20261023-0709，Android 17 |
| 内核 | Android Common Kernel 6.6.118 系列，4 KiB 页，含本项目适配 |
| 数据池 | 440 GiB，450560 个 1 MiB chunk，每个 chunk 等于 2048 个 512 B 扇区 |
| 逻辑卷 | A、B 各 440 GiB，分别使用 F2FS，保留 FBE 与元数据加密 |
| 映射与保留 | dm-thin 元数据 1 GiB，cp3 的内部保留上限 8192 个 4 KiB 块，即 32 MiB |
| Android 元数据 | A 沿用 metadata，B 独立使用 64 MiB 的 metadata2 |
| 维护与切换 | 定制 TWRP，KernelSU WebUI 模块 1.0.2。B 侧记录的 KernelSU 管理器为 3.3.1，版本码 32680，LKM 模式 |

以上为样本配置。没有测过最低 RAM、其他容量档或其他机型。手机内存大小未取得可核实的验收值。下文虚拟机的 768 MiB 与手机 RAM 无关。具体分区起点、设备身份和已安装配置需在独立环境重新取得，不能照表创建分区。

## 源码阅读顺序

| 要回答的问题 | 源码 | 应当检查的行为 |
| --- | --- | --- |
| 谁选择下次启动的系统 | [控制器](MultiOS/slot_manager/ksu/lib/bootcontrol.sh) · [厂商适配](MultiOS/deployment/bootcontrol_countrycode.py) | 启动完成、当前槽、目标可启动性、快照状态和选槽结果读回。只接受对应版本的输入 |
| 怎样防止把对方当成备用空间 | [A 槽复用策略](MultiOS/deployment/stock_ab_reuse_policy.py) | 针对已识别的四处原厂调用。输入发生变化时拒绝变换 |
| 该挂哪个卷 | [系统配置](MultiOS/deployment/android_integration.py) · [启动入口](MultiOS/storage/native/production_activate_vendor_main.c) · [配置解析](MultiOS/recovery/native/thin_profile.c) | 核对磁盘身份、逻辑卷、配置和实际挂载来源。初装和既有卷走不同入口 |
| 什么时候才允许继续启动 | [激活事务](MultiOS/storage/native/activation_txn.c) · [既有卷激活](MultiOS/storage/native/existing_activation.c) · [就绪通知](MultiOS/startup/native/ready_notify.c) | 区分已创建映射、完成验证、已发布就绪信号和用户已解锁 |
| 两边用户 0 如何共存 | [元数据密钥策略](MultiOS/deployment/metadata_key_policy.py) · [GateKeeper](MultiOS/deployment/gatekeeper_isolation_policy.py) | 分别处理首次初始化全局清理和硬件用户命名空间冲突，保留密码验证。旧凭据迁移需要另行处理 |
| 什么决定应用看到的剩余空间 | [容量计算器](MultiOS/storage/native/shared_capacity.c) · [内核 statfs](BuildSystem/build_os4/patches/P16-0005-shared-pool-statfs.patch) · [框架变换](MultiOS/storage/android/patch_shared_capacity.py) | 区分独立计算器、内核运行路径和框架返回值，不重复扣除内部预留 |

内核从有效映射获取同一代的余量信息，对 F2FS 的可用块数取上限。框架在默认内部卷上将原有的 `getFreeBytes` 和 `getAllocatableBytes` 返回量限制到 `/data` 的可用量，外部卷沿原路径返回。报告余量不会为应用锁定物理块。真正的分配保护见 [ROADMAP](ROADMAP.md)。

`MultiOS/deployment` 里有些工具仍然只生成离线提案，另一些只处理早期单卷布局。其阻断条件适用于各自的工具。不能把它们拼成无人值守的整机安装流程。

## 构建与测试环境

| 用途 | 有记录的版本或参数 |
| --- | --- |
| 初始内核构建 | WSL 3.0.1，Ubuntu 24.04，Linux 6.18.40.1-microsoft-standard-WSL2，ext4 工作区 |
| 内核工具链 | [AOSP Clang](https://android.googlesource.com/platform/prebuilts/clang/host/linux-x86) r510928，18.0.0，Android 11368308 |
| Android 维护工具 | clang-r547379、Bionic、libc++、Expat、Boost 1.83 头文件、libaio 0.3.113 头文件 |
| 共享容量反馈实验 | QEMU system-aarch64，TCG，virt-8.2，GICv3，2 vCPU，768 MiB，Alpine minirootfs 3.21.9 aarch64。virt-8.2 是机器类型 |
| 框架适配 | [SharedCapacitySmali.java](MultiOS/storage/android/SharedCapacitySmali.java)，google-smali 与 dexlib2。两套原始 DEX 均为 039，适配器选 API 28 保持编码格式，与设备系统版本分开 |
| 本仓库离线复测 | Windows 10 x64，Python 3.11.5，Node.js 24.16.0，MinGW-w64 GCC 16.2.0，Git for Windows 2.54.0，Bash 5.3.9 |

### 源码版本锁定

下表的提交号取自实验时的源码记录，链接指向相应仓库。先在对应源码树中用 `git rev-parse HEAD` 核对版本。ACK 接口实现只提供回移参考，不能用它替换起始内核。TWRP 主体与设备树也要分别核对。

| 上游仓库 | 对照提交 |
| --- | --- |
| [AOSP Clang](https://android.googlesource.com/platform/prebuilts/clang/host/linux-x86) | `921f6da692b1ffc96a0daa7e741373f0089d40b0` |
| [Android Common Kernel](https://android.googlesource.com/kernel/common) | `f9c84f40b6ba6152b6f51daba0193c9564af4172` |
| [ACK 接口实现](https://android.googlesource.com/kernel/common) | `920c5aa20d712c9fd3c902d4ed04a0f0299e31e0` |
| [TWRP-Test](https://github.com/TWRP-Test/android_bootable_recovery) | `8a58fc3b586b8a908337fa87529cfbbb119ec7bb` |
| [YuKongA 的 SM8750 设备树](https://github.com/YuKongA/twrp_device_xiaomi_sm8750_thales) | `ba8dc259c86d8287f9260e5f393f0a4cf230f4e7` |
| [thin-provisioning-tools](https://github.com/jthornber/thin-provisioning-tools) | `d6d93c3157631b242a13a81d30f75453e576c55a` |

### 固定输入如何核对

下面的 SHA-256 均对应软件发布包、原始框架文件或开发工具，未附手机分区读回摘要。A 对照的是包内单个压缩文件，B 对照的是完整 ZIP。摘要用于判断是否与实验输入相同，不代表软件源真实性、签名验证或适配保证。

| 原始输入 | SHA-256 |
| --- | --- |
| A 4.1.2 包内 super.img.zst | `5f572241e365835902aab5786a1dd7ef0ff8928437b073c93f6c115f9c39118e` |
| B Fastboot ZIP | `384639676f12de104cc25c9efedec2e86f8dd712b240d7327e7b22a41adc1795` |
| A 原始 services.jar | `e67000c7f004e5590ba923511473ce1812f0470294c573c9c3eb2df7490c9015` |
| B 原始 services.jar | `fc7e4e96c4027f85fa1e5ab0f8c80dc43e82684dcd209efffb0c43d341801bae` |
| 当时提供 smali 库的 jadx-headless-mcp-0.7.1-all.jar | `6e5eacf500b64292bfb73c49797c1958f6ee44646e43e868039ae7feb573ff75` |

可用 Python 3.11 标准库逐个检查输入。以下示例只读当前目录的文件。

```python
import hashlib
from pathlib import Path

with Path("services.jar").open("rb") as stream:
    print(hashlib.file_digest(stream, "sha256").hexdigest())
```

## 上游项目与致谢

以下列出实际采用的组件、构建工具和参考实现。项目首页链接用于查阅源码，不能据此认定某个第三方安装包由上游官方发布。仓库内文件的许可和署名另见 [NOTICE](NOTICE)。

| 项目 | 在本工程中的用途与来源 |
| --- | --- |
| Xiaomi、NexusHyper、d2u8 与 [PixelOS](https://github.com/PixelOS-AOSP) 社区 | 小米 15 平台与系统基础，早期 A 侧整合包和后续 NexusHyper 适配，B 侧 PixelOS 构建。感谢 ROM 维护者。未分发 ROM 或厂商二进制 |
| [Linux](https://github.com/torvalds/linux)、[Device Mapper](https://docs.kernel.org/admin-guide/device-mapper/thin-provisioning.html)、[F2FS](https://docs.kernel.org/filesystems/f2fs.html) | 存储池和文件系统基础。感谢 LongPing Wei、Mikulas Patocka 等贡献者，[dm-thin 内联加密上游提交](https://github.com/torvalds/linux/commit/55a0fbd2ac3fe8f61a30ea697b2eb3034f6778c8)保留原始署名 |
| [Android Common Kernel](https://android.googlesource.com/kernel/common) | 初始标签 android15-6.6-2026-01_r1。P1、P10 另对照 [ACK 接口实现](https://android.googlesource.com/kernel/common)。[内核补丁顺序](docs/testing.md) |
| [AOSP](https://android.googlesource.com/) | [vold](https://android.googlesource.com/platform/system/vold/)、[框架](https://android.googlesource.com/platform/frameworks/base/)、GateKeeper、KeyMint、[BootControl](https://android.googlesource.com/platform/hardware/interfaces/+/android-16.0.0_r1/boot/)、Bionic、Soong、ADB、Fastboot、[AVB](https://android.googlesource.com/platform/external/avb/) 与 SELinux 策略工具 |
| [KernelSU](https://github.com/tiann/KernelSU) | 切换模块运行环境与 WebUI API。随库 SDK 为 kernelsu 3.3.0，与管理器和自研模块各有独立版本。[原件清单](MultiOS/slot_manager/ksu/third_party/sources.json) |
| [Team Win](https://twrp.me/)、[TWRP-Test](https://github.com/TWRP-Test/android_bootable_recovery)、[YuKongA 的 SM8750 设备树](https://github.com/YuKongA/twrp_device_xiaomi_sm8750_thales) | 恢复与冷态维护环境。设备树分支 twrp-16.0，构建依赖 [TWRP-Test manifest](https://github.com/TWRP-Test/platform_manifest_twrp_aosp)。独立适配的 Recovery 未随库发布 |
| [thin-provisioning-tools](https://github.com/jthornber/thin-provisioning-tools) | Joe Thornber 等维护，使用 v0.9.0 的 thin_check、thin_dump 和元数据工具。原工程额外的几何输出与 Android 构建适配未随库发布 |
| [google/smali](https://github.com/google/smali)、[JADX](https://github.com/skylot/jadx) | 框架 DEX 读取、局部变换与重新解析。历史工具包只用于提供库 API |
| [EROFS 工具](https://git.kernel.org/pub/scm/linux/kernel/git/xiang/erofs-utils.git/)、[e2fsprogs](https://github.com/tytso/e2fsprogs)、[f2fs-tools](https://git.kernel.org/pub/scm/linux/kernel/git/jaegeuk/f2fs-tools.git/)、[Zstandard](https://github.com/facebook/zstd) | 原工程离线镜像处理、文件系统检查与解压 |
| [QEMU](https://www.qemu.org/)、[Alpine Linux](https://alpinelinux.org/)、[WSL](https://github.com/microsoft/WSL)、[Ubuntu](https://ubuntu.com/) | 隔离实验与构建环境。感谢 LLVM、GCC、Python、Node.js、Git、Bash、Boost、Expat 和 libaio 等工具与基础库维护者 |

欢迎上游作者补充更准确的出处或版本信息。涉及第三方文件时请保留原有许可和署名。
