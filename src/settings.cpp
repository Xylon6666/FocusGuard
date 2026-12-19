/* ------------------------------------------------------------------
   settings.cpp  —  设置页（自绘 UI，见 ui.h）

   与旧版的区别
   1. 全部视觉由 Direct2D 画：卡片、开关、分段、滑杆、按钮、下拉都是
      同一套圆角与配色，不再和系统主题化控件混着用。
   2. 立即模式：每帧由 PageBuild() 按 g_cfg 重新描述控件，界面没有第二份
      状态，也就没有「界面与配置不同步」这一类 bug。
   3. DPI：全部布局是 DIP，渲染目标自带 DPI。跨屏时只做
      「SetDpi + 改窗口大小 + 子窗口重新摆放」，不再销毁重建任何控件，
      所以不会再出现拖到另一块屏时卡住鼠标、矩形与布局错位。
   4. 高度按工作区收缩 + 竖向滚动，窗口永远不会长得超出屏幕。
   ------------------------------------------------------------------ */
#include "app.h"
#include "ui.h"
#include <uxtheme.h>
#include <shlobj.h>      /* SHParseDisplayName / SHOpenFolderAndSelectItems */
#include <objbase.h>

#pragma comment(lib, "ole32.lib")

#define WM_APP_FIT  (WM_APP + 111)

/* ---------------- 版面（DIP） ---------------- */
#define PAGE_W      880.0f
#define PAGE_H      908.0f      /* 内容 860 + 底部条 48 */
#define CONTENT_H   860.0f
#define FOOT_H      48.0f
#define LEFT_X      16.0f
#define LEFT_W      430.0f      /* 左列加宽 6 DIP：两列之间的缝从 16 收窄到 10 */
#define RIGHT_X     456.0f
#define RIGHT_W     408.0f
/* 卡片起始 y：页头（标题行 + 关闭键）到第一排卡片原来是 12 DIP 的空白，压到 6 */
#define TOP_Y       46.0f

/* 卡片内的两列网格：左侧标签列统一宽度 LBLW，控件从这里开始；行右端贴内边距 */
#define LBLW        46.0f
#define CX0(x)      ((x) + 16.0f + LBLW)          /* 内容列左边界 */
#define CWD(w)      ((w) - 32.0f - LBLW)          /* 内容列宽度 */
#define ROWY(y, i)  ((y) + 44.0f + (float)(i) * 34.0f)

/* 文案输入框的单行字数上限：默认 420×150、字号 22 的弹窗按每行 ~17 字折行，
   40 字正好两行多一点；再多就只能被弹窗裁掉，所以输入阶段就拦住 */
#define TXT_UI_MAX  40
/* 输入框里的文字相对输入框左缘的缩进（DIP）：原生 EDIT 的左边距与确认浮层里
   补画的"幽灵文案"共用这一个数，切换前后文字位置才不会跳 */
#define TXT_PAD_X   10.0f
/* 幽灵文案的纵向补偿：D2D 按行框居中、GDI 的 EDIT 按字符框居中，
   两者差半条上下留白（本机 125% 实测 4 px ≈ 3.2 DIP），不补就会上下跳一下 */
#define TXT_GHOST_DY (-3.2f)

/* ---------------- 控件 id ---------------- */
enum {
    ID_SW_PIV = 1, ID_N_PIV, ID_SW_PIDLE, ID_N_PIDLE,
    ID_SW_SIV, ID_N_SIV, ID_SW_SIDLE, ID_N_SIDLE,
    ID_SW_SCHED, ID_TAG_D0, ID_TAG_D1, ID_TAG_D2, ID_TAG_D3, ID_TAG_D4, ID_TAG_D5, ID_TAG_D6,
    ID_N_SH, ID_N_SM, ID_N_EH, ID_N_EM,

    ID_SW_POPUP, ID_SW_TOPMOST,
    ID_S_POS1, ID_S_POS2, ID_S_POSGRID, ID_N_CX, ID_N_CY,
    ID_N_W, ID_N_H, ID_SL_OPACITY,
    ID_SW_BG, ID_SW_FG, ID_N_FONT,
    ID_N_DUR, ID_SW_AUTOCLOSE,
    ID_S_PMON,

    ID_SW_SOUND, ID_DD_SRC, ID_B_BROWSE, ID_B_SNDDIR,
    ID_SL_VOL, ID_SW_FADE, ID_S_REPEAT,

    ID_SW_FS, ID_B_WADD, ID_B_WDEL,

    ID_SW_AUTOSTART, ID_SW_KEEP, ID_B_CFGDIR, ID_S_THEME,

    ID_SW_EDGE, ID_DD_PRESET, ID_SW_ECOLOR, ID_S_EMON,
    ID_TAG_ET, ID_TAG_EB, ID_TAG_EL, ID_TAG_ER, ID_N_ETHICK,
    ID_S_EMODE, ID_N_ESECS, ID_B_EPREVIEW,

    ID_B_PREVIEW, ID_B_TESTSOUND, ID_B_DEFAULT, ID_B_CLOSE, ID_B_XCLOSE,

    /* 「由谁带」的复选项单独占号：以前用 ID_TAG_ET+10 正好撞上底部条的
       ID_B_DEFAULT(64) / ID_B_CLOSE(65)，点「恢复默认」「关闭」会被这两项吃掉 */
    ID_TAG_BYP = 70, ID_TAG_BYS,

    /* 「恢复默认」自绘确认框里的两个按钮（不进正文表，走 UiAddOverlay） */
    ID_C_CANCEL = 76, ID_C_OK,

    ID_HOLE_TEXT = 90, ID_HOLE_LIST
};

/* ---------------- 选项文案 ---------------- */
static const wchar_t* kPos1[3]   = { L"左上角", L"右上角", L"屏幕居中" };
static const wchar_t* kPos2[3]   = { L"左下角", L"右下角", L"自定义坐标" };
static const wchar_t* kPMon[3]   = { L"主显示器", L"鼠标所在", L"所有显示器" };
static const wchar_t* kRepeat[2] = { L"单次", L"重复 2 次" };
static const wchar_t* kEMon[2]   = { L"鼠标所在", L"所有显示器" };
static const wchar_t* kEMode[3]  = { L"跟随弹窗", L"固定秒数", L"点击后熄灭" };
static const wchar_t* kSides[4]  = { L"上", L"下", L"左", L"右" };
static const wchar_t* kBy[2]     = { L"弹窗时亮", L"提示音时亮" };
static const wchar_t* kDays[7]   = { L"一", L"二", L"三", L"四", L"五", L"六", L"日" };
static const wchar_t* kTheme[3]  = { L"跟随系统", L"浅色", L"深色" };

/* 位置 6 项拆成两行，行内下标 → popupPos */
static const int kPos1Map[3] = { 0, 1, 4 };   /* 左上 右上 居中 */
static const int kPos2Map[3] = { 2, 3, 5 };   /* 左下 右下 自定义 */

/* 位置 2×3 网格：一个控件 6 格，下标 0–5 依次对应
   左上 / 右上 / 居中 / 左下 / 右下 / 自定义（按视觉行优先） */
static const wchar_t* kPosAll[6] = {
    L"左上角", L"右上角", L"屏幕居中", L"左下角", L"右下角", L"自定义坐标"
};
static const int kPosAllMap[6] = { 0, 1, 4, 2, 3, 5 };

/* ---------------- 状态 ---------------- */
static HWND     s_hwnd;
static int      s_dpi  = 96;
static float    s_scale = 1.0f;
static BOOL     s_ready;
static BOOL     s_trackLeave;   /* 已向系统登记 TME_LEAVE，避免每帧重复登记 */
static BOOL     s_dirty;
static UINT_PTR s_dirtyTimer;
static UINT_PTR s_caretTimer;
static int      s_listSel;
static HWND     s_edText, s_lbWhite;
static HFONT    s_fntEdit, s_fntList;
static BOOL     s_uiReady;

static wchar_t  s_bufState[192];
static wchar_t  s_bufFile[640];
static wchar_t  s_bufCfgPath[600];
static wchar_t  s_bufWl[64];
static wchar_t  s_bufPct[16];
static wchar_t  s_bufPct2[16];
static wchar_t  s_bufCnt[16];
static wchar_t  s_bufSec[24];

/* 「恢复默认」的自绘确认框：1 = 显示。不进配置、不落盘 */
static int      s_confirm;

static void LayoutChildren(void);
static void ApplyChildTheme(void);

/* 音源 */
enum { SND_BUILTIN = 0, SND_FILE = 1, SND_BROWSE = 2 };
struct SndItem {
    int      kind;
    wchar_t  name[MAX_PATH];
    wchar_t  path[MAX_PATH * 2];
};
static SndItem       s_snd[SND_MAX + 8];
static int           s_sndCount;
static const wchar_t* s_sndNames[SND_MAX + 8];

/* ---------------- 小工具 ---------------- */
static int ClampI(int v, int lo, int hi) { return v < lo ? lo : (v > hi ? hi : v); }
/* 主题色 0xRRGGBB → COLORREF（GDI 用 0x00BBGGRR） */
static COLORREF RgbOf(unsigned rgb)
{
    return RGB((rgb >> 16) & 0xFF, (rgb >> 8) & 0xFF, rgb & 0xFF);
}
static int ChkIdxToDay(int i) { return (i + 1) % 7; }   /* 界面一..日 → 配置 1..6,0 */

/* 把主题色按遮罩（scrim + scrimA）压暗成「被蒙住」的样子，给确认框期间的
   原生 EDIT 用：等效于把该颜色与遮罩色按 scrimA 混合 */
static unsigned DimByScrim(unsigned rgb)
{
    /* 注意：必须走有符号整数。直接写 (0 - 0xE7u)*k 会先做无符号减法，
       下溢成 42 亿再乘浮点、强转 int 是未定义行为 —— 实测整块变纯黑。
       这里用千分位定点：out = (c*(1000-k) + scrim*k + 500)/1000 */
    int k  = (int)(g_th.scrimA * 1000.0f + 0.5f);
    if (k < 0)   k = 0;
    if (k > 1000) k = 1000;
    int sr = (int)((g_th.scrim >> 16) & 0xFF);
    int sg = (int)((g_th.scrim >> 8)  & 0xFF);
    int sb = (int)( g_th.scrim        & 0xFF);
    int cr = (int)((rgb >> 16) & 0xFF);
    int cg = (int)((rgb >> 8)  & 0xFF);
    int cb = (int)( rgb        & 0xFF);
    int r = (cr * (1000 - k) + sr * k + 500) / 1000;
    int g = (cg * (1000 - k) + sg * k + 500) / 1000;
    int b = (cb * (1000 - k) + sb * k + 500) / 1000;
    return ((unsigned)(r & 0xFF) << 16) | ((unsigned)(g & 0xFF) << 8) | (unsigned)(b & 0xFF);
}

typedef UINT (WINAPI *PFN_GetDpiForWin)(HWND);
typedef UINT (WINAPI *PFN_GetDpiForSys)(void);
typedef BOOL (WINAPI *PFN_AdjRectForDpi)(LPRECT, DWORD, BOOL, DWORD, UINT);

static PFN_GetDpiForWin     pGetDpiForWindow;
static PFN_GetDpiForSys     pGetDpiForSystem;
static PFN_AdjRectForDpi    pAdjRectForDpi;
static BOOL                 s_procsGot;

static void LoadProcs(void)
{
    if (s_procsGot) return;
    HMODULE u = GetModuleHandleW(L"user32.dll");
    pGetDpiForWindow = (PFN_GetDpiForWin)GetProcAddress(u, "GetDpiForWindow");
    pGetDpiForSystem = (PFN_GetDpiForSys)GetProcAddress(u, "GetDpiForSystem");
    pAdjRectForDpi   = (PFN_AdjRectForDpi)GetProcAddress(u, "AdjustWindowRectExForDpi");
    s_procsGot = TRUE;
}

static UINT DpiOfWindow(HWND h)
{
    LoadProcs();
    UINT d = pGetDpiForWindow ? pGetDpiForWindow(h) : 0;
    if (!d) {
        HDC dc = GetDC(NULL);
        d = (UINT)GetDeviceCaps(dc, LOGPIXELSY);
        ReleaseDC(NULL, dc);
    }
    return d ? d : 96;
}

