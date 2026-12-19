/* ------------------------------------------------------------------
   ui.cpp  —  自绘 UI 层：Direct2D 绘制 + DirectWrite 文字 + 命中测试
   见 ui.h 的设计说明。
   ------------------------------------------------------------------ */
#include "ui.h"

#include <d2d1.h>
#include <dwrite.h>

/* d2d1 / dwrite 不静态链接：托盘常驻期间不加载，只有打开设置窗才 LoadLibrary，
   关窗即释放，省下 9 MB 左右的工作集 */
typedef HRESULT (WINAPI *PFN_D2D1CreateFactory)(D2D1_FACTORY_TYPE, REFIID, const void*, void**);
typedef HRESULT (WINAPI *PFN_DWriteCreateFactory)(DWRITE_FACTORY_TYPE, REFIID, IUnknown**);

#pragma comment(lib, "uxtheme.lib")
#pragma comment(lib, "ole32.lib")

#ifndef GET_X_LPARAM
#define GET_X_LPARAM(lp) ((int)(short)LOWORD(lp))
#define GET_Y_LPARAM(lp) ((int)(short)HIWORD(lp))
#endif

#define UI_MAX_W   256

UiState g_ui;

static ID2D1Factory*          s_d2d;
static IDWriteFactory*        s_dw;
static ID2D1HwndRenderTarget* s_rt;
static ID2D1SolidColorBrush*  s_br;
static IDWriteTextFormat*     s_fmt[FT_COUNT][3];
static HWND                   s_hwnd;
static int                    s_dpi = 96;
static BOOL                   s_com;
static HMODULE                s_libD2D, s_libDW;

static UiW   s_w[UI_MAX_W];
static int   s_n;
static UiW   s_fw[24];
static int   s_fn;
static UiW   s_ov[12];      /* 模态浮层：不滚动、画在最上面、独占命中 */
static int   s_ovn;

/* 下拉列表用的是同一套绘图原语，先声明 */
static void ListPaint(HWND h);

/* ==================================================================
   调色板：浅色 / 深色
   浅色沿用 v1.9 的原值（一个色都不改），深色是对着它重新配的一套。
   ================================================================== */
UiTh g_th;

static BOOL s_dark    = FALSE;
static BOOL s_themeOK = FALSE;

static void PaletteLight(void)
{
    g_th.bg      = 0xF3F5F8; g_th.card    = 0xFFFFFF; g_th.line   = 0xE2E7EF;
    g_th.lineSoft= 0xEFF2F7; g_th.inputBg = 0xFFFFFF; g_th.track  = 0xE4E9F1;
    g_th.ok      = 0x12A150;
    g_th.text    = 0x1D2432; g_th.text2   = 0x596273; g_th.muted  = 0x939CAB;
    g_th.dis     = 0xBFC6D1;
    g_th.accent  = 0x2F6FEB; g_th.accentD = 0x1D5BD6; g_th.accentL = 0xE9F0FE;
    g_th.onAccent= 0xFFFFFF; g_th.danger  = 0xD9433F; g_th.dangerD = 0xC2362F;
    g_th.disBg   = 0xF6F8FB; g_th.disBd   = 0xEDF0F5; g_th.disAccent = 0xCBD4E2;
    g_th.fieldBdHot = 0xC5CFDE;
    g_th.boxBg   = 0xFFFFFF; g_th.boxBd   = 0xD3DBE7;
    g_th.boxBdHot= 0xBFCFE6; g_th.boxBdDis = 0xE9EDF3;
    g_th.checkBg = 0xF4F6FA; g_th.checkBd = 0xE6EAF2;
    g_th.thumbBg = 0xFFFFFF; g_th.thumbBd = 0xDCE2EC;
    g_th.swOff   = 0xD5DBE5; g_th.swOffHot = 0xC9D0DC;
    g_th.swOffDis= 0xEDF0F5; g_th.swKnob  = 0xFFFFFF; g_th.swKnobDis = 0xFFFFFF;
    g_th.ghostHot= 0xEEF2F8; g_th.btnHot  = 0xF8FAFD;
    g_th.btnDown = 0xEDF1F7; g_th.btnBdHot = 0xCFD8E6;
    g_th.popBd   = 0xD8DFEA;
    g_th.closeHot= 0xFBE9EA; g_th.closeDown = 0xF4D2D5;
    g_th.closeIcon = 0x8A93A4; g_th.closeIconHot = 0xD93A3F; g_th.closeIconDown = 0xC02A31;
    g_th.shadow  = 0x1D2432; g_th.shadowA = 0.035f;
    g_th.scrim   = 0x0B1220; g_th.scrimA  = 0.34f;
}

static void PaletteDark(void)
{
    /* 底色 19 1C 20 → 卡片 22 26 2B（亮一档）；凹槽 1D 21 26（暗一档） */
    g_th.bg      = 0x191C20; g_th.card    = 0x22262B; g_th.line   = 0x33383F;
    g_th.lineSoft= 0x2B3037; g_th.inputBg = 0x1D2126; g_th.track  = 0x2E343B;
    g_th.ok      = 0x35C77B;
    g_th.text    = 0xE7EAF0; g_th.text2   = 0xAEB6C2; g_th.muted  = 0x808A97;
    g_th.dis     = 0x5B636E;
    g_th.accent  = 0x4C8DFF; g_th.accentD = 0x3A79EE; g_th.accentL = 0x24324A;
    g_th.onAccent= 0xFFFFFF; g_th.danger  = 0xE0605C; g_th.dangerD = 0xC94C49;
    g_th.disBg   = 0x24282D; g_th.disBd   = 0x2E3339; g_th.disAccent = 0x2E4C77;
    g_th.fieldBdHot = 0x4E5763;
    g_th.boxBg   = 0x1F2328; g_th.boxBd   = 0x4B5461;
    g_th.boxBdHot= 0x6B7788; g_th.boxBdDis = 0x323840;
    g_th.checkBg = 0x2C3239; g_th.checkBd = 0x3E4650;
    g_th.thumbBg = 0x3A4149; g_th.thumbBd = 0x4A525C;
    g_th.swOff   = 0x3C434C; g_th.swOffHot = 0x474F5A;
    g_th.swOffDis= 0x2C3137; g_th.swKnob  = 0xF2F4F7; g_th.swKnobDis = 0x5E6773;
    g_th.ghostHot= 0x2C3238; g_th.btnHot  = 0x2A2F36;
    g_th.btnDown = 0x262B31; g_th.btnBdHot = 0x4E5866;
    g_th.popBd   = 0x3E4651;
    g_th.closeHot= 0x3A2A2E; g_th.closeDown = 0x4B2F33;
    g_th.closeIcon = 0x8B93A0; g_th.closeIconHot = 0xF0726F; g_th.closeIconDown = 0xD2524F;
    g_th.shadow  = 0x000000; g_th.shadowA = 0.45f;
    g_th.scrim   = 0x000000; g_th.scrimA  = 0.52f;
}

BOOL SysPrefersDark(void)
{
    HKEY k = NULL;
    DWORD v = 1, sz = sizeof(v), type = 0;
    if (RegOpenKeyExW(HKEY_CURRENT_USER,
                      L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
                      0, KEY_QUERY_VALUE, &k) == ERROR_SUCCESS) {
        RegQueryValueExW(k, L"AppsUseLightTheme", NULL, &type, (LPBYTE)&v, &sz);
        RegCloseKey(k);
    }
    return v == 0 ? TRUE : FALSE;
}

void UiThemeRefresh(void)
{
    int want;
    if (g_cfg.theme == 2)      want = 1;
    else if (g_cfg.theme == 1) want = 0;
    else                       want = SysPrefersDark() ? 1 : 0;

    if (s_themeOK && want == (s_dark ? 1 : 0)) return;
    s_dark = want ? TRUE : FALSE;
    if (s_dark) PaletteDark(); else PaletteLight();
    s_themeOK = TRUE;

    /* 画刷只有一个、颜色每帧现设，所以这里不需要重建任何东西；
       调用方负责 InvalidateRect。 */
}

BOOL  UiThemeIsDark(void) { UiThemeRefresh(); return s_dark; }
const UiTh* UiTheme(void) { UiThemeRefresh(); return &g_th; }


D2D1_COLOR_F UiCol(unsigned rgb, float a)
{
    return D2D1::ColorF(((rgb >> 16) & 0xFF) / 255.0f,
                        ((rgb >> 8) & 0xFF) / 255.0f,
                        (rgb & 0xFF) / 255.0f, a);
}

static D2D1_COLOR_F C(unsigned rgb) { return UiCol(rgb, 1.0f); }
static D2D1_COLOR_F Ca(unsigned rgb, float a) { return UiCol(rgb, a); }

static D2D1_COLOR_F FromRef(COLORREF c) { return UiCol(RGB(GetRValue(c), GetGValue(c), GetBValue(c)), 1.0f); }
static unsigned RefToRgb(COLORREF c) { return ((unsigned)GetRValue(c) << 16) | ((unsigned)GetGValue(c) << 8) | GetBValue(c); }

static void SetBrush(D2D1_COLOR_F c)
{
    if (s_br) s_br->SetColor(c);
}

static BOOL MakeFormats(void)
{
    const wchar_t* fams[3] = { L"Microsoft YaHei UI", L"Microsoft YaHei", L"Segoe UI" };
    const float size[FT_COUNT] = { 15.5f, 13.5f, 13.0f, 11.5f, 13.0f };
    const DWRITE_FONT_WEIGHT wgt[FT_COUNT] = {
        DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_FONT_WEIGHT_SEMI_BOLD,
        DWRITE_FONT_WEIGHT_NORMAL, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_FONT_WEIGHT_NORMAL
    };

    for (int st = 0; st < FT_COUNT; st++) {
        for (int al = 0; al < 3; al++) {
            if (s_fmt[st][al]) { s_fmt[st][al]->Release(); s_fmt[st][al] = NULL; }

            /* 三种对齐必须是三个独立对象：QueryInterface 拿回来的是同一个，
               一起改对齐会让所有文字都变成最后一次设的那种。 */
            IDWriteTextFormat* g = NULL;
            for (int k = 0; k < 3 && !g; k++) {
                if (FAILED(s_dw->CreateTextFormat(fams[k], NULL, wgt[st],
                        DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
                        size[st], L"zh-CN", &g))) {
                    g = NULL;
                }
            }
            if (!g) return FALSE;

            g->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
            g->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
            g->SetTextAlignment(al == 0 ? DWRITE_TEXT_ALIGNMENT_LEADING
                              : al == 1 ? DWRITE_TEXT_ALIGNMENT_CENTER
                                        : DWRITE_TEXT_ALIGNMENT_TRAILING);

            DWRITE_TRIMMING tr;
            tr.granularity = DWRITE_TRIMMING_GRANULARITY_CHARACTER;
            tr.delimiter   = 0;
            tr.delimiterCount = 0;
            IDWriteInlineObject* ell = NULL;
            if (SUCCEEDED(s_dw->CreateEllipsisTrimmingSign(g, &ell)) && ell) {
                g->SetTrimming(&tr, ell);
                ell->Release();
            }
            s_fmt[st][al] = g;
        }
    }
    return TRUE;
}

