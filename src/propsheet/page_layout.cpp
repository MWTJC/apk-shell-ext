#include "propsheet/page_layout.h"

#include <algorithm>

namespace apksx {
namespace {

int Scale(int dip, int dpi) { return ::MulDiv(dip, dpi, 96); }

RECT MakeRect(int left, int top, int width, int height) {
  RECT rect{};
  rect.left = left;
  rect.top = top;
  rect.right = left + std::max(0, width);
  rect.bottom = top + std::max(0, height);
  return rect;
}

}  // namespace

LayoutMetrics MakeLayoutMetrics(int dpi, int font_line_height, int hash_text_width,
                                int copy_text_width, int retry_text_width, int key_text_width,
                                int link_text_width) {
  LayoutMetrics out;
  if (dpi <= 0) dpi = 96;
  const int button_pad = Scale(24, dpi);   // 按钮左右内边距合计
  const int column_pad = Scale(24, dpi);   // 列表列的内边距合计（含排序箭头余量）
  out.line_height = font_line_height;
  out.hash_width = hash_text_width > 0 ? hash_text_width + button_pad : 0;
  out.copy_width = copy_text_width > 0 ? copy_text_width + button_pad : 0;
  out.retry_width = retry_text_width > 0 ? retry_text_width + button_pad : 0;
  out.key_column_width = key_text_width > 0 ? key_text_width + column_pad : 0;
  out.link_width = link_text_width > 0 ? link_text_width + Scale(4, dpi) : 0;
  return out;
}

PageLayout ComputePageLayout(int dpi, int width, int height, bool show_hash, bool show_retry,
                             const LayoutMetrics& metrics) {
  PageLayout out;
  if (dpi <= 0) dpi = 96;

  const int pad = Scale(12, dpi);
  const int icon_size = Scale(32, dpi);

  // 高度全部取「DIP 地板」与「字体行高 + 留白」的较大者：字体决定文字要多高，DIP 决定最小观感。
  // metrics 为空时 text_h 为 0，结果与旧的常数布局逐像素一致。
  const bool measured = metrics.line_height > 0;
  const int text_h = measured ? metrics.line_height : 0;
  const int line_height = measured ? std::max(Scale(18, dpi), text_h + Scale(4, dpi))
                                   : Scale(18, dpi);
  const int label_height = measured ? std::max(Scale(20, dpi), text_h + Scale(6, dpi))
                                    : Scale(20, dpi);

  // 头部：图标 + 三行文字（应用名 / 包名 / 版本）；右上角留给项目主页链接
  const int header_top = pad;
  out.icon = MakeRect(pad, header_top, icon_size, icon_size);
  const int text_left = pad + icon_size + Scale(10, dpi);
  int text_width = std::max(0, width - text_left - pad);
  // 链接只在「文字区还剩至少 80 DIP」时摆；否则整块让给标题（link 保持零矩形 → 控件隐藏）
  const int link_gap = Scale(8, dpi);
  if (metrics.link_width > 0 && text_width >= metrics.link_width + link_gap + Scale(80, dpi)) {
    out.link = MakeRect(width - pad - metrics.link_width, header_top, metrics.link_width,
                        label_height);
    text_width = std::max(0, text_width - metrics.link_width - link_gap);
  }
  out.label = MakeRect(text_left, header_top, text_width, label_height);
  out.package = MakeRect(text_left, header_top + label_height, text_width, line_height);
  out.version =
      MakeRect(text_left, header_top + label_height + line_height, text_width, line_height);

  const int header_bottom = header_top + std::max(icon_size, label_height + line_height * 2);
  out.separator = MakeRect(pad, header_bottom, std::max(0, width - pad * 2), 1);

  // 底栏：按钮从右往左摆，状态文字吃剩下的宽度
  const int button_height = measured ? std::max(Scale(24, dpi), text_h + Scale(10, dpi))
                                     : Scale(24, dpi);
  const int footer_height =
      measured ? std::max(Scale(34, dpi), button_height + Scale(8, dpi)) : Scale(34, dpi);
  const int footer_top = height - footer_height;
  const int button_top = footer_top + (footer_height - button_height) / 2;
  int right = width - pad;

  // 按钮宽度 = max(DIP 地板, 文字宽 + 内边距)。文字放大后按钮会变宽；一页装不下时按比例压缩，
  // 保证「不越界、不重叠」这两条判据永远成立（极端窄页下宁可截按钮文字，也不让控件跑出客户区）。
  const int gap = Scale(6, dpi);
  int copy_width = std::max(Scale(128, dpi), metrics.copy_width);
  int hash_width = std::max(Scale(112, dpi), metrics.hash_width);
  int retry_width = std::max(Scale(64, dpi), metrics.retry_width);

  {
    const int gaps = (show_hash ? gap : 0) + (show_retry ? gap : 0);
    const int available = std::max(0, width - pad * 2 - gaps);
    int total = copy_width + (show_hash ? hash_width : 0) + (show_retry ? retry_width : 0);
    if (available < 3) {
      copy_width = 0;
      hash_width = 0;
      retry_width = 0;
    } else if (total > available) {
      const auto shrink = [total, available](int value) {
        return std::max(1, static_cast<int>(static_cast<long long>(value) * available / total));
      };
      copy_width = shrink(copy_width);
      if (show_hash) hash_width = shrink(hash_width);
      if (show_retry) retry_width = shrink(retry_width);
      // 整数取整可能多出几像素：差额从左边的复制按钮里扣
      int sum = copy_width + (show_hash ? hash_width : 0) + (show_retry ? retry_width : 0);
      while (sum > available && copy_width > 1) {
        --copy_width;
        --sum;
      }
    }
  }

  out.copy_button = MakeRect(right - copy_width, button_top, copy_width, button_height);
  right -= copy_width + gap;
  if (show_hash) {
    out.hash_button = MakeRect(right - hash_width, button_top, hash_width, button_height);
    right -= hash_width + gap;
  }
  if (show_retry) {
    out.retry_button = MakeRect(right - retry_width, button_top, retry_width, button_height);
    right -= retry_width + gap;
  }

  out.status =
      MakeRect(pad, footer_top, std::max(0, right - pad - Scale(8, dpi)), footer_height);

  // 列表吃掉头部与底栏之间的所有空间
  const int list_top = header_bottom + Scale(8, dpi);
  const int list_bottom = footer_top - Scale(6, dpi);
  out.list = MakeRect(pad, list_top, std::max(0, width - pad * 2),
                      std::max(0, list_bottom - list_top));

  out.button_height = button_height;
  out.footer_top = footer_top;
  return out;
}

}  // namespace apksx