static UINT DpiOfSystem(void)
{
    LoadProcs();
    if (pGetDpiForSystem) {
        UINT d = pGetDpiForSystem();
        if (d) return d;
    }
    return DpiOfWindow(NULL);
}

static void AdjRectForDpi(RECT* r, DWORD style, DWORD ex, int dpi)
{
    LoadProcs();
    if (pAdjRectForDpi) {
        pAdjRectForDpi(r, style, FALSE, ex, (UINT)dpi);
        return;
    }
    AdjustWindowRectEx(r, style, FALSE, ex);
}

/* ---------------- 提交（防抖落盘） ---------------- */
static void SaveNow(void)
{
    CfgSave();
    AppOnSettingsChanged();
}

static void MarkDirty(void)
{
    if (!s_ready || !s_hwnd) return;
    s_dirty = TRUE;
    if (s_dirtyTimer) KillTimer(s_hwnd, 3);
    s_dirtyTimer = SetTimer(s_hwnd, 3, 260, NULL);
}

/* ==================================================================
   控件构造助手
   ================================================================== */
static UiW W(int kind, float x, float y, float w, float h)
{
    UiW u;
    ZeroMemory(&u, sizeof(u));
    u.kind = kind;
    u.x = x; u.y = y; u.w = w; u.h = h;
    u.step = 1;
    return u;
}

static void AddCard(float x, float y, float w, float h, const wchar_t* t)
{
    UiW u = W(UK_CARD, x, y, w, h);
    u.text = t;
    UiAdd(u);
}

static void AddText(const wchar_t* s, float x, float y, float w, float h,
                    int st, int al, BOOL dis)
{
    UiW u = W(UK_TEXT, x, y, w, h);
    u.text = s; u.style = st; u.align = al; u.dis = dis;
    UiAdd(u);
}

static void Lbl(const wchar_t* s, float x, float y, float w, float h)
{
    AddText(s, x, y, w, h, FT_BODY, 0, FALSE);
}

static void LblS(const wchar_t* s, float x, float y, float w, float h)
{
    AddText(s, x, y, w, h, FT_SMALL, 0, FALSE);
}

static void AddSep(float x, float y, float w)
{
    UiW u = W(UK_SEP, x, y, w, 1.0f);
    UiAdd(u);
}

static void AddSwitch(int id, float x, float y, BOOL on, BOOL dis)
{
    UiW u = W(UK_SWITCH, x, y, 36.0f, 20.0f);
    u.id = id; u.v = on ? 1 : 0; u.dis = dis;
    u.hot = (g_ui.hot == id);
    u.focus = (g_ui.focus == id);
    UiAdd(u);
}

static void AddNum(int id, float x, float y, float w, int v, int lo, int hi, BOOL dis, int step)
{
    UiW u = W(UK_NUM, x, y, w, 26.0f);
    u.id = id; u.v = v; u.vmin = lo; u.vmax = hi; u.step = step;
    u.dis = dis; u.hot = (g_ui.hot == id); u.focus = (g_ui.focus == id);
    UiAdd(u);
}

static void AddGrid(int id, float x, float y, float w, float h, int sel,
                    const wchar_t* const* o, int n, BOOL dis)
{
    UiW u = W(UK_GRID, x, y, w, h);
    u.id = id; u.v = sel; u.opts = o; u.nopts = n; u.dis = dis;
    u.hot = (g_ui.hot == id); u.focus = (g_ui.focus == id);
    UiAdd(u);
}

static void AddSeg(int id, float x, float y, float w, float h, int sel,
                   const wchar_t* const* o, int n, BOOL dis)
{
    UiW u = W(UK_SEG, x, y, w, h);
    u.id = id; u.v = sel; u.opts = o; u.nopts = n; u.dis = dis;
    u.hot = (g_ui.hot == id); u.focus = (g_ui.focus == id);
    UiAdd(u);
}

static void AddTags(int id, float x, float y, float w, float h, int bits,
                    const wchar_t* const* o, int n, BOOL dis)
{
    UiW u = W(UK_TAG, x, y, w, h);
    u.id = id; u.v = bits; u.opts = o; u.nopts = n; u.dis = dis;
    u.hot = (g_ui.hot == id); u.focus = (g_ui.focus == id);
    UiAdd(u);
}

static void AddChecks(int id, float x, float y, float w, float h, int bits,
                      const wchar_t* const* o, int n, BOOL dis)
{
    UiW u = W(UK_CHECK, x, y, w, h);
    u.id = id; u.v = bits; u.opts = o; u.nopts = n; u.dis = dis;
    u.hot = (g_ui.hot == id); u.focus = (g_ui.focus == id);
    UiAdd(u);
}

static void AddSlider(int id, float x, float y, float w, int v, int lo, int hi, BOOL dis)
{
    UiW u = W(UK_SLIDER, x, y, w, 26.0f);
    u.id = id; u.v = v; u.vmin = lo; u.vmax = hi; u.dis = dis;
    u.hot = (g_ui.hot == id); u.focus = (g_ui.focus == id);
    UiAdd(u);
}

static void AddBtn(int id, float x, float y, float w, float h, const wchar_t* t, int variant, BOOL dis)
{
    UiW u = W(UK_BTN, x, y, w, h);
    u.id = id; u.text = t; u.pad = variant; u.dis = dis;
    u.hot = (g_ui.hot == id);
    u.focus = (g_ui.focus == id);
    UiAdd(u);
}

static void AddCombo(int id, float x, float y, float w, const wchar_t* cur, BOOL dis)
{
    UiW u = W(UK_COMBO, x, y, w, 26.0f);
    u.id = id; u.text = cur; u.dis = dis;
    u.hot = (g_ui.hot == id); u.focus = (g_ui.focus == id);
    UiAdd(u);
}

static void AddSwatch(int id, float x, float y, float w, COLORREF c, BOOL dis)
{
    UiW u = W(UK_SWATCH, x, y, w, 26.0f);
    u.id = id; u.col = c; u.dis = dis; u.hot = (g_ui.hot == id);
    UiAdd(u);
}

static void AddHole(int id, float x, float y, float w, float h)
{
    UiW u = W(UK_HOLE, x, y, w, h);
    u.id = id;
    UiAdd(u);
}

/* ==================================================================
   音源枚举
   ================================================================== */
static void EnumSounds(void)
{
    SndItem* tmp = (SndItem*)malloc(sizeof(SndItem) * (SND_MAX + 1));
    if (!tmp) return;
    int n = 0;

    const wchar_t* dir = CfgSoundDir();
    wchar_t pat[MAX_PATH * 2];
    _snwprintf_s(pat, _countof(pat), _TRUNCATE, L"%s\\*", dir);

    WIN32_FIND_DATAW fd;
    HANDLE f = FindFirstFileW(pat, &fd);
    if (f != INVALID_HANDLE_VALUE) {
        do {
            if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
            const wchar_t* dot = wcsrchr(fd.cFileName, L'.');
            if (!dot) continue;
            if (_wcsicmp(dot, L".wav") && _wcsicmp(dot, L".mp3") && _wcsicmp(dot, L".ogg")) continue;
            if (n >= SND_MAX) break;
            tmp[n].kind = SND_FILE;
            _snwprintf_s(tmp[n].path, MAX_PATH * 2, _TRUNCATE, L"%s\\%s", dir, fd.cFileName);
            lstrcpynW(tmp[n].name, fd.cFileName, MAX_PATH);
            n++;
        } while (FindNextFileW(f, &fd));
        FindClose(f);
    }

    for (int i = 1; i < n; i++) {
        SndItem t = tmp[i];
        int j = i - 1;
        while (j >= 0 && _wcsicmp(tmp[j].name, t.name) > 0) { tmp[j + 1] = tmp[j]; j--; }
        tmp[j + 1] = t;
    }

    s_snd[0].kind = SND_BUILTIN;
    lstrcpynW(s_snd[0].name, L"柔铃（内置①）", MAX_PATH);
    s_snd[0].path[0] = 0;
    s_snd[1].kind = SND_BUILTIN;
    lstrcpynW(s_snd[1].name, L"深呼吸（内置②）", MAX_PATH);
    s_snd[1].path[0] = 0;
    s_sndCount = 2;

    for (int i = 0; i < n; i++) s_snd[s_sndCount++] = tmp[i];

    s_snd[s_sndCount].kind = SND_BROWSE;
    lstrcpynW(s_snd[s_sndCount].name, L"浏览其他文件…", MAX_PATH);
    s_snd[s_sndCount].path[0] = 0;
    s_sndCount++;

    free(tmp);

    for (int i = 0; i < s_sndCount; i++) s_sndNames[i] = s_snd[i].name;
}

/* 当前配置对应下拉里的第几项 */
static int SrcIndexOfCfg(void)
{
    if (g_cfg.soundSource == 2 && g_cfg.soundFile[0]) {
        for (int i = 2; i < s_sndCount; i++)
            if (s_snd[i].kind == SND_FILE && _wcsicmp(s_snd[i].path, g_cfg.soundFile) == 0) return i;
        return 0;
    }
    return (g_cfg.soundSource == 1) ? 1 : 0;
}

static const wchar_t* SrcLabel(void)
{
    if (g_cfg.soundSource == 2 && g_cfg.soundFile[0]) {
        const wchar_t* nm = wcsrchr(g_cfg.soundFile, L'\\');
        return nm ? nm + 1 : g_cfg.soundFile;
    }
    return (g_cfg.soundSource == 1) ? L"深呼吸（内置②）" : L"柔铃（内置①）";
}

/* ==================================================================
   版面：每帧按 g_cfg 描述一遍
   ================================================================== */