BOOL UiInit(void)
{
    if (s_d2d) return TRUE;

    HRESULT hr = CoInitializeEx(NULL, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    s_com = SUCCEEDED(hr);

    if (!s_libD2D) s_libD2D = LoadLibraryW(L"d2d1.dll");
    if (!s_libDW)  s_libDW  = LoadLibraryW(L"dwrite.dll");
    if (!s_libD2D || !s_libDW) { UiShut(); return FALSE; }

    PFN_D2D1CreateFactory pfD2D =
        (PFN_D2D1CreateFactory)GetProcAddress(s_libD2D, "D2D1CreateFactory");
    PFN_DWriteCreateFactory pfDW =
        (PFN_DWriteCreateFactory)GetProcAddress(s_libDW, "DWriteCreateFactory");
    if (!pfD2D || !pfDW) { UiShut(); return FALSE; }

    if (FAILED(pfD2D(D2D1_FACTORY_TYPE_SINGLE_THREADED, __uuidof(ID2D1Factory),
                     NULL, (void**)&s_d2d)) || !s_d2d) {
        s_d2d = NULL;
        UiShut();
        return FALSE;
    }
    if (FAILED(pfDW(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
                    (IUnknown**)&s_dw)) || !s_dw) {
        s_dw = NULL;
        UiShut();
        return FALSE;
    }
    return MakeFormats();
}

void UiShut(void)
{
    if (s_rt)     { s_rt->Release();  s_rt = NULL; }
    if (s_br)     { s_br->Release();  s_br = NULL; }
    for (int st = 0; st < FT_COUNT; st++)
        for (int al = 0; al < 3; al++)
            if (s_fmt[st][al]) { s_fmt[st][al]->Release(); s_fmt[st][al] = NULL; }
    if (s_dw)  { s_dw->Release();  s_dw = NULL; }
    if (s_d2d) { s_d2d->Release(); s_d2d = NULL; }
    if (s_com) { CoUninitialize(); s_com = FALSE; }
    if (s_libDW)  { FreeLibrary(s_libDW);  s_libDW = NULL; }
    if (s_libD2D) { FreeLibrary(s_libD2D); s_libD2D = NULL; }
}

void UiSetDpi(int dpi)
{
    if (dpi < 48) dpi = 96;
    s_dpi = dpi;
    if (s_rt) s_rt->SetDpi((float)dpi, (float)dpi);
}

void UiResize(int pxW, int pxH)
{
    if (s_rt && pxW > 0 && pxH > 0)
        s_rt->Resize(D2D1::SizeU((UINT32)pxW, (UINT32)pxH));
}

static BOOL EnsureRT(HWND h)
{
    if (s_rt) return TRUE;
    if (!s_d2d) return FALSE;

    RECT rc;
    GetClientRect(h, &rc);
    int pw = rc.right > 0 ? rc.right : 1;
    int ph = rc.bottom > 0 ? rc.bottom : 1;

    D2D1_RENDER_TARGET_PROPERTIES rp = D2D1::RenderTargetProperties();
    rp.dpiX = (float)s_dpi;
    rp.dpiY = (float)s_dpi;
    /* 软件光栅：设置页是静态界面，CPU 画一次几毫秒，但不用碰 D3D 设备，
       省掉显卡驱动那一坨线程与上百 MB 提交内存 */
    rp.type = D2D1_RENDER_TARGET_TYPE_SOFTWARE;

    D2D1_HWND_RENDER_TARGET_PROPERTIES hp =
        D2D1::HwndRenderTargetProperties(h, D2D1::SizeU((UINT32)pw, (UINT32)ph),
                                         D2D1_PRESENT_OPTIONS_NONE);

    ID2D1HwndRenderTarget* rt = NULL;
    if (FAILED(s_d2d->CreateHwndRenderTarget(rp, hp, &rt)) || !rt) return FALSE;
    s_rt = rt;

    if (!s_br) {
        if (FAILED(s_rt->CreateSolidColorBrush(C(CLR_ACCENT), &s_br))) {
            s_br = NULL;
            return FALSE;
        }
    }
    return TRUE;
}

float UiClientWDip(void) { return s_rt ? s_rt->GetSize().width  : 0.0f; }
float UiClientHDip(void) { return s_rt ? s_rt->GetSize().height : 0.0f; }

void UiInvalidate(void)
{
    if (s_hwnd) InvalidateRect(s_hwnd, NULL, FALSE);
}

/* ==================================================================
   绘图原语
   ================================================================== */
static void FillRR(float x, float y, float w, float h, float r, D2D1_COLOR_F col)
{
    SetBrush(col);
    s_rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(x, y, x + w, y + h), r, r), s_br);
}

static void StrokeRR(float x, float y, float w, float h, float r, D2D1_COLOR_F col, float sw)
{
    SetBrush(col);
    s_rt->DrawRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(x, y, x + w, y + h), r, r), s_br, sw);
}

static void FillRect2(float x, float y, float w, float h, D2D1_COLOR_F col)
{
    SetBrush(col);
    s_rt->FillRectangle(D2D1::RectF(x, y, x + w, y + h), s_br);
}

static void Txt(const wchar_t* s, float x, float y, float w, float h,
                int style, int align, D2D1_COLOR_F col, float a)
{
    if (!s || !s[0] || w <= 1.0f || !s_rt || !s_br) return;
    if (style < 0 || style >= FT_COUNT) style = FT_BODY;
    if (align < 0 || align > 2) align = 0;
    IDWriteTextFormat* f = s_fmt[style][align];
    if (!f) return;
    D2D1_COLOR_F c = col;
    c.a = a;
    SetBrush(c);
    s_rt->DrawTextW(s, (UINT32)wcslen(s), f, D2D1::RectF(x, y, x + w, y + h), s_br,
                    D2D1_DRAW_TEXT_OPTIONS_CLIP, DWRITE_MEASURING_MODE_NATURAL);
}

static void TxtS(const wchar_t* s, float x, float y, float w, float h,
                 int style, int align, unsigned rgb)
{
    Txt(s, x, y, w, h, style, align, C(rgb), 1.0f);
}

void UiTextRaw(const wchar_t* s, float x, float y, float w, float h,
               int style, int align, unsigned rgb, float a)
{
    if (!s_rt) return;
    Txt(s, x, y, w, h, style, align, C(rgb), a);
}

/* 单行文本宽度：勾选框组要按内容自适应铺开，必须能先量出字宽 */
float UiTextWidth(const wchar_t* s, int style)
{
    if (!s || !s[0] || !s_dw) return 0.0f;
    if (style < 0 || style >= FT_COUNT) style = FT_BODY;
    IDWriteTextLayout* lay = NULL;
    float w = 0.0f;
    if (SUCCEEDED(s_dw->CreateTextLayout(s, (UINT32)wcslen(s), s_fmt[style][0],
                                        1200.0f, 200.0f, &lay)) && lay) {
        DWRITE_TEXT_METRICS tm;
        if (SUCCEEDED(lay->GetMetrics(&tm))) w = tm.width;
        lay->Release();
    }
    return w;
}

/* 圆形（画开关旋钮） */
static void FillCircle(float cx, float cy, float r, D2D1_COLOR_F col)
{
    SetBrush(col);
    s_rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), r, r), s_br);
}

/* ==================================================================
   控件绘制
   ================================================================== */
static void DrawCard(const UiW& w)
{
    /* 一点点投影，让卡片从底色上浮起来（深色用更重的黑色，否则等于没画） */
    FillRR(w.x + 0.5f, w.y + 2.0f, w.w - 1.0f, w.h - 1.0f, 10.5f, Ca(g_th.shadow, g_th.shadowA));
    FillRR(w.x, w.y, w.w, w.h, 10.0f, C(CLR_CARD));
    StrokeRR(w.x + 0.5f, w.y + 0.5f, w.w - 1.0f, w.h - 1.0f, 10.0f, C(CLR_LINE), 1.0f);
    if (w.text && w.text[0])
        TxtS(w.text, w.x + 16.0f, w.y + 12.0f, w.w - 32.0f, 20.0f, FT_H2, 0, CLR_TEXT);
}

static void DrawSwitch(const UiW& w)
{
    float tw = 36.0f, th = 20.0f;
    float tw2 = w.w > 0 ? w.w : tw;
    float th2 = w.h > 0 ? w.h : th;
    float x = w.x, y = w.y + (w.h - th2) * 0.5f;

    if (w.dis) {
        FillRR(x, y, tw2, th2, th2 * 0.5f, C(g_th.swOffDis));
        FillCircle(x + th2 * 0.5f + 2.0f, y + th2 * 0.5f, th2 * 0.5f - 3.0f, C(g_th.swKnobDis));
        return;
    }
    if (w.v) {
        FillRR(x, y, tw2, th2, th2 * 0.5f, w.hot ? C(CLR_ACCENT_D) : C(CLR_ACCENT));
        FillCircle(x + tw2 - th2 * 0.5f - 2.0f, y + th2 * 0.5f, th2 * 0.5f - 3.0f, C(g_th.swKnob));
    } else {
        FillRR(x, y, tw2, th2, th2 * 0.5f, w.hot ? C(g_th.swOffHot) : C(g_th.swOff));
        FillCircle(x + th2 * 0.5f + 2.0f, y + th2 * 0.5f, th2 * 0.5f - 3.0f, C(g_th.swKnob));
    }
    if (w.focus) StrokeRR(x - 2.5f, y - 2.5f, tw2 + 5.0f, th2 + 5.0f, th2 * 0.5f + 2.5f,
                          Ca(CLR_ACCENT, 0.35f), 1.5f);
}

static void NumText(const UiW& w, wchar_t* out, int cch)
{
    if (g_ui.editing && g_ui.editId == w.id) {
        out[0] = 0;
        lstrcpynW(out, g_ui.buf, cch);
        return;
    }
    /* 时/分（max 恰为 23 / 59）补零到两位，读起来像 09:05 */
    if (!(g_ui.editing && g_ui.editId == w.id) && (w.vmax == 23 || w.vmax == 59) && w.v >= 0 && w.v < 10)
        _snwprintf_s(out, cch, _TRUNCATE, L"0%d", w.v);
    else
        _snwprintf_s(out, cch, _TRUNCATE, L"%d", w.v);
}

