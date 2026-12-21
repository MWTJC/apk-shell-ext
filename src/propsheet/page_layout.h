// 属性页布局的**纯函数**版本。
//
// 为什么抽出来：M3 验收里"150%/200% DPI 下不裁切"原本只能人眼在真实缩放下看。
// 布局数学（图标尺寸、底栏按钮、列表区域、各处间距）全部是 dpi + 客户区尺寸的函数，
// 抽成纯函数后就能在没有 explorer、没有窗口的情况下对 DPI × 客户区尺寸做断言。
// prop_page.cpp 的 Relayout 只负责把这里算出来的矩形搬给 MoveWindow，不再自己算。
#pragma once

#include <windows.h>

namespace apksx {

// 字维度量：**只在字体或文案变化时量一次**（theme.cpp 的 FontLineHeight / MeasureTextWidth），
// Relayout 只是读它，不再重复测量。全 0 = 未提供，退回纯 DIP 假设（老行为，黄金值测试据此保留）。
struct LayoutMetrics {
  int line_height = 0;        // 字体行高（tmHeight），物理像素
  int hash_width = 0;         // 底栏按钮所需最小宽度：文字宽 + 内边距
  int copy_width = 0;
  int retry_width = 0;
  int key_column_width = 0;   // 列表第一列所需最小宽度：「属性」表头文字宽 + 内边距
  int link_width = 0;         // 页头右上角项目主页链接所需宽度：文字宽 + 余量（0 = 不摆）
};

// 把"量出来的字"折算成布局要用的下限（加内边距、夹到 DIP 地板）。纯函数，可单测。
LayoutMetrics MakeLayoutMetrics(int dpi, int font_line_height, int hash_text_width,
                                int copy_text_width, int retry_text_width, int key_text_width,
                                int link_text_width = 0);

// 所有 RECT 都是页面客户区坐标、单位是物理像素（已按 dpi 缩放）
struct PageLayout {
  RECT icon{};
  RECT label{};
  RECT package{};
  RECT version{};
  RECT separator{};
  RECT list{};
  RECT hash_button{};
  RECT copy_button{};
  RECT retry_button{};
  RECT status{};
  RECT link{};  // 页头右上角项目主页链接；宽为 0 表示不显示（未度量 / 页太窄）
  int button_height = 0;
  int footer_top = 0;
};

// show_hash / show_retry 决定底栏是否给这两个按钮留位（与控件的可见性一致）。
// metrics 为空（全 0）时行为与之前完全一致：所有高度/宽度都是 DIP 常数 × dpi。
// 提供 metrics 时，行高与按钮尺寸取「字体度量」与「DIP 地板」的较大者——系统文字大小被调大
// （辅助功能文本缩放）时控件跟着长，文字不会被裁。
// 宽度不够时各矩形会被夹到 0（宽度不为负），但不会互相重叠。
PageLayout ComputePageLayout(int dpi, int width, int height, bool show_hash, bool show_retry,
                             const LayoutMetrics& metrics = LayoutMetrics{});

}  // namespace apksx
