# 发布流程（tag 驱动，CI 执行）

> 正常发版：改版本号 → 提交 → `git tag` → `git push` tag，CI 自动编译两个架构、出两个安装包、建 Release。
> 下文 §1/§2 是**本地预检与兜底**（CI 不可用时手工发版用）。CI 形态见 [ADR-0011](adr/0011-ci-on-windows-runners.md)。

## 0b. 发版（现在的方式）

```bat
:: 1) 只改 src/version.h（MAJOR/MINOR/PATCH/BUILD + STRING/FULL 自洽）
powershell -ExecutionPolicy Bypass -File tools\sync-version.ps1        :: 写进 .iss
powershell -ExecutionPolicy Bypass -File tools\sync-version.ps1 -Check  :: 确认无漂移

:: 2) 本地预检（可选但推荐）：两个架构编一次、出两个包
tools\build.cmd Release --clean
tools\build.cmd Release arm64
tools\pack.cmd x64
tools\pack.cmd arm64

:: 3) 提交 + 打 tag + 推 tag（tag 就是发版按钮）
git add -A && git commit -m "版本 <ver>"
git push origin main
git tag -a v<ver> -m "v<ver>"
git push origin v<ver>
```

CI 之后会：`build (x64)` + `build (arm64)` → `package`（两个安装包 + `SHA256SUMS.txt`）→
`release`（`softprops/action-gh-release` 建 Release，带 `--generate-notes` 自动生成说明）。

验收一句话：`gh release download v<ver>` 后 `sha256sum -c SHA256SUMS.txt` 两个包都 `OK`，
且 `release` 里恰好三个资产（两个 exe + 校验和）。

**手工兜底**：CI 不可用时按 §1 → §2 走原流程（本地产包、手工上传）。

## 0c. 代码签名（不做）

已决（2026-12-21）：项目不做产品化，**不做代码签名**，发版保持无签名；开机首次右键延迟（智能应用控制
SAC 云信誉查询）**仅记录**，不做预热/自启动，见 [limitations/first-launch-delay.md](limitations/first-launch-delay.md)。
顺序：`tools\pack.cmd x64` 直接出 `out\dist\apk-shell-ext-setup-<ver>-x64.exe`，未经签名步骤。

## 0. 版本号只有一个来源

`src/version.h`：

```c
#define APKSX_VERSION_MAJOR 1
#define APKSX_VERSION_MINOR 0
#define APKSX_VERSION_PATCH 0
#define APKSX_VERSION_BUILD 0
#define APKSX_VERSION_STRING "1.0.0"      // 必须是 MAJOR.MINOR.PATCH
#define APKSX_VERSION_FULL   "1.0.0.0"    // 必须是 MAJOR.MINOR.PATCH.BUILD
```

派生关系：

| 用到的地方 | 怎么拿到 |
| --- | --- |
| 三个二进制的 VERSIONINFO | 编译时从 `version.h` 取（`src/*/*.rc`） |
| 安装器 `AppVersion` / `DisplayVersion` | `tools\sync-version.ps1` 写进 `installer\apk-shell-ext.iss` |
| 安装包文件名 | `.iss` 的 `OutputBaseFilename=apk-shell-ext-setup-{#AppVersion}-{#ArchName}`（按架构分包，见 [ADR-0010](adr/0010-arch-specific-builds-and-installers.md)） |

改版本就只改 `version.h` 一处，然后：

```bat
powershell -ExecutionPolicy Bypass -File tools\sync-version.ps1 -Check   :: 只看有没有漂
powershell -ExecutionPolicy Bypass -File tools\sync-version.ps1          :: 同步（pack.cmd 会自动做）
```

## 1. 发版检查单（本地预检 / 手工兜底）

1. **改版本号**：`src/version.h`（三个数字 + `STRING` / `FULL` 一起改）。
2. **构建（两个架构）**：`tools\build.cmd Release --clean`，再 `tools\build.cmd Release arm64`；
   确认没有警告（编译选项是 `/W4 /WX`，有警告就编不过）。产物分别是 `out\x64` 与 `out\arm64`，
   PE 机器码应为 `0x8664` / `0xAA64`（`dumpbin /headers` 或 `link /dump /headers`）。
3. **打包（两个架构）**：`tools\pack.cmd` 与 `tools\pack.cmd arm64`（内部都会先 `sync-version.ps1`）→
   `out\dist\apk-shell-ext-setup-<ver>-x64.exe` / `…-arm64.exe`。
4. **本机 smoke**（约 5 分钟，只能验本机架构那个包；另一个包至少要验"能启动 + 架构守卫拦不拦"）：
   - 装：双击或 `/VERYSILENT`；控制面板能看到条目、图标与发布者正常；
   - 大图标视图出缩略图；小图标视图是格式图标；右键属性出「安装包信息」且数字对得上 `aapt2 dump badging`；
   - `apkinfo --features` 显示 `thumb/icon/prop` 全开；`--features icon=off` 后图标回落到系统图标，再 `on` 恢复；
   - 卸：设置里卸载，`%LOCALAPPDATA%\Programs\apk-shell-ext` 与注册表值都不留。