static void DrawNum(const UiW& w)
{
    float x = w.x, y = w.y, ww = w.w, hh = w.h;
    float rnd = 7.0f;

    if (w.dis) {
        FillRR(x, y, ww, hh, rnd, C(g_th.disBg));
        StrokeRR(x + 0.5f, y + 0.5f, ww - 1.0f, hh - 1.0f, rnd, C(g_th.disBd), 1.0f);
    } else {
        FillRR(x, y, ww, hh, rnd, C(g_th.inputBg));
        StrokeRR(x + 0.5f, y + 0.5f, ww - 1.0f, hh - 1.0f, rnd,
                 w.focus ? C(CLR_ACCENT) : (w.hot ? C(g_th.fieldBdHot) : C(CLR_LINE)),
                 w.focus ? 1.5f : 1.0f);
        if (w.focus && !(g_ui.editing && g_ui.editId == w.id))
            StrokeRR(x - 2.0f, y - 2.0f, ww + 4.0f, hh + 4.0f, rnd + 2.0f, Ca(CLR_ACCENT, 0.18f), 1.0f);
    }

    float zw = 18.0f;
    unsigned gcol = w.dis ? CLR_DIS : CLR_TEXT2;
    TxtS(L"\u2212", x, y, zw, hh, FT_BODY, 1, gcol);                    /* − */
    TxtS(L"+", x + ww - zw, y, zw, hh, FT_BODY, 1, gcol);

    wchar_t buf[24];
    NumText(w, buf, _countof(buf));
    float tx = x + zw, tw = ww - zw * 2.0f;

    if (g_ui.editing && g_ui.editId == w.id) {
        TxtS(buf, tx, y, tw, hh, FT_BODY, 1, CLR_TEXT);
        /* 光标：贴在最右一个字符之后 */
        float cwid = 0.0f;
        if (buf[0]) {
            IDWriteTextLayout* lay = NULL;
            if (SUCCEEDED(s_dw->CreateTextLayout(buf, (UINT32)wcslen(buf), s_fmt[FT_BODY][0],
                                                200.0f, hh, &lay)) && lay) {
                DWRITE_TEXT_METRICS tm;
                if (SUCCEEDED(lay->GetMetrics(&tm))) cwid = tm.width;
                lay->Release();
            }
        }
        if (g_ui.caretOn) {
            float cxp = tx + tw * 0.5f + cwid * 0.5f + 1.0f;
            FillRect2(cxp, y + 5.0f, 1.4f, hh - 10.0f, C(CLR_ACCENT));
        }
    } else {
        TxtS(buf, tx, y, tw, hh, FT_BODY, 1, w.dis ? CLR_DIS : CLR_TEXT);
    }
}

static void SegRect(const UiW& w, int i, float* ox, float* ow)
{
    int n = w.nopts > 0 ? w.nopts : 1;
    float gap = 2.0f;
    float cw = (w.w - gap * (n - 1)) / n;
    *ox = w.x + i * (cw + gap);
    *ow = cw;
}

static void DrawSeg(const UiW& w, BOOL multi)
{
    /* 多选标签组（星期）用「浅底 + 细边」的容器，和勾选组同一套语言：
       深色下只靠 CLR_TRACK 一层几乎看不出边界，用户会以为那排字是裸文本。 */
    if (multi) {
        FillRR(w.x, w.y, w.w, w.h, 8.0f, C(w.dis ? g_th.disBg : g_th.checkBg));
        StrokeRR(w.x + 0.5f, w.y + 0.5f, w.w - 1.0f, w.h - 1.0f, 8.0f,
                 C(w.dis ? g_th.disBd : g_th.checkBd), 1.0f);
    } else {
        FillRR(w.x, w.y, w.w, w.h, 8.0f, C(w.dis ? g_th.disBg : CLR_TRACK));
    }

    for (int i = 0; i < w.nopts; i++) {
        float ox, ow;
        SegRect(w, i, &ox, &ow);
        BOOL on = multi ? ((w.v >> i) & 1) != 0 : (w.v == i);

        if (on) {
            if (multi) {
                FillRR(ox + 1.0f, w.y + 2.0f, ow - 2.0f, w.h - 4.0f, 6.5f,
                       C(w.hot ? CLR_ACCENT_D : CLR_ACCENT));
            } else {
                FillRR(ox, w.y + 2.0f, ow, w.h - 4.0f, 6.5f, C(g_th.thumbBg));
                StrokeRR(ox + 0.5f, w.y + 2.5f, ow - 1.0f, w.h - 5.0f, 6.5f, C(g_th.thumbBd), 1.0f);
            }
        }
        unsigned col = w.dis ? CLR_DIS
                     : on ? (multi ? g_th.onAccent : CLR_TEXT)
                          : (w.hot ? CLR_TEXT : CLR_TEXT2);
        TxtS(w.opts[i], ox, w.y, ow, w.h, FT_BTN, 1, col);
    }
    if (w.focus) StrokeRR(w.x - 2.0f, w.y - 2.0f, w.w + 4.0f, w.h + 4.0f, 9.5f, Ca(CLR_ACCENT, 0.25f), 1.0f);
}

/* 多选复选框组：方框 + 文字。跟 SEG/TAG 的「实心药丸」故意拉开区别——
   实心 = 单选，方框打勾 = 可多选，用户不用试就知道两种控件不是一回事。

   排版按内容自适应（方框 16 + 间距 8 + 文字实测宽，项间固定 18），整组外面套一个浅底圆角容器，
   所以「这几个方框是一件事」本身就有视觉边界；也顺带解决了原来按等分格摆放时
   「2 项被拉得很开、4 项挤在一起」的不一致。 */
#define CK_BOX      16.0f
#define CK_BOXGAP    8.0f
#define CK_ITEMGAP  18.0f
#define CK_PADX      9.0f

static float CheckItemW(const UiW& w, int i)
{
    const wchar_t* s = (w.opts && i < w.nopts && w.opts[i]) ? w.opts[i] : L"";
    return CK_BOX + CK_BOXGAP + UiTextWidth(s, FT_BODY);
}

static float CheckTotalW(const UiW& w)
{
    float t = CK_PADX * 2.0f;
    for (int i = 0; i < w.nopts; i++) {
        t += CheckItemW(w, i);
        if (i + 1 < w.nopts) t += CK_ITEMGAP;
    }
    return t;
}

static void CheckItemRect(const UiW& w, int i, float* px, float* pw)
{
    float x = w.x + CK_PADX;
    for (int k = 0; k < i; k++) x += CheckItemW(w, k) + CK_ITEMGAP;
    *px = x;
    *pw = CheckItemW(w, i);
}

static int CheckIndexAt(const UiW& w, float mx)
{
    for (int i = 0; i < w.nopts; i++) {
        float x, cw;
        CheckItemRect(w, i, &x, &cw);
        float lo = x - CK_ITEMGAP * 0.5f;
        float hi = x + cw + CK_ITEMGAP * 0.5f;
        if (mx >= lo && (mx <= hi || i == w.nopts - 1)) return i;
    }
    return 0;
}

static void DrawCheck(const UiW& w)
{
    float tw = CheckTotalW(w);
    if (tw > w.w) tw = w.w;
    float cy = w.y + w.h * 0.5f;

    /* 分组底：浅填充 + 1 DIP 细边，把这一组圈在一起 */
    FillRR(w.x, w.y, tw, w.h, 8.0f, C(w.dis ? g_th.disBg : g_th.checkBg));
    StrokeRR(w.x + 0.5f, w.y + 0.5f, tw - 1.0f, w.h - 1.0f, 8.0f,
             C(w.dis ? g_th.disBd : g_th.checkBd), 1.0f);

    for (int i = 0; i < w.nopts; i++) {
        float ox, ow;
        CheckItemRect(w, i, &ox, &ow);
        BOOL on = ((w.v >> i) & 1) != 0;

        float bx = ox;
        float by = cy - CK_BOX * 0.5f;
        if (on) {
            FillRR(bx, by, CK_BOX, CK_BOX, 4.5f, C(w.dis ? g_th.disAccent : CLR_ACCENT));
            float kx = bx + 4.0f, ky = by + 8.0f;
            SetBrush(C(g_th.onAccent));
            s_rt->DrawLine(D2D1::Point2F(kx, ky), D2D1::Point2F(kx + 2.6f, ky + 2.8f), s_br, 1.7f);
            s_rt->DrawLine(D2D1::Point2F(kx + 2.6f, ky + 2.8f), D2D1::Point2F(kx + 8.0f, ky - 3.6f), s_br, 1.7f);
        } else {
            FillRR(bx, by, CK_BOX, CK_BOX, 4.5f, C(g_th.boxBg));
            StrokeRR(bx + 0.5f, by + 0.5f, CK_BOX - 1.0f, CK_BOX - 1.0f, 4.5f,
                     C(w.dis ? g_th.boxBdDis : (w.hot ? g_th.boxBdHot : g_th.boxBd)), 1.0f);
        }
        TxtS(w.opts[i], bx + CK_BOX + CK_BOXGAP - 1.0f, w.y,
             ow - CK_BOX - CK_BOXGAP + 4.0f, w.h, FT_BODY, 0,
             w.dis ? CLR_DIS : (on ? CLR_TEXT : CLR_TEXT2));
    }
    if (w.focus) StrokeRR(w.x - 2.0f, w.y - 2.0f, tw + 4.0f, w.h + 4.0f, 9.5f, Ca(CLR_ACCENT, 0.25f), 1.0f);
}

/* 单选网格（两行三列）：一个容器、内部按键位排 6 格，
   视觉上是一次「选格」，不会像两条分段那样被误读成两个独立组。 */
#define GRID_ROWS 2
static void GridRect(const UiW& w, int i, float* px, float* py, float* pw, float* ph)
{
    int cols = (w.nopts + GRID_ROWS - 1) / GRID_ROWS;
    if (cols < 1) cols = 1;
    float pad = 3.0f, gap = 4.0f;
    float cw = (w.w - pad * 2.0f - gap * (cols - 1)) / cols;
    float ch = (w.h - pad * 2.0f - gap * (GRID_ROWS - 1)) / GRID_ROWS;
    int col = i % cols, row = i / cols;
    *px = w.x + pad + col * (cw + gap);
    *py = w.y + pad + row * (ch + gap);
    *pw = cw;
    *ph = ch;
}

static int GridIndexAt(const UiW& w, float mx, float my)
{
    float x, y, cw, ch;
    for (int i = 0; i < w.nopts; i++) {
        GridRect(w, i, &x, &y, &cw, &ch);
        if (mx >= x - 2.0f && mx <= x + cw + 2.0f && my >= y - 2.0f && my <= y + ch + 2.0f)
            return i;
    }
    return -1;
}