void PageBuild(void)
{
    const AppSettings* c = &g_cfg;

    const BOOL popupOn   = c->popupEnabled;
    const BOOL soundOn   = c->soundEnabled;
    const BOOL schedOn   = c->scheduleEnabled;
    const BOOL edgeOn    = c->edgeEnabled;
    const BOOL customXY  = (c->popupPos == 5);
    const BOOL autoClose = popupOn && c->autoClose;
    const BOOL secsOn    = edgeOn && (c->edgeMode == 1);

    /* ---------- 标题行（自绘页头，无系统标题栏） ---------- */
    /* 状态文字现算现画：只靠主窗口每秒一次的心跳会显得"慢半拍"，
       这里按需重算一次；改完设置/时间到点，下一帧就是新状态 */
    {
        /* 先把挂起的"改配置"落盘并重排计时（MarkDirty 有 260ms 去抖）。
           不先落地的话，点完开关到定时器触发之间这几帧里，
           状态文本会拿"新配置 + 旧的下次提醒时间"算出中间状态，看着像闪了一下相反的结果。 */
        static BOOL flushing = FALSE;
        if (s_dirty && !flushing) {
            flushing = TRUE;
            if (s_dirtyTimer) { KillTimer(s_hwnd, 3); s_dirtyTimer = 0; }
            s_dirty = FALSE;
            SaveNow();
            flushing = FALSE;
        }
    }
    AppRefreshStateNow();
    AppStateText(s_bufState, _countof(s_bufState));
    AddText(L"专注守卫 · 设置", LEFT_X, 12.0f, 420.0f, 26.0f, FT_TITLE, 0, FALSE);
    AddText(s_bufState, 296.0f, 14.0f, 520.0f, 22.0f, FT_SMALL, 2, FALSE);
    /* 关闭按钮 30×30、文字行 26 高：y 取 10 让两者中心都落在 y=25 上 */
    AddBtn(ID_B_XCLOSE, PAGE_W - 46.0f, 10.0f, 30.0f, 30.0f, L"", BTN_XCLOSE, FALSE);

    /* ================= A 提醒节奏 =================
       两列（固定间隔 / 空闲）用完全相同的内部步距：开关 +0、数字 +40、单位 +100，
       宽度也都取 56，这样上下两行、左右两列的三个控件竖着都能对齐。 */
    {
        float x = LEFT_X, y = TOP_Y, w = LEFT_W;
        float cx = CX0(x), cw = CWD(w);
        float ix = x + 198.0f;                        /* 右列（空闲）起点：与左列「分」只隔 16 DIP */
        AddCard(x, y, w, 240.0f, L"提醒节奏");

        LblS(L"通道", x + 16, y + 36, LBLW, 16);
        LblS(L"固定间隔", cx, y + 36, 80, 16);
        LblS(L"空闲", ix, y + 36, 60, 16);

        /* 弹窗通道 */
        Lbl(L"弹窗", x + 16, y + 54, LBLW, 26);
        AddSwitch(ID_SW_PIV, cx, y + 57, c->popupIntervalOn, !popupOn);
        AddNum(ID_N_PIV, cx + 40, y + 54, 56, c->popupIntervalMin, 1, 120,
               !popupOn || !c->popupIntervalOn, 1);
        AddText(L"分", cx + 100, y + 54, 20, 26, FT_SMALL, 0, !popupOn);
        AddSwitch(ID_SW_PIDLE, ix, y + 57, c->popupIdleOn, !popupOn);
        AddNum(ID_N_PIDLE, ix + 40, y + 54, 56, c->popupIdleMin, 1, 60,
               !popupOn || !c->popupIdleOn, 1);
        AddText(L"分", ix + 100, y + 54, 20, 26, FT_SMALL, 0, !popupOn);

        /* 提示音通道 */
        Lbl(L"提示音", x + 16, y + 90, LBLW, 26);
        AddSwitch(ID_SW_SIV, cx, y + 93, c->soundIntervalOn, !soundOn);
        AddNum(ID_N_SIV, cx + 40, y + 90, 56, c->soundIntervalMin, 1, 120,
               !soundOn || !c->soundIntervalOn, 1);
        AddText(L"分", cx + 100, y + 90, 20, 26, FT_SMALL, 0, !soundOn);
        AddSwitch(ID_SW_SIDLE, ix, y + 93, c->soundIdleOn, !soundOn);
        AddNum(ID_N_SIDLE, ix + 40, y + 90, 56, c->soundIdleMin, 1, 60,
               !soundOn || !c->soundIdleOn, 1);
        AddText(L"分", ix + 100, y + 90, 20, 26, FT_SMALL, 0, !soundOn);

        AddSep(x + 16, y + 126, w - 32);

        AddSwitch(ID_SW_SCHED, x + 16, y + 138, c->scheduleEnabled, FALSE);
        Lbl(L"仅在生效时段内提醒", x + 60, y + 134, 200, 26);
        /* 后缀说明紧跟在「仅在生效时段内提醒」后面（该标签 9 字 ≈117 DIP，止于 x+177） */
        LblS(L"（两条通道都受此约束）", x + 178, y + 136, 200, 24);

        /* 星期：界面一..日 */
        int bits = 0;
        for (int i = 0; i < 7; i++) if (c->days[ChkIdxToDay(i)]) bits |= (1 << i);
        Lbl(L"星期", x + 16, y + 168, LBLW, 26);
        AddTags(ID_TAG_D0, cx, y + 168, cw, 26, bits, kDays, 7, !schedOn);

        Lbl(L"开始", x + 16, y + 202, LBLW, 26);
        AddNum(ID_N_SH, cx, y + 202, 56, c->startHour, 0, 23, !schedOn, 1);
        AddText(L":", cx + 58, y + 202, 12, 26, FT_BODY, 1, !schedOn);
        AddNum(ID_N_SM, cx + 72, y + 202, 56, c->startMinute, 0, 59, !schedOn, 5);
        Lbl(L"结束", cx + 164, y + 202, 44, 26);
        AddNum(ID_N_EH, cx + 212, y + 202, 56, c->endHour, 0, 23, !schedOn, 1);
        AddText(L":", cx + 270, y + 202, 12, 26, FT_BODY, 1, !schedOn);
        AddNum(ID_N_EM, cx + 284, y + 202, 52, c->endMinute, 0, 59, !schedOn, 5);
    }

    /* ================= B 弹窗提醒 ================= */
    {
        float x = LEFT_X, y = 298.0f, w = LEFT_W;
        float cx = CX0(x), cw = CWD(w);
        AddCard(x, y, w, 376.0f, L"弹窗提醒");

        AddSwitch(ID_SW_POPUP, x + 16, y + 44, c->popupEnabled, FALSE);
        Lbl(L"启用弹窗提醒", x + 60, y + 40, 100, 26);
        AddSwitch(ID_SW_TOPMOST, x + 164, y + 44, c->topmost, !popupOn);
        Lbl(L"置顶显示", x + 208, y + 40, 90, 26);

        /* 位置：改成 2×3 的键位网格（一个容器），避免被误读成两组单选 */
        Lbl(L"位置", x + 16, y + 84, LBLW, 26);
        int rp = 5;
        for (int i = 0; i < 6; i++) if (kPosAllMap[i] == c->popupPos) rp = i;
        AddGrid(ID_S_POSGRID, cx, y + 76, cw, 60, rp, kPosAll, 6, !popupOn);

        Lbl(L"坐标", x + 16, y + 144, LBLW, 26);
        AddText(L"X", cx, y + 144, 12, 26, FT_BODY, 1, !customXY);
        AddNum(ID_N_CX, cx + 16, y + 144, 76, c->customX, -2000, 4000, !customXY, 10);
        AddText(L"Y", cx + 104, y + 144, 12, 26, FT_BODY, 1, !customXY);
        AddNum(ID_N_CY, cx + 120, y + 144, 76, c->customY, -2000, 4000, !customXY, 10);
        LblS(L"需选「自定义坐标」", cx + 208, y + 146, 128, 24);

        Lbl(L"宽度", x + 16, y + 178, LBLW, 26);
        AddNum(ID_N_W, cx, y + 178, 68, c->popupWidth, 160, 1200, !popupOn, 10);
        AddText(L"px", cx + 72, y + 178, 22, 26, FT_SMALL, 0, !popupOn);
        Lbl(L"高度", x + 196, y + 178, 44, 26);
        AddNum(ID_N_H, x + 240, y + 178, 68, c->popupHeight, 60, 600, !popupOn, 10);
        AddText(L"px", x + 312, y + 178, 22, 26, FT_SMALL, 0, !popupOn);

        Lbl(L"透明", x + 16, y + 212, LBLW, 26);
        AddSlider(ID_SL_OPACITY, cx, y + 212, 212, c->opacity, 10, 100, !popupOn);
        _snwprintf_s(s_bufPct2, _countof(s_bufPct2), _TRUNCATE, L"%d%%", c->opacity);
        AddText(s_bufPct2, cx + 220, y + 212, 48, 26, FT_SMALL, 0, !popupOn);

        Lbl(L"颜色", x + 16, y + 246, LBLW, 26);
        AddSwatch(ID_SW_BG, cx, y + 246, 40, c->bgColor, !popupOn);
        LblS(L"背景", cx + 44, y + 248, 36, 24);
        AddSwatch(ID_SW_FG, cx + 88, y + 246, 40, c->fgColor, !popupOn);
        LblS(L"文字", cx + 132, y + 248, 36, 24);
        Lbl(L"字号", cx + 192, y + 246, 40, 26);
        AddNum(ID_N_FONT, cx + 232, y + 246, 68, c->fontSize, 12, 48, !popupOn, 1);

        Lbl(L"停留", x + 16, y + 280, LBLW, 26);
        AddNum(ID_N_DUR, cx, y + 280, 58, c->duration, 1, 10, !autoClose, 1);
        AddText(L"秒", cx + 62, y + 280, 20, 26, FT_SMALL, 0, !popupOn);
        /* 开关左缘与上一行的「置顶显示」对齐（x+164），文案紧跟在开关后面 */
        AddSwitch(ID_SW_AUTOCLOSE, x + 164, y + 283, c->autoClose, !popupOn);
        Lbl(L"自动消失", cx + 146, y + 280, 84, 26);
        LblS(L"关掉则点击关闭", cx + 204, y + 282, 110, 24);

        Lbl(L"文案", x + 16, y + 314, LBLW, 26);
        AddHole(ID_HOLE_TEXT, cx, y + 314, cw - 62, 28);
        /* 字数计数：一眼看出上限，超了输入框也不会再吃字符 */
        _snwprintf_s(s_bufCnt, _countof(s_bufCnt), _TRUNCATE, L"%d / %d",
                     (int)wcslen(c->text), (int)TXT_UI_MAX);
        AddText(s_bufCnt, cx + cw - 54, y + 317, 54, 22, FT_SMALL, 0, FALSE);

        LblS(L"弹窗不抢键盘焦点；尺寸与字号随屏幕自动缩放。",
             cx, y + 346, cw, 22);
    }

    /* ================= C 提示音 ================= */
    {
        float x = RIGHT_X, y = TOP_Y, w = RIGHT_W;
        float cx = CX0(x), cw = CWD(w);
        AddCard(x, y, w, 206.0f, L"提示音");

        AddSwitch(ID_SW_SOUND, x + 16, y + 44, c->soundEnabled, FALSE);
        Lbl(L"启用提示音", x + 60, y + 40, 110, 26);

        Lbl(L"音源", x + 16, y + 78, LBLW, 26);
        AddCombo(ID_DD_SRC, cx, y + 78, cw - 120, SrcLabel(), !soundOn);
        AddBtn(ID_B_BROWSE, cx + cw - 114, y + 78, 54, 26, L"浏览…", BTN_SECONDARY, !soundOn);
        AddBtn(ID_B_SNDDIR, cx + cw - 54, y + 78, 54, 26, L"目录", BTN_SECONDARY, !soundOn);

        /* 文件名 / 空文件夹提示 */
        {
            int nFile = 0;
            for (int i = 0; i < s_sndCount; i++) if (s_snd[i].kind == SND_FILE) nFile++;
            if (c->soundSource == 2 && c->soundFile[0]) {
                const wchar_t* nm = wcsrchr(c->soundFile, L'\\');
                _snwprintf_s(s_bufFile, _countof(s_bufFile), _TRUNCATE,
                             L"文件：%s", nm ? nm + 1 : c->soundFile);
            } else if (nFile == 0) {
                lstrcpynW(s_bufFile, L"把 mp3 / wav 放进 sounds 文件夹即可在此选择", _countof(s_bufFile));
            } else {
                lstrcpynW(s_bufFile, L"使用程序内置音（不占空间、无需文件）", _countof(s_bufFile));
            }
            AddText(s_bufFile, cx, y + 108, cw, 20, FT_SMALL, 0, !soundOn);
        }

        Lbl(L"音量", x + 16, y + 134, LBLW, 26);
        AddSlider(ID_SL_VOL, cx, y + 134, cw - 82, c->volume, 0, 100, !soundOn);
        _snwprintf_s(s_bufPct, _countof(s_bufPct), _TRUNCATE, L"%d%%", c->volume);
        AddText(s_bufPct, cx + cw - 76, y + 134, 44, 26, FT_SMALL, 0, !soundOn);

        AddSwitch(ID_SW_FADE, x + 16, y + 172, c->fadeIn, !soundOn);
        Lbl(L"渐强", x + 60, y + 168, 40, 26);
        Lbl(L"次数", x + 112, y + 168, 32, 26);
        AddSeg(ID_S_REPEAT, x + 148, y + 167, 130, 26, c->repeatCount > 1 ? 1 : 0, kRepeat, 2, !soundOn);
    }

    /* ================= D 场景适配 ================= */
    {
        float x = RIGHT_X, y = 264.0f, w = RIGHT_W;
        float cx = CX0(x), cw = CWD(w);
        AddCard(x, y, w, 238.0f, L"场景适配");

        AddSwitch(ID_SW_FS, x + 16, y + 44, c->pauseOnFullscreen, FALSE);
        Lbl(L"全屏时自动暂停", x + 60, y + 40, 140, 26);

        _snwprintf_s(s_bufWl, _countof(s_bufWl), _TRUNCATE, L"白名单 %d / %d", c->wlCount, WL_MAX);
        AddText(s_bufWl, x + 16, y + 74, 200, 20, FT_SMALL, 0, FALSE);
        LblS(L"这些程序在前台时自动静默", x + 150, y + 74, 242, 20);

        AddHole(ID_HOLE_LIST, x + 16, y + 96, w - 32, 100);
        AddBtn(ID_B_WADD, x + 16, y + 204, 96, 26, L"添加程序…", BTN_SECONDARY, FALSE);
        AddBtn(ID_B_WDEL, x + 120, y + 204, 64, 26, L"移除", BTN_SECONDARY, c->wlCount == 0);
    }

    /* ================= E 常用 =================
       两个开关并排一行，腾出第二行放「外观」；配置行与按钮不动，卡高不变。 */
    {
        float x = RIGHT_X, y = 514.0f, w = RIGHT_W;
        float cx = CX0(x), cw = CWD(w);
        AddCard(x, y, w, 160.0f, L"常用");

        AddSwitch(ID_SW_AUTOSTART, x + 16, y + 40, c->autoStart, FALSE);
        Lbl(L"开机自动启动", x + 60, y + 36, 118, 26);
        AddSwitch(ID_SW_KEEP, x + 196, y + 40, c->keepAwake, FALSE);
        Lbl(L"保持屏幕常亮", x + 240, y + 36, 128, 26);

        Lbl(L"外观", x + 16, y + 80, LBLW, 26);
        AddSeg(ID_S_THEME, cx, y + 79, 216, 26, ClampI(c->theme, 0, 2), kTheme, 3, FALSE);
        LblS(L"随系统变化", cx + 226, y + 82, 110, 22);

        AddText(L"配置：FocusGuard.ini · 音源：sounds\\", x + 16, y + 126, 300, 20,
                FT_SMALL, 0, FALSE);
        AddBtn(ID_B_CFGDIR, x + w - 16 - 116, y + 120, 116, 26, L"打开配置目录",
               BTN_SECONDARY, FALSE);
    }

    /* ================= F 边缘呼吸灯 =================
       四行、三列。列基准（从卡片左边算）：
         L1 主标签 16、"L1 控件" 62；L2 标签 326、L2 控件 362；L3 标签 470、L3 控件 520。
       所以「光色」「宽度」「秒数」三个标签同列，「色块 / 宽度数字 / 秒数数字」也同列，
       「显示边」组右边的设置和「时长」组右边的设置左边缘对齐。
       第一行只放「启用边缘呼吸灯」一个开关（用户要求单独一行），
       行距压到 33（原 40）以便四行仍塞进 166 高的卡片——页高受 150% 屏工作区限制，不能再长。 */
    {
        float x = LEFT_X, y = 684.0f, w = 848.0f;
        AddCard(x, y, w, 166.0f, L"边缘呼吸灯");

        const float C1 = x + 62.0f;     /* 第一列控件 */
        const float L2 = x + 326.0f;    /* 第二列标签 */
        const float C2 = x + 362.0f;    /* 第二列控件 */
        const float L3 = x + 470.0f;    /* 第三列标签 */
        const float C3 = x + 520.0f;    /* 第三列控件 */

        /* 第一行：只放总开关 */
        AddSwitch(ID_SW_EDGE, x + 16, y + 33, c->edgeEnabled, FALSE);
        Lbl(L"启用边缘呼吸灯", x + 60, y + 29, 200, 26);

        /* 第二行：预设 / 光色 / 屏幕（左侧标签与下面几行同一起点 x+16） */
        Lbl(L"预设", x + 16, y + 64, 32, 26);
        AddCombo(ID_DD_PRESET, x + 62, y + 64, 200, EdgePresetName(ClampI(c->edgePreset, 0, 5)), !edgeOn);

        Lbl(L"光色", L2, y + 64, 32, 26);
        AddSwatch(ID_SW_ECOLOR, C2, y + 64, 40, c->edgeColor, !edgeOn);

        /* 第三列：屏幕 / 由谁带 —— 两行标签同起于 L3，控件同起于 C3 */
        Lbl(L"屏幕", L3, y + 64, 32, 26);
        AddSeg(ID_S_EMON, C3, y + 64, 160, 26, ClampI(c->edgeMonitor, 0, 1), kEMon, 2, !edgeOn);

        /* 第三行：显示边 / 宽度 / 由谁带 */
        Lbl(L"显示边", x + 16, y + 97, LBLW, 26);
        AddChecks(ID_TAG_ET, C1, y + 97, 240, 26, (c->edgeSides & 15) >> 0, kSides, 4, !edgeOn);

        Lbl(L"宽度", L2, y + 97, 32, 26);
        AddNum(ID_N_ETHICK, C2, y + 97, 58, c->edgeThick, 6, 80, !edgeOn, 2);
        AddText(L"px", C2 + 62, y + 97, 22, 26, FT_SMALL, 0, !edgeOn);

        Lbl(L"由谁带", L3, y + 97, LBLW, 26);
        int byBits = (c->edgeByPopup ? 1 : 0) | (c->edgeBySound ? 2 : 0);
        AddChecks(ID_TAG_BYP, C3, y + 97, 210, 26, byBits, kBy, 2, !edgeOn);

        /* 第四行：时长 / 秒数 */
        Lbl(L"时长", x + 16, y + 130, 32, 26);
        AddSeg(ID_S_EMODE, C1, y + 130, 250, 26, ClampI(c->edgeMode, 0, 2), kEMode, 3, !edgeOn);

        Lbl(L"秒数", L2, y + 130, 32, 26);
        AddNum(ID_N_ESECS, C2, y + 130, 52, c->edgeSecs, 1, 10, !secsOn, 1);
        LblS(L"仅「固定秒数」模式使用", C2 + 62, y + 130, 260, 26);
    }

    /* ================= 底部条（固定在窗口底部） ================= */
    {
        float vh = UiClientHDip();
        if (vh < 120.0f) vh = PAGE_H;
        float fy = (vh > FOOT_H ? vh - FOOT_H : CONTENT_H) + 9.0f;

        UiW u;
        /* 这行提示属于固定条：必须走 UiAddFixed，用 UiAdd 会被正文的滚动裁剪区切掉（以前就是这么丢的）。
           位置改到「关闭」左侧、右对齐贴着关闭按钮，读起来是"这些动作 → 自动保存 → 关闭"一条线 */
        u = W(UK_TEXT, 438.0f, fy, 302.0f, 30.0f);
        u.text = L"修改即生效并自动保存"; u.style = FT_SMALL; u.align = 2;
        UiAddFixed(u);

        u = W(UK_BTN, 16.0f, fy, 104.0f, 30.0f);
        u.id = ID_B_PREVIEW; u.text = L"预览弹窗"; u.pad = BTN_SECONDARY;
        u.hot = (g_ui.hot == ID_B_PREVIEW);
        UiAddFixed(u);

        u = W(UK_BTN, 126.0f, fy, 104.0f, 30.0f);
        u.id = ID_B_TESTSOUND; u.text = L"预览提示音"; u.pad = BTN_SECONDARY;
        u.hot = (g_ui.hot == ID_B_TESTSOUND);
        UiAddFixed(u);

        u = W(UK_BTN, 236.0f, fy, 104.0f, 30.0f);
        u.id = ID_B_EPREVIEW; u.text = L"预览呼吸灯"; u.pad = BTN_SECONDARY;
        u.hot = (g_ui.hot == ID_B_EPREVIEW);
        UiAddFixed(u);

        u = W(UK_BTN, 346.0f, fy, 92.0f, 30.0f);
        u.id = ID_B_DEFAULT; u.text = L"恢复默认"; u.pad = BTN_GHOST;
        u.hot = (g_ui.hot == ID_B_DEFAULT);
        UiAddFixed(u);

        u = W(UK_BTN, 752.0f, fy, 96.0f, 30.0f);
        u.id = ID_B_CLOSE; u.text = L"关闭"; u.pad = BTN_PRIMARY;
        u.hot = (g_ui.hot == ID_B_CLOSE); u.focus = (g_ui.focus == ID_B_CLOSE);
        UiAddFixed(u);
    }

    /* ================= 模态浮层：恢复默认确认 =================
       不用系统 MessageBoxW：它是系统配色，深色模式下会突兀地弹一块白底。
       这里用同一套 D2D 画：遮罩 + 圆角卡 + 说明 + 取消 / 恢复默认。 */
    if (s_confirm) {
        float vw = UiClientWDip(), vh = UiClientHDip();
        if (vw < 200.0f) vw = PAGE_W;
        if (vh < 200.0f) vh = PAGE_H;

        /* 确认框出现时原生「文案」输入框**不再收起**：它原地留着，只把字色 / 底色
           换成「跟遮罩混合后的颜色」（WM_CTLCOLOREDIT 里做），于是同一个 HWND、同一份
           字体、同一个位置，弹窗前后一个像素都不动 —— 之前用 D2D 补画影子文字的办法
           永远差 1~3 px（GDI 16px 字面 vs DWrite 16.25px 字面）。 */
        (void)0;

        const float dw = 452.0f, dh = 226.0f;
        float dx = (vw - dw) * 0.5f;
        float dy = (vh - dh) * 0.5f;
        if (dx < 16.0f) dx = 16.0f;
        if (dy < 16.0f) dy = 16.0f;

        UiW u;
        u = W(UK_DIALOG, dx, dy, dw, dh);
        UiAddOverlay(u);

        u = W(UK_TEXT, dx + 24, dy + 22, dw - 48, 24);
        u.text = L"恢复默认设置？"; u.style = FT_H2;
        UiAddOverlay(u);

        static const wchar_t* lines[3] = {
            L"· 提醒节奏、弹窗外观、提示音、场景适配、边缘呼吸灯都会重置",
            L"· 白名单（前台自动静默的程序）会被清空",
            L"· 当前 FocusGuard.ini 会被覆盖，这一步不可撤销"
        };
        for (int i = 0; i < 3; i++) {
            u = W(UK_TEXT, dx + 24, dy + 60 + (float)i * 24, dw - 48, 22);
            u.text = lines[i]; u.style = FT_SMALL;
            UiAddOverlay(u);
        }

        /* 默认按钮落在「取消」：误按回车不会清配置（与系统 MessageBox 的语义保持一致） */
        u = W(UK_BTN, dx + dw - 24 - 106 - 10 - 88, dy + dh - 24 - 32, 88, 32);
        u.id = ID_C_CANCEL; u.text = L"取消"; u.pad = BTN_SECONDARY;
        u.hot = (g_ui.hot == ID_C_CANCEL); u.focus = (g_ui.focus == ID_C_CANCEL);
        UiAddOverlay(u);

        u = W(UK_BTN, dx + dw - 24 - 106, dy + dh - 24 - 32, 106, 32);
        u.id = ID_C_OK; u.text = L"恢复默认"; u.pad = BTN_DANGER;
        u.hot = (g_ui.hot == ID_C_OK);
        UiAddOverlay(u);
    }
}

