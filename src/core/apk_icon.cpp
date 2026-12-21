#include "core/apk_icon.h"

#include <windows.h>

#include <algorithm>
#include <cctype>
#include <string_view>

#include "core/arsc.h"
#include "core/arsc_stream.h"
#include "core/axml.h"
#include "core/log.h"
#include "core/zip_reader.h"

namespace apksx {
namespace {

constexpr const char* kManifestEntry = "AndroidManifest.xml";
constexpr const char* kArscEntry = "resources.arsc";

// 图标 XML 里指向图层的属性（AOSP public.xml）
constexpr uint32_t kAttrDrawable = 0x01010199u;  // android:drawable
constexpr uint32_t kAttrSrc = 0x01010119u;       // android:src

double QpcToMs(long long ticks) {
  static const double freq = [] {
    LARGE_INTEGER f{};
    ::QueryPerformanceFrequency(&f);
    return static_cast<double>(f.QuadPart);
  }();
  return static_cast<double>(ticks) * 1000.0 / freq;
}

long long QpcNow() {
  LARGE_INTEGER t{};
  ::QueryPerformanceCounter(&t);
  return t.QuadPart;
}

std::string Lower(std::string_view in) {
  std::string out(in);
  std::transform(out.begin(), out.end(), out.begin(),
                 [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
  return out;
}

bool EndsWith(std::string_view s, std::string_view suffix) {
  return s.size() >= suffix.size() && s.substr(s.size() - suffix.size()) == suffix;
}

bool IsRasterIconName(std::string_view lower) {
  return EndsWith(lower, ".png") || EndsWith(lower, ".webp") || EndsWith(lower, ".jpg") ||
         EndsWith(lower, ".jpeg");
}

// 从路径里读密度：-xxxhdpi-v4 / _xxxhdpi / anydpi
int DensityRankFromPath(std::string_view path) {
  const std::string lower = Lower(path);
  static const struct {
    const char* token;
    int rank;
  } kTable[] = {
      {"xxxhdpi", 640}, {"xxhdpi", 480}, {"xhdpi", 320}, {"hdpi", 240},
      {"mdpi", 160},    {"ldpi", 120},   {"nodpi", 1},   {"anydpi", 0},
  };
  for (const auto& t : kTable) {
    if (lower.find(t.token) != std::string::npos) return t.rank;
  }
  return 2;  // 无密度限定：当作比 nodpi 好、比 mdpi 差
}

uint16_t DensityFromRank(int rank) {
  if (rank <= 0) return kDensityAny;
  if (rank == 1) return kDensityNone;
  if (rank == 2) return kDensityDefault;
  return static_cast<uint16_t>(rank);
}

std::string Basename(std::string_view path) {
  const size_t pos = path.find_last_of('/');
  return std::string(pos == std::string_view::npos ? path : path.substr(pos + 1));
}

// 启发式"按文件名猜"时允许的目录。arsc 解析出的路径不受此限制：
// AndResGuard / MT·NP 资源混淆会把 res/ 改成 r/<短目录>/<短名>，aapt2 的
// --shorten-resource-paths 也会把 res/mipmap-xhdpi-v4/ic_launcher.png 压成
// res/FS.png（docs/formats.md §8）。读条目只按中央目录偏移、不落盘，
// 前缀白名单拦不住任何真实风险，只会把混淆包的候选全丢掉。
bool IsGuessableIconPath(std::string_view path) {
  return path.rfind("res/", 0) == 0 || path.rfind("base/res/", 0) == 0;
}

// 在 entries 里按名字找（精确 → 大小写不敏感 → 仅 basename）
const ZipEntry* FindEntryLoose(const ZipReader& zip, std::string_view path) {
  if (const ZipEntry* e = zip.Find(path)) return e;
  const std::string want = Lower(path);
  for (const ZipEntry& e : zip.entries()) {
    if (Lower(e.name) == want) return &e;
  }
  const std::string want_base = Lower(Basename(path));
  for (const ZipEntry& e : zip.entries()) {
    if (Lower(Basename(e.name)) == want_base) return &e;
  }
  return nullptr;
}

}  // namespace

bool ParseManifestElements(const std::vector<AxmlElement>& elements, ManifestInfo* out,
                           Error* err) {
  if (out == nullptr) return false;
  *out = ManifestInfo();

  const AxmlElement* application = nullptr;
  for (const AxmlElement& el : elements) {
    if (el.tag == "manifest") {
      GetStringAttr(el, 0, "package", &out->package);
      GetIntAttr(el, kAttrVersionCode, "versionCode", &out->version_code);
      GetStringAttr(el, kAttrVersionName, "versionName", &out->version_name);
      GetStringAttr(el, kAttrLabel, "label", &out->label);
    } else if (el.tag == "uses-sdk") {
      GetIntAttr(el, kAttrMinSdkVersion, "minSdkVersion", &out->min_sdk);
      GetIntAttr(el, kAttrTargetSdkVersion, "targetSdkVersion", &out->target_sdk);
    } else if (el.tag == "application" && application == nullptr) {
      application = &el;
    }
  }

  if (application == nullptr) {
    if (err) err->set(L"清单里没有 <application>");
    return false;
  }

  if (out->label.empty()) {
    GetStringAttr(*application, kAttrLabel, "label", &out->label);
  }

  if (const AxmlAttr* icon = application->Find(kAttrIcon, "icon")) {
    out->has_icon = true;
    if (icon->type == kResTypeReference && icon->data != 0) {
      out->icon_res_id = icon->data;
    } else if (icon->has_string) {
      out->icon_literal_path = icon->string_value;
    }
  }
  return true;
}

namespace {


// 候选排序：光栅优先，mipmap 优先，密度最高优先。
// 路径被混淆/缩短后 "/mipmap" 与密度限定词都不在路径里，只能靠 arsc 配置里的 density。
bool IconCandidateBetter(const ArscCandidate& a, const ArscCandidate& b) {
  const bool a_raster = IsRasterIconName(Lower(a.value_string));
  const bool b_raster = IsRasterIconName(Lower(b.value_string));
  if (a_raster != b_raster) return a_raster;  // 光栅在前
  const bool a_mipmap = Lower(a.value_string).find("/mipmap") != std::string::npos;
  const bool b_mipmap = Lower(b.value_string).find("/mipmap") != std::string::npos;
  if (a_mipmap != b_mipmap) return a_mipmap;
  return a.density > b.density;
}

// 从 arsc 候选里挑第一张可用的光栅图并落到条目上
bool PickRasterCandidate(const ZipReader& zip, std::vector<ArscCandidate>* resolved,
                         IconLocation* icon, const char* note) {
  std::sort(resolved->begin(), resolved->end(), IconCandidateBetter);
  for (const ArscCandidate& c : *resolved) {
    if (!IsRasterIconName(Lower(c.value_string))) continue;
    const ZipEntry* entry = FindEntryLoose(zip, c.value_string);
    if (entry == nullptr) continue;
    icon->entry_path = entry->name;
    icon->density = c.density;
    icon->adaptive_xml = false;
    icon->note = note;
    return true;
  }
  return false;
}

// 资源 ID → 候选（跟随一层 @ref），内存表与流式表共用
template <typename CollectFn>
void CollectIconCandidates(CollectFn collect, uint32_t icon_res_id,
                           std::vector<ArscCandidate>* out) {
  uint32_t pending_id = icon_res_id;
  for (int depth = 0; depth < 4 && pending_id != kInvalidResId; ++depth) {
    std::vector<ArscCandidate> cands;
    collect(pending_id, &cands);

    bool followed = false;
    for (const ArscCandidate& c : cands) {
      if (c.value_type == kResTypeReference && !c.is_bag && c.value_data != 0) {
        pending_id = c.value_data;
        followed = true;
        break;
      }
    }
    if (followed) continue;

    for (ArscCandidate& c : cands) {
      if (c.value_type != kResTypeString || c.value_string.empty()) continue;
      out->push_back(std::move(c));
    }
    break;
  }
}

// 图标候选只命中 XML（adaptive-icon / layer-list / bitmap / vector）时：
// 读 XML 里各图层元素上的资源引用（<foreground> 的 android:drawable 优先，
// 其余 android:drawable / android:src 依次），回 arsc 解出光栅条目。
// 背景只有 @color 的情况解不出候选，自动跳过。
template <typename CollectFn>
bool ResolveXmlIconRefs(const ZipReader& zip, const std::string& xml_path, CollectFn collect,
                        IconLocation* icon) {
  const ZipEntry* xml_entry = zip.Find(xml_path);
  if (xml_entry == nullptr) return false;
  std::vector<uint8_t> bytes;
  if (!zip.Read(*xml_entry, kMaxManifestRead, &bytes, nullptr)) return false;
  std::vector<AxmlElement> elements;
  if (!ParseAxml(bytes, &elements, nullptr)) return false;

  std::vector<uint32_t> refs;
  for (int pass = 0; pass < 2; ++pass) {
    for (const AxmlElement& el : elements) {
      const bool foreground = el.tag == "foreground";
      if ((pass == 0) != foreground) continue;
      for (const AxmlAttr& a : el.attrs) {
        if (a.type != kResTypeReference || a.data == 0) continue;
        if (!a.Is(kAttrDrawable, "drawable") && !a.Is(kAttrSrc, "src")) continue;
        if (std::find(refs.begin(), refs.end(), a.data) == refs.end()) refs.push_back(a.data);
      }
    }
  }
  for (const uint32_t ref : refs) {
    std::vector<ArscCandidate> cands;
    CollectIconCandidates(collect, ref, &cands);
    if (PickRasterCandidate(zip, &cands, icon, "xml-ref")) return true;
  }
  return false;
}

bool ParseManifestBytes(const std::vector<uint8_t>& bytes, ManifestInfo* out, Error* err) {
  std::vector<AxmlElement> elements;
  if (!ParseAxml(bytes, &elements, err)) return false;
  return ParseManifestElements(elements, out, err);
}

}  // namespace

double Deadline::elapsed_ms() const { return QpcToMs(Now() - start_); }
long long Deadline::Now() { return QpcNow(); }

bool ReadManifestFromZip(const ZipReader& zip, ManifestInfo* manifest, Error* err,
                         const Deadline* deadline) {
  if (manifest == nullptr) return false;
  *manifest = ManifestInfo();

  const ZipEntry* entry = zip.Find(kManifestEntry);
  if (entry == nullptr) {
    if (err) err->set(L"包内缺少 AndroidManifest.xml（不是有效 APK）");
    return false;
  }

  std::vector<uint8_t> bytes;
  if (!zip.Read(*entry, kMaxManifestRead, &bytes, err)) return false;
  if (deadline != nullptr && deadline->expired()) {
    if (err) err->set(L"读取清单超时");
    return false;
  }
  return ParseManifestBytes(bytes, manifest, err);
}

bool ReadApkManifest(const std::wstring& file, ManifestInfo* manifest, Error* err,
                     const Deadline* deadline) {
  ZipReader zip;
  if (!zip.Open(file, err)) return false;
  return ReadManifestFromZip(zip, manifest, err, deadline);
}

bool LocateIconInZip(const ZipReader& zip, const ManifestInfo& info, IconLocation* icon,
                     Error* err, const Deadline* deadline) {
  if (icon == nullptr) return false;

  if (!info.has_icon) {
    if (err) err->set(L"应用未声明 android:icon");
    return false;
  }

  // --- 1) android:icon 直接写路径
  if (!info.icon_literal_path.empty()) {
    const ZipEntry* entry = FindEntryLoose(zip, info.icon_literal_path);
    if (entry != nullptr) {
      icon->entry_path = entry->name;
      icon->note = "literal";
      return true;
    }
    DebugLogf(L"literal icon path not found: %hs", info.icon_literal_path.c_str());
  }

  // --- 2) 资源 ID → resources.arsc
  // 优先流式（TD-001）：arsc 通常是 Stored，直接在文件上开窗口按需读；
  // 只有 deflate 的 arsc 才回退到有界整读。
  ArscStreamTable stream_table;
  ArscTable memory_table;
  bool have_arsc = false;
  bool streaming = false;
  const auto collect = [&](uint32_t id, std::vector<ArscCandidate>* out) {
    if (streaming) {
      stream_table.CollectCandidates(id, out);
    } else if (have_arsc) {
      memory_table.CollectCandidates(id, out);
    }
  };

  std::vector<ArscCandidate> resolved;
  if (info.icon_res_id != kInvalidResId) {
    const ZipEntry* arsc_entry = zip.Find(kArscEntry);
    if (arsc_entry != nullptr) {
      if (auto stored = zip.OpenStoredEntry(*arsc_entry)) {
        streaming = stream_table.Open(stored, nullptr);
      }
      if (streaming) {
        CollectIconCandidates(collect, info.icon_res_id, &resolved);
        DebugLogf(L"arsc streaming: %llu bytes table, %zu candidates",
                  static_cast<unsigned long long>(stream_table.size()), resolved.size());
      } else if (arsc_entry->uncompressed_size <= kMaxArscRead) {
        std::vector<uint8_t> arsc_bytes;
        if (zip.Read(*arsc_entry, kMaxArscRead, &arsc_bytes, nullptr)) {
          if (memory_table.Parse(arsc_bytes, nullptr)) {
            have_arsc = true;
            CollectIconCandidates(collect, info.icon_res_id, &resolved);
          }
        }
      } else {
        DebugLogf(L"arsc is deflated and > 8 MB, skipped (TD-002)");
      }
      if (deadline != nullptr && deadline->expired()) {
        if (err) err->set(L"解析资源表超时");
        return false;
      }
    }
  }

  // --- 3) 从候选里挑最合适的：光栅优先，密度最高优先，mipmap 优先于 drawable
  // 候选路径来自 arsc，不做前缀白名单：AndResGuard / MT·NP 的资源混淆会把
  // res/ 改成 r/<短目录>/<短名>，只要求它确实是 ZIP 里的条目（按中央目录偏移读）。
  std::sort(resolved.begin(), resolved.end(), IconCandidateBetter);

  std::string xml_path;  // 候选里优先级最高的 XML（adaptive / layer-list / vector）
  for (const ArscCandidate& c : resolved) {
    if (c.value_string.empty()) continue;
    const ZipEntry* entry = FindEntryLoose(zip, c.value_string);
    if (entry == nullptr) continue;
    if (EndsWith(Lower(entry->name), ".xml")) {
      if (xml_path.empty()) xml_path = entry->name;
      continue;
    }
    icon->entry_path = entry->name;
    icon->density = c.density;
    icon->adaptive_xml = false;
    icon->note = "arsc";
    return true;
  }

  // --- 4) 只剩 XML（adaptive icon 等）：先读 XML 里的资源引用解光栅，再退同名光栅
  if (!xml_path.empty()) {
    if (ResolveXmlIconRefs(zip, xml_path, collect, icon)) return true;

    const std::string xml_base = Basename(xml_path);
    const std::string xml_stem = Lower(xml_base.substr(0, xml_base.find_last_of('.')));
    const ZipEntry* best = nullptr;
    int best_rank = -1;
    for (const ZipEntry& e : zip.entries()) {
      if (!IsRasterIconName(Lower(e.name)) || !IsGuessableIconPath(e.name)) continue;
      const std::string name = Lower(Basename(e.name));
      const size_t dot = name.find_last_of('.');
      if (dot == std::string::npos || name.substr(0, dot) != xml_stem) continue;
      const int rank = DensityRankFromPath(e.name);
      if (rank > best_rank) {
        best_rank = rank;
        best = &e;
      }
    }
    if (best != nullptr) {
      icon->entry_path = best->name;
      icon->density = DensityFromRank(best_rank);
      icon->adaptive_xml = false;
      icon->note = "xml→同名光栅回退";
      return true;
    }
    icon->entry_path = xml_path;
    icon->adaptive_xml = true;
    icon->note = "arsc";
    if (err) err->set(L"只有 adaptive icon（M1 不支持合成）");
    return false;
  }

  // --- 5) 启发式：按文件名在 res/ 下猜（arsc 损坏/缺失/资源丢失时的兜底）
  // 只认 res/、base/res/ 下且文件名精确等于 launcher 图标常见命名：assets/ 里
  // icon_loading_black.png 之类"以 icon 开头"的文件是错图的主要来源（实测 qq/wechat）。
  {
    const ZipEntry* best = nullptr;
    int best_rank = -1;
    for (const ZipEntry& e : zip.entries()) {
      if (!IsGuessableIconPath(e.name) || !IsRasterIconName(Lower(e.name))) continue;
      const std::string name = Lower(Basename(e.name));
      const size_t dot = name.find_last_of('.');
      const std::string stem = dot == std::string::npos ? name : name.substr(0, dot);
      const bool named = stem == "ic_launcher" || stem == "ic_launcher_round" ||
                         stem == "app_icon" || stem == "icon" ||
                         stem.rfind("ic_launcher_", 0) == 0 || stem.rfind("app_icon_", 0) == 0;
      if (!named) continue;
      const int rank = DensityRankFromPath(e.name);
      const bool mipmap = Lower(e.name).find("/mipmap") != std::string::npos;
      const int score = (mipmap ? 10000 : 0) + rank;
      if (score > best_rank) {
        best_rank = score;
        best = &e;
      }
    }
    if (best != nullptr) {
      icon->entry_path = best->name;
      icon->density = DensityFromRank(best_rank % 10000);
      icon->heuristic = true;
      icon->note = "heuristic";
      return true;
    }
  }

  if (err) err->set(L"未找到可用的 launcher 图标");
  return false;
}

bool LocateApkIconInZip(const ZipReader& zip, IconLocation* icon, ManifestInfo* manifest,
                        Error* err, const Deadline* deadline) {
  if (icon == nullptr) return false;
  *icon = IconLocation();

  ManifestInfo info;
  if (!ReadManifestFromZip(zip, &info, err, deadline)) return false;
  if (manifest != nullptr) *manifest = info;
  return LocateIconInZip(zip, info, icon, err, deadline);
}

bool LocateApkIcon(const std::wstring& file, IconLocation* icon, ManifestInfo* manifest,
                   Error* err, const Deadline* deadline) {
  ZipReader zip;
  if (!zip.Open(file, err)) return false;
  return LocateApkIconInZip(zip, icon, manifest, err, deadline);
}

}  // namespace apksx
