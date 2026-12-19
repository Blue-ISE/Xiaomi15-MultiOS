# 离线验证与集成边界

从仓库根目录运行。建议使用 Python 3.11 及以上、Node.js 22 及以上、Bash 和 GCC。Windows 的切换测试默认使用 Git for Windows 的 Bash。Linux 的原生测试还会用到 cc、标准开发头文件、Expat 和 GNU patch。

## 与 PR 自动检查一致的入口

在仓库根目录运行 `python -B -X utf8 Tests/host/run_ci.py --storage-protection`。此入口只选不需要真机和外部固件的用例，选中的测试缺失、跳过或失败都会使检查失败。Git 工作区还会检查是否跟踪了忽略规则匹配的文件、符号链接或子模块。源码压缩包没有 Git 索引，只执行测试部分。

GitHub 上的检查名为 `host-checks`。检查通过只表示这些用例通过。合并由维护者决定。完整测试集和最小复现集的范围与此入口不同。

## 按目标选择复现范围

| 想验证什么 | 建议入口 | 怎样判定 |
| --- | --- | --- |
| 无设备运行核心检查 | 下面四条命令 | 容量 13 项、控制器 10 项、框架 6 项、网页 4 项均通过，未跳过 |
| 模块能否打包 | 本文“可单独检查的部分” | 输出一个 ZIP 和 package.json，SDK、AIDL、许可证校验通过，无需安装 |
| 框架变换是否适配自己的文件 | 本文“可选的离线框架复核” | 核对固定输入、输出和重新解析结果，遇到不匹配时停止 |
| 内核和手机表现 | [架构与输入](../ARCHITECTURE.md)及[实测记录](../VERIFICATION.md) | 对照实现、参数、失败条件与历史结果。独立重建仍需外部资源 |

### 最小离线检查

```sh
python -B -X utf8 -m unittest discover -s Tests/host -p "test_shared_pool_capacity.py" -v
python -B -X utf8 -m unittest discover -s Tests/host -p "test_ksu_slot_switch.py" -v
python -B -X utf8 -m unittest discover -s Tests/host -p "test_android_shared_capacity_patch.py" -v
node --experimental-vm-modules Tests/host/test_ksu_switch_webui.cjs
```

容量检查会在临时目录编译真实 C 计算器。若显示 skipped，请确认 cc 或 gcc 在 PATH。控制器检查包含重复请求、过期页面、目标不可用和读回失败。Node 报告 SyntheticModule 不可用时，检查命令中的实验参数。

### 完整主机测试集

```sh
python -B -X utf8 -m unittest discover -s Tests/host -p "test_*.py"
node --experimental-vm-modules Tests/host/test_ksu_switch_webui.cjs
```

Python 测试包含合成 GPT、容量边界、错误输入、凭据隔离策略和模块封装检查。切换测试用模拟 BootControl 与重启函数，WebUI 测试使用 Node 的虚拟模块。无需连接手机。用 `-v` 查看 unittest 的具体跳过原因。

## 可单独检查的部分

```sh
python -B -X utf8 -m unittest discover -s Tests/host -p "test_shared_pool_capacity.py" -v
python -B -X utf8 MultiOS/slot_manager/build_ksu_module.py
```

第二条命令在 `out/ksu/` 生成模块 ZIP 和校验清单。脚本核对 SDK、AIDL 和许可文件的固定摘要。请保持 LF 换行。模块涉及真实启动槽，仅在已经完成适配的目标系统上才有意义。

## 外部输入与跳过项

- Linux 专用的挂载、设备映射、权限与原生调用测试会在其他系统跳过。部分测试另需特定运行权限或 `MULTIOS_GEOMETRY_PDATA_TOOLS` 指向匹配的工具。不要为消除跳过项在日用设备上提权。
- `local-fixtures/kernel/` 用于固定版本的内核源码片段，文件名和摘要约束见 `test_thin_metadata_checkpoint.py` 与 `test_thin_metadata_reserve.py`。
- `local-fixtures/startup/` 用于两个 fstab 和 vendor init 输入，`local-fixtures/gatekeeper/` 用于匹配版本的 gatekeeperd。缺少这些输入时跳过对应的原件测试。请勿提交这些文件。
- 服务框架的离线变换需要匹配的 services.jar、JDK，以及包含 google-smali 和 dexlib2 依赖的工具包。运行 `python MultiOS/storage/android/patch_shared_capacity.py --help` 查看输入及摘要参数。人工构造的测试片段无法验证完整系统镜像。

## 可选的离线框架复核

只在有权使用并核对过的输入上运行。准备 JDK 和可信来源的工具包，先检查 `java -version` 与 `javac -version`。以下示例针对[输入表](../ARCHITECTURE.md)中的 A 侧原件，按命令中的相对文件名放入本地忽略目录。输出目录须尚未创建。

```sh
python -B -X utf8 MultiOS/storage/android/patch_shared_capacity.py --source local-fixtures/a/services.jar --source-sha256 e67000c7f004e5590ba923511473ce1812f0470294c573c9c3eb2df7490c9015 --tool local-fixtures/tools/jadx-headless-mcp-0.7.1-all.jar --tool-sha256 6e5eacf500b64292bfb73c49797c1958f6ee44646e43e868039ae7feb573ff75 --output out/framework-a
```

复核 B 时同时更换输入路径、原件摘要和新输出目录。不要把未知输入现场计算出的摘要直接当作认可值。检查输出清单、未变更条目和目标类重新解析结果。缺少匹配工具或原件时，仅运行上面的合成测试。这次整理仓库没有重新装配真实 JAR。

## 集成基线

原工程初始内核基于 [Android Common Kernel 6.6.118](https://android.googlesource.com/kernel/common/+/f9c84f40b6ba6152b6f51daba0193c9564af4172)（`android15-6.6-2026-01_r1`），使用 Clang r510928。研发时采用以下顺序。

1. P1-0001 对齐厂商模块依赖的内核接口，P2-0001 引入上游 dm-thin 内联加密支持。
2. P10-0002 补齐 OS4 所需接口，直接接在 P2 后。已省略未采用的 P10-0001。P16-0001 涉及设备 SELinux 兼容性。此时原工程内核树版本为 `f58920dcb2da463141367310bcb61e8b4c28c147`，只用于标识适配基线。
3. P16-0002 至 0005 依次涉及元数据检查点、容量标识、保留量和 statfs。

文件名前缀沿用研发阶段编号。补丁依赖对应树的上下文，并非面向任意原版内核的完整构建序列。

Android 侧 Soong 文件按 `vendor/multios` 布局引用 `MultiOS/` 下的包。正常启动与维护入口分别选择。构建目标、产品配置、可信磁盘布局、匹配的 thin 工具、策略和厂商接口需要独立集成。保留的单卷布局工具仅用于对应阶段的离线检查。

仓库省略整套 ROM、厂商二进制、设备配置快照、私钥、虚拟机、镜像生成与刷写流程。通过主机测试只能验证各自覆盖的代码路径。