/* ==================================================================
   回调：写回配置
   ================================================================== */
void PageNumSet(int id, int v)
{
    AppSettings* c = &g_cfg;
    switch (id) {
    case ID_N_PIV:    c->popupIntervalMin = ClampI(v, 1, 120); break;
    case ID_N_PIDLE:  c->popupIdleMin     = ClampI(v, 1, 60);  break;
    case ID_N_SIV:    c->soundIntervalMin = ClampI(v, 1, 120); break;
    case ID_N_SIDLE:  c->soundIdleMin     = ClampI(v, 1, 60);  break;
    case ID_N_SH:     c->startHour        = ClampI(v, 0, 23);  break;
    case ID_N_SM:     c->startMinute      = ClampI(v, 0, 59);  break;
    case ID_N_EH:     c->endHour          = ClampI(v, 0, 23);  break;
    case ID_N_EM:     c->endMinute        = ClampI(v, 0, 59);  break;
    case ID_N_CX:     c->customX          = ClampI(v, -2000, 4000); break;
    case ID_N_CY:     c->customY          = ClampI(v, -2000, 4000); break;
    case ID_N_W:      c->popupWidth       = ClampI(v, 160, 1200); break;
    case ID_N_H:      c->popupHeight      = ClampI(v, 60, 600);   break;
    case ID_N_FONT:   c->fontSize         = ClampI(v, 12, 48);    break;
    case ID_N_DUR:    c->duration         = ClampI(v, 1, 10);     break;
    case ID_N_ETHICK: c->edgeThick        = ClampI(v, 6, 80); c->edgePreset = 5; break;
    case ID_N_ESECS:  c->edgeSecs         = ClampI(v, 1, 10);     break;
    default: return;
    }
    MarkDirty();
    UiInvalidate();
}

void PageSlide(int id, int v)
{
    if (id == ID_SL_OPACITY)      g_cfg.opacity = ClampI(v, 10, 100);
    else if (id == ID_SL_VOL)     g_cfg.volume  = ClampI(v, 0, 100);
    else return;
    MarkDirty();
    UiInvalidate();
}