5. **自动化验收**：

   ```bat
   powershell -File tools\verify-install.ps1 -Phase snapshot -Path a.txt
   out\dist\apk-shell-ext-setup-<ver>.exe /VERYSILENT /SUPPRESSMSGBOXES /NORESTART
   powershell -File tools\verify-install.ps1 -Phase check -State installed
   "%LOCALAPPDATA%\Programs\apk-shell-ext\unins000.exe" /VERYSILENT /SUPPRESSMSGBOXES
   powershell -File tools\verify-install.ps1 -Phase check -State removed
   powershell -File tools\verify-install.ps1 -Phase snapshot -Path b.txt
   powershell -File tools\verify-install.ps1 -Phase diff -A a.txt -B b.txt
   ```

   最后一行必须输出 `identical (zero residue)`。
6. **换一台没装过的机器/用户再装一次**（可选但推荐，尤其是改过 `.iss` 的版本）。
7. **记录**：在 [verification.md](verification.md) 追加一条记录；有行为变化就同步
   [install.md](install.md) / [architecture.md](architecture.md) / ADR。
8. **提交**：`git add -A && git commit`，然后打 tag：`git tag -a v1.0.0 -m "v1.0.0" && git push --tags`。
9. **发 Release**（下面两种方式，任选）。

## 2. 上传 Release（手工兜底；正常发版由 CI 完成）

先算校验和（写进 Release 说明）：

```bat
powershell -NoProfile -Command "Get-ChildItem out\dist\apk-shell-ext-setup-<ver>-*.exe | Get-FileHash -Algorithm SHA256 | Format-List"
```

**方式 A：网页**——GitHub → Releases → *Draft a new release* → 选 tag → 标题 `v1.0.0` →
粘贴下面的模板 → 拖入 `apk-shell-ext-setup-1.0.0.exe` → Publish。

**方式 B：gh CLI**

```bat
gh release create v1.0.0 out\dist\apk-shell-ext-setup-1.0.0-x64.exe out\dist\apk-shell-ext-setup-1.0.0-arm64.exe ^
   --title "v1.0.0" --notes-file notes.md
```

上传清单（**两个安装包，按架构各一个**）：

| 传 | 不传 |
| --- | --- |
| `apk-shell-ext-setup-<ver>-x64.exe` | `out\<arch>\*.dll/exe`（未打包的二进制） |
| `apk-shell-ext-setup-<ver>-arm64.exe` | 测试夹具 `tests\fixtures\**` |
| （可选）`SHA256SUMS.txt` | 日志、`build\`、`out\` 里的其余东西 |

## 3. Release notes 模板

```markdown
Windows 资源管理器扩展：让 .apk / .xapk / .hap 显示应用自己的图标，并在属性里多一页安装包信息。

## 安装
下载下面的 `apk-shell-ext-setup-x.y.z.exe`，双击即可（默认按当前用户安装，不弹 UAC；
勾"为所有用户安装"才需要管理员权限）。要求 Windows 10 1809+ / Windows 11，64 位。

## 本版变化
- …

## 已知问题
- 安装包没有代码签名（发版保持未签名），SmartScreen 会提示"未知发布者"，点"更多信息 → 仍要运行"。
- 开机后第一次右键属性可能晚数秒（Windows 智能应用控制云信誉查询，与扩展解析无关）。
- `.apk/.xapk/.hap` 没有默认打开方式，右键属性时偶尔会闪过系统的"选择一个应用以打开文件"，
  与本扩展无关。

SHA-256（apk-shell-ext-setup-x.y.z.exe）：
`<粘贴校验和>`
```

## 4. 仓库地址

仓库已公开：**https://github.com/MWTJC/apk-shell-ext**（默认分支 `main`）。
README 里的下载链接写的是 `https://github.com/mwtjc/apk-shell-ext/releases`——大小写不敏感，能用；
若要改成一致，只改 README 顶部那一处（没有别处引用）。

首个 release：`v1.0.0`（2026-11-05），产物 `apk-shell-ext-setup-1.0.0.exe`，2,176,005 字节。

## 5. 从命令行发版时的坑

`gh` 能用不代表一路顺，这三条都是实测踩过的：

- **`git push` 中途 `send-pack: unexpected disconnect while reading sideband packet`**：
  多半是 HTTP/2 被代理/中间设备打断。`git config http.version HTTP/1.1` 后重推即成功
  （必要时再加 `http.postBuffer`）。只影响本仓库，不写进全局配置。
- **`gh` 报 `failed to run git: fork/exec …Access is denied`**：它按 PATH 找 `git`，
  拿到别的 `git`（比如某个打包环境自带的）就会失败。把系统 Git 的目录前置即可：
  `set PATH=C:\Program Files\Git\cmd;%PATH%`。
- **`gh` 直连 API 报 `TLS handshake timeout` 而 `curl` 正常**：给 `gh` 加 `https_proxy`
  环境变量；`git push` 同理（`http.proxy` 或环境变量）。

发布后**必须回读**：`gh release view <tag> --json assets` 看 `state=uploaded`，
再把产物下载回来比对 SHA-256——"命令返回 0"不等于"字节对得上"。本次实测下载件与本地产物
哈希一致（`A2095345…66AD0C`）。

## 6. 以后什么时候值得上 CI

- 若将来做**代码签名**（2026-12-21 已决本阶段不做，见 [limitations/first-launch-delay.md](limitations/first-launch-delay.md)）；
- 需要**多机/多版本 Windows** 的回归（现在只有一台真机跑验收）；
- 发布频率高到"每次手工打包"成负担。

在那之前，`tools\build.cmd` + `tools\pack.cmd` + 本文的检查单就够了。
