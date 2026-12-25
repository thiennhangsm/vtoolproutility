#pragma once

#include <windows.h>
#include <objidl.h>
#include <gdiplus.h>

enum class UiThemeId : int { Classic = 0, Dark = 1, Aurora = 2 };

namespace Theme {
inline COLORREF ToRgb(int r, int g, int b) { return RGB(r, g, b); }
inline Gdiplus::Color ToGdi(int r, int g, int b) { return Gdiplus::Color(255, (BYTE)r, (BYTE)g, (BYTE)b); }
inline Gdiplus::Color ToGdi(COLORREF c) {
    return Gdiplus::Color(255, GetRValue(c), GetGValue(c), GetBValue(c));
}

void Init();
UiThemeId ActiveId();
void SetActive(UiThemeId id);
const wchar_t* ActiveDisplayName();
void PreviewSwatch(UiThemeId id, COLORREF& a, COLORREF& b, COLORREF& c);

COLORREF Bg();
COLORREF CardBg();
COLORREF CardBgLight();
COLORREF CardBorder();
COLORREF Border();
COLORREF BorderHighlight();
COLORREF Track();
COLORREF BottomBarBg();
COLORREF Separator();

COLORREF TextPrimary();
COLORREF TextSecondary();
COLORREF TextMuted();

COLORREF Blue();
COLORREF BlueHover();
COLORREF Green();
COLORREF GreenSoft();
COLORREF GreenBorder();
COLORREF Emerald();
COLORREF Amber();
COLORREF Purple();
COLORREF Rose();

COLORREF BtnFace();
COLORREF BtnText();
COLORREF BtnActive();
COLORREF BtnActiveHover();

COLORREF BadgeNoneBg();
COLORREF BadgeActiveBg();
COLORREF BadgePendingBg();
COLORREF BadgeDeactBg();

COLORREF BannerErrBg();
COLORREF BannerErrBorder();
COLORREF BannerErrText();
COLORREF BannerErrIcon();
COLORREF BannerInfoBg();
COLORREF BannerInfoBorder();
COLORREF BannerInfoText();
COLORREF BannerInfoIcon();
COLORREF BannerOkBg();
COLORREF BannerOkBorder();
COLORREF BannerOkText();
COLORREF BannerOkIcon();

int CardCornerRadius();
int HeaderIosPillRadius();
} // namespace Theme

enum class LogLevel { Head, Ok, Warn, Err, Info, Dim };