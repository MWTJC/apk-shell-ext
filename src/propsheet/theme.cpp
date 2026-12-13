#include "propsheet/theme.h"

#include "core/log.h"

namespace apksx {
namespace {

HFONT CreateHostFont(HWND host, int dpi, LONG weight) {
  LOGFONTW logfont{};
  bool have_logfont = false;

  if (host != nullptr) {
    auto font = reinterpret_cast<HFONT>(::SendMessageW(host, WM_GETFONT, 0, 0));
    if (font != nullptr && ::GetObjectW(font, sizeof(logfont), &logfont) == sizeof(logfont)) {
      have_logfont = true;
    }
  }
  if (!have_logfont) {
    NONCLIENTMETRICSW metrics{};
    metrics.cbSize = sizeof(metrics);
    // 只有回退路径要自己缩：优先用 SystemParametersInfoForDpi（直接给目标 DPI 下的量），
    // 老系统上退回 SPI_GETNONCLIENTMETRICS + MulDiv。
    bool ok = false;
    using SpiForDpiFn = BOOL(WINAPI*)(UINT, UINT, PVOID, UINT, UINT);
    static auto spi_for_dpi = reinterpret_cast<SpiForDpiFn>(
        ::GetProcAddress(::GetModuleHandleW(L"user32.dll"), "SystemParametersInfoForDpi"));
    if (spi_for_dpi != nullptr && dpi > 0) {
      ok = spi_for_dpi(SPI_GETNONCLIENTMETRICS, sizeof(metrics), &metrics, 0,
                       static_cast<UINT>(dpi)) != FALSE;
    }
    if (!ok) {
      ok = ::SystemParametersInfoW(SPI_GETNONCLIENTMETRICS, sizeof(metrics), &metrics, 0) != FALSE;
      if (ok && dpi > 0) {
        metrics.lfMessageFont.lfHeight = ::MulDiv(metrics.lfMessageFont.lfHeight, dpi, 96);
      }
    }
    if (ok) {
      logfont = metrics.lfMessageFont;
      have_logfont = true;
    }
  }
  if (!have_logfont) return static_cast<HFONT>(::GetStockObject(DEFAULT_GUI_FONT));

  // 宿主给的 LOGFONT 已经是当前 DPI 的像素高度（属性表由 explorer 按显示器 DPI 建，
  // 168 DPI 上是 -21）。这里**不能再乘一次 dpi/96**：那会得到 -37 的字，而行高只有
  // Scale(18, dpi) = 31 px，标题行被裁、按钮文字被裁（R-0024）。
  logfont.lfWeight = weight;
  HFONT created = ::CreateFontIndirectW(&logfont);
  DebugLogf(L"propsheet: font dpi=%d height=%d weight=%d", dpi, logfont.lfHeight,
            static_cast<int>(weight));
  return created != nullptr ? created : static_cast<HFONT>(::GetStockObject(DEFAULT_GUI_FONT));
}

}  // namespace

bool LoadTheme(PageTheme* out, HWND page) {
  if (out == nullptr) return false;
  PageTheme theme;

  UINT dpi = 96;
  if (page != nullptr) {
    dpi = ::GetDpiForWindow(page);
    if (dpi == 0) dpi = 96;
  }
  theme.dpi = static_cast<int>(dpi);

  const HWND host = page == nullptr ? nullptr : ::GetParent(page);
  theme.font = CreateHostFont(host, theme.dpi, FW_NORMAL);
  theme.font_bold = CreateHostFont(host, theme.dpi, FW_SEMIBOLD);
  *out = theme;
  DebugLogf(L"propsheet: font dpi=%d", theme.dpi);
  return true;
}

int FontLineHeight(HFONT font) {
  if (font == nullptr) return 0;
  HDC dc = ::GetDC(nullptr);
  if (dc == nullptr) return 0;
  HGDIOBJ old = ::SelectObject(dc, font);
  TEXTMETRICW metrics{};
  const int height = ::GetTextMetricsW(dc, &metrics) != FALSE ? static_cast<int>(metrics.tmHeight) : 0;
  if (old != nullptr) ::SelectObject(dc, old);
  ::ReleaseDC(nullptr, dc);
  return height;
}

int MeasureTextWidth(HFONT font, const wchar_t* text) {
  if (font == nullptr || text == nullptr || *text == L'\0') return 0;
  HDC dc = ::GetDC(nullptr);
  if (dc == nullptr) return 0;
  HGDIOBJ old = ::SelectObject(dc, font);
  SIZE size{};
  const int length = static_cast<int>(wcslen(text));
  const bool ok = ::GetTextExtentPoint32W(dc, text, length, &size) != FALSE;
  if (old != nullptr) ::SelectObject(dc, old);
  ::ReleaseDC(nullptr, dc);
  return ok ? static_cast<int>(size.cx) : 0;
}

void DestroyTheme(PageTheme* theme) {
  if (theme == nullptr) return;
  if (theme->font != nullptr) {
    ::DeleteObject(theme->font);
    theme->font = nullptr;
  }
  if (theme->font_bold != nullptr) {
    ::DeleteObject(theme->font_bold);
    theme->font_bold = nullptr;
  }
}

}  // namespace apksx
