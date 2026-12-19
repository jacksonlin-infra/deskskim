# Contributing to DeskSkim

[简体中文](#参与贡献)

Bug reports, documentation fixes, and code are all welcome. Issues and pull requests can be written in English or Chinese.

## Report a bug

Search the [existing issues](https://github.com/jacksonlin-infra/deskskim/issues?q=is%3Aissue) first. A useful report includes:

- the DeskSkim version, from **Help → About**
- the operating system version of each computer, and which one is the controller
- what you did, what you expected, and what happened
- a diagnostic file, if you can: turn on **Settings → Diagnostics → Detailed logging**, reproduce the problem, export the file, and review it before you upload it

Report security problems through [SECURITY.md](SECURITY.md), not in a public issue.

## Change the code

Open an issue before you start on a large change, so that we can agree on the approach.

1. Build the project with the [build guide](docs/building.md).
2. Do not edit `upstream/deskflow/`. The build checks that it matches the pinned Deskflow source. Change product code in `src/`, and change Deskflow code through a patch in `src/fork/`.
3. Run the tests.

   ```sh
   DESKSKIM_QT=/path/to/Qt/6.9.3/<kit> tools/test_fork.sh
   ```

4. Say in the pull request which platforms you tested. Input, clipboard, and audio code behaves differently on each one.

The Omarchy window is a separate GTK program in `tools/omarchy/`. A change to the Qt interface usually needs the same change there.

## Submit a pull request

1. Fork the repository and create a branch from `main`.
2. Keep each pull request to one topic. Explain what changed and why, and link the issue if there is one.
3. Open the pull request against `main`. A maintainer reviews it and may ask for changes.
4. Once it is approved, a maintainer merges it. It ships in the next release.

## License of contributions

By contributing, you agree that your work is licensed under the same terms as the files you change. For most of the project that is GPL-2.0-only with the OpenSSL exception. See [NOTICE.md](NOTICE.md).

---

## 参与贡献

欢迎提交问题、文档修改和代码，中文或英文都可以。

**报告问题**：先搜索[已有问题](https://github.com/jacksonlin-infra/deskskim/issues?q=is%3Aissue)。请写明 DeskSkim 版本（「帮助 → 关于」）、每台电脑的系统版本、哪台是主控，以及操作步骤、预期和实际结果。可以在「设置 → 诊断」打开「详细日志」，重现后导出诊断文件，上传前先检查内容。安全问题请按 [SECURITY.md](SECURITY.md) 私下报告。

**修改代码**：较大的改动请先开 issue 讨论。按[构建指南](docs/building.zh-CN.md)构建。不要直接修改 `upstream/deskflow/`，构建时会校验它与固定的 Deskflow 源码一致；产品代码改 `src/`，对 Deskflow 的改动写成 `src/fork/` 里的补丁。提交前运行 `tools/test_fork.sh`，并在 PR 里说明测试过哪些平台。Omarchy 使用 `tools/omarchy/` 里独立的 GTK 窗口，改 Qt 界面时通常也要改那里。

**提交 PR**：Fork 本仓库，从 `main` 新建分支。每个 PR 只做一件事，写清改了什么、为什么改，有相关 issue 时附上链接。PR 提交到 `main` 后由维护者审查，可能会请你调整；通过后合并，随下一个版本发布。

**许可**：提交贡献即表示你同意按所改文件的现有许可证授权，大部分代码是 GPL-2.0-only 加 OpenSSL 例外，见 [NOTICE.md](NOTICE.md)。