static void DrawGrid(const UiW& w)
{
    FillRR(w.x, w.y, w.w, w.h, 9.0f, C(w.dis ? g_th.disBg : g_th.inputBg));
    StrokeRR(w.x + 0.5f, w.y + 0.5f, w.w - 1.0f, w.h - 1.0f, 9.0f,
             C(w.dis ? g_th.disBd : CLR_LINE), 1.0f);

    /* 单元格分隔线：不画的话 6 格会糊成一片文字，读不出"这是 6 个可选格" */
    if (w.nopts > 1) {
        int cols = (w.nopts + GRID_ROWS - 1) / GRID_ROWS;
        if (cols < 1) cols = 1;
        float pad = 3.0f, gap = 4.0f;
        float cw = (w.w - pad * 2.0f - gap * (cols - 1)) / cols;
        float ch = (w.h - pad * 2.0f - gap * (GRID_ROWS - 1)) / GRID_ROWS;
        unsigned ln = w.dis ? g_th.disBd : g_th.text;
        for (int c = 1; c < cols; c++) {
            float lx = w.x + pad + c * (cw + gap) - gap * 0.5f;
            FillRect2(lx, w.y + pad + 2.0f, 1.0f, w.h - pad * 2.0f - 4.0f, Ca(ln, w.dis ? 1.0f : 0.07f));
        }
        for (int r = 1; r < GRID_ROWS; r++) {
            float ly = w.y + pad + r * (ch + gap) - gap * 0.5f;
            FillRect2(w.x + pad + 4.0f, ly, w.w - pad * 2.0f - 8.0f, 1.0f, Ca(ln, w.dis ? 1.0f : 0.07f));
        }
    }

    for (int i = 0; i < w.nopts; i++) {
        float x, y, cw, ch;
        GridRect(w, i, &x, &y, &cw, &ch);
        BOOL on = (w.v == i);
        if (on) {
            FillRR(x, y, cw, ch, 6.5f, C(w.dis ? g_th.disAccent : (w.hot ? CLR_ACCENT_D : CLR_ACCENT)));
        }
        TxtS(w.opts[i], x, y, cw, ch, FT_BTN, 1,
             w.dis ? CLR_DIS : (on ? g_th.onAccent : CLR_TEXT2));
    }
    if (w.focus) StrokeRR(w.x - 2.0f, w.y - 2.0f, w.w + 4.0f, w.h + 4.0f, 10.5f, Ca(CLR_ACCENT, 0.25f), 1.0f);
}

static void DrawSlider(const UiW& w)
{
    float trackX = w.x + 7.0f;
    float trackW = w.w - 14.0f;
    float cy = w.y + w.h * 0.5f;
    float range = (float)(w.vmax - w.vmin);
    float t = range > 0 ? (float)(w.v - w.vmin) / range : 0.0f;
    if (t < 0) t = 0;
    if (t > 1) t = 1;
    float kx = trackX + trackW * t;

    FillRR(trackX, cy - 2.0f, trackW, 4.0f, 2.0f, C(w.dis ? g_th.disBd : CLR_TRACK));
    if (!w.dis) {
        FillRR(trackX, cy - 2.0f, (kx - trackX) > 1.0f ? (kx - trackX) : 1.0f, 4.0f, 2.0f,
               C(g_ui.dragId == w.id ? CLR_ACCENT_D : CLR_ACCENT));
        FillCircle(kx, cy, 9.0f, Ca(CLR_ACCENT, g_ui.dragId == w.id ? 0.16f : 0.10f));
        FillCircle(kx, cy, 6.5f, C(g_th.thumbBg));
        StrokeRR(kx - 6.5f, cy - 6.5f, 13.0f, 13.0f, 6.5f, C(CLR_ACCENT), 2.0f);
    } else {
        FillCircle(kx, cy, 5.5f, C(g_th.thumbBg));
        StrokeRR(kx - 5.5f, cy - 5.5f, 11.0f, 11.0f, 5.5f, C(g_th.thumbBd), 1.5f);
    }
    if (w.focus) StrokeRR(w.x - 1.0f, w.y, w.w + 2.0f, w.h, 8.0f, Ca(CLR_ACCENT, 0.25f), 1.0f);
}

static void DrawBtn(const UiW& w)
{
    int variant = w.pad;         /* 0 次 1 主 2 幽灵 */
    BOOL down = (g_ui.press == w.id && w.hot);
    float r = 7.0f;

    if (w.dis) {
        if (variant == BTN_PRIMARY || variant == BTN_DANGER) {
            FillRR(w.x, w.y, w.w, w.h, r, C(g_th.disAccent));
            TxtS(w.text, w.x, w.y, w.w, w.h, FT_BTN, 1, g_th.onAccent);
        } else {
            FillRR(w.x, w.y, w.w, w.h, r, C(g_th.disBg));
            StrokeRR(w.x + 0.5f, w.y + 0.5f, w.w - 1.0f, w.h - 1.0f, r, C(g_th.disBd), 1.0f);
            TxtS(w.text, w.x, w.y, w.w, w.h, FT_BTN, 1, CLR_DIS);
        }
        return;
    }

    if (variant == BTN_PRIMARY || variant == BTN_DANGER) {
        BOOL danger = (variant == BTN_DANGER);
        unsigned base = (down || w.hot) ? (danger ? g_th.dangerD : CLR_ACCENT_D)
                                        : (danger ? g_th.danger  : CLR_ACCENT);
        FillRR(w.x, w.y + (down ? 1.0f : 0.0f), w.w, w.h, r, C(base));
        TxtS(w.text, w.x, w.y + (down ? 1.0f : 0.0f), w.w, w.h, FT_BTN, 1, g_th.onAccent);
    } else if (variant == BTN_GHOST) {
        if (w.hot) FillRR(w.x, w.y, w.w, w.h, r, C(g_th.ghostHot));
        TxtS(w.text, w.x, w.y, w.w, w.h, FT_BTN, 1, w.hot ? CLR_TEXT : CLR_TEXT2);
    } else if (variant == BTN_XCLOSE) {
        /* 关闭：不用字形（✕ 在各字体下粗细/基线都不稳），直接画两根 1.4 DIP 的线。
           常态只留一根灰线，悬停给浅红圆底 + 红叉，按下再深一档。 */
        float cx = w.x + w.w * 0.5f;
        float cy = w.y + w.h * 0.5f + (down ? 0.5f : 0.0f);
        if (w.hot) FillCircle(cx, cy, w.h * 0.5f, C(down ? g_th.closeDown : g_th.closeHot));
        unsigned ic = down ? g_th.closeIconDown : (w.hot ? g_th.closeIconHot : g_th.closeIcon);
        float arm = 5.0f;
        SetBrush(C(ic));
        s_rt->DrawLine(D2D1::Point2F(cx - arm, cy - arm), D2D1::Point2F(cx + arm, cy + arm), s_br, 1.4f);
        s_rt->DrawLine(D2D1::Point2F(cx + arm, cy - arm), D2D1::Point2F(cx - arm, cy + arm), s_br, 1.4f);
    } else {
        FillRR(w.x, w.y, w.w, w.h, r, C(down ? g_th.btnDown : (w.hot ? g_th.btnHot : g_th.card)));
        StrokeRR(w.x + 0.5f, w.y + 0.5f, w.w - 1.0f, w.h - 1.0f, r,
                 C(w.hot ? g_th.btnBdHot : CLR_LINE), 1.0f);
        TxtS(w.text, w.x, w.y, w.w, w.h, FT_BTN, 1, CLR_TEXT);
    }
    if (w.focus) StrokeRR(w.x - 2.0f, w.y - 2.0f, w.w + 4.0f, w.h + 4.0f, r + 2.0f, Ca(CLR_ACCENT, 0.22f), 1.0f);
}

static void DrawCombo(const UiW& w)
{
    float x = w.x, y = w.y, ww = w.w, hh = w.h, rnd = 7.0f;

    FillRR(x, y, ww, hh, rnd, C(w.dis ? g_th.disBg : g_th.inputBg));
    StrokeRR(x + 0.5f, y + 0.5f, ww - 1.0f, hh - 1.0f, rnd,
             w.focus ? C(CLR_ACCENT) : (w.hot ? C(g_th.fieldBdHot) : C(CLR_LINE)),
             w.focus ? 1.5f : 1.0f);

    TxtS(w.text && w.text[0] ? w.text : L"请选择", x + 10.0f, y, ww - 34.0f, hh,
         FT_BODY, 0, w.dis ? CLR_DIS : (w.text && w.text[0] ? CLR_TEXT : CLR_MUTED));

    /* 右侧向下小三角 */
    float cx = x + ww - 15.0f, cy = y + hh * 0.5f;
    SetBrush(C(w.dis ? CLR_DIS : CLR_TEXT2));
    D2D1_POINT_2F pts[3] = {
        D2D1::Point2F(cx - 4.5f, cy - 2.0f),
        D2D1::Point2F(cx + 4.5f, cy - 2.0f),
        D2D1::Point2F(cx,        cy + 3.0f)
    };
    ID2D1PathGeometry* geo = NULL;
    ID2D1GeometrySink* snk = NULL;
    if (SUCCEEDED(s_d2d->CreatePathGeometry(&geo)) && geo &&
        SUCCEEDED(geo->Open(&snk)) && snk) {
        snk->BeginFigure(pts[0], D2D1_FIGURE_BEGIN_FILLED);
        snk->AddLine(pts[1]);
        snk->AddLine(pts[2]);
        snk->EndFigure(D2D1_FIGURE_END_CLOSED);
        snk->Close();
        s_rt->FillGeometry(geo, s_br);
    }
    if (snk) snk->Release();
    if (geo) geo->Release();

    if (w.focus) StrokeRR(x - 2.0f, y - 2.0f, ww + 4.0f, hh + 4.0f, rnd + 2.0f, Ca(CLR_ACCENT, 0.18f), 1.0f);
}

static void DrawSwatch(const UiW& w)
{
    unsigned rgb = RefToRgb(w.col);
    FillRR(w.x, w.y, w.w, w.h, 6.0f, UiCol(rgb, 1.0f));
    StrokeRR(w.x + 0.5f, w.y + 0.5f, w.w - 1.0f, w.h - 1.0f, 6.0f, Ca(g_th.onAccent, 0.55f), 1.0f);
    StrokeRR(w.x + 0.5f, w.y + 0.5f, w.w - 1.0f, w.h - 1.0f, 6.0f,
             w.hot ? C(CLR_ACCENT) : Ca(g_th.text, 0.18f), 1.0f);
}

static void DrawHole(const UiW& w)
{
    FillRR(w.x, w.y, w.w, w.h, 7.0f, C(g_th.inputBg));
    StrokeRR(w.x + 0.5f, w.y + 0.5f, w.w - 1.0f, w.h - 1.0f, 7.0f,
             w.focus ? C(CLR_ACCENT) : C(CLR_LINE), w.focus ? 1.5f : 1.0f);
}

/* 模态对话框底板：三层外扩的半透明圆角当"柔和投影"，
   深色下投影是黑、浅色下是极淡的墨蓝，两套都靠 g_th.shadow/shadowA 统一。 */
static void DrawDialog(const UiW& w)
{
    for (int i = 3; i >= 1; i--) {
        float o = (float)i * 3.0f;
        FillRR(w.x - o, w.y - o + 3.0f, w.w + o * 2.0f, w.h + o * 2.0f, 12.0f + o,
               Ca(g_th.shadow, g_th.shadowA * 0.30f / (float)i));
    }
    FillRR(w.x, w.y, w.w, w.h, 12.0f, C(CLR_CARD));
    StrokeRR(w.x + 0.5f, w.y + 0.5f, w.w - 1.0f, w.h - 1.0f, 12.0f, C(CLR_LINE), 1.0f);
}

