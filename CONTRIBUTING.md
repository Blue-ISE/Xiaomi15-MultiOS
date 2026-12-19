# 如何参与 Xiaomi15-MultiOS

欢迎提交可重复的失败用例、容量保护改进、文档勘误和新机型适配报告。第一次参与可以从[复现指南](docs/testing.md)里的四条最小检查开始，无需手机。

**外部贡献者请在自己的 Fork 里创建分支，再向本项目提交 Pull Request（PR）。** 维护者决定是否合并。提出建议、提交 PR 或自动检查通过都不会自动改动上游分支。

## 先选合适的入口

| 你想做什么 | 建议入口 | PR 目标 |
| --- | --- | --- |
| 报告可重复的错误 | 故障报告，注明版本、复现步骤、预期和实际结果 | 通用修复选 `main` |
| 改正文档、补充通用测试、完善切换逻辑 | 可直接提交范围清晰的 PR | `main` |
| 改进池满处理、分配边界、回收或异步增长 | 说明旧行为、失败样本和新检查 | `main` |
| 适配新机型或 ROM | 机型适配表，先写清与 dada 的差异和现有证据 | 通用部分选 `main`，实验性存储改动单独提 PR |
| 讨论新设计 | 功能建议，说明使用场景与验收条件 | 讨论后向 `main` 提交 |
| 发现可能泄露数据、破坏隔离或引发安全问题的缺陷 | 依照 [SECURITY.md](SECURITY.md) 私下报告 | 不在公开 PR 中披露细节 |

## 在自己的 Fork 开发

1. 在 GitHub 上 Fork 本仓库。容量保护和其他改动都以 `main` 为目标。
2. 克隆自己的 Fork，把原仓库设为 `upstream`。将示例中的 Fork 地址替换为自己的仓库地址。已有本地副本时从获取上游更新开始。
3. 从目标分支新建工作分支。确保 `origin` 指向自己的 Fork。只添加本次改动的文件。
4. 推送到自己的 Fork，创建 PR，确认页面上的目标仓库和目标分支。仍在实验时可用 Draft PR。

```sh
git clone <你的-Fork-地址> Xiaomi15-MultiOS
cd Xiaomi15-MultiOS
git remote add upstream https://github.com/Blue-ISE/Xiaomi15-MultiOS.git
git fetch upstream
git switch -c fix/capacity-report upstream/main
git remote -v
```

下例假设这次只修改了中文文档。

```sh
git add -- VERIFICATION.md
git diff --cached --check
git diff --cached
git commit -m "补充容量观察的复现条件"
git push -u origin HEAD
```

## 检查与证据

在仓库根目录使用 Python 3.11 及以上、GCC、Bash 和 Node.js 22 及以上运行本地检查。Windows 需要 Git for Windows 的 Bash。

以下命令与主分支的自动检查一致，包含容量保护用例。必测用例缺失或跳过会导致检查失败。

```sh
python -B -X utf8 Tests/host/run_ci.py --storage-protection
```

- **修复缺陷**时写清能触发原问题的最小输入，尽可能附回归测试。说明修改前后的观察结果，保留失败记录。
- **修改启动、存储或凭据逻辑**时写明涉及的槽位、失败时如何处理、数据风险、如何验证另一侧未受影响。不要为通过测试而移除身份、边界、完整性或认证检查。
- 分开报告主机、普通文件虚拟机、真机结果。真实桌面要能显示并操作。没有测试的项目直接写“未测试”。不要求贡献者刷机或做真机写满测试。
- 仅提交可分享的源码和必要样本。提交前检查差异、提交者邮箱和截图。设备序列号、账户、启动标识、分区表、日志原件、凭据、固件、虚拟磁盘和构建缓存请留在本地。
- 引入第三方代码时注明出处、版本、适用许可并保留原署名。使用 AI 辅助时也请自己核对来源、改动及测试结论。许可范围见 [NOTICE](NOTICE)。

## 审核

维护者检查变更、测试和数据风险，可以请求修改、接受或关闭 PR。外部 PR 的 GitHub Actions 可能需要维护者先批准运行。批准运行检查与批准合并是两个独立动作。若改动涉及工作流或测试入口，请在 PR 描述中单独说明。
