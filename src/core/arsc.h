// resources.arsc 的最小解析：只回答"这个资源 ID 在哪些配置里有值、值对应的 APK 内路径是什么"。
// M1 采用 TD-001 的整读策略（≤ 8 MB），M2 改成按 chunk 分段读。
#pragma once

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
