#include "Theme.h"

#include "AppPaths.h"
#include "WinUtil.h"

#include <fstream>

namespace {

struct Palette {
    COLORREF bg;
    COLORREF cardBg;
    COLORREF cardBgLight;
    COLORREF cardBorder;
    COLORREF border;
    COLORREF borderHighlight;
    COLORREF track;
    COLORREF bottomBarBg;
    COLORREF separator;
    COLORREF textPrimary;
    COLORREF textSecondary;
    COLORREF textMuted;
    COLORREF blue;
    COLORREF blueHover;
    COLORREF green;
    COLORREF greenSoft;
    COLORREF greenBorder;
    COLORREF emerald;
    COLORREF amber;
    COLORREF purple;
    COLORREF rose;
    COLORREF btnFace;
    COLORREF btnText;
    COLORREF btnActive;
    COLORREF btnActiveHover;
    COLORREF badgeNoneBg;
    COLORREF badgeActiveBg;
    COLORREF badgePendingBg;
    COLORREF badgeDeactBg;
    COLORREF bannerErrBg;
    COLORREF bannerErrBorder;
    COLORREF bannerErrText;
    COLORREF bannerInfoBg;
    COLORREF bannerInfoBorder;
    COLORREF bannerInfoText;
    COLORREF bannerOkBg;
    COLORREF bannerOkBorder;
    COLORREF bannerOkText;
    COLORREF swatchA;
    COLORREF swatchB;
    COLORREF swatchC;
    int cardRadius;
    int iosPillRadius;
    const wchar_t* displayName;
};

Palette gP;

#define C(r, g, b) Theme::ToRgb(r, g, b)

Palette MakeClassic() {
    return Palette{
        .bg = C(243, 245, 250),
        .cardBg = C(255, 255, 255),
        .cardBgLight = C(248, 250, 253),
        .cardBorder = C(230, 234, 242),
        .border = C(230, 234, 242),
        .borderHighlight = C(212, 219, 232),
        .track = C(229, 233, 240),
        .bottomBarBg = C(237, 241, 247),
        .separator = C(237, 241, 247),
        .textPrimary = C(21, 26, 36),
        .textSecondary = C(107, 114, 128),
        .textMuted = C(154, 163, 178),
        .blue = C(37, 99, 235),
        .blueHover = C(29, 79, 215),
        .green = C(22, 163, 74),
        .greenSoft = C(236, 253, 243),
        .greenBorder = C(134, 239, 172),
        .emerald = C(22, 163, 74),
        .amber = C(217, 119, 6),
        .purple = C(124, 58, 237),
        .rose = C(220, 38, 38),
        .btnFace = C(229, 233, 240),
        .btnText = C(154, 163, 178),
        .btnActive = C(234, 88, 12),    // V-Tool Pro Orange
        .btnActiveHover = C(220, 38, 38),
        .badgeNoneBg = C(254, 242, 242),
        .badgeActiveBg = C(236, 253, 243),
        .badgePendingBg = C(255, 251, 235),
        .badgeDeactBg = C(245, 243, 255),
        .bannerErrBg = C(254, 242, 242),
        .bannerErrBorder = C(254, 202, 202),
        .bannerErrText = C(220, 38, 38),
        .bannerInfoBg = C(239, 246, 255),
        .bannerInfoBorder = C(191, 219, 254),
        .bannerInfoText = C(29, 78, 216),
        .bannerOkBg = C(236, 253, 243),
        .bannerOkBorder = C(187, 247, 208),
        .bannerOkText = C(21, 128, 61),
        .swatchA = C(243, 245, 250),
        .swatchB = C(255, 255, 255),
        .swatchC = C(37, 99, 235),
        .cardRadius = 14,
        .iosPillRadius = 13,
        .displayName = L"Classic",
    };
}

Palette MakeDark() {
    return Palette{
        .bg = C(11, 18, 32),            // #0B1220
        .cardBg = C(19, 29, 49),        // #131D31
        .cardBgLight = C(15, 23, 42),   // #0F172A
        .cardBorder = C(30, 41, 59),    // #1E293B
        .border = C(30, 41, 59),
        .borderHighlight = C(51, 65, 85),
        .track = C(30, 41, 59),
        .bottomBarBg = C(8, 13, 24),    // #080D18
        .separator = C(30, 41, 59),
        .textPrimary = C(241, 245, 249),
        .textSecondary = C(148, 163, 184),
        .textMuted = C(100, 116, 139),
        .blue = C(56, 189, 248),        // #38BDF8
        .blueHover = C(14, 165, 233),
        .green = C(52, 211, 153),       // #34D399
        .greenSoft = C(16, 48, 40),
        .greenBorder = C(45, 120, 95),
        .emerald = C(52, 211, 153),
        .amber = C(251, 191, 36),
        .purple = C(167, 139, 250),
        .rose = C(248, 113, 113),       // #F87171
        .btnFace = C(30, 41, 59),
        .btnText = C(100, 116, 139),
        .btnActive = C(255, 107, 26),   // #FF6B1A
        .btnActiveHover = C(230, 57, 70),
        .badgeNoneBg = C(60, 28, 34),
        .badgeActiveBg = C(16, 48, 40),
        .badgePendingBg = C(56, 44, 24),
        .badgeDeactBg = C(35, 32, 58),
        .bannerErrBg = C(60, 28, 34),
        .bannerErrBorder = C(159, 48, 58),
        .bannerErrText = C(252, 165, 165),
        .bannerInfoBg = C(20, 38, 66),
        .bannerInfoBorder = C(45, 85, 140),
        .bannerInfoText = C(147, 197, 253),
        .bannerOkBg = C(16, 48, 40),
        .bannerOkBorder = C(45, 120, 95),
        .bannerOkText = C(110, 231, 183),
        .swatchA = C(11, 18, 32),
        .swatchB = C(19, 29, 49),
        .swatchC = C(255, 107, 26),
        .cardRadius = 12,
        .iosPillRadius = 11,
        .displayName = L"Sidebar Pro",
    };
}

Palette MakeAurora() {
    return Palette{
        .bg = C(236, 240, 255),
        .cardBg = C(255, 255, 255),
        .cardBgLight = C(245, 243, 255),
        .cardBorder = C(221, 214, 254),
        .border = C(221, 214, 254),
        .borderHighlight = C(196, 181, 253),
        .track = C(233, 228, 255),
        .bottomBarBg = C(228, 232, 255),
        .separator = C(233, 228, 255),
        .textPrimary = C(30, 27, 56),
        .textSecondary = C(107, 99, 140),
        .textMuted = C(148, 140, 180),
        .blue = C(124, 58, 237),
        .blueHover = C(109, 40, 217),
        .green = C(16, 185, 129),
        .greenSoft = C(236, 253, 245),
        .greenBorder = C(110, 231, 183),
        .emerald = C(16, 185, 129),
        .amber = C(245, 158, 11),
        .purple = C(124, 58, 237),
        .rose = C(244, 63, 94),
        .btnFace = C(233, 228, 255),
        .btnText = C(148, 140, 180),
        .btnActive = C(124, 58, 237),
        .btnActiveHover = C(109, 40, 217),
        .badgeNoneBg = C(255, 241, 242),
        .badgeActiveBg = C(236, 253, 245),
        .badgePendingBg = C(255, 251, 235),
        .badgeDeactBg = C(245, 243, 255),
        .bannerErrBg = C(255, 241, 242),
        .bannerErrBorder = C(254, 205, 211),
        .bannerErrText = C(225, 29, 72),
        .bannerInfoBg = C(245, 243, 255),
        .bannerInfoBorder = C(196, 181, 253),
        .bannerInfoText = C(91, 33, 182),
        .bannerOkBg = C(236, 253, 245),
        .bannerOkBorder = C(167, 243, 208),
        .bannerOkText = C(4, 120, 87),
        .swatchA = C(236, 240, 255),
        .swatchB = C(245, 243, 255),
        .swatchC = C(124, 58, 237),
        .cardRadius = 16,
        .iosPillRadius = 14,
        .displayName = L"Aurora",
    };
}

Palette PaletteFor(UiThemeId id) {
    switch (id) {
        case UiThemeId::Dark:
            return MakeDark();
        case UiThemeId::Aurora:
            return MakeAurora();
        default:
            return MakeClassic();
    }
}

UiThemeId gActiveId = UiThemeId::Classic;

void ApplyPalette(UiThemeId id) {
    gActiveId = id;
    gP = PaletteFor(id);
}

void SaveTheme(UiThemeId id) {
    const auto path = WinUtil::CombinePath(AppPaths::LocalData(), L"ui_theme.txt");
    std::wofstream f(path, std::ios::trunc);
    if (f) f << static_cast<int>(id);
}

UiThemeId LoadTheme() {
    const auto path = WinUtil::CombinePath(AppPaths::LocalData(), L"ui_theme.txt");
    std::wifstream f(path);
    int v = 0;
    if (f >> v) {
        if (v >= 0 && v <= 2) return static_cast<UiThemeId>(v);
    }
    return UiThemeId::Classic;
}

#undef C

} // namespace