static void DrawWidget(const UiW& w)
{
    switch (w.kind) {
    case UK_CARD:   DrawCard(w); break;
    case UK_TEXT: {
        /* col 非 0 时用它当字色：确认浮层里用来补画"被遮暗的文案" */
        unsigned col = w.dis ? CLR_DIS : (w.style == FT_SMALL ? CLR_MUTED : CLR_TEXT);
        if (w.col) col = ((unsigned)GetRValue(w.col) << 16) | ((unsigned)GetGValue(w.col) << 8) | (unsigned)GetBValue(w.col);
        TxtS(w.text, w.x, w.y, w.w, w.h, w.style, w.align, col);
        break;
    }
    case UK_SWITCH: DrawSwitch(w); break;
    case UK_NUM:    DrawNum(w); break;
    case UK_SEG:    DrawSeg(w, FALSE); break;
    case UK_TAG:    DrawSeg(w, TRUE); break;
    case UK_GRID:   DrawGrid(w); break;
    case UK_CHECK:  DrawCheck(w); break;
    case UK_SLIDER: DrawSlider(w); break;
    case UK_BTN:    DrawBtn(w); break;
    case UK_COMBO:  DrawCombo(w); break;
    case UK_SWATCH: DrawSwatch(w); break;
    case UK_HOLE:   DrawHole(w); break;
    case UK_DIALOG: DrawDialog(w); break;
    case UK_SEP:    FillRect2(w.x, w.y, w.w, 1.0f, C(CLR_LINE_SOFT)); break;
    default: break;
    }
}

/* ==================================================================
   控件表 / 命中测试
   ================================================================== */
void UiReset(void)
{
    s_n = 0;
    s_fn = 0;
    s_ovn = 0;
}

void UiAdd(const UiW& w)
{
    if (s_n >= UI_MAX_W) return;
    s_w[s_n] = w;
    if (s_w[s_n].kind == UK_SWITCH) {
        if (s_w[s_n].w <= 0) s_w[s_n].w = 36.0f;
        if (s_w[s_n].h <= 0) s_w[s_n].h = 20.0f;
    }
    s_n++;
}

void UiAddFixed(const UiW& w)
{
    if (s_fn >= (int)(sizeof(s_fw) / sizeof(s_fw[0]))) return;
    s_fw[s_fn++] = w;
}

void UiAddOverlay(const UiW& w)
{
    if (s_ovn >= (int)(sizeof(s_ov) / sizeof(s_ov[0]))) return;
    s_ov[s_ovn++] = w;
}

BOOL UiOverlayActive(void) { return s_ovn > 0; }

int UiCount(void) { return s_n; }
const UiW* UiItems(void) { return s_w; }

const UiW* UiFind(int id)
{
    if (!id) return NULL;
    for (int i = 0; i < s_n; i++)
        if (s_w[i].id == id) return &s_w[i];
    for (int i = 0; i < s_fn; i++)
        if (s_fw[i].id == id) return &s_fw[i];
    for (int i = 0; i < s_ovn; i++)
        if (s_ov[i].id == id) return &s_ov[i];
    return NULL;
}

static BOOL Interactive(int kind)
{
    return kind == UK_SWITCH || kind == UK_NUM || kind == UK_SEG || kind == UK_TAG ||
           kind == UK_GRID || kind == UK_CHECK ||
           kind == UK_SLIDER || kind == UK_BTN || kind == UK_COMBO || kind == UK_SWATCH;
}

static int HitIn(const UiW* arr, int n, float x, float y)
{
    for (int i = n - 1; i >= 0; i--) {
        const UiW& w = arr[i];
        if (!Interactive(w.kind)) continue;
        if (x >= w.x && x <= w.x + w.w && y >= w.y && y <= w.y + w.h) return w.id;
    }
    return 0;
}

int UiHitTest(float x, float yRaw)
{
    /* 浮层存在时它独占命中：底下的按钮一律点不到（真模态） */
    if (s_ovn) return HitIn(s_ov, s_ovn, x, yRaw);
    /* 固定条永远在最上层 */
    int h = HitIn(s_fw, s_fn, x, yRaw);
    if (h) return h;
    return HitIn(s_w, s_n, x, yRaw + g_ui.scroll);
}

/* ==================================================================
   数值框的键盘输入
   ================================================================== */
static void BeginEdit(const UiW& w)
{
    g_ui.editing = TRUE;
    g_ui.editId  = w.id;
    g_ui.bufLen  = _snwprintf_s(g_ui.buf, _countof(g_ui.buf), _TRUNCATE, L"%d", w.v);
    if (g_ui.bufLen < 0) g_ui.bufLen = 0;
    g_ui.bufAll  = TRUE;
    g_ui.caretOn = TRUE;
}

static void CommitEdit(void)
{
    if (!g_ui.editing) return;
    int id = g_ui.editId;
    int v = 0;
    BOOL has = FALSE;
    for (int i = 0; i < g_ui.bufLen; i++) {
        wchar_t c = g_ui.buf[i];
        if (c >= L'0' && c <= L'9') { v = v * 10 + (c - L'0'); has = TRUE; if (v > 99999) v = 99999; }
        else if (c == L'-' && i == 0) { /* 负号后面按数字处理 */ }
    }
    g_ui.editing = FALSE;
    g_ui.editId  = 0;
    if (has) PageNumSet(id, v);
    UiInvalidate();
}

static void CancelEdit(void)
{
    g_ui.editing = FALSE;
    g_ui.editId = 0;
    UiInvalidate();
}

/* ==================================================================
   鼠标处理（页面在窗口过程里转发过来）
   ================================================================== */
static void SliderTo(const UiW& w, float mx)
{
    float trackX = w.x + 7.0f, trackW = w.w - 14.0f;
    float t = trackW > 0 ? (mx - trackX) / trackW : 0.0f;
    if (t < 0) t = 0;
    if (t > 1) t = 1;
    int v = w.vmin + (int)(t * (w.vmax - w.vmin) + 0.5f);
    PageSlide(w.id, v);
}

static int SegIndexAt(const UiW& w, float mx)
{
    int n = w.nopts > 0 ? w.nopts : 1;
    float gap = 2.0f;
    float cw = (w.w - gap * (n - 1)) / n;
    int i = (int)((mx - w.x) / (cw + gap));
    if (i < 0) i = 0;
    if (i > n - 1) i = n - 1;
    return i;
}

BOOL UiOnMouse(UINT msg, WPARAM wp, LPARAM lp)
{
    if (!s_rt) return FALSE;

    float mx = (float)GET_X_LPARAM(lp) * 96.0f / (float)s_dpi;
    float my = (float)GET_Y_LPARAM(lp) * 96.0f / (float)s_dpi;

    UiReset();
    PageBuild();

    int hit = UiHitTest(mx, my);
    const UiW* w = UiFind(hit);

    switch (msg) {
    case WM_MOUSEMOVE: {
        if (g_ui.dragId) {
            const UiW* d = UiFind(g_ui.dragId);
            if (d) SliderTo(*d, mx);
            return TRUE;
        }
        int newHot = (w && !w->dis) ? hit : 0;
        if (newHot != g_ui.hot) { g_ui.hot = newHot; UiInvalidate(); }
        return TRUE;
    }

    case WM_LBUTTONDOWN: {
        SetFocus(s_hwnd);
        if (g_ui.listOpen) {
            /* 点在下拉框自己是收起；点在别处先收起再按正常流程处理 */
            BOOL sameCombo = (w && w->kind == UK_COMBO);
            UiCloseList();
            if (sameCombo) { UiInvalidate(); return TRUE; }
        }
        if (g_ui.editing) CommitEdit();
        if (!w || w->dis) { g_ui.focus = 0; UiInvalidate(); return TRUE; }

        switch (w->kind) {
        case UK_SWITCH:
            g_ui.focus = hit;
            PageToggle(hit);
            break;
        case UK_TAG:
            g_ui.focus = hit;
            PageTag(hit, SegIndexAt(*w, mx));
            break;
        case UK_SEG:
            g_ui.focus = hit;
            PageSegSet(hit, SegIndexAt(*w, mx));
            break;
        case UK_GRID: {
            g_ui.focus = hit;
            int gi = GridIndexAt(*w, mx, my);
            if (gi >= 0) PageSegSet(hit, gi);
            break;
        }
        case UK_CHECK:
            g_ui.focus = hit;
            PageTag(hit, CheckIndexAt(*w, mx));
            break;
        case UK_COMBO:
            g_ui.focus = hit;
            PageAct(hit);
            break;
        case UK_BTN:
        case UK_SWATCH:
            g_ui.press = hit;
            break;
        case UK_NUM: {
            g_ui.focus = hit;
            float zw = 18.0f;
            if (mx < w->x + zw)             PageNumSet(hit, w->v - w->step);
            else if (mx > w->x + w->w - zw) PageNumSet(hit, w->v + w->step);
            else                            BeginEdit(*w);
            break;
        }
        case UK_SLIDER:
            g_ui.focus = hit;
            g_ui.dragId = hit;
            SetCapture(s_hwnd);
            SliderTo(*w, mx);
            break;
        default: break;
        }
        UiInvalidate();
        return TRUE;
    }

    case WM_LBUTTONUP: {
        if (g_ui.dragId) { g_ui.dragId = 0; ReleaseCapture(); UiInvalidate(); return TRUE; }
        if (g_ui.press) {
            int p = g_ui.press;
            g_ui.press = 0;
            if (p == hit) PageAct(p);
            UiInvalidate();
            return TRUE;
        }
        return TRUE;
    }

    case WM_LBUTTONDBLCLK:
        if (w && w->kind == UK_NUM) { g_ui.focus = hit; BeginEdit(*w); UiInvalidate(); return TRUE; }
        return FALSE;

    default: break;
    }
    return FALSE;
}

/* ==================================================================
   键盘
   ================================================================== */
static int NextFocus(int dir)
{
    /* 按控件表顺序找下一个可聚焦控件 */
    int cur = -1;
    for (int i = 0; i < s_n; i++) if (s_w[i].id == g_ui.focus) { cur = i; break; }
    for (int k = 1; k <= s_n; k++) {
        int i = cur + dir * k;
        if (i < 0 || i >= s_n) return g_ui.focus;
        if (!Interactive(s_w[i].kind) || s_w[i].dis) continue;
        return s_w[i].id;
    }
    return g_ui.focus;
}