void PageSegSet(int id, int idx)
{
    AppSettings* c = &g_cfg;
    switch (id) {
    case ID_S_POSGRID:
        if (idx >= 0 && idx < 6) c->popupPos = kPosAllMap[idx];
        break;
    case ID_S_POS1:
        if (idx >= 0 && idx < 3) c->popupPos = kPos1Map[idx];
        break;
    case ID_S_POS2:
        if (idx >= 0 && idx < 3) c->popupPos = kPos2Map[idx];
        break;
    case ID_S_PMON:
        c->popupMonitor = ClampI(idx, 0, 2);
        break;
    case ID_S_REPEAT:
        c->repeatCount = (idx == 1) ? 2 : 1;
        break;
    case ID_S_EMON:
        c->edgeMonitor = ClampI(idx, 0, 1);
        break;
    case ID_S_EMODE:
        c->edgeMode = ClampI(idx, 0, 2);
        break;
    case ID_S_THEME:
        c->theme = ClampI(idx, 0, 2);
        UiThemeRefresh();
        ApplyChildTheme();
        if (s_hwnd) { UiReset(); PageBuild(); LayoutChildren(); }
        break;
    case ID_DD_PRESET: {
        int pi = ClampI(idx, 0, 5);
        c->edgePreset = pi;
        int sides = 0, thick = 0;
        COLORREF col = c->edgeColor;
        if (EdgePresetValues(pi, &sides, &thick, &col)) {
            c->edgeSides = sides;
            c->edgeThick = thick;
            c->edgeColor = col;
        }
        break;
    }
    case ID_DD_SRC: {
        if (idx < 0 || idx >= s_sndCount) return;
        if (s_snd[idx].kind == SND_BROWSE) {
            UiInvalidate();
            return;
        }
        if (s_snd[idx].kind == SND_BUILTIN) {
            c->soundSource = idx;
        } else {
            c->soundSource = 2;
            lstrcpynW(c->soundFile, s_snd[idx].path, MAX_PATH);
        }
        break;
    }
    default:
        return;
    }
    MarkDirty();
    UiInvalidate();
}

void PageToggle(int id)
{
    AppSettings* c = &g_cfg;

    switch (id) {
    case ID_SW_PIV:        c->popupIntervalOn = !c->popupIntervalOn; break;
    case ID_SW_PIDLE:      c->popupIdleOn     = !c->popupIdleOn; break;
    case ID_SW_SIV:        c->soundIntervalOn = !c->soundIntervalOn; break;
    case ID_SW_SIDLE:      c->soundIdleOn     = !c->soundIdleOn; break;
    case ID_SW_SCHED:      c->scheduleEnabled = !c->scheduleEnabled; break;
    case ID_SW_POPUP:      c->popupEnabled    = !c->popupEnabled; break;
    case ID_SW_TOPMOST:    c->topmost         = !c->topmost; break;
    case ID_SW_AUTOCLOSE:  c->autoClose       = !c->autoClose; break;
    case ID_SW_SOUND:      c->soundEnabled    = !c->soundEnabled; break;
    case ID_SW_FADE:       c->fadeIn          = !c->fadeIn; break;
    case ID_SW_FS:         c->pauseOnFullscreen = !c->pauseOnFullscreen; break;
    case ID_SW_EDGE:       c->edgeEnabled     = !c->edgeEnabled; break;
    case ID_SW_AUTOSTART:
        c->autoStart = c->autoStart ? FALSE : TRUE;
        AppSetAutoStart(c->autoStart);
        break;
    case ID_SW_KEEP:
        c->keepAwake = c->keepAwake ? FALSE : TRUE;
        AppApplyKeepAwake();
        break;
    default:
        return;
    }
    MarkDirty();
    UiInvalidate();
}

/* 多选标签：idx 是被点中的那一格 */
void PageTag(int id, int idx)
{
    AppSettings* c = &g_cfg;

    if (id == ID_TAG_D0) {
        if (idx < 0 || idx > 6) return;
        int d = ChkIdxToDay(idx);
        c->days[d] = c->days[d] ? FALSE : TRUE;
    } else if (id >= ID_TAG_ET && id < ID_TAG_ET + 4) {
        if (idx < 0 || idx > 3) return;
        c->edgeSides ^= (1 << idx);
        if (!(c->edgeSides & 15)) c->edgeSides = 15;
        c->edgePreset = 5;
    } else if (id == ID_TAG_BYP || id == ID_TAG_BYS) {
        if (idx == 0)      c->edgeByPopup = c->edgeByPopup ? FALSE : TRUE;
        else if (idx == 1) c->edgeBySound = c->edgeBySound ? FALSE : TRUE;
        else return;
        if (!c->edgeByPopup && !c->edgeBySound)
            (idx == 0 ? c->edgeByPopup : c->edgeBySound) = TRUE;
    } else {
        return;
    }
    MarkDirty();
    UiInvalidate();
}

/* ---------------- 颜色 / 文件 ---------------- */
static BOOL PickColor(HWND owner, COLORREF* c)
{
    static COLORREF custom[16];
    CHOOSECOLORW cc;
    ZeroMemory(&cc, sizeof(cc));
    cc.lStructSize  = sizeof(cc);
    cc.hwndOwner    = owner;
    cc.rgbResult    = *c;
    cc.lpCustColors = custom;
    cc.Flags        = CC_FULLOPEN | CC_RGBINIT | CC_ANYCOLOR;
    if (ChooseColorW(&cc)) { *c = cc.rgbResult; return TRUE; }
    return FALSE;
}

static void BrowseSound(void)
{
    wchar_t file[MAX_PATH * 2];
    lstrcpynW(file, g_cfg.soundFile, MAX_PATH);
    OPENFILENAMEW ofn;
    ZeroMemory(&ofn, sizeof(ofn));
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner   = s_hwnd;
    ofn.lpstrFilter = L"音频文件 (*.wav;*.mp3)\0*.wav;*.mp3\0"
                      L"WAV 波形 (*.wav)\0*.wav\0"
                      L"MP3 音频 (*.mp3)\0*.mp3\0"
                      L"所有文件 (*.*)\0*.*\0";
    ofn.lpstrFile   = file;
    ofn.nMaxFile    = MAX_PATH;
    ofn.lpstrTitle  = L"选择提示音";
    ofn.lpstrInitialDir = CfgSoundDir();
    ofn.Flags       = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
    if (!GetOpenFileNameW(&ofn)) return;

    lstrcpynW(g_cfg.soundFile, file, MAX_PATH);
    g_cfg.soundSource = 2;
    SaveNow();
    UiInvalidate();
}

static void OpenSoundDir(void)
{
    const wchar_t* dir = CfgSoundDir();
    CreateDirectoryW(dir, NULL);
    ShellExecuteW(s_hwnd, L"open", dir, NULL, NULL, SW_SHOWNORMAL);
}

/* 打开 FocusGuard.ini 所在目录，并把这个文件选中。
   走 shell 的「打开并选中」接口（SHOpenFolderAndSelectItems）：请求交给
   已在运行的 explorer 处理，不自己 CreateProcess 一个 explorer.exe。
   旧写法 ShellExecuteW(L"explorer.exe", L"/select,...") 会以本进程为父
   启动 explorer.exe 子进程，360 主动防御把它当成「程序要操作资源管理器」
   拦截弹框；而「提示音 · 目录」走的是 shell 的 open 动词（DDE 请求，
   不产生新进程），所以不会弹。 */
