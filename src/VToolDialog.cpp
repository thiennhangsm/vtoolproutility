#include "VToolDialog.h"

#include <dwmapi.h>
#include <objidl.h>
#include <gdiplus.h>
#include <windowsx.h>
#include <algorithm>
#include <memory>

#pragma comment(lib, "dwmapi.lib")

namespace {

constexpr UINT_PTR kIdBtnOk = 2001;
constexpr UINT_PTR kIdBtnClose = 2002;
constexpr UINT_PTR kIdBtnNo = 2003;
constexpr int kTitleH = 32;
constexpr int kFooterH = 44;

struct DialogModel {
    bool isSuccess = false;
    bool isError = false;
    bool isYesNo = false;
    bool resultYes = false;
    std::wstring windowTitle;
    std::wstring heading;
    std::wstring body;
    std::wstring deviceLine;
    bool closeHover = false;
    bool okHover = false;
    bool noHover = false;
    bool closed = false;
};

Gdiplus::GraphicsPath* MakeRoundRect(const Gdiplus::Rect& bounds, int radius) {
    auto* path = new Gdiplus::GraphicsPath();
    const int d = std::max(2, radius * 2);
    path->AddArc(bounds.X, bounds.Y, d, d, 180.0f, 90.0f);
    path->AddArc(bounds.X + bounds.Width - d, bounds.Y, d, d, 270.0f, 90.0f);
    path->AddArc(bounds.X + bounds.Width - d, bounds.Y + bounds.Height - d, d, d, 0.0f, 90.0f);
    path->AddArc(bounds.X, bounds.Y + bounds.Height - d, d, d, 90.0f, 90.0f);
    path->CloseFigure();
    return path;
}

void ApplyWin10DwmEffects(HWND hwnd) {
    // Windows 11 rounded corners if supported; Windows 10 uses CS_DROPSHADOW + crisp 1px border
    const DWORD pref = 2; // DWMWCP_ROUND
    DwmSetWindowAttribute(hwnd, 33 /* DWMWA_WINDOW_CORNER_PREFERENCE */, &pref, sizeof(pref));
    const MARGINS margins{1, 1, 1, 1};
    DwmExtendFrameIntoClientArea(hwnd, &margins);
}

void PaintWin10Dialog(HWND hwnd, HDC hdc, const DialogModel* m) {
    if (!m) return;
    RECT rc{};
    GetClientRect(hwnd, &rc);
    const int w = rc.right;
    const int h = rc.bottom;

    Gdiplus::Graphics g(hdc);
    g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
    g.SetTextRenderingHint(Gdiplus::TextRenderingHintClearTypeGridFit);

    // 1. Clean white body
    Gdiplus::SolidBrush whiteBr(Gdiplus::Color(255, 255, 255, 255));
    g.FillRectangle(&whiteBr, 0, 0, w, h);

    // 2. Windows 10 Footer Strip (#F3F4F6)
    Gdiplus::SolidBrush footerBr(Gdiplus::Color(255, 243, 244, 246));
    g.FillRectangle(&footerBr, 0, h - kFooterH, w, kFooterH);
    Gdiplus::Pen divPen(Gdiplus::Color(255, 229, 231, 235), 1.0f);
    g.DrawLine(&divPen, 0, h - kFooterH, w, h - kFooterH);

    // 3. Title Bar
    Gdiplus::Font fWinTitle(L"Segoe UI", 8.5f, Gdiplus::FontStyleRegular);
    Gdiplus::SolidBrush bTitleTxt(Gdiplus::Color(255, 71, 85, 105));
    g.DrawString(m->windowTitle.c_str(), -1, &fWinTitle, Gdiplus::PointF(14.0f, 8.0f), &bTitleTxt);
    g.DrawLine(&divPen, 0, kTitleH, w, kTitleH);

    // Close 'X' button (Windows 10 style)
    const RECT closeR{w - 42, 1, w - 1, kTitleH};
    if (m->closeHover) {
        Gdiplus::SolidBrush closeHoverBr(Gdiplus::Color(255, 232, 17, 35));
        g.FillRectangle(&closeHoverBr, Gdiplus::Rect(closeR.left, closeR.top, closeR.right - closeR.left,
                                                      closeR.bottom - closeR.top));
    }
    Gdiplus::Pen xPen(m->closeHover ? Gdiplus::Color(255, 255, 255, 255) : Gdiplus::Color(255, 100, 116, 139), 1.3f);
    const int xcx = (closeR.left + closeR.right) / 2;
    const int xcy = (closeR.top + closeR.bottom) / 2;
    g.DrawLine(&xPen, xcx - 5, xcy - 5, xcx + 5, xcy + 5);
    g.DrawLine(&xPen, xcx + 5, xcy - 5, xcx - 5, xcy + 5);

    // 4. Status Icon Badge (left)
    const int icx = 34;
    const int icy = kTitleH + 28;
    Gdiplus::Color badgeBg = m->isSuccess ? Gdiplus::Color(255, 220, 252, 231)
                                          : (m->isError ? Gdiplus::Color(255, 254, 226, 226)
                                                        : Gdiplus::Color(255, 219, 234, 254));
    Gdiplus::Color badgeFg = m->isSuccess ? Gdiplus::Color(255, 22, 163, 74)
                                          : (m->isError ? Gdiplus::Color(255, 220, 38, 38)
                                                        : Gdiplus::Color(255, 0, 103, 192));
    Gdiplus::SolidBrush badgeBr(badgeBg);
    g.FillEllipse(&badgeBr, icx - 16, icy - 16, 32, 32);

    if (m->isSuccess) {
        Gdiplus::Pen chk(badgeFg, 2.4f);
        chk.SetStartCap(Gdiplus::LineCapRound);
        chk.SetEndCap(Gdiplus::LineCapRound);
        g.DrawLine(&chk, icx - 6, icy + 1, icx - 1, icy + 6);
        g.DrawLine(&chk, icx - 1, icy + 6, icx + 7, icy - 5);
    } else if (m->isError) {
        Gdiplus::Pen ex(badgeFg, 2.4f);
        ex.SetStartCap(Gdiplus::LineCapRound);
        ex.SetEndCap(Gdiplus::LineCapRound);
        g.DrawLine(&ex, icx, icy - 7, icx, icy + 2);
        Gdiplus::SolidBrush dotBr(badgeFg);
        g.FillEllipse(&dotBr, icx - 1.6f, icy + 5.0f, 3.2f, 3.2f);
    } else {
        Gdiplus::Font fInfo(L"Segoe UI", 13.0f, Gdiplus::FontStyleBold);
        Gdiplus::SolidBrush bInfo(badgeFg);
        Gdiplus::StringFormat fmtC;
        fmtC.SetAlignment(Gdiplus::StringAlignmentCenter);
        fmtC.SetLineAlignment(Gdiplus::StringAlignmentCenter);
        g.DrawString(L"i", -1, &fInfo, Gdiplus::RectF((float)(icx - 16), (float)(icy - 16), 32.0f, 32.0f), &fmtC,
                     &bInfo);
    }

    // 5. Heading + Body
    Gdiplus::Font fHead(L"Segoe UI Semibold", 10.8f, Gdiplus::FontStyleBold);
    Gdiplus::Font fBody(L"Segoe UI", 8.8f, Gdiplus::FontStyleRegular);
    Gdiplus::Font fFoot(L"Segoe UI", 8.0f, Gdiplus::FontStyleRegular);
    Gdiplus::SolidBrush bDark(Gdiplus::Color(255, 15, 23, 42));
    Gdiplus::SolidBrush bBody(Gdiplus::Color(255, 71, 85, 105));
    Gdiplus::SolidBrush bMuted(Gdiplus::Color(255, 107, 114, 128));

    const float textX = 62.0f;
    const float textW = (float)(w - 76);
    g.DrawString(m->heading.c_str(), -1, &fHead, Gdiplus::RectF(textX, (float)(kTitleH + 13), textW, 24.0f), nullptr,
                 &bDark);

    if (m->deviceLine.empty() == false && (m->isSuccess || m->isYesNo)) {
        Gdiplus::Rect card(62, kTitleH + 40, w - 76, 30);
        std::unique_ptr<Gdiplus::GraphicsPath> cp(MakeRoundRect(card, 6));
        Gdiplus::SolidBrush cardFill(Gdiplus::Color(255, 248, 250, 252));
        Gdiplus::Pen cardBorder(Gdiplus::Color(255, 226, 232, 240), 1.0f);
        g.FillPath(&cardFill, cp.get());
        g.DrawPath(&cardBorder, cp.get());

        Gdiplus::SolidBrush bAccent(m->isSuccess ? Gdiplus::Color(255, 21, 128, 61)
                                                 : Gdiplus::Color(255, 0, 103, 192));
        Gdiplus::Font fDev(L"Segoe UI Semibold", 8.5f, Gdiplus::FontStyleBold);
        Gdiplus::StringFormat fmtL;
        fmtL.SetLineAlignment(Gdiplus::StringAlignmentCenter);
        g.DrawString(m->deviceLine.c_str(), -1, &fDev,
                     Gdiplus::RectF((float)(card.X + 10), (float)card.Y, (float)(card.Width - 20), (float)card.Height),
                     &fmtL, &bAccent);

        g.DrawString(m->body.c_str(), -1, &fBody,
                     Gdiplus::RectF(textX, (float)(kTitleH + 78), textW, (float)(h - kFooterH - kTitleH - 82)),
                     nullptr, &bBody);
    } else {
        g.DrawString(m->body.c_str(), -1, &fBody,
                     Gdiplus::RectF(textX, (float)(kTitleH + 40), textW, (float)(h - kFooterH - kTitleH - 46)), nullptr,
                     &bBody);
    }

    // Footer left watermark
    Gdiplus::StringFormat fmtFoot;
    fmtFoot.SetLineAlignment(Gdiplus::StringAlignmentCenter);
    g.DrawString(L"V-Tool Pro Utility V4.0", -1, &fFoot,
                 Gdiplus::RectF(14.0f, (float)(h - kFooterH), 200.0f, (float)kFooterH), &fmtFoot, &bMuted);

    // 6. Crisp 1px outer Windows 10 border
    Gdiplus::Pen outerPen(Gdiplus::Color(255, 180, 188, 200), 1.0f);
    g.DrawRectangle(&outerPen, 0, 0, w - 1, h - 1);
}

void DrawWin10Button(Gdiplus::Graphics& g, const RECT& rc, const wchar_t* label, const DialogModel* m) {
    g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
    g.SetTextRenderingHint(Gdiplus::TextRenderingHintClearTypeGridFit);

    Gdiplus::SolidBrush footerBr(Gdiplus::Color(255, 243, 244, 246));
    g.FillRectangle(&footerBr, Gdiplus::Rect(rc.left, rc.top, rc.right - rc.left, rc.bottom - rc.top));

    Gdiplus::Rect r(rc.left, rc.top, rc.right - rc.left - 1, rc.bottom - rc.top - 1);
    std::unique_ptr<Gdiplus::GraphicsPath> p(MakeRoundRect(r, 5));

    // Windows 10 Fluent Accent Blue (#0067C0) for standard/success, or refined Crimson (#C42B1C) for error
    const bool err = m && m->isError;
    const bool hov = m && m->okHover;
    Gdiplus::Color fill = err ? (hov ? Gdiplus::Color(255, 178, 34, 22) : Gdiplus::Color(255, 196, 43, 28))
                              : (hov ? Gdiplus::Color(255, 0, 90, 168) : Gdiplus::Color(255, 0, 103, 192));
    Gdiplus::SolidBrush br(fill);
    g.FillPath(&br, p.get());

    Gdiplus::Font f(L"Segoe UI Semibold", 9.2f, Gdiplus::FontStyleBold);
    Gdiplus::SolidBrush tb(Gdiplus::Color(255, 255, 255, 255));
    Gdiplus::StringFormat fmt;
    fmt.SetAlignment(Gdiplus::StringAlignmentCenter);
    fmt.SetLineAlignment(Gdiplus::StringAlignmentCenter);
    g.DrawString(label, -1, &f, Gdiplus::RectF((float)r.X, (float)r.Y, (float)r.Width, (float)r.Height), &fmt, &tb);
}

void DrawWin10NoButton(Gdiplus::Graphics& g, const RECT& rc, const DialogModel* m) {
    g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
    g.SetTextRenderingHint(Gdiplus::TextRenderingHintClearTypeGridFit);

    Gdiplus::SolidBrush footerBr(Gdiplus::Color(255, 243, 244, 246));
    g.FillRectangle(&footerBr, Gdiplus::Rect(rc.left, rc.top, rc.right - rc.left, rc.bottom - rc.top));

    Gdiplus::Rect r(rc.left, rc.top, rc.right - rc.left - 1, rc.bottom - rc.top - 1);
    std::unique_ptr<Gdiplus::GraphicsPath> p(MakeRoundRect(r, 5));
    const bool hov = m && m->noHover;
    Gdiplus::SolidBrush br(hov ? Gdiplus::Color(255, 229, 231, 235) : Gdiplus::Color(255, 255, 255, 255));
    Gdiplus::Pen pen(Gdiplus::Color(255, 203, 213, 225), 1.0f);
    g.FillPath(&br, p.get());
    g.DrawPath(&pen, p.get());

    Gdiplus::Font f(L"Segoe UI Semibold", 9.2f, Gdiplus::FontStyleBold);
    Gdiplus::SolidBrush tb(Gdiplus::Color(255, 51, 65, 85));
    Gdiplus::StringFormat fmt;
    fmt.SetAlignment(Gdiplus::StringAlignmentCenter);
    fmt.SetLineAlignment(Gdiplus::StringAlignmentCenter);
    g.DrawString(L"No", -1, &f, Gdiplus::RectF((float)r.X, (float)r.Y, (float)r.Width, (float)r.Height), &fmt, &tb);
}

LRESULT CALLBACK Win10DlgProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    auto* m = reinterpret_cast<DialogModel*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    switch (msg) {
        case WM_CREATE: {
            auto* cs = reinterpret_cast<CREATESTRUCTW*>(lp);
            m = reinterpret_cast<DialogModel*>(cs->lpCreateParams);
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(m));
            ApplyWin10DwmEffects(hwnd);
            RECT rc{};
            GetClientRect(hwnd, &rc);
            const int btnY = rc.bottom - (kFooterH + 28) / 2;
            if (m && m->isYesNo) {
                CreateWindowExW(0, L"BUTTON", L"No", WS_CHILD | WS_VISIBLE | BS_OWNERDRAW, rc.right - 14 - 84 - 8 - 84,
                                btnY, 84, 28, hwnd, reinterpret_cast<HMENU>(kIdBtnNo), nullptr, nullptr);
                CreateWindowExW(0, L"BUTTON", L"Yes", WS_CHILD | WS_VISIBLE | BS_OWNERDRAW, rc.right - 14 - 84, btnY,
                                84, 28, hwnd, reinterpret_cast<HMENU>(kIdBtnOk), nullptr, nullptr);
            } else {
                CreateWindowExW(0, L"BUTTON", L"OK", WS_CHILD | WS_VISIBLE | BS_OWNERDRAW, rc.right - 14 - 88, btnY, 88,
                                28, hwnd, reinterpret_cast<HMENU>(kIdBtnOk), nullptr, nullptr);
            }
            return 0;
        }
        case WM_ERASEBKGND:
            return 1;
        case WM_PAINT: {
            PAINTSTRUCT ps{};
            HDC hdc = BeginPaint(hwnd, &ps);
            RECT rc{};
            GetClientRect(hwnd, &rc);
            HDC mem = CreateCompatibleDC(hdc);
            HBITMAP bmp = CreateCompatibleBitmap(hdc, std::max(1L, rc.right), std::max(1L, rc.bottom));
            HGDIOBJ old = SelectObject(mem, bmp);
            PaintWin10Dialog(hwnd, mem, m);
            BitBlt(hdc, 0, 0, rc.right, rc.bottom, mem, 0, 0, SRCCOPY);
            SelectObject(mem, old);
            DeleteObject(bmp);
            DeleteDC(mem);
            EndPaint(hwnd, &ps);
            return 0;
        }
        case WM_DRAWITEM: {
            auto* di = reinterpret_cast<DRAWITEMSTRUCT*>(lp);
            if (di->CtlID == kIdBtnOk) {
                Gdiplus::Graphics g(di->hDC);
                const wchar_t* lbl = (m && m->isYesNo) ? L"Yes" : (m && m->isSuccess ? L"Done" : L"OK");
                DrawWin10Button(g, di->rcItem, lbl, m);
                return TRUE;
            }
            if (di->CtlID == kIdBtnNo) {
                Gdiplus::Graphics g(di->hDC);
                DrawWin10NoButton(g, di->rcItem, m);
                return TRUE;
            }
            break;
        }
        case WM_NCHITTEST: {
            POINT pt{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
            ScreenToClient(hwnd, &pt);
            RECT rc{};
            GetClientRect(hwnd, &rc);
            if (pt.y >= 0 && pt.y < kTitleH && pt.x < rc.right - 44) return HTCAPTION;
            return HTCLIENT;
        }
        case WM_MOUSEMOVE: {
            if (!m) break;
            TRACKMOUSEEVENT tme{sizeof(tme), TME_LEAVE, hwnd, 0};
            TrackMouseEvent(&tme);
            POINT pt{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
            RECT rc{};
            GetClientRect(hwnd, &rc);
            const bool overClose = (pt.y >= 1 && pt.y < kTitleH && pt.x >= rc.right - 42 && pt.x < rc.right - 1);
            if (overClose != m->closeHover) {
                m->closeHover = overClose;
                RECT inv{rc.right - 44, 0, rc.right, kTitleH};
                InvalidateRect(hwnd, &inv, FALSE);
            }
            break;
        }
        case WM_MOUSELEAVE:
            if (m && m->closeHover) {
                m->closeHover = false;
                RECT rc{};
                GetClientRect(hwnd, &rc);
                RECT inv{rc.right - 44, 0, rc.right, kTitleH};
                InvalidateRect(hwnd, &inv, FALSE);
            }
            break;
        case WM_LBUTTONUP: {
            if (!m) break;
            POINT pt{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
            RECT rc{};
            GetClientRect(hwnd, &rc);
            if (pt.y >= 1 && pt.y < kTitleH && pt.x >= rc.right - 42 && pt.x < rc.right - 1) {
                m->closed = true;
                DestroyWindow(hwnd);
                return 0;
            }
            break;
        }
        case WM_COMMAND:
            if (LOWORD(wp) == kIdBtnOk) {
                if (m) {
                    m->resultYes = true;
                    m->closed = true;
                }
                DestroyWindow(hwnd);
                return 0;
            }
            if (LOWORD(wp) == kIdBtnNo) {
                if (m) {
                    m->resultYes = false;
                    m->closed = true;
                }
                DestroyWindow(hwnd);
                return 0;
            }
            break;
        case WM_KEYDOWN:
            if (wp == VK_RETURN || wp == VK_ESCAPE) {
                if (m) m->closed = true;
                DestroyWindow(hwnd);
                return 0;
            }
            break;
        case WM_CLOSE:
            if (m) m->closed = true;
            DestroyWindow(hwnd);
            return 0;
        default:
            break;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

void ShowWin10Modal(HWND owner, DialogModel& model, int dlgW, int dlgH) {
    static bool registered = false;
    if (!registered) {
        WNDCLASSEXW wc{sizeof(wc)};
        wc.style = CS_DROPSHADOW;
        wc.lpfnWndProc = Win10DlgProc;
        wc.hInstance = GetModuleHandleW(nullptr);
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        wc.lpszClassName = L"VToolWin10Modal";
        RegisterClassExW(&wc);
        registered = true;
    }

    int x = CW_USEDEFAULT, y = CW_USEDEFAULT;
    if (owner) {
        RECT r{};
        GetWindowRect(owner, &r);
        x = r.left + ((r.right - r.left) - dlgW) / 2;
        y = r.top + ((r.bottom - r.top) - dlgH) / 2;
    }

    HWND dlg = CreateWindowExW(WS_EX_TOPMOST, L"VToolWin10Modal", model.windowTitle.c_str(), WS_POPUP | WS_VISIBLE, x,
                               y, dlgW, dlgH, owner, nullptr, GetModuleHandleW(nullptr), &model);
    if (!dlg) {
        MessageBoxW(owner, model.body.c_str(), model.windowTitle.c_str(), MB_OK | MB_TOPMOST | MB_SETFOREGROUND);
        return;
    }

    if (owner) EnableWindow(owner, FALSE);
    SetForegroundWindow(dlg);

    MSG msg{};
    while (!model.closed && IsWindow(dlg) && GetMessageW(&msg, nullptr, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    if (owner) {
        EnableWindow(owner, TRUE);
        SetForegroundWindow(owner);
    }
}

} // namespace

namespace VToolDialog {

void Ok(HWND owner, const wchar_t* title, const wchar_t* body) {
    const std::wstring t = title ? title : L"V-Tool Pro Utility V4.0";
    const std::wstring b = body ? body : L"";
    const bool isErr = b.find(L"did not") != std::wstring::npos || b.find(L"fail") != std::wstring::npos ||
                       b.find(L"not registered") != std::wstring::npos || b.find(L"missing") != std::wstring::npos ||
                       b.find(L"Error") != std::wstring::npos;

    std::wstring heading = isErr ? L"Operation could not be completed" : t;
    if (b.find(L"211") != std::wstring::npos) heading = L"Find My iPhone is Enabled (Error 211)";
    else if (b.find(L"not registered") != std::wstring::npos) heading = L"Serial Not Registered";

    DialogModel model;
    model.isSuccess = false;
    model.isError = isErr;
    model.windowTitle = t;
    model.heading = heading;
    model.body = b;

    ShowWin10Modal(owner, model, 430, 238);
}

bool Confirm(HWND owner, const wchar_t* title, const wchar_t* body) {
    return MessageBoxW(owner, body, title, MB_OKCANCEL | MB_ICONINFORMATION | MB_TOPMOST) == IDOK;
}

void ShowSuccessForm(HWND owner, const std::wstring& modelName, const std::wstring& iosVersion,
                     const std::wstring& serial, bool isHiddenMode) {
    DialogModel model;
    model.isSuccess = true;
    model.isError = false;
    model.windowTitle = L"V-Tool Pro Utility V4.0";
    model.heading = isHiddenMode ? L"Hidden Process Success" : L"Bypass MDM Success";
    model.deviceLine = (modelName.empty() ? L"iOS Device" : modelName) +
                       (iosVersion.empty() ? L"" : L"  |  iOS " + iosVersion) +
                       (serial.empty() ? L"" : L"  |  " + serial);
    model.body = isHiddenMode
                     ? L"Completed. Device is restarting to apply changes."
                     : L"Completed. Keep Wi-Fi OFF until Setup Assistant finishes.";

    ShowWin10Modal(owner, model, 380, 198);
}

bool ShowUpdatePrompt(HWND owner, const std::wstring& currentVersion, const std::wstring& latestVersion,
                      bool hasDownloadUrl) {
    DialogModel model;
    model.isSuccess = false;
    model.isError = false;
    model.isYesNo = true;
    model.windowTitle = L"V-Tool Pro Utility V4.0";
    model.heading = L"Update Available";
    model.deviceLine = L"Current: v" + currentVersion + L"   ->   Latest: v" + latestVersion;
    model.body = hasDownloadUrl
                     ? L"Download and install the new version now?\r\nClick No to exit."
                     : L"A new version is available.\r\nClick No to exit.";

    ShowWin10Modal(owner, model, 386, 204);
    return model.resultYes;
}

} // namespace VToolDialog
