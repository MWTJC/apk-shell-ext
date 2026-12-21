// resources.arsc 的最小解析：只回答"这个资源 ID 在哪些配置里有值、值对应的 APK 内路径是什么"。
// M1 采用 TD-001 的整读策略（≤ 8 MB），M2 改成按 chunk 分段读。
#pragma once

#include <cctype>
#include <cstdint>
#include <string>
#include <vector>

#include "core/common.h"
#include "core/string_pool.h"

namespace apksx {

// 密度常量（ResTable_config::density）
inline constexpr uint16_t kDensityDefault = 0;
inline constexpr uint16_t kDensityLow = 120;
inline constexpr uint16_t kDensityMedium = 160;
inline constexpr uint16_t kDensityHigh = 240;
inline constexpr uint16_t kDensityXHigh = 320;
inline constexpr uint16_t kDensityXXHigh = 480;
inline constexpr uint16_t kDensityXXXHigh = 640;
inline constexpr uint16_t kDensityAny = 0xFFFEu;  // anydpi（多为 adaptive icon 的 XML）
inline constexpr uint16_t kDensityNone = 0xFFFFu;

// ResTable_config 的 language / country 各占两个字节。高位为 1 时是三字母代码的打包形式：
//   byte0 = 0x80 | ((c2-base) << 2) | ((c1-base) >> 3)
//   byte1 = ((c1-base) << 5) | (c0-base)
// 语言以 'a' 为基、地区以 '0' 为基（对应 Android ResTable_config::packLanguageOrRegion）。
// 默认配置两个字节都是 0 → 空串；普通两字母代码按 ASCII 原样返回；其它非法字节返回空串。
inline std::string UnpackLocaleChars(const uint8_t* p, char base) {
  if (p[0] == 0) return std::string();
  std::string out;
  if ((p[0] & 0x80) != 0) {
    const int v0 = p[1] & 0x1F;
    const int v1 = ((p[0] & 0x03) << 3) | ((p[1] & 0xE0) >> 5);
    const int v2 = (p[0] & 0x7C) >> 2;
    const char c[3] = {static_cast<char>(base + v0), static_cast<char>(base + v1),
                       static_cast<char>(base + v2)};
    for (int i = 0; i < 3; ++i) {
      if (c[i] < 0x30 || c[i] > 0x7A) return std::string();
      out.push_back(c[i]);
    }
    return out;
  }
  for (int i = 0; i < 2; ++i) {
    const uint8_t c = p[i];
    if (c == 0) break;
    if (c < 0x20 || c > 0x7E) return std::string();
    out.push_back(static_cast<char>(c));
  }
  return out;
}

// 语言代码别名：Android 资源表沿用旧代码（in / iw / ji），系统 BCP-47 用新代码（id / he / yi）。
inline std::string NormalizeLocaleLanguage(std::string lang) {
  for (char& c : lang) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  if (lang == "in") return "id";
  if (lang == "iw") return "he";
  if (lang == "ji") return "yi";
  return lang;
}

inline std::string NormalizeLocaleCountry(std::string country) {
  for (char& c : country) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
  return country;
}

// 一个 (配置, 值) 组合
struct ArscCandidate {
  uint8_t type_id = 0;
  uint32_t entry_index = 0;
  uint16_t density = kDensityDefault;
  uint16_t sdk_version = 0;
  // 语言/国家（两个字节的 pack，空串表示默认配置）
  std::string language;
  std::string country;
  uint8_t value_type = 0;
  uint32_t value_data = 0;      // TYPE_STRING 时是全局字符串池下标
  std::string value_string;     // 解析出的字符串（路径/名字）
  bool is_bag = false;          // 复杂条目（bag/map），M1 不用
};

// 一个候选对目标语言的匹配分：同语言精确地区 15 / 同语言无地区 12 / 同语言其它地区 11 /
// 默认配置 1 / 不匹配 0。lang 为空时只认默认配置。
inline int LocaleMatchScore(const ArscCandidate& c, const std::string& lang,
                            const std::string& country) {
  if (c.language.empty() && c.country.empty()) return 1;
  if (lang.empty()) return 0;
  if (NormalizeLocaleLanguage(c.language) != lang) return 0;
  const std::string cc = NormalizeLocaleCountry(c.country);
  if (cc.empty()) return 12;
  if (!country.empty() && cc == country) return 15;
  return 11;
}

// 按目标语言从候选里挑字符串（应用名等）：分高者胜；同分先比地区码（CN < TW，系统 zh-SG
// 这类没有精确匹配时偏向字母序靠前的地区）再比值的字典序，保证确定性；
// 没有任何匹配时退回默认配置，连默认配置都没有才拿一个非空候选兜底。
inline std::string PickLocalizedString(const std::vector<ArscCandidate>& cands,
                                       const std::string& lang, const std::string& country) {
  const ArscCandidate* best = nullptr;
  int best_score = -1;
  for (const ArscCandidate& c : cands) {
    if (c.value_string.empty()) continue;
    const int score = LocaleMatchScore(c, lang, country);
    bool take = score > best_score;
    if (!take && score == best_score && best != nullptr) {
      const std::string cc = NormalizeLocaleCountry(c.country);
      const std::string best_cc = NormalizeLocaleCountry(best->country);
      take = cc < best_cc || (cc == best_cc && c.value_string < best->value_string);
    }
    if (take) {
      best = &c;
      best_score = score;
    }
  }
  return best == nullptr ? std::string() : best->value_string;
}

// 一个 ResTable_config 的摘要（M2 的"支持的语言/密度"用）
struct ArscConfig {
  uint16_t density = kDensityDefault;
  uint16_t sdk_version = 0;
  std::string language;
  std::string country;
};

struct ArscPackageInfo {
  uint8_t id = 0;
  std::string name;
};

class ArscTable {
 public:
  bool Parse(const std::vector<uint8_t>& data, Error* err);

  // 收集某个资源 ID 的全部候选（跨 density/sdk 配置）
  void CollectCandidates(uint32_t res_id, std::vector<ArscCandidate>* out) const;

  // 遍历所有 type chunk 的配置（用于汇总语言/密度）
  void CollectConfigs(std::vector<ArscConfig>* out) const;

  bool GetGlobalString(uint32_t index, std::string* out) const;
  const std::vector<ArscPackageInfo>& packages() const { return packages_; }
  // 供诊断：资源 ID 是否属于本表的某个 package
  bool HasPackage(uint8_t id) const;

 private:
  std::vector<uint8_t> data_;
  StringPool global_strings_;
  std::vector<ArscPackageInfo> packages_;
  bool parsed_ = false;
};

}  // namespace apksx