namespace Theme {

void Init() { ApplyPalette(LoadTheme()); }

UiThemeId ActiveId() { return gActiveId; }

void SetActive(UiThemeId id) {
    ApplyPalette(id);
    SaveTheme(id);
}

const wchar_t* ActiveDisplayName() { return gP.displayName; }

void PreviewSwatch(UiThemeId id, COLORREF& a, COLORREF& b, COLORREF& c) {
    const Palette p = PaletteFor(id);
    a = p.swatchA;
    b = p.swatchB;
    c = p.swatchC;
}

COLORREF Bg() { return gP.bg; }
COLORREF CardBg() { return gP.cardBg; }
COLORREF CardBgLight() { return gP.cardBgLight; }
COLORREF CardBorder() { return gP.cardBorder; }
COLORREF Border() { return gP.border; }
COLORREF BorderHighlight() { return gP.borderHighlight; }
COLORREF Track() { return gP.track; }
COLORREF BottomBarBg() { return gP.bottomBarBg; }
COLORREF Separator() { return gP.separator; }
COLORREF TextPrimary() { return gP.textPrimary; }
COLORREF TextSecondary() { return gP.textSecondary; }
COLORREF TextMuted() { return gP.textMuted; }
COLORREF Blue() { return gP.blue; }
COLORREF BlueHover() { return gP.blueHover; }
COLORREF Green() { return gP.green; }
COLORREF GreenSoft() { return gP.greenSoft; }
COLORREF GreenBorder() { return gP.greenBorder; }
COLORREF Emerald() { return gP.emerald; }
COLORREF Amber() { return gP.amber; }
COLORREF Purple() { return gP.purple; }
COLORREF Rose() { return gP.rose; }
COLORREF BtnFace() { return gP.btnFace; }
COLORREF BtnText() { return gP.btnText; }
COLORREF BtnActive() { return gP.btnActive; }
COLORREF BtnActiveHover() { return gP.btnActiveHover; }
COLORREF BadgeNoneBg() { return gP.badgeNoneBg; }
COLORREF BadgeActiveBg() { return gP.badgeActiveBg; }
COLORREF BadgePendingBg() { return gP.badgePendingBg; }
COLORREF BadgeDeactBg() { return gP.badgeDeactBg; }
COLORREF BannerErrBg() { return gP.bannerErrBg; }
COLORREF BannerErrBorder() { return gP.bannerErrBorder; }
COLORREF BannerErrText() { return gP.bannerErrText; }
COLORREF BannerInfoBg() { return gP.bannerInfoBg; }
COLORREF BannerInfoBorder() { return gP.bannerInfoBorder; }
COLORREF BannerInfoText() { return gP.bannerInfoText; }
COLORREF BannerOkBg() { return gP.bannerOkBg; }
COLORREF BannerOkBorder() { return gP.bannerOkBorder; }
COLORREF BannerOkText() { return gP.bannerOkText; }
COLORREF BannerErrIcon() { return gP.bannerErrText; }
COLORREF BannerInfoIcon() { return gP.blue; }
COLORREF BannerOkIcon() { return gP.green; }
int CardCornerRadius() { return gP.cardRadius; }
int HeaderIosPillRadius() { return gP.iosPillRadius; }

} // namespace Theme