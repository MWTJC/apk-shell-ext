# APK 图标定位：特例与已知局限

> 对象：`src/core/apk_icon.cpp` 的 `LocateIconInZip`（缩略图 `ReadPackageIcon` 与 worker `ScanApkZip` 共用同一条路径）。
> 结论：2026-12-21 已修掉「资源路径被混淆成 `r/` 后候选全丢」与「只有 adaptive XML 时只靠同名光栅」；§2 的 B1–B10 **只记录不排期**，等真实样本触发再动。

## 1. 已覆盖的形态（对照用）

| 形态 | 例子 / 证据 | 处理 |
| --- | --- | --- |
| AndResGuard / MT·NP 资源混淆：`res/x/y.png` → `r/<短目录>/<短名>` | `qq.apk`（38,906 / 40,231 条目在 `r/`，`res/` 为 0）、`wechat.apk` `r/an/a.png` `[实测]`；AndResGuard README、MT 管理器手册 `[上游]` | arsc 候选不过前缀白名单（只按条目名找）；夹具 `f_obfuscated.apk` |
| 保留 `res/`、文件名缩短：`res/xC.webp` | `qwxds-1.6.1.apk`（R-0004）`[实测]` | 同上 |
| aapt2 `--shorten-resource-paths`：`res/mipmap-xhdpi-v4/ic_launcher.png` → `res/FS.png` | 本机 aapt2 36.0.0 实测 `[实测]`；Chromium 官方构建开此开关 `[上游]` | 仍以 `res/` 开头；密度只能靠 arsc 配置（已是） |
| 只有 `mipmap-anydpi-v26/*.xml`（adaptive，无同名光栅） | kkguo/apkshellext 已知 issue「Apk which only has adaptive-icon is not support」`[上游]`；夹具 `f_adaptive_only.apk` `[实测]` | 读 XML 图层 `android:drawable`(0x01010199) / `android:src`(0x01010119) 回 arsc 解光栅，`<foreground>` 优先 |
| `<layer-list>` / `<bitmap>` 包裹的图标 | androidbinary `apk/layer_list.go` `[上游]` | 同一路 XML 引用解析（不做多层合成） |
| `--collapse-resource-names`、`--enable-sparse-encoding` / offset16、`typeIdOffset` | aapt2 文档 `[上游]`；`arsc.cpp` 有 sparse/offset16 分支；R-0004 `[实测]` | 按资源 ID 解析，不依赖资源名 |
| 容器根 `icon.png`（xapk/apkm）、manifest 字面路径、`@ref` 链（≤ 4 层）、按字节 ordinal 比条目名 | `package.cpp`、`apk_icon.cpp` `[实测]` | 已有 |

## 2. 未处理特例（B 表）

> 不排优先级；触发条件统一是「有人拿真实样本撞上」。参考实现多为 Go 库 [androidbinary](https://github.com/chenhuifeng/androidbinary)（v2.0.7）与 [ApkShellext2-Plus](https://github.com/MaterDawn/ApkShellext2-Plus)。

### B1 纯矢量图标（vector drawable）

- **现象**：`android:icon` 最终是 `<vector>` 路径（或 adaptive 只有矢量 foreground + 颜色背景），包里没有任何可解码的光栅。
- **现状**：`ResolveXmlIconRefs` 解不到字符串路径候选 → 同名光栅也找不到 → 报「只有 adaptive icon（M1 不支持合成）」，Explorer 回落类型图标。
- **可选做法**：解析 `<vector>` 的 `pathData` 渲染（androidbinary 是转 SVG 再 rasterize）；或只认 adaptive 里带光栅的 `foreground` / `monochrome` 变体。
- **代价**：大——要引入矢量渲染或自写路径填充，且与 [ADR-0004](../adr/0004-stack-and-dependency-boundary.md)（解码只用系统库）冲突，需先开 ADR。
- **来源**：androidbinary `apk/svg_render.go`、`apk/adaptive_icon.go` `[上游]`。

### B2 图标只在 activity / activity-alias，或只有 `android:roundIcon`

- **现象**：`<application>` 没有 `android:icon`，只有 `roundIcon`（0x0101052C），或图标写在首个 activity / launcher activity-alias 上。
- **现状**：`ParseManifestElements` 只读 `<application>` 的 `android:icon`，直接判「应用未声明 android:icon」。
- **可选做法**：application icon 缺失/不可解时退 `roundIcon` → 首个 activity 的 `android:icon`；`ManifestInfo` 加 fallback 字段即可。
- **代价**：小（解析器本来就在遍历全部元素）。
- **来源**：androidbinary `apk/apk.go` `Icon()` 退 `Activities[0].Icon` `[上游]`。

### B3 `android:icon` 指向 framework 资源（`@android:drawable/…`，0x01xxxxxx）

- **现象**：icon 引用包外资源，常见 `@android:drawable/sym_def_app_icon`。
- **现状**：app 的 `resources.arsc` 里没有 0x01 包 → 候选为空 → 启发式或失败。
- **可选做法**：识别 `pkg id != 0x7f` 时直接跳过 arsc 按「无可用图标」处理，别在包里乱猜。
- **代价**：小。
- **来源**：aapt2 badging 输出里 `@android:` 形式 `[上游]`。

### B4 icon 资源值不是文件路径（`<shape>` / 颜色 / `@null`）

- **现状**：`CollectIconCandidates` 只收 `TYPE_STRING`，非路径值没有候选 → 启发式或失败。
- **可选做法**：`<shape>`/颜色只能画占位（纯色圆角），价值低；可只把失败原因写清楚（当前文案是「未找到可用的 launcher 图标」）。
- **代价**：小～中（占位图长什么样属产品决策）。
- **来源**：androidbinary `apk/shape_render.go`、`apk/xml_color.go` `[上游]`。

### B5 图标在 split APK（`split_config.xxhdpi.apk` 等）

- **现象**：base 的 arsc 里有 ID，但实际文件在密度 split 里；`.apks/.xapk/.apkm` 只解 base 时出不了图。
- **现状**：v1 明确只读 base（`docs/formats.md` §2）；base 无图时退容器根 `icon.png`。
- **可选做法**：把各 split 的 arsc 与 zip 一起查（androidbinary `split_apk.go` 会并读全部 split 的表）。
- **代价**：中（要改容器解析与缓存键语义）。
- **来源**：androidbinary `apk/split_apk.go` `[上游]`；ApkShellext2-Plus「Split APKs: Graceful fallback」`[上游]`。

### B6 deflated 且 > 8 MB 的 `resources.arsc`

- **现状**：流式读要求 Stored；deflate 大表跳过 → 混淆包（无 `res/` 前缀）启发式也救不回。AndResGuard `use7zip` 重打包可能压 arsc `[上游]`。
- **可选做法**：可重定位的流式解压，或解压到内存上限内再解析。
- **代价**：中；**已有编号 TD-002**（见 [roadmap.md §5](../roadmap.md)），此处只做交叉引用，不重复登记。

### B7 `res/` 下的诱饵文件 / 同名图

- **现象**：apk-info 文档提到 release 构建改名后 `res/` 下还有 decoy 文件；启发式可能选中 decoy。
- **现状**：修好后 arsc 优先，只有 arsc 失败/缺失时才走启发式（概率低）。
- **可选做法**：启发式再收紧（只在 `res/mipmap-*` 里找、或要求与 manifest 图标名/密度目录一致）。
- **代价**：小。
- **来源**：apk-info `docs/guides/files.md` `[上游]`。

### B8 宽图 / Banner 形状的 icon 资源

- **现象**：有的包把 TV banner 之类宽图也放进 `mipmap-*`，按密度挑可能挑到宽图。
- **现状**：只按 光栅 → mipmap → density 排序，不看宽高比。
- **可选做法**：对候选读 PNG/WebP 头拿宽高（worker 已有 `PngSize`），近似正方形优先（androidbinary 的评分：宽高比偏差 ≤ 0.05 优先，其次 density）。
- **代价**：小（多读几 KB 头）。
- **来源**：androidbinary `apk/split_apk.go` `getResourcePathPreferSquareRaster`、`apk/icon_shape.go` `[上游]`。

### B9 畸形 ZIP（BadPack 类）

- **现象**：local header 与中央目录不一致、伪造/重复 EOCD 藏在注释里、中央目录记录数超过声明值、条目名非 UTF-8、条目名与目录冲突。
- **现状**：只读中央目录（与 Android 一致，local header 只取 name/extra 长度）；EOCD 从文件尾 64 KB 回扫且要求注释长度自证；没有专门识别「重复 EOCD 藏在注释里」等手法（当普通包解析，坏样本走错误态）。
- **可选做法**：若要跟 Android 完全一致可参考 apk-info 的 anomaly 检测；对扩展而言只是鲁棒性，不是图标正确性问题。
- **代价**：中；低优先级。
- **来源**：apk-info `docs/guides/malformed-apks.md`、Unit42 BadPack `[上游]`；ApkShellext2-Plus「central directory wins」`[上游]`。

### B10 条目名用反斜杠分隔

- **现状**：`FindEntryLoose` 只按 `/` 取 basename、按精确 → 大小写不敏感 → 仅 basename 三层找；若某打包器把 `res\drawable\ic_launcher.png` 当条目名，basename 兜底也匹配不到。
- **可选做法**：查表前把条目名里的 `\` 归一成 `/`（或兜底比较时同时归一）。
- **代价**：极小。
- **来源**：无，代码审读推断，**待验证**。

## 3. 触发时怎么做

1. 先拿真实包：`apkinfo.exe --json --pretty <file>` 看 `icon` 与 `diagnostics.warnings`；再看 `apkinfo --diag on` 日志里的 `arsc streaming: … candidates`。
2. 命中哪条就照那条的「可选做法」改 `apk_icon.cpp`，补生成夹具（`tests/gen_fixtures.py`；混淆形态可仿 `obfuscate_resource_paths`）。
3. 处理掉后：本文件把该条并入 §1（或删除），`docs/verification.md` 记一条 `R-xxxx`，涉及决策的补 ADR。