static void OpenCfgDir(void)
{
    wchar_t dir[MAX_PATH * 2];
    lstrcpynW(dir, CfgPath(), _countof(dir));
    wchar_t* slash = wcsrchr(dir, L'\\');
    if (slash) *slash = 0;

    BOOL done = FALSE;
    /* 壳接口要求本线程已初始化 COM；设置页线程平时没初始化，这里临时补上 */
    HRESULT hrInit = CoInitializeEx(NULL, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    if (SUCCEEDED(hrInit)) {
        PIDLIST_ABSOLUTE pidl = NULL;
        SFGAOF attrs = 0;
        if (SUCCEEDED(SHParseDisplayName(CfgPath(), NULL, &pidl, 0, &attrs)) && pidl) {
            done = SUCCEEDED(SHOpenFolderAndSelectItems(pidl, 0, NULL, 0));
            CoTaskMemFree(pidl);
        }
        CoUninitialize();
    }

    /* 退路：与「提示音 · 目录」同一条路径，只开目录、不选中文件 */
    if (!done)
        ShellExecuteW(s_hwnd, L"open", dir, NULL, NULL, SW_SHOWNORMAL);
}

static void WlSync(void)
{
    if (!s_lbWhite) return;
    SendMessageW(s_lbWhite, LB_RESETCONTENT, 0, 0);
    for (int i = 0; i < g_cfg.wlCount; i++)
        SendMessageW(s_lbWhite, LB_ADDSTRING, 0, (LPARAM)g_cfg.wl[i]);
    if (s_listSel >= g_cfg.wlCount) s_listSel = g_cfg.wlCount - 1;
    if (s_listSel < 0) s_listSel = -1;
    if (s_listSel >= 0) SendMessageW(s_lbWhite, LB_SETCURSEL, s_listSel, 0);
    /* 列表是先按 10x10 建好再摆位的，LB_ADDSTRING 会把滚动位置顶到尾部；
       不显式拨回来就会「第一条藏起来了、底下都被裁掉」 */
    SendMessageW(s_lbWhite, LB_SETTOPINDEX, (WPARAM)(s_listSel > 0 ? s_listSel : 0), 0);
}

static void WlAdd(void)
{
    if (g_cfg.wlCount >= WL_MAX) {
        MessageBoxW(s_hwnd, L"白名单最多 24 项。", L"提示", MB_OK | MB_ICONINFORMATION);
        return;
    }
    wchar_t file[MAX_PATH * 2];
    file[0] = 0;
    OPENFILENAMEW ofn;
    ZeroMemory(&ofn, sizeof(ofn));
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner   = s_hwnd;
    ofn.lpstrFilter = L"程序 (*.exe)\0*.exe\0所有文件 (*.*)\0*.*\0";
    ofn.lpstrFile   = file;
    ofn.nMaxFile    = MAX_PATH;
    ofn.lpstrTitle  = L"选择要静默的程序";
    ofn.Flags       = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
    if (!GetOpenFileNameW(&ofn)) return;

    const wchar_t* nm = wcsrchr(file, L'\\');
    nm = nm ? nm + 1 : file;

    for (int i = 0; i < g_cfg.wlCount; i++) {
        if (!_wcsicmp(g_cfg.wl[i], nm)) {
            MessageBoxW(s_hwnd, L"该程序已在白名单中。", L"提示", MB_OK | MB_ICONINFORMATION);
            return;
        }
    }
    lstrcpynW(g_cfg.wl[g_cfg.wlCount], nm, WL_LEN);
    g_cfg.wlCount++;
    SaveNow();
    WlSync();
    UiInvalidate();
}

static void WlDel(void)
{
    int sel = (int)SendMessageW(s_lbWhite, LB_GETCURSEL, 0, 0);
    if (sel < 0 || sel >= g_cfg.wlCount) return;

    for (int i = sel; i < g_cfg.wlCount - 1; i++)
        lstrcpynW(g_cfg.wl[i], g_cfg.wl[i + 1], WL_LEN);
    g_cfg.wlCount--;
    SaveNow();
    WlSync();
    UiInvalidate();
}

/* 打开下拉列表：把控件矩形换算成像素坐标喂给弹出窗 */
static void OpenComboList(int id)
{
    const UiW* w = UiFind(id);
    if (!w) return;

    int pxLeft  = (int)(w->x * s_scale);
    int pxTop   = (int)((w->y - g_ui.scroll) * s_scale);          /* 控件顶边 */
    int pxComboH= (int)(w->h * s_scale);
    int pxW     = (int)(w->w * s_scale);
    int pxMaxH  = (int)((id == ID_DD_SRC ? 330.0f : 260.0f) * s_scale);

    if (id == ID_DD_SRC) {
        EnumSounds();
        int n = s_sndCount;
        int sel = SrcIndexOfCfg();
        UiOpenList(id, pxLeft, pxTop, pxComboH, pxW, pxMaxH, s_sndNames, n, sel);
    } else if (id == ID_DD_PRESET) {
        static const wchar_t* names[6];
        for (int i = 0; i < 6; i++) names[i] = EdgePresetName(i);
        UiOpenList(id, pxLeft, pxTop, pxComboH, pxW, pxMaxH, names, 6, ClampI(g_cfg.edgePreset, 0, 5));
    }
}

void PageAct(int id)
{
    switch (id) {
    case ID_B_BROWSE:   BrowseSound(); break;
    case ID_B_SNDDIR:   OpenSoundDir(); break;
    case ID_B_CFGDIR:   OpenCfgDir(); break;
    case ID_B_WADD:     WlAdd(); break;
    case ID_B_WDEL:     WlDel(); break;
    case ID_B_PREVIEW:  SaveNow(); PopupShow(&g_cfg); break;
    case ID_B_TESTSOUND: SaveNow(); AudioPlay(&g_cfg); break;
    case ID_B_EPREVIEW: SaveNow(); EdgePreview(); break;
    case ID_B_CLOSE:    if (s_hwnd) SendMessageW(s_hwnd, WM_CLOSE, 0, 0); break;
    case ID_B_XCLOSE:   if (s_hwnd) SendMessageW(s_hwnd, WM_CLOSE, 0, 0); break;
    case ID_B_DEFAULT:
        /* 两步确认：先在窗口里叠一层自绘确认框（深浅色跟着走），
           默认按钮落在「取消」上，误按回车不会清配置 */
        s_confirm = 1;
        g_ui.focus = 0;
        g_ui.hot = 0;
        SetFocus(s_hwnd);          /* 焦点从 EDIT 收回父窗口，否则插入符还在闪 */
        LayoutChildren();
        UiInvalidate();
        break;
    case ID_C_CANCEL:
        s_confirm = 0;
        if (s_edText) InvalidateRect(s_edText, NULL, TRUE);   /* 配色恢复不压暗 */
        LayoutChildren();          /* 把收起的白名单列表放回来 */
        UiInvalidate();
        break;
    case ID_C_OK: {
        s_confirm = 0;
        CfgDefaults(&g_cfg);
        AppSetAutoStart(FALSE);
        SaveNow();
        WlSync();
        UiThemeRefresh();          /* 外观也回到「跟随系统」，可能要换调色板 */
        ApplyChildTheme();
        if (s_edText) InvalidateRect(s_edText, NULL, TRUE);
        LayoutChildren();          /* 文案框文本 / 白名单列表按默认值重新摆回来 */
        UiInvalidate();
        break;
    }
    case ID_SW_BG:
        if (PickColor(s_hwnd, &g_cfg.bgColor)) { SaveNow(); UiInvalidate(); }
        break;
    case ID_SW_FG:
        if (PickColor(s_hwnd, &g_cfg.fgColor)) { SaveNow(); UiInvalidate(); }
        break;
    case ID_SW_ECOLOR:
        if (PickColor(s_hwnd, &g_cfg.edgeColor)) {
            g_cfg.edgePreset = 5;
            SaveNow();
            UiInvalidate();
        }
        break;
    case ID_DD_SRC:
    case ID_DD_PRESET:
        OpenComboList(id);
        break;
    default: break;
    }
}

/* ==================================================================
   原生子窗口：文案输入框 + 白名单列表
   ================================================================== */
/* 列表行高按 DPI 现算：LBS_OWNERDRAWFIXED 只在第一次要行高时问一次父窗口，
   窗口换到另一块缩放不同的屏上不会重问，行高就会永远停在旧 DPI 上 */
static void ApplyListMetrics(void)
{
    if (!s_lbWhite) return;
    SendMessageW(s_lbWhite, LB_SETITEMHEIGHT, 0, (LPARAM)MulDiv(24, s_dpi, 96));
}

static void MakeChildFonts(void)
{
    if (s_fntEdit) DeleteObject(s_fntEdit);
    if (s_fntList) DeleteObject(s_fntList);
    s_fntEdit = CreateFontW(-MulDiv(13, s_dpi, 96), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                            DEFAULT_CHARSET, OUT_TT_PRECIS, CLIP_DEFAULT_PRECIS,
                            CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_DONTCARE, L"Microsoft YaHei UI");
    s_fntList = CreateFontW(-MulDiv(13, s_dpi, 96), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                            DEFAULT_CHARSET, OUT_TT_PRECIS, CLIP_DEFAULT_PRECIS,
                            CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_DONTCARE, L"Microsoft YaHei UI");
    ApplyListMetrics();
}

/* 让 uxtheme 也按深色画系统部件（滚动条、输入框边框这些我们画不到的地方）。
   135 / 136 是 uxtheme 未公开的 SetPreferredAppMode / FlushMenuThemes，Win10 1809+ 稳定可用，
   拿不到就静默跳过——最坏情况是列表的滚动条仍是浅色。 */
static void ApplyUxDark(BOOL dark)
{
    static HMODULE ux;
    if (!ux) ux = GetModuleHandleW(L"uxtheme.dll");
    if (!ux) ux = LoadLibraryW(L"uxtheme.dll");
    if (!ux) return;
    typedef int  (WINAPI *PFN_MODE)(int);
    typedef void (WINAPI *PFN_FLUSH)(void);
    PFN_MODE  setMode = (PFN_MODE)GetProcAddress(ux, MAKEINTRESOURCEA(135));
    PFN_FLUSH flush   = (PFN_FLUSH)GetProcAddress(ux, MAKEINTRESOURCEA(136));
    if (setMode) setMode(dark ? 2 /*ForceDark*/ : 0 /*Default*/);
    if (flush) flush();
}

/* 原生子窗口的颜色是系统画的，只能靠 WM_CTLCOLOR* 和 SetWindowTheme 追上主题 */
static void ApplyChildTheme(void)
{
    BOOL dark = UiThemeIsDark();
    ApplyUxDark(dark);

    const wchar_t* cls = dark ? L"DarkMode_Explorer" : L" ";
    const wchar_t* sub = dark ? NULL : L" ";
    if (s_edText) {
        SetWindowTheme(s_edText, cls, sub);
        InvalidateRect(s_edText, NULL, TRUE);
    }
    if (s_lbWhite) {
        SetWindowTheme(s_lbWhite, cls, sub);
        /* 变主题后滚动条要重画，整块失效一次 */
        InvalidateRect(s_lbWhite, NULL, TRUE);
        RedrawWindow(s_lbWhite, NULL, NULL, RDW_INVALIDATE | RDW_FRAME | RDW_UPDATENOW);
    }
}

/* 输入框内边距只能靠「把 EDIT 缩小、往里挪」来做：单行 EDIT 不认 EM_SETMARGINS
   （实测 EM_GETMARGINS 恒为 0），所以左右留白直接由控件位置决定。 */
static void ApplyEditMetrics(void)
{
    if (!s_edText) return;
    SendMessageW(s_edText, EM_LIMITTEXT, TXT_UI_MAX, 0);
}

/* 「文案」输入框的子类化：确认框（模态遮罩）在的时候吞掉鼠标 / 键盘，
   不然点它会把焦点抢回去、插入符又开始闪，看起来像能编辑 */
static WNDPROC s_edOldProc;
static LRESULT CALLBACK EdSubProc(HWND h, UINT m, WPARAM wp, LPARAM lp)
{
    if (s_confirm) {
        switch (m) {
        case WM_MOUSEMOVE: case WM_LBUTTONDOWN: case WM_LBUTTONUP: case WM_LBUTTONDBLCLK:
        case WM_RBUTTONDOWN: case WM_RBUTTONUP: case WM_MBUTTONDOWN: case WM_MBUTTONUP:
        case WM_MOUSEWHEEL: case WM_KEYDOWN: case WM_KEYUP: case WM_CHAR:
            return 0;
        case WM_MOUSEACTIVATE:
            return MA_NOACTIVATE;      /* 别把焦点从模态层抢走 */
        case WM_SETCURSOR:
            return TRUE;
        case WM_SETFOCUS:
            SetFocus(GetParent(h));    /* 真被塞了焦点就还回去 */
            return 0;
        default: break;
        }
    }
    return CallWindowProcW(s_edOldProc, h, m, wp, lp);
}

static void CreateChildren(HWND h)
{
    /* uxtheme 的深色偏好要在建子窗口之前设好，滚动条才会按深色创建 */
    UiThemeRefresh();
    ApplyUxDark(UiThemeIsDark());
    s_edText = CreateWindowExW(0, L"EDIT", L"",
        WS_CHILD | WS_VISIBLE | ES_LEFT | ES_AUTOHSCROLL | WS_TABSTOP,
        0, 0, 10, 10, h, (HMENU)(INT_PTR)ID_HOLE_TEXT, g_hinst, NULL);
    if (s_edText) {
        ApplyEditMetrics();
        SendMessageW(s_edText, WM_SETFONT, (WPARAM)s_fntEdit, TRUE);
        SetWindowTextW(s_edText, g_cfg.text);
        s_edOldProc = (WNDPROC)SetWindowLongPtrW(s_edText, GWLP_WNDPROC, (LONG_PTR)EdSubProc);
    }

    s_lbWhite = CreateWindowExW(0, L"LISTBOX", L"",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | WS_VSCROLL |
        LBS_NOTIFY | LBS_NOINTEGRALHEIGHT | LBS_HASSTRINGS | LBS_OWNERDRAWFIXED,
        0, 0, 10, 10, h, (HMENU)(INT_PTR)ID_HOLE_LIST, g_hinst, NULL);
    if (s_lbWhite) {
        SendMessageW(s_lbWhite, WM_SETFONT, (WPARAM)s_fntList, TRUE);
        ApplyListMetrics();
    }
    ApplyChildTheme();
    WlSync();
}

static void PlaceChild(HWND c, int id)
{
    if (!c || !IsWindow(c)) return;
    const UiW* w = UiFind(id);
    if (!w) { ShowWindow(c, SW_HIDE); return; }

    float viewH = UiClientHDip() - FOOT_H;
    float topDip = w->y - g_ui.scroll;
    if (topDip < 0.0f || topDip + w->h > viewH) { ShowWindow(c, SW_HIDE); return; }

    int in = MulDiv(2, s_dpi, 96);
    int inx = in, iny = in;
    /* 文案输入框：左右留 TXT_PAD_X、上下各 3 DIP，让字不贴着坑位描边；
       确认浮层里补画的那行影子文字用同一组数值，切换时字不会横跳 */
    if (id == ID_HOLE_TEXT) {
        inx = (int)(TXT_PAD_X * s_scale);
        iny = MulDiv(3, s_dpi, 96);
    }
    int x  = (int)(w->x * s_scale) + inx;
    int y  = (int)(topDip * s_scale) + iny;
    int cw = (int)(w->w * s_scale) - inx * 2;
    int ch = (int)(w->h * s_scale) - iny * 2;
    if (cw < 1) cw = 1;
    if (ch < 1) ch = 1;
    SetWindowPos(c, HWND_TOP, x, y, cw, ch, SWP_NOACTIVATE);
    ShowWindow(c, SW_SHOWNA);
}

static void LayoutChildren(void)
{
    if (!s_ready) return;
    /* 确认框挡在最上层时：白名单列表收起（它的行由 D2D 重画不了，留着会「穿过」遮罩），
       但「文案」输入框保持原样显示，只换配色变暗 —— 位置和字体一律不动 */
    if (s_confirm) {
        if (s_lbWhite) ShowWindow(s_lbWhite, SW_HIDE);
        if (s_edText)  InvalidateRect(s_edText, NULL, TRUE);
        return;
    }
    PlaceChild(s_edText, ID_HOLE_TEXT);
    PlaceChild(s_lbWhite, ID_HOLE_LIST);
}

/* ==================================================================
   尺寸 / 定位
   ================================================================== */
/* 目标显示器工作区（像素） */
static BOOL WorkAreaPx(HWND h, RECT* out)
{
    HMONITOR mon = MonitorFromWindow(h, MONITOR_DEFAULTTONEAREST);
    MONITORINFO mi;
    mi.cbSize = sizeof(mi);
    if (mon && GetMonitorInfoW(mon, &mi)) { *out = mi.rcWork; return TRUE; }
    SetRect(out, 0, 0, GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN));
    return FALSE;
}