BOOL UiOnKey(UINT vk, BOOL shift)
{
    (void)shift;
    UiReset();
    PageBuild();

    if (g_ui.editing) {
        if (vk == VK_RETURN) { CommitEdit(); return TRUE; }
        if (vk == VK_ESCAPE) { CancelEdit(); return TRUE; }
        if (vk == VK_BACK) {
            if (g_ui.bufAll) { g_ui.bufLen = 0; g_ui.bufAll = FALSE; }
            else if (g_ui.bufLen > 0) g_ui.bufLen--;
            g_ui.buf[g_ui.bufLen] = 0;
            g_ui.caretOn = TRUE;
            UiInvalidate();
            return TRUE;
        }
        const UiW* w = UiFind(g_ui.editId);
        if (w && (vk == VK_UP || vk == VK_DOWN)) {
            int v = 0;
            for (int i = 0; i < g_ui.bufLen; i++)
                if (g_ui.buf[i] >= L'0' && g_ui.buf[i] <= L'9') v = v * 10 + (g_ui.buf[i] - L'0');
            v += (vk == VK_UP ? w->step : -w->step);
            g_ui.bufLen = _snwprintf_s(g_ui.buf, _countof(g_ui.buf), _TRUNCATE, L"%d", v);
            g_ui.bufAll = FALSE;
            UiInvalidate();
            return TRUE;
        }
        return TRUE;   /* 编辑中吞掉其它键，避免误触 */
    }

    if (vk == VK_TAB) {
        g_ui.focus = NextFocus(1);
        UiInvalidate();
        return TRUE;
    }

    const UiW* w = UiFind(g_ui.focus);
    if (!w || w->dis) return FALSE;

    switch (vk) {
    case VK_LEFT:
        if (w->kind == UK_SLIDER) PageSlide(w->id, w->v - (w->vmax - w->vmin) / 20 - 1);
        else if (w->kind == UK_NUM) PageNumSet(w->id, w->v - w->step);
        else if (w->kind == UK_SEG || w->kind == UK_GRID) PageSegSet(w->id, w->v > 0 ? w->v - 1 : 0);
        else return FALSE;
        return TRUE;
    case VK_RIGHT:
        if (w->kind == UK_SLIDER) PageSlide(w->id, w->v + (w->vmax - w->vmin) / 20 + 1);
        else if (w->kind == UK_NUM) PageNumSet(w->id, w->v + w->step);
        else if (w->kind == UK_SEG || w->kind == UK_GRID) PageSegSet(w->id, w->v < w->nopts - 1 ? w->v + 1 : w->v);
        else return FALSE;
        return TRUE;
    case VK_UP:
        if (w->kind == UK_NUM) { PageNumSet(w->id, w->v + w->step); return TRUE; }
        return FALSE;
    case VK_DOWN:
        if (w->kind == UK_NUM) { PageNumSet(w->id, w->v - w->step); return TRUE; }
        return FALSE;
    case VK_SPACE:
        if (w->kind == UK_SWITCH) { PageToggle(w->id); return TRUE; }
        if (w->kind == UK_BTN || w->kind == UK_COMBO) { PageAct(w->id); return TRUE; }
        return FALSE;
    case VK_RETURN:
        if (w->kind == UK_NUM) { BeginEdit(*w); UiInvalidate(); return TRUE; }
        if (w->kind == UK_BTN) { PageAct(w->id); return TRUE; }
        return FALSE;
    default: break;
    }
    return FALSE;
}

BOOL UiOnChar(wchar_t ch)
{
    if (!g_ui.editing) return FALSE;
    if (g_ui.bufAll) { g_ui.bufLen = 0; g_ui.buf[0] = 0; g_ui.bufAll = FALSE; }
    if ((ch >= L'0' && ch <= L'9') || (ch == L'-' && g_ui.bufLen == 0)) {
        if (g_ui.bufLen < (int)_countof(g_ui.buf) - 1) {
            g_ui.buf[g_ui.bufLen++] = ch;
            g_ui.buf[g_ui.bufLen] = 0;
            g_ui.caretOn = TRUE;
            UiInvalidate();
        }
    }
    return TRUE;
}

void UiBindHost(HWND h) { s_hwnd = h; }

/* ==================================================================
   绘制一帧
   ================================================================== */

void UiPaint(HWND h)
{
    s_hwnd = h;
    if (!EnsureRT(h)) return;
    UiThemeRefresh();

    PAINTSTRUCT ps;
    HDC hdc = BeginPaint(h, &ps);

    s_rt->BeginDraw();
    s_rt->SetTransform(D2D1::Matrix3x2F::Identity());
    s_rt->Clear(C(CLR_BG));

    float vw = (float)s_rt->GetSize().width;
    float vh = (float)s_rt->GetSize().height;
    float footH = 48.0f;
    float bodyH = vh - footH;
    if (bodyH < 0.0f) bodyH = 0.0f;

    /* ---- 正文（可滚动） ---- */
    s_rt->PushAxisAlignedClip(D2D1::RectF(0, 0, vw, bodyH), D2D1_ANTIALIAS_MODE_ALIASED);
    s_rt->SetTransform(D2D1::Matrix3x2F::Translation(0.0f, -g_ui.scroll));
    for (int i = 0; i < s_n; i++) DrawWidget(s_w[i]);
    s_rt->SetTransform(D2D1::Matrix3x2F::Identity());

    /* 滚动条：只在内容高于可视区时出现 */
    if (g_ui.contentH > g_ui.viewH + 0.5f && g_ui.viewH > 1.0f) {
        float trackY = 6.0f, trackH = bodyH - 12.0f;
        float th = trackH * (g_ui.viewH / g_ui.contentH);
        if (th < 28.0f) th = 28.0f;
        float maxs = g_ui.contentH - g_ui.viewH;
        float ty = trackY + (trackH - th) * (maxs > 0 ? g_ui.scroll / maxs : 0.0f);
        FillRR(vw - 8.0f, trackY, 4.0f, trackH, 2.0f, Ca(g_th.text, 0.06f));
        FillRR(vw - 8.0f, ty, 4.0f, th, 2.0f, Ca(g_th.text, 0.20f));
    }

    s_rt->PopAxisAlignedClip();

    /* ---- 底部条（固定） ---- */
    FillRect2(0, bodyH, vw, footH, C(CLR_BG));
    FillRect2(0, bodyH, vw, 1.0f, C(CLR_LINE));
    for (int i = 0; i < s_fn; i++) DrawWidget(s_fw[i]);

    /* ---- 模态浮层：先铺遮罩，再画卡片与按钮（画在最上面，盖住底栏） ---- */
    if (s_ovn) {
        FillRect2(0, 0, vw, vh, Ca(g_th.scrim, g_th.scrimA));
        s_rt->PushAxisAlignedClip(D2D1::RectF(0, 0, vw, vh), D2D1_ANTIALIAS_MODE_ALIASED);
        for (int i = 0; i < s_ovn; i++) DrawWidget(s_ov[i]);
        s_rt->PopAxisAlignedClip();
    }

    HRESULT hr = s_rt->EndDraw();
    EndPaint(h, &ps);

    if (hr == D2DERR_RECREATE_TARGET) {
        if (s_br) { s_br->Release(); s_br = NULL; }
        s_rt->Release();
        s_rt = NULL;
        InvalidateRect(h, NULL, FALSE);
    }
}

/* ==================================================================
   自绘弹出窗（下拉列表 / 托盘菜单）的圆角裁剪
   D2D 画的是圆角白卡，但窗口本身还是矩形，四角那一小块没画到的区域
   会显示成窗口底色（一块黑色矩形）。用窗口区域把四角切掉即可。
   ================================================================== */
static void UiRoundRegion(HWND h, int dpi, float radiusDip)
{
    RECT rc;
    GetWindowRect(h, &rc);
    int w = rc.right - rc.left;
    int hh = rc.bottom - rc.top;
    if (w <= 0 || hh <= 0) return;
    /* CreateRoundRectRgn 的宽高是「椭圆直径」，所以半径要乘 2 */
    int d2 = (int)(radiusDip * 2.0f * (float)(dpi > 0 ? dpi : 96) / 96.0f + 0.5f);
    HRGN rg = CreateRoundRectRgn(0, 0, w + 1, hh + 1, d2, d2);
    if (rg) SetWindowRgn(h, rg, TRUE);   /* 成功后区域归系统所有，不要再 DeleteObject */
}

/* ==================================================================
   自绘下拉列表
   ================================================================== */
#define DROP_CLASS L"FocusGuard.DropList"

typedef struct {
    const wchar_t* const* items;
    int    n;
    int    sel;
    int    hover;
    int    scroll;      /* 行 */
    int    rowH;        /* DIP */
    int    ownerId;
    HWND   owner;
    HWND   hwnd;
    ID2D1HwndRenderTarget* rt;
    ID2D1SolidColorBrush*  br;
    int    dpi;
} Drop;

static Drop s_drop;

static void DropClose(void)
{
    if (s_drop.hwnd && IsWindow(s_drop.hwnd)) DestroyWindow(s_drop.hwnd);
    s_drop.hwnd = NULL;
    g_ui.listOpen = FALSE;
}

void UiCloseList(void) { DropClose(); }
BOOL UiListIsOpen(void) { return s_drop.hwnd != NULL; }

static int DropVisibleRows(void)
{
    RECT rc;
    if (!s_drop.hwnd) return 0;
    GetClientRect(s_drop.hwnd, &rc);
    int hpx = rc.bottom;
    int hdip = MulDiv(hpx, 96, s_drop.dpi);
    return (hdip - 8) / s_drop.rowH;
}

static void DropDraw(void)
{
    Drop* d = &s_drop;
    if (!d->rt || !d->br) return;

    ID2D1HwndRenderTarget* saveRT = s_rt;
    ID2D1SolidColorBrush*  saveBR = s_br;
    s_rt = d->rt;
    s_br = d->br;
    UiThemeRefresh();

    d->rt->BeginDraw();
    d->rt->Clear(D2D1::ColorF(0, 0.0f));

    float w = (float)d->rt->GetSize().width;
    float h = (float)d->rt->GetSize().height;

    FillRR(0.5f, 0.5f, w - 1.0f, h - 1.0f, 8.0f, C(CLR_CARD));
    StrokeRR(0.5f, 0.5f, w - 1.0f, h - 1.0f, 8.0f, C(g_th.popBd), 1.0f);

    int rows = DropVisibleRows();
    for (int i = 0; i < rows; i++) {
        int idx = d->scroll + i;
        if (idx >= d->n) break;
        float ry = 4.0f + i * (float)d->rowH;
        if (idx == d->hover)
            FillRR(4.0f, ry, w - 8.0f, (float)d->rowH - 2.0f, 6.0f, C(CLR_ACCENT_L));
        if (idx == d->sel)
            FillRect2(4.0f, ry + 6.0f, 3.0f, (float)d->rowH - 14.0f, C(CLR_ACCENT));
        TxtS(d->items[idx], 14.0f, ry, w - 24.0f, (float)d->rowH - 2.0f, FT_BODY, 0,
             idx == d->sel ? CLR_ACCENT_D : CLR_TEXT);
    }

    HRESULT hr = d->rt->EndDraw();

    s_rt = saveRT;
    s_br = saveBR;

    if (hr == D2DERR_RECREATE_TARGET) {
        if (d->br) { d->br->Release(); d->br = NULL; }
        d->rt->Release();
        d->rt = NULL;
    }
}

