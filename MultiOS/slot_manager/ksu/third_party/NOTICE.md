# 固定上游来源

- `webroot/kernelsu.js`：KernelSU 官方 npm 包 `kernelsu@3.3.0` 的 `package/index.js`，未修改；Apache-2.0。
- `IBootControl.aidl`：AOSP `platform/hardware/interfaces`、`android-16.0.0_r1` 标签的 boot AIDL v1 冻结接口，未修改；Apache-2.0。事务顺序（FIRST_CALL_TRANSACTION=1）用于 Android 自带 `service`，并非自行定义的 Binder 协议。
- `LICENSE.Apache-2.0`：上述文件适用的 Apache License 2.0。

具体来源与内容 SHA-256 见 `sources.json`。包内 SDK 完全本地加载，运行期间无需网络。