/* 指定 DPI 下，整窗（含边框）应为多少像素 */
static void WindowPxSize(HWND h, int dpi, int* ww, int* wh)
{
    DWORD style = (DWORD)GetWindowLongPtrW(h, GWL_STYLE);
    DWORD ex    = (DWORD)GetWindowLongPtrW(h, GWL_EXSTYLE);
    RECT rc = { 0, 0, MulDiv((int)PAGE_W, dpi, 96), MulDiv((int)PAGE_H, dpi, 96) };
    AdjRectForDpi(&rc, style, ex, dpi);
    *ww = rc.right - rc.left;
    *wh = rc.bottom - rc.top;
}

/* 把窗口尺寸夹进目标显示器工作区，并按 center 决定落位 */
static void FitWindow(HWND h, BOOL center)
{
    if (!h) return;

    int ww = 0, wh = 0;
    WindowPxSize(h, s_dpi, &ww, &wh);

    RECT wa;
    WorkAreaPx(h, &wa);
    int availW = (wa.right - wa.left) - 8;
    int availH = (wa.bottom - wa.top) - 8;

    /* 最小窗口高：标题区 + 一行内容 + 底部固定条 */
    DWORD style = (DWORD)GetWindowLongPtrW(h, GWL_STYLE);
    DWORD ex    = (DWORD)GetWindowLongPtrW(h, GWL_EXSTYLE);
    RECT mn = { 0, 0, MulDiv((int)PAGE_W, s_dpi, 96), MulDiv(420, s_dpi, 96) };
    AdjRectForDpi(&mn, style, ex, s_dpi);
    int minH = mn.bottom - mn.top;

    if (ww > availW) ww = availW;
    if (wh > availH) wh = (availH < minH) ? minH : availH;

    RECT cur;
    GetWindowRect(h, &cur);

    int x, y;
    if (center) {
        x = wa.left + ((wa.right - wa.left) - ww) / 2;
        y = wa.top  + ((wa.bottom - wa.top) - wh) / 2;
    } else {
        x = cur.left;
        y = cur.top;
    }
    if (x + ww > wa.right)  x = wa.right - ww;
    if (x < wa.left)        x = wa.left;
    if (y + wh > wa.bottom) y = wa.bottom - wh;
    if (y < wa.top)         y = wa.top;

    if (cur.left == x && cur.top == y &&
        (cur.right - cur.left) == ww && (cur.bottom - cur.top) == wh)
        return;

    SetWindowPos(h, NULL, x, y, ww, wh, SWP_NOZORDER | SWP_NOACTIVATE);
}

/* 滚动量夹紧 */
static void ClampScroll(void)
{
    float viewH = UiClientHDip() - FOOT_H;
    if (viewH < 40.0f) viewH = 40.0f;
    g_ui.viewH = viewH;
    g_ui.contentH = CONTENT_H;
    float maxs = g_ui.contentH - viewH;
    if (maxs < 0.0f) maxs = 0.0f;
    if (g_ui.scroll > maxs) g_ui.scroll = maxs;
    if (g_ui.scroll < 0.0f) g_ui.scroll = 0.0f;
}

/* ==================================================================
   窗口过程
   ================================================================== */
static void EnsureCaretTimer(BOOL on)
{
    if (on && !s_caretTimer) s_caretTimer = SetTimer(s_hwnd, 5, 530, NULL);
    if (!on && s_caretTimer) { KillTimer(s_hwnd, 5); s_caretTimer = 0; }
}

