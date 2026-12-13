# ADR-0012 · 属性页两处注册：扩展名键 + `SystemFileAssociations`

- 状态：**已采纳**（2026-12-13）
- 日期：2026-12-13
- 相关：[architecture.md §2.2/§4](../architecture.md)、[install.md](../install.md)、
  [verification.md §31 R-0023](../verification.md)、[ADR-0002](0002-lazy-metadata-and-banned-handlers.md)、
  [ADR-0008](0008-feature-toggles-and-upgrade-policy.md)

## 上下文

属性页 handler 一直只注册在 `HKCR\.<ext>\shellex\PropertySheetHandlers\ApkInfo`（按扩展名、不挂 `*`，
ADR-0002）。这个位置**只在文件类型没有 ProgID 时生效**：Explorer 解析属性页时先取扩展名默认值指向的
ProgID，再去 `HKCR\<ProgID>\shellex\PropertySheetHandlers` 找 handler，扩展名键上的那一处就不看了。

`.apk/.xapk/.apks/.apkm/.hap` 在干净系统上确实没有 ProgID（也就没有默认打开方式），所以 M3 到 1.0.3 一直
是好的——`verification.md §R-0009` 那句"注册表只需要 `HKCR\.apk\shellex\PropertySheetHandlers\ApkInfo`"
正是在这个前提下得出的。但只要用户（或某个 APK 工具）给 `.apk` 指定了"默认打开方式"，扩展名默认值就变成
ProgID（本机实测 `apk_auto_file`，由 `apk_helper.exe` 建立），页面**静默消失**：不报错、事件日志无记录、
图标与缩略图看不出异常（`DefaultIcon` 会回退到扩展名键，静态图标仍然在）。

更糟的是 1.0.3 的 FAQ 写着"想彻底不出现［选择一个应用］框，就给这些类型指定一个默认应用"——正好踩中。

## 决策

**保留**扩展名键注册，五个扩展名各**再注册一处**：

```
HKCR\SystemFileAssociations\.<ext>\shellex\PropertySheetHandlers\ApkInfo = {A7C4E1B0-5E8D-4C3A-9F2B-6D1C8E4A7B02}
```

1. 两处都写，安装期**不判断**用户有没有设默认应用，也**不跟踪** ProgID 变化（仍然不碰文件关联）。
2. 卸载时两处都撤；父级空壳键用"标记值 + `uninsdeletekeyifempty`"清掉，且这些条目必须登记在
   所有有值条目**之前**（Inno 卸载按条目反序执行，详见修订段）。
3. `apkinfo --status` 报 `属性页注册：扩展名键 x/5 · SystemFileAssociations x/5`；某类型有 ProgID
   而缺 SFAssoc 时直接告警。这类失效是静默的，必须能从命令行看见。

## 后果

**正面**

- 设了默认打开方式之后属性页照样出现（本机 A/B：加键前无此页 → 加键后有页）。
- 没有违反 architecture.md §4：不写 ProgID、不改 `.apk` 的默认值、不需要知道用户装的是哪个 APK 工具。
- 两处同时注册**不会出两页**：无 ProgID 的 `.apkt` 上双注册实测只有一页（系统按 CLSID 去重）。

**负面**

- 注册面从 5 个值变成 10 个值，卸载回滚、`--status`、`tools\verify-install.ps1` 都要覆盖两处。
- `SystemFileAssociations` 是全局共享树，写它比写扩展名键更"显眼"（安全软件可能更敏感）；但只有一个
  CLSID 值，卸载即撤，也不会影响别人的 handler。
- "SFAssoc 与 ProgID 并存、且两者去重"是**实测**结论，不是官方文档的承诺，换 Windows 大版本要复验。

## 替代方案

| 方案 | 否决原因 |
| --- | --- |
| 动态跟随 ProgID：安装时/关联变更时枚举 `.ext` 的实际 ProgID 逐个写 `shellex` | 用户每换一次默认应用就得重写，要挂关联变更自愈；失败模式多、回滚难，而且真的碰到"打开方式" |
| 自己注册一个 ProgID 并把扩展名指过去 | 直接违反 architecture.md §4，还会抢用户的打开方式 |
| 只留扩展名键，文档里写明"设了默认打开方式就没有属性页" | 把 `.apk` 关联给某个安装器是最常见的动作之一，等于交付一个"随机消失"的功能 |
| 只写 SFAssoc、删掉扩展名键 | 没有收益，且失去"类型无 ProgID"这条主路径上的既有验证 |

## 修订段

### 2026-12-13 · 卸载空壳键（标记值法）

Inno 的 `uninsdeletekeyifempty` **只对"写过值的条目"生效**：纯建键的条目在卸载时不参与删除。所以
1.0.3 及更早版本卸载后会留下 `.<ext>\shellex\PropertySheetHandlers` 这类空键（两处注册后变成 10 条）。
现在给每层父键写一个标记值 `apk-shell-ext = 1`（`uninsdeletevalue uninsdeletekeyifempty`），并把这些条目
排到所有有值条目之前——卸载按条目反序执行，父键最后才检查是否为空。

本机实测（`[实测]`）：干净基线 → 安装 → 卸载，10 条探针全 `ABSENT`；把这块挪到有值条目之后，10 条全留。

## 修订条件

1. Windows 大版本升级后重跑 `verification.md §31` 的三条：有 ProgID 时有页、无 ProgID 时只有一页、
   卸载后两处都不留键。
2. 若某个 build 上两处 handler 不再去重（出现两页），改为"检测到 ProgID 时只写 ProgID 一处"，并同步
   改 `--status` 的判据。
3. 若 `SystemFileAssociations` 被安全软件拦写，安装器要能降级：报一条警告、保留扩展名键，不让安装失败。