static LRESULT CALLBACK DropProc(HWND h, UINT msg, WPARAM wp, LPARAM lp)
{
    Drop* d = &s_drop;

    switch (msg) {
    case WM_ERASEBKGND:
        return 1;

    case WM_PAINT:
        if (!d->rt) {
            RECT rc;
            GetClientRect(h, &rc);
            D2D1_RENDER_TARGET_PROPERTIES rp = D2D1::RenderTargetProperties();
            rp.dpiX = rp.dpiY = (float)d->dpi;
            rp.type = D2D1_RENDER_TARGET_TYPE_SOFTWARE;
            D2D1_HWND_RENDER_TARGET_PROPERTIES hp =
                D2D1::HwndRenderTargetProperties(h,
                    D2D1::SizeU(rc.right > 0 ? rc.right : 1, rc.bottom > 0 ? rc.bottom : 1),
                    D2D1_PRESENT_OPTIONS_NONE);
            ID2D1HwndRenderTarget* rt = NULL;
            if (s_d2d && SUCCEEDED(s_d2d->CreateHwndRenderTarget(rp, hp, &rt))) d->rt = rt;
        }
        if (d->rt && !d->br) {
            if (FAILED(d->rt->CreateSolidColorBrush(C(CLR_ACCENT), &d->br))) d->br = NULL;
        }
        {
            PAINTSTRUCT ps;
            BeginPaint(h, &ps);
            DropDraw();
            EndPaint(h, &ps);
        }
        return 0;

    case WM_MOUSEACTIVATE:
        return MA_NOACTIVATE;   /* 点列表绝不抢激活，否则属主窗的 WA_INACTIVE 会先把列表关掉 */

    case WM_MOUSEMOVE: {
        int y = GET_Y_LPARAM(lp) * 96 / d->dpi;
        int i = (y - 4) / d->rowH;
        int idx = d->scroll + i;
        if (idx < 0 || idx >= d->n) idx = -1;
        if (idx != d->hover) { d->hover = idx; InvalidateRect(h, NULL, FALSE); }
        return 0;
    }

    case WM_LBUTTONDOWN: {
        int y = GET_Y_LPARAM(lp) * 96 / d->dpi;
        int i = (y - 4) / d->rowH;
        int idx = d->scroll + i;
        if (idx >= 0 && idx < d->n) {
            int id = d->ownerId;
            DropClose();
            PageSegSet(id, idx);
            if (d->owner) {
                InvalidateRect(d->owner, NULL, FALSE);
                SetFocus(d->owner);
            }
        } else {
            DropClose();
        }
        return 0;
    }

    case WM_MOUSEWHEEL: {
        int delta = GET_WHEEL_DELTA_WPARAM(wp) > 0 ? -1 : 1;
        int rows = DropVisibleRows();
        int maxs = d->n - rows;
        if (maxs < 0) maxs = 0;
        int ns = d->scroll + delta;
        if (ns < 0) ns = 0;
        if (ns > maxs) ns = maxs;
        if (ns != d->scroll) { d->scroll = ns; InvalidateRect(h, NULL, FALSE); }
        return 0;
    }

    case WM_KEYDOWN:
        if (wp == VK_ESCAPE) { DropClose(); if (d->owner) SetFocus(d->owner); return 0; }
        if (wp == VK_DOWN || wp == VK_UP) {
            int ns = d->sel + (wp == VK_DOWN ? 1 : -1);
            if (ns < 0) ns = 0;
            if (ns >= d->n) ns = d->n - 1;
            d->sel = ns;
            int rows = DropVisibleRows();
            if (d->sel < d->scroll) d->scroll = d->sel;
            if (d->sel >= d->scroll + rows) d->scroll = d->sel - rows + 1;
            InvalidateRect(h, NULL, FALSE);
            return 0;
        }
        if (wp == VK_RETURN) {
            int id = d->ownerId, sel = d->sel;
            HWND ow = d->owner;
            DropClose();
            PageSegSet(id, sel);
            if (ow) { InvalidateRect(ow, NULL, FALSE); SetFocus(ow); }
            return 0;
        }
        return 0;

    case WM_KILLFOCUS:
        DropClose();
        return 0;

    case WM_DESTROY:
        if (d->br) { d->br->Release(); d->br = NULL; }
        if (d->rt) { d->rt->Release(); d->rt = NULL; }
        d->hwnd = NULL;
        return 0;
    }
    return DefWindowProcW(h, msg, wp, lp);
}

static void DropClassOnce(void)
{
    static BOOL done = FALSE;
    if (done) return;
    WNDCLASSEXW wc;
    ZeroMemory(&wc, sizeof(wc));
    wc.cbSize        = sizeof(wc);
    wc.style         = CS_DROPSHADOW;
    wc.lpfnWndProc   = DropProc;
    wc.hInstance     = g_hinst;
    wc.hCursor       = LoadCursorW(NULL, IDC_ARROW);
    wc.lpszClassName = DROP_CLASS;
    RegisterClassExW(&wc);
    done = TRUE;
}

void UiOpenList(int id, int pxLeft, int pxTop, int pxComboH, int pxWidth, int pxMaxH,
                const wchar_t* const* items, int n, int sel)
{
    DropClose();
    if (!items || n <= 0) return;
    DropClassOnce();

    Drop* d = &s_drop;
    ZeroMemory(d, sizeof(*d));
    d->items   = items;
    d->n       = n;
    d->sel     = sel;
    d->hover   = -1;
    d->rowH    = 30;
    d->ownerId = id;
    d->owner   = s_hwnd;
    d->dpi     = s_dpi;

    int hpx = pxMaxH;
    int wantPx = (n * d->rowH + 8) * s_dpi / 96;
    if (wantPx < hpx) hpx = wantPx;

    /* 定位：默认贴在控件正下方 4 DIP；下方放不下就整体翻到控件正上方（像系统下拉那样）。
       pxTop 是控件顶边，所以两种摆法都要用控件高度算，避免列表压住控件本身
       （早先一律贴工作区底边，列表会盖住下拉框，看起来像"点了没反应"）。 */
    POINT pt = { pxLeft, pxTop };
    ClientToScreen(s_hwnd, &pt);

    const int gap = MulDiv(4, s_dpi, 96);
    const int below = pt.y + pxComboH + gap;
    const int above = pt.y - gap - hpx;

    MONITORINFO mi;
    mi.cbSize = sizeof(mi);
    HMONITOR mon = MonitorFromPoint(pt, MONITOR_DEFAULTTONEAREST);
    GetMonitorInfoW(mon, &mi);
    if (below + hpx <= mi.rcWork.bottom)      pt.y = below;
    else if (above >= mi.rcWork.top)          pt.y = above;
    else                                      pt.y = mi.rcWork.bottom - hpx;
    if (pt.y < mi.rcWork.top)          pt.y = mi.rcWork.top;
    if (pt.x + pxWidth > mi.rcWork.right) pt.x = mi.rcWork.right - pxWidth;
    if (pt.x < mi.rcWork.left)            pt.x = mi.rcWork.left;

    d->hwnd = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_TOPMOST | WS_EX_NOACTIVATE, DROP_CLASS, L"",
                              WS_POPUP, pt.x, pt.y, pxWidth, hpx, s_hwnd, NULL, g_hinst, NULL);
    if (!d->hwnd) return;

    /* 圆角靠窗口区域裁出来：不裁的话圆角外面那圈会露出窗口底色（一块黑矩形） */
    UiRoundRegion(d->hwnd, d->dpi, 8.0f);

    g_ui.listOpen = TRUE;
    /* 不激活：一旦把前台/焦点抢过来，属主窗就收到 WM_ACTIVATE(WA_INACTIVE) 把列表关掉，
       表现就是「点了没反应」。show 用 NOACTIVATE，键盘从属主窗转发（UiListKey）。 */
    ShowWindow(d->hwnd, SW_SHOWNOACTIVATE);
    InvalidateRect(d->hwnd, NULL, FALSE);

    /* 让当前选中项可见 */
    RECT rc;
    GetClientRect(d->hwnd, &rc);
    int rows = (MulDiv(rc.bottom, 96, d->dpi) - 8) / d->rowH;
    if (rows < 1) rows = 1;
    if (d->sel >= rows) d->scroll = d->sel - rows + 1;
}

/* 列表不拿焦点，键盘由属主窗转发过来（↑↓ 移动、回车选中、Esc 关闭） */
BOOL UiListKey(UINT vk)
{
    Drop* d = &s_drop;
    if (!d->hwnd) return FALSE;

    if (vk == VK_ESCAPE) { DropClose(); return TRUE; }

    if (vk == VK_UP || vk == VK_DOWN) {
        int ns = d->sel + (vk == VK_DOWN ? 1 : -1);
        if (ns < 0) ns = 0;
        if (ns >= d->n) ns = d->n - 1;
        d->sel = ns;
        int rows = DropVisibleRows();
        if (d->sel < d->scroll) d->scroll = d->sel;
        if (d->sel >= d->scroll + rows) d->scroll = d->sel - rows + 1;
        InvalidateRect(d->hwnd, NULL, FALSE);
        return TRUE;
    }

    if (vk == VK_RETURN) {
        int id = d->ownerId, sel = d->sel;
        HWND ow = d->owner;
        DropClose();
        PageSegSet(id, sel);
        if (ow) { InvalidateRect(ow, NULL, FALSE); SetFocus(ow); }
        return TRUE;
    }
    return FALSE;
}

/* ==================================================================
   自绘弹出菜单（托盘右键）
   - 与设置页同一套视觉：圆角白卡 + 细边 + 系统投影
   - 左侧对勾列、悬停与键盘选中高亮、分隔线
   - 内部跑一个模态消息循环，返回命令 id（0 = 取消）
   ================================================================== */
#define MENU_CLASS L"FocusGuard.PopMenu"
#define MENU_PADY  3.0f
#define MENU_ROW   20.0f
#define MENU_SEP   6.0f
#define MENU_CHKW  16.0f
#define MENU_RPAD  10.0f
#define MENU_FT    FT_SMALL     /* 比正文小一号，密度接近系统菜单 */

typedef struct {
    const UiMenuItem* items;
    int   n;
    int   hover;
    int   sel;
    int   dpi;
    HWND  hwnd, owner;
    ID2D1HwndRenderTarget* rt;
    ID2D1SolidColorBrush*  br;
    int   result;
    BOOL  done;
    BOOL  hasChk;
} MenuWnd;

static MenuWnd s_menu;

BOOL UiMenuIsOpen(void) { return s_menu.hwnd != NULL; }

static float MenuMeasure(const wchar_t* s, int style)
{
    return UiTextWidth(s, style);
}

static float MenuItemY(const MenuWnd* m, int idx)
{
    float y = MENU_PADY;
    for (int i = 0; i < idx && i < m->n; i++)
        y += m->items[i].text ? MENU_ROW : MENU_SEP;
    return y;
}