static LRESULT CALLBACK SettingsProc(HWND h, UINT msg, WPARAM wp, LPARAM lp)
{
    switch (msg) {
    case WM_ERASEBKGND:
        return 1;

    case WM_NCHITTEST: {
        /* 自绘页头当标题栏：除右上角 ✕ 外整条都能拖窗口 */
        POINT p = { (short)LOWORD(lp), (short)HIWORD(lp) };
        ScreenToClient(h, &p);
        float sc = (s_scale > 0.0f) ? s_scale : 1.0f;
        if (p.y >= 0 && p.y < (int)(46.0f * sc) && p.x >= 0) {
            if (UiHitTest(p.x / sc, p.y / sc) != ID_B_XCLOSE) return HTCAPTION;
        }
        return HTCLIENT;
    }

    case WM_CREATE:
        return 0;

    case WM_PAINT: {
        if (!s_ready) { ValidateRect(h, NULL); return 0; }
        /* 底部条要盖在正文之上，先摆好原生子窗口再画 */
        UiReset();
        PageBuild();
        LayoutChildren();
        UiPaint(h);
        return 0;
    }

    case WM_MOUSELEAVE:
        /* 光标离开客户区：清掉 hover，按钮不再"粘住"高亮 */
        s_trackLeave = FALSE;
        if (g_ui.hot) { g_ui.hot = 0; UiInvalidate(); }
        return 0;

    case WM_NCMOUSEMOVE:
        /* 页头被 WM_NCHITTEST 判成 HTCAPTION，光标进去后客户区就收不到 WM_MOUSEMOVE 了，
           而 hover 还留着上一次的控件 → 关闭按钮在顶栏里一直带着底色。这里一并清掉。 */
        if (g_ui.hot) { g_ui.hot = 0; UiInvalidate(); }
        return 0;

    case WM_MOVE:
        /* 窗口被拖动：下拉列表是独立的顶层弹出窗，不会跟着走，直接收起（和系统 ComboBox 一致） */
        if (UiListIsOpen()) UiCloseList();
        return 0;

    case WM_SIZE:
        if (!s_ready) return 0;
        /* 尺寸变了列表的锚点也就错了，一并收起 */
        if (UiListIsOpen()) UiCloseList();
        UiResize(LOWORD(lp) > 0 ? LOWORD(lp) : 1, HIWORD(lp) > 0 ? HIWORD(lp) : 1);
        ClampScroll();
        LayoutChildren();
        /* 从最小化还原后，挪到过另一块屏也要按新 DPI 重新落位 */
        if (wp == SIZE_RESTORED) PostMessageW(h, WM_APP_FIT, 0, 0);
        InvalidateRect(h, NULL, FALSE);
        return 0;

    case WM_SYSCOMMAND:
        /* WS_POPUP 没有系统菜单，任务栏按钮发的 SC_MINIMIZE 会没人接；
           这里自己转成最小化，保证任务栏那个按钮能点下去、也能还原 */
        if ((wp & 0xFFF0) == SC_MINIMIZE) {
            ShowWindow(h, SW_MINIMIZE);
            return 0;
        }
        break;

    case WM_DPICHANGED: {
        int d = HIWORD(wp);
        if (d < 48) d = 96;
        s_dpi = d;
        s_scale = d / 96.0f;
        UiSetDpi(d);

        /* 用系统给的矩形落位：拖动时窗口跟着光标，不跳 */
        RECT* sug = (RECT*)lp;
        if (sug)
            SetWindowPos(h, NULL, sug->left, sug->top,
                         sug->right - sug->left, sug->bottom - sug->top,
                         SWP_NOZORDER | SWP_NOACTIVATE);

        if (!s_ready) return 0;
        /* 尺寸/位置的最终校正放到消息循环里做，别堵在系统的模态移动循环中 */
        PostMessageW(h, WM_APP_FIT, 0, 0);
        return 0;
    }

    case WM_GETDPISCALEDSIZE: {
        /* 告诉系统「这个窗口在新 DPI 下应该是多大」，省掉一次尺寸纠正 */
        UINT d = (UINT)wp;
        SIZE* sz = (SIZE*)lp;
        if (!sz || d < 48) return FALSE;
        int ww = 0, wh = 0;
        WindowPxSize(h, (int)d, &ww, &wh);
        sz->cx = ww;
        sz->cy = wh;
        return TRUE;
    }

    case WM_APP_FIT:
        if (!s_ready) return 0;
        {
            /* 消息顺序不保证：这里自己再核一次 DPI，谁先到都能收敛 */
            int d = (int)DpiOfWindow(h);
            if (d != s_dpi) {
                s_dpi = d;
                s_scale = d / 96.0f;
                UiSetDpi(d);
                MakeChildFonts();
                if (s_edText)  SendMessageW(s_edText, WM_SETFONT, (WPARAM)s_fntEdit, TRUE);
                if (s_lbWhite) SendMessageW(s_lbWhite, WM_SETFONT, (WPARAM)s_fntList, TRUE);
                ApplyEditMetrics();
            }
            FitWindow(h, FALSE);
            ClampScroll();
            LayoutChildren();
            InvalidateRect(h, NULL, FALSE);
        }
        return 0;

    case WM_WINDOWPOSCHANGED: {
        LRESULT r = DefWindowProcW(h, msg, wp, lp);
        if (s_ready) LayoutChildren();
        return r;
    }

    case WM_MOUSEWHEEL: {
        if (!s_ready) return 0;
        if (s_confirm) return 0;          /* 模态框在，正文不滚 */
        int delta = GET_WHEEL_DELTA_WPARAM(wp);
        float step = 68.0f * (delta > 0 ? -1.0f : 1.0f);
        float before = g_ui.scroll;
        g_ui.scroll += step;
        ClampScroll();
        if (g_ui.scroll != before) {
            UiCloseList();
            LayoutChildren();
            InvalidateRect(h, NULL, FALSE);
        }
        return 0;
    }

    case WM_MOUSEMOVE:
    case WM_LBUTTONDOWN:
    case WM_LBUTTONUP:
    case WM_LBUTTONDBLCLK:
        if (!s_ready) return 0;
        /* 登记「鼠标离开客户区」通知：不登记的话，光标一走，hover 就永远停在最后一个控件上 */
        if (msg == WM_MOUSEMOVE && !s_trackLeave) {
            TRACKMOUSEEVENT tme;
            tme.cbSize = sizeof(tme);
            tme.dwFlags = TME_LEAVE;
            tme.hwndTrack = h;
            tme.dwHoverTime = 0;
            s_trackLeave = TrackMouseEvent(&tme) ? TRUE : FALSE;
        }
        UiOnMouse(msg, wp, lp);
        if (msg == WM_LBUTTONDOWN) EnsureCaretTimer(g_ui.editing);
        return 0;

    case WM_KEYDOWN: {
        if (!s_ready) return 0;
        /* 确认框挡在最上层：只认 Esc / 回车（默认按钮是「取消」） */
        if (s_confirm) {
            if (wp == VK_ESCAPE || wp == VK_RETURN || wp == VK_SPACE) PageAct(ID_C_CANCEL);
            return 0;
        }
        /* 下拉列表打开时键盘先喂给它（列表窗 NOACTIVATE，自己拿不到焦点） */
        if (UiListKey((UINT)wp)) return 0;
        BOOL shift = (GetKeyState(VK_SHIFT) & 0x8000) != 0;
        if (UiOnKey((UINT)wp, shift)) {
            EnsureCaretTimer(g_ui.editing);
            return 0;
        }
        if (wp == VK_ESCAPE) { SendMessageW(h, WM_CLOSE, 0, 0); return 0; }
        return 0;
    }

    case WM_SETTINGCHANGE:
        /* 系统深浅色变了（设置 → 个性化 → 颜色）：只在「跟随系统」时才会真的换调色板 */
        if (lp && !_wcsicmp((const wchar_t*)lp, L"ImmersiveColorSet")) {
            UiThemeRefresh();
            ApplyChildTheme();
            if (s_ready) {
                UiReset();
                PageBuild();
                LayoutChildren();
                InvalidateRect(h, NULL, FALSE);
            }
        }
        return 0;

    case WM_CHAR:
        if (!s_ready) return 0;
        if (UiOnChar((wchar_t)wp)) return 0;
        return 0;

    case WM_TIMER:
        if (wp == 3) {
            KillTimer(h, 3);
            s_dirtyTimer = 0;
            if (s_dirty) { s_dirty = FALSE; SaveNow(); }
            return 0;
        }
        if (wp == 5) {
            if (!g_ui.editing) { EnsureCaretTimer(FALSE); return 0; }
            g_ui.caretOn = !g_ui.caretOn;
            InvalidateRect(h, NULL, FALSE);
            return 0;
        }
        break;

    case WM_SETCURSOR: {
        if (LOWORD(lp) == HTCLIENT && g_ui.hot) {
            SetCursor(LoadCursorW(NULL, IDC_HAND));
            return TRUE;
        }
        break;
    }

    case WM_MEASUREITEM: {
        LPMEASUREITEMSTRUCT mis = (LPMEASUREITEMSTRUCT)lp;
        if (mis && mis->CtlID == ID_HOLE_LIST) {
            mis->itemHeight = (UINT)MulDiv(24, s_dpi, 96);
            return TRUE;
        }
        break;
    }

    case WM_DRAWITEM: {
        LPDRAWITEMSTRUCT dis = (LPDRAWITEMSTRUCT)lp;
        if (!dis) break;
        if (dis->CtlID != ID_HOLE_LIST) break;

        /* 列表为空时给一行提示 */
        if (dis->itemID == (UINT)-1) return TRUE;

        wchar_t txt[WL_LEN];
        txt[0] = 0;
        SendMessageW(dis->hwndItem, LB_GETTEXT, dis->itemID, (LPARAM)txt);

        BOOL sel = (dis->itemState & ODS_SELECTED) != 0;
        RECT r = dis->rcItem;
        HBRUSH b = CreateSolidBrush(RgbOf(sel ? CLR_ACCENT_L : g_th.inputBg));
        FillRect(dis->hDC, &r, b);
        DeleteObject(b);

        if (sel) {
            RECT bar = r;
            bar.right = bar.left + MulDiv(3, s_dpi, 96);
            HBRUSH ac = CreateSolidBrush(RgbOf(CLR_ACCENT));
            FillRect(dis->hDC, &bar, ac);
            DeleteObject(ac);
        }

        SetBkMode(dis->hDC, TRANSPARENT);
        SetTextColor(dis->hDC, RgbOf(sel ? CLR_TEXT : CLR_TEXT2));
        HFONT old = (HFONT)SelectObject(dis->hDC, s_fntList);
        RECT tr = r;
        tr.left += MulDiv(12, s_dpi, 96);
        DrawTextW(dis->hDC, txt, -1, &tr, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
        SelectObject(dis->hDC, old);
        return TRUE;
    }

    case WM_CTLCOLOREDIT: {
        HDC dc = (HDC)wp;
        /* 确认框在时输入框不隐藏，只换成「被遮罩压暗」的前景 / 背景色 */
        unsigned fg = s_confirm ? DimByScrim(CLR_TEXT)   : CLR_TEXT;
        unsigned bg = s_confirm ? DimByScrim(g_th.inputBg) : g_th.inputBg;
        SetTextColor(dc, RgbOf(fg));
        SetBkColor(dc, RgbOf(bg));
        static HBRUSH bw;
        static unsigned bwCol;
        if (!bw || bwCol != bg) {
            if (bw) DeleteObject(bw);
            bw = CreateSolidBrush(RgbOf(bg));
            bwCol = bg;
        }
        return (LRESULT)bw;
    }

    case WM_CTLCOLORLISTBOX: {
        HDC dc = (HDC)wp;
        SetTextColor(dc, RgbOf(CLR_TEXT));
        SetBkColor(dc, RgbOf(g_th.inputBg));
        static HBRUSH bw2;
        static unsigned bw2Col;
        if (!bw2 || bw2Col != g_th.inputBg) {
            if (bw2) DeleteObject(bw2);
            bw2 = CreateSolidBrush(RgbOf(g_th.inputBg));
            bw2Col = g_th.inputBg;
        }
        return (LRESULT)bw2;
    }

    case WM_COMMAND: {
        int id   = LOWORD(wp);
        int code = HIWORD(wp);

        if (id == ID_HOLE_TEXT && code == EN_CHANGE) {
            wchar_t t[TXT_MAX];
            t[0] = 0;
            GetWindowTextW(s_edText, t, TXT_MAX);
            if (t[0]) lstrcpynW(g_cfg.text, t, TXT_MAX);
            /* 计数用的就是 s_bufCnt 这块缓冲，PageBuild 里挂的是它的地址，
               就地改完再重画即可，不用整页重建（重建会让输入框闪一下） */
            _snwprintf_s(s_bufCnt, _countof(s_bufCnt), _TRUNCATE, L"%d / %d",
                         (int)wcslen(t), (int)TXT_UI_MAX);
            MarkDirty();
            UiInvalidate();
            return 0;
        }
        if (id == ID_HOLE_LIST && code == LBN_SELCHANGE) {
            s_listSel = (int)SendMessageW(s_lbWhite, LB_GETCURSEL, 0, 0);
            InvalidateRect(h, NULL, FALSE);
            return 0;
        }
        return 0;
    }

    case WM_ACTIVATE:
        if (LOWORD(wp) == WA_INACTIVE) UiCloseList();
        break;

    case WM_CLOSE:
        if (s_dirtyTimer) { KillTimer(h, 3); s_dirtyTimer = 0; }
        if (s_dirty) { s_dirty = FALSE; SaveNow(); }
        DestroyWindow(h);
        return 0;

    case WM_DESTROY:
        EnsureCaretTimer(FALSE);
        UiCloseList();
        if (s_dirtyTimer) { KillTimer(h, 3); s_dirtyTimer = 0; }
        if (s_edText)  { DestroyWindow(s_edText);  s_edText = NULL; }
        if (s_lbWhite) { DestroyWindow(s_lbWhite); s_lbWhite = NULL; }
        s_hwnd = NULL;
        s_ready = FALSE;
        /* 关窗就把 D2D/DWrite 与那几张位图一起还给系统，托盘常驻不再背这几十 MB */
        UiShut();
        /* D2D/DWrite 内部有一块页高速缓存留在进程堆里（下次开窗要复用，不留反而是浪费），
           但物理页没必要占着：直接把工作集修剪到最小，任务管理器「内存」列立刻回落到 1 MB 以内 */
        SetProcessWorkingSetSize(GetCurrentProcess(), (SIZE_T)-1, (SIZE_T)-1);
        s_uiReady = FALSE;
        return 0;
    }
    return DefWindowProcW(h, msg, wp, lp);
}

/* ==================================================================
   对外接口
   ================================================================== */
void SettingsInit(void)
{
    static BOOL once = FALSE;

    /* 工厂/渲染资源每次开窗重建（关窗时已经 UiShut 掉） */
    if (!s_uiReady) s_uiReady = UiInit();

    if (once) return;
    once = TRUE;

    WNDCLASSEXW wc;
    ZeroMemory(&wc, sizeof(wc));
    wc.cbSize        = sizeof(wc);
    wc.style         = CS_DBLCLKS;
    wc.lpfnWndProc   = SettingsProc;
    wc.hInstance     = g_hinst;
    wc.hIcon         = LoadIconW(g_hinst, MAKEINTRESOURCEW(IDI_APP));
    wc.hIconSm       = wc.hIcon;
    wc.hCursor       = LoadCursorW(NULL, IDC_ARROW);
    wc.hbrBackground = NULL;
    wc.lpszClassName = APP_SET_CLASS;
    RegisterClassExW(&wc);
}

void SettingsOpen(HWND owner)
{
    (void)owner;
    if (s_hwnd && IsWindow(s_hwnd)) {
        ShowWindow(s_hwnd, SW_RESTORE);
        SetForegroundWindow(s_hwnd);
        return;
    }

    SettingsInit();

    POINT pt;
    GetCursorPos(&pt);
    HMONITOR mon = MonitorFromPoint(pt, MONITOR_DEFAULTTONEAREST);

    s_dpi = (int)DpiOfSystem();
    s_scale = s_dpi / 96.0f;

    int cw = (int)(PAGE_W * s_scale);
    int ch = (int)(PAGE_H * s_scale);

    /* WS_EX_APPWINDOW：让设置窗在任务栏上占一个按钮（原来是 TOOLWINDOW，被别的窗口盖住后
       只能先把它们都关掉再从桌面/托盘找回来）。WS_MINIMIZEBOX 让任务栏点击能最小化还原。 */
    s_hwnd = CreateWindowExW(WS_EX_APPWINDOW, APP_SET_CLASS, L"专注守卫 · 设置",
                             WS_POPUP | WS_CLIPCHILDREN | WS_MINIMIZEBOX,
                             0, 0, cw, ch, NULL, NULL, g_hinst, NULL);
    if (!s_hwnd) return;

    /* 圆角交给 DWM（Win11 22H2+ 的 DWMWA_WINDOW_CORNER_PREFERENCE）。
       自己用 SetWindowRgn 切是 1 位掩码，圆角会有锯齿，而且没有系统阴影；
       DWM 画的是平滑圆角 + 阴影，且不占我们的绘制代码。旧系统上调用直接失败，忽略即可。 */
    {
        HMODULE dwm = LoadLibraryW(L"dwmapi.dll");
        if (dwm) {
            typedef HRESULT (WINAPI *PFN_DwmSetWindowAttribute)(HWND, DWORD, LPCVOID, DWORD);
            PFN_DwmSetWindowAttribute setAttr =
                (PFN_DwmSetWindowAttribute)GetProcAddress(dwm, "DwmSetWindowAttribute");
            if (setAttr) {
                int corner = 2;   /* DWMWCP_ROUND */
                setAttr(s_hwnd, 33 /*DWMWA_WINDOW_CORNER_PREFERENCE*/, &corner, sizeof(corner));
            }
            FreeLibrary(dwm);
        }
    }

    /* 先落到光标所在屏，再问这块屏的 DPI */
    MONITORINFO mi;
    mi.cbSize = sizeof(mi);
    RECT wa = { 0, 0, GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN) };
    if (GetMonitorInfoW(mon, &mi)) wa = mi.rcWork;

    int x = wa.left + ((wa.right - wa.left) - cw) / 2;
    int y = wa.top + ((wa.bottom - wa.top) - ch) / 2;
    if (x < wa.left) x = wa.left;
    if (y < wa.top) y = wa.top;
    if (x + cw > wa.right) x = wa.right - cw;
    if (y + ch > wa.bottom) y = wa.bottom - ch;
    SetWindowPos(s_hwnd, NULL, x, y, cw, ch, SWP_NOZORDER | SWP_NOACTIVATE);

    int d = (int)DpiOfWindow(s_hwnd);
    if (d != s_dpi) {
        s_dpi = d;
        s_scale = d / 96.0f;
    }
    UiBindHost(s_hwnd);
    UiSetDpi(s_dpi);

    MakeChildFonts();

    s_ready = TRUE;
    CreateChildren(s_hwnd);

    /* 窗口真正挂到目标屏之后 DPI 可能又变了，再核一次并以它为准重排尺寸 */
    int d2 = (int)DpiOfWindow(s_hwnd);
    if (d2 < 48) d2 = 96;
    if (d2 != s_dpi) {
        s_dpi = d2;
        s_scale = d2 / 96.0f;
        UiSetDpi(d2);
        MakeChildFonts();
        if (s_edText)  SendMessageW(s_edText, WM_SETFONT, (WPARAM)s_fntEdit, TRUE);
        if (s_lbWhite) SendMessageW(s_lbWhite, WM_SETFONT, (WPARAM)s_fntList, TRUE);
    }

    FitWindow(s_hwnd, TRUE);

    ClampScroll();
    UiReset();
    PageBuild();
    LayoutChildren();

    ShowWindow(s_hwnd, SW_SHOW);
    UpdateWindow(s_hwnd);
    SetForegroundWindow(s_hwnd);

    /* 首次显示后系统才把窗口真正挂到目标屏的 DPI 上，补一次尺寸校正 */
    SendMessageW(s_hwnd, WM_APP_FIT, 0, 0);
}

BOOL SettingsIsOpen(void)
{
    return (s_hwnd && IsWindow(s_hwnd)) ? TRUE : FALSE;
}

void SettingsRefreshStatus(void)
{
    if (!s_hwnd || !IsWindow(s_hwnd)) return;
    AppRefreshStateNow();
    wchar_t st[192];
    st[0] = 0;
    AppStateText(st, _countof(st));
    if (lstrcmpW(st, s_bufState) != 0) InvalidateRect(s_hwnd, NULL, FALSE);
}

void SettingsSyncFromConfig(void)
{
    if (!s_hwnd || !IsWindow(s_hwnd)) return;
    if (s_edText) SetWindowTextW(s_edText, g_cfg.text);
    WlSync();
    InvalidateRect(s_hwnd, NULL, FALSE);
}

void SettingsDestroy(void)
{
    if (s_hwnd && IsWindow(s_hwnd)) DestroyWindow(s_hwnd);
    s_hwnd = NULL;
}