/* 返回命中的项下标；分隔线、纯标题、空白都返回 -1 */
static int MenuHit(const MenuWnd* m, float yDip)
{
    float y = MENU_PADY;
    for (int i = 0; i < m->n; i++) {
        float hh = m->items[i].text ? MENU_ROW : MENU_SEP;
        if (yDip >= y && yDip < y + hh)
            return (m->items[i].text && m->items[i].id) ? i : -1;
        y += hh;
    }
    return -1;
}

/* 从 from 出发按 dir 找下一个可点项，找不到返回 -1 */
static int MenuNext(const MenuWnd* m, int from, int dir)
{
    int i = from;
    for (int k = 0; k <= m->n; k++) {
        i += dir;
        if (i < 0) i = m->n - 1;
        if (i >= m->n) i = 0;
        if (m->items[i].text && m->items[i].id) return i;
    }
    return -1;
}

static void MenuDraw(void)
{
    MenuWnd* m = &s_menu;
    if (!m->rt || !m->br) return;

    ID2D1HwndRenderTarget* saveRT = s_rt;
    ID2D1SolidColorBrush*  saveBR = s_br;
    s_rt = m->rt;
    s_br = m->br;
    UiThemeRefresh();

    m->rt->BeginDraw();
    m->rt->Clear(D2D1::ColorF(0, 0.0f));

    float w = (float)m->rt->GetSize().width;
    float h = (float)m->rt->GetSize().height;

    FillRR(0.5f, 0.5f, w - 1.0f, h - 1.0f, 10.0f, C(CLR_CARD));
    StrokeRR(0.5f, 0.5f, w - 1.0f, h - 1.0f, 10.0f, C(g_th.popBd), 1.0f);

    const float txtX = 8.0f + MENU_CHKW;

    for (int i = 0; i < m->n; i++) {
        const UiMenuItem* it = &m->items[i];
        float y = MenuItemY(m, i);
        if (!it->text) {
            FillRect2(8.0f, y + MENU_SEP * 0.5f, w - 16.0f, 1.0f, C(CLR_LINE_SOFT));
            continue;
        }
        if (i == m->hover || (i == m->sel && m->hover < 0 && m->sel >= 0))
            FillRR(3.0f, y + 1.0f, w - 6.0f, MENU_ROW - 2.0f, 5.0f, C(CLR_ACCENT_L));
        if (it->checked)
            TxtS(L"\u2713", 7.0f, y, MENU_CHKW, MENU_ROW, MENU_FT, 0,
                 it->dis ? CLR_DIS : CLR_ACCENT);
        TxtS(it->text, txtX, y, w - txtX - MENU_RPAD, MENU_ROW, MENU_FT, 0,
             it->dis ? CLR_DIS : CLR_TEXT);
    }

    HRESULT hr = m->rt->EndDraw();

    s_rt = saveRT;
    s_br = saveBR;

    if (hr == D2DERR_RECREATE_TARGET) {
        if (m->br) { m->br->Release(); m->br = NULL; }
        m->rt->Release();
        m->rt = NULL;
    }
}

static LRESULT CALLBACK MenuProc(HWND h, UINT msg, WPARAM wp, LPARAM lp)
{
    MenuWnd* m = &s_menu;

    switch (msg) {
    case WM_ERASEBKGND:
        return 1;

    case WM_PAINT: {
        if (!m->rt) {
            RECT rc;
            GetClientRect(h, &rc);
            D2D1_RENDER_TARGET_PROPERTIES rp = D2D1::RenderTargetProperties();
            rp.dpiX = rp.dpiY = (float)m->dpi;
            rp.type = D2D1_RENDER_TARGET_TYPE_SOFTWARE;
            D2D1_HWND_RENDER_TARGET_PROPERTIES hp =
                D2D1::HwndRenderTargetProperties(h,
                    D2D1::SizeU(rc.right > 0 ? rc.right : 1, rc.bottom > 0 ? rc.bottom : 1),
                    D2D1_PRESENT_OPTIONS_NONE);
            ID2D1HwndRenderTarget* rt = NULL;
            if (s_d2d && SUCCEEDED(s_d2d->CreateHwndRenderTarget(rp, hp, &rt))) m->rt = rt;
        }
        if (m->rt && !m->br) {
            if (FAILED(m->rt->CreateSolidColorBrush(C(CLR_ACCENT), &m->br))) m->br = NULL;
        }
        PAINTSTRUCT ps;
        BeginPaint(h, &ps);
        MenuDraw();
        EndPaint(h, &ps);
        return 0;
    }

    case WM_MOUSEMOVE: {
        float y = (float)GET_Y_LPARAM(lp) * 96.0f / (float)m->dpi;
        int idx = MenuHit(m, y);
        if (idx != m->hover) {
            m->hover = idx;
            if (idx >= 0) m->sel = idx;
            InvalidateRect(h, NULL, FALSE);
        }
        return 0;
    }

    case WM_LBUTTONDOWN: {
        float y = (float)GET_Y_LPARAM(lp) * 96.0f / (float)m->dpi;
        int idx = MenuHit(m, y);
        if (idx >= 0) {
            m->result = m->items[idx].id;
            DestroyWindow(h);
        }
        return 0;
    }

    case WM_KEYDOWN:
        if (wp == VK_ESCAPE) { DestroyWindow(h); return 0; }
        if (wp == VK_RETURN || wp == VK_SPACE) {
            if (m->sel >= 0 && m->sel < m->n && m->items[m->sel].id) {
                m->result = m->items[m->sel].id;
                DestroyWindow(h);
            }
            return 0;
        }
        if (wp == VK_UP || wp == VK_DOWN) {
            int ns = MenuNext(m, m->sel, wp == VK_DOWN ? 1 : -1);
            if (ns >= 0) {
                m->sel = ns;
                m->hover = -1;
                InvalidateRect(h, NULL, FALSE);
            }
            return 0;
        }
        return 0;

    case WM_ACTIVATE:
        if (LOWORD(wp) == WA_INACTIVE) DestroyWindow(h);
        return 0;

    case WM_MOUSEACTIVATE:
        return MA_ACTIVATE;

    case WM_DESTROY:
        if (m->br) { m->br->Release(); m->br = NULL; }
        if (m->rt) { m->rt->Release(); m->rt = NULL; }
        m->hwnd = NULL;
        m->done = TRUE;
        return 0;
    }
    return DefWindowProcW(h, msg, wp, lp);
}

static void MenuClassOnce(void)
{
    static BOOL done = FALSE;
    if (done) return;
    WNDCLASSEXW wc;
    ZeroMemory(&wc, sizeof(wc));
    wc.cbSize        = sizeof(wc);
    wc.style         = CS_DROPSHADOW;
    wc.lpfnWndProc   = MenuProc;
    wc.hInstance     = g_hinst;
    wc.hCursor       = LoadCursorW(NULL, IDC_ARROW);
    wc.lpszClassName = MENU_CLASS;
    RegisterClassExW(&wc);
    done = TRUE;
}

int UiMenuShow(HWND owner, int pxLeft, int pxTop, const UiMenuItem* items, int n)
{
    if (!items || n <= 0) return 0;
    MenuClassOnce();

    /* 托盘菜单可能在设置页从未打开过时被调用：这里自备 D2D，用完再还给系统 */
    BOOL ownUi = FALSE;
    if (!s_d2d) {
        if (!UiInit()) return 0;
        ownUi = TRUE;
    }

    MenuWnd* m = &s_menu;
    ZeroMemory(m, sizeof(*m));
    m->items = items;
    m->n     = n;
    m->owner = owner;
    m->hover = -1;

    float maxw = 0.0f;
    for (int i = 0; i < n; i++) {
        if (!items[i].text) continue;
        if (items[i].checked) m->hasChk = TRUE;
        float tw = MenuMeasure(items[i].text, MENU_FT);
        if (tw > maxw) maxw = tw;
    }
    /* +4：给像素取整留余量，否则最宽那行会被裁掉一个字的宽度 */
    float wDip = 7.0f + MENU_CHKW + maxw + MENU_RPAD + 4.0f;
    if (wDip < 122.0f) wDip = 122.0f;
    float hDip = MENU_PADY * 2.0f;
    for (int i = 0; i < n; i++) hDip += items[i].text ? MENU_ROW : MENU_SEP;

    /* 先按 96dpi 建窗，再问窗口所在屏幕的真实 DPI 校准尺寸与字号 */
    int x = pxLeft, y = pxTop;
    m->dpi = 96;
    m->hwnd = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_TOPMOST, MENU_CLASS, L"", WS_POPUP,
                              x, y, (int)wDip, (int)hDip, owner, NULL, g_hinst, NULL);
    if (!m->hwnd) {
        if (ownUi) UiShut();
        return 0;
    }

    UINT sdpi = GetDpiForWindow(m->hwnd);
    if (sdpi >= 48) m->dpi = (int)sdpi;

    int wPx = (int)(wDip * m->dpi / 96.0f + 0.5f);
    int hPx = (int)(hDip * m->dpi / 96.0f + 0.5f);

    MONITORINFO mi;
    mi.cbSize = sizeof(mi);
    POINT anchor = { pxLeft, pxTop };
    HMONITOR mon = MonitorFromPoint(anchor, MONITOR_DEFAULTTONEAREST);
    GetMonitorInfoW(mon, &mi);

    /* 锚在「左下角」：光标就是菜单的左下角，菜单往右上展开。
       只有放不下才镜像——右边溢出就改成右下角贴光标（向左展开），上方溢出就改成左上角（向下展开），
       这样光标永远落在菜单的某个**角**上，不会停在某条边的中间。
       竖直方向只夹一次：光标在任务栏里（低于 rcWork.bottom）时，底边退到任务栏上沿，
       跟系统托盘菜单一样不压任务栏；光标在工作区内则严格贴光标。 */
    int bottom = (pxTop > mi.rcWork.bottom) ? mi.rcWork.bottom : pxTop;
    x = pxLeft;
    y = bottom - hPx;
    if (x + wPx > mi.rcWork.right)  x = pxLeft - wPx;
    if (y < mi.rcWork.top)          y = pxTop;
    if (x < mi.rcWork.left)         x = mi.rcWork.left;
    if (y < mi.rcWork.top)          y = mi.rcWork.top;

    SetWindowPos(m->hwnd, HWND_TOPMOST, x, y, wPx, hPx, SWP_NOACTIVATE);
    UiRoundRegion(m->hwnd, m->dpi, 10.0f);   /* 与 MenuDraw 里 FillRR 的 10 对齐 */

    m->sel = -1;   /* 不预先高亮：鼠标动过或按方向键才出现选中项 */

    ShowWindow(m->hwnd, SW_SHOWNORMAL);
    SetForegroundWindow(m->hwnd);
    SetFocus(m->hwnd);
    UpdateWindow(m->hwnd);

    MSG msg;
    while (!m->done && GetMessageW(&msg, NULL, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    if (m->hwnd && IsWindow(m->hwnd)) DestroyWindow(m->hwnd);
    if (ownUi) UiShut();
    return m->result;
}
