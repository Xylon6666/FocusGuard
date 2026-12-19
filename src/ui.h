#pragma once
/* ------------------------------------------------------------------
   ui.h  —  设置页的自绘 UI 层（Direct2D + DirectWrite）

   设计要点
   - 立即模式（immediate mode）：每帧由页面重新「描述」一遍控件，
     页面只有 g_cfg 一份真状态，不存在「控件里的值和配置里的值不一致」
     这类同步 bug，也就不需要在 DPI 变化时销毁重建任何子窗口。
   - 所有布局坐标都是 DIP（96dpi 下的逻辑像素）。渲染目标自己带 DPI，
     所以同一个 880 宽的布局在 100% / 125% / 150% 下文字与线条都清晰，
     不需要任何 MulDiv 缩放。
   - 只有两个原生子窗口：文案输入框（要 IME 打中文）和白名单列表
     （要键盘上下键与滚动条）。其余全部自绘。
   ------------------------------------------------------------------ */

#include "app.h"
#include <d2d1.h>

/* ---------------- 配色（0xRRGGBB） ----------------
   两套调色板，运行时切换（跟随系统 / 强制浅色 / 强制深色）。

   深色不是把浅色反过来：页面底 #191C20，卡片比底色**亮一档** #22262B，
   靠"亮一档"而不是投影来分层（深底上的浅投影等于没画）；
   输入框、网格这类"凹槽"反而比卡片**暗一档**，形成进深。
   所有绘制代码都只引用 g_th 的字段，不写死任何色值。 */
typedef struct UiTh {
    /* 面 */
    unsigned bg, card, line, lineSoft, inputBg, track, ok;
    /* 字 */
    unsigned text, text2, muted, dis;
    /* 强调 */
    unsigned accent, accentD, accentL, onAccent, danger, dangerD;
    /* 置灰 */
    unsigned disBg, disBd, disAccent;
    /* 输入 / 复选框 / 分段 */
    unsigned fieldBdHot, boxBg, boxBd, boxBdHot, boxBdDis;
    unsigned checkBg, checkBd, thumbBg, thumbBd;
    /* 开关 */
    unsigned swOff, swOffHot, swOffDis, swKnob, swKnobDis;
    /* 按钮 */
    unsigned ghostHot, btnHot, btnDown, btnBdHot;
    /* 弹出层 */
    unsigned popBd, closeHot, closeDown, closeIcon, closeIconHot, closeIconDown;
    /* 投影与遮罩 */
    unsigned shadow, scrim;
    float    shadowA, scrimA;
} UiTh;

extern UiTh g_th;

/* 老名字保持可用：整套绘制代码不用改一遍 */
#define CLR_BG          g_th.bg
#define CLR_CARD        g_th.card
#define CLR_LINE        g_th.line
#define CLR_LINE_SOFT   g_th.lineSoft
#define CLR_TEXT        g_th.text
#define CLR_TEXT2       g_th.text2
#define CLR_MUTED       g_th.muted
#define CLR_DIS         g_th.dis
#define CLR_ACCENT      g_th.accent
#define CLR_ACCENT_D    g_th.accentD
#define CLR_ACCENT_L    g_th.accentL
#define CLR_FIELD       g_th.inputBg
#define CLR_TRACK       g_th.track
#define CLR_OK          g_th.ok

/* 按 g_cfg.theme + 系统「应用模式」重算一次调色板（无变化时什么都不做） */
void  UiThemeRefresh(void);
BOOL  UiThemeIsDark(void);
BOOL  SysPrefersDark(void);          /* 读 HKCU\\…\\Themes\\Personalize\\AppsUseLightTheme */
const UiTh* UiTheme(void);            /* 取当前调色板（顺带刷新一次） */

/* ---------------- 字体样式 ---------------- */
enum {
    FT_TITLE = 0,   /* 15.5 半粗：页面大标题 */
    FT_H2,          /* 13.5 中粗：卡片标题 */
    FT_BODY,        /* 13   常规：正文 / 控件文字 */
    FT_SMALL,       /* 11.5 常规：辅助说明 */
    FT_BTN,         /* 13   常规：按钮文字 */
    FT_COUNT
};

/* ---------------- 控件类型 ---------------- */
enum {
    UK_CARD = 1,    /* 卡片底板 + 标题 */
    UK_TEXT,        /* 纯文字 */
    UK_SWITCH,      /* 开关 */
    UK_NUM,         /* 数值步进框（- 值 +，可键盘输入） */
    UK_SEG,         /* 单选分段 */
    UK_TAG,         /* 多选标签（可单独开关，样式同 SEG） */
    UK_GRID,        /* 单选网格：两行三列共用一个容器，像键位图 */
    UK_CHECK,       /* 多选复选框组：方框 + 文字，一眼看出可多选 */
    UK_SLIDER,      /* 滑杆 */
    UK_BTN,         /* 按钮 */
    UK_COMBO,       /* 下拉框（点击弹出列表） */
    UK_SWATCH,      /* 颜色块 */
    UK_HOLE,        /* 给原生子窗口留的坑：只画底板与描边 */
    UK_SEP,         /* 分割线 */
    UK_DIALOG       /* 模态对话框底板：多层柔和投影 + 圆角卡 */
};

/* 按钮样式 */
#define BTN_SECONDARY 0
#define BTN_PRIMARY   1
#define BTN_GHOST     2
#define BTN_XCLOSE    3   /* 页头关闭：矢量画的两根线，悬停浅红圆底 */
#define BTN_DANGER    4   /* 破坏性动作（恢复默认）：红底白字 */

struct UiW {
    int   kind;
    int   id;
    float x, y, w, h;
    const wchar_t* text;
    int   style;      /* FT_* */
    int   align;      /* 0 左 1 中 2 右 */
    int   v;          /* 开关 0/1、当前值、选中项 */
    int   vmin, vmax; /* 数值范围 */
    int   step;       /* 数值步进 */
    int   dis;        /* 1 = 置灰不可用 */
    int   hot;        /* 1 = 鼠标悬停 */
    int   focus;      /* 1 = 键盘焦点 */
    COLORREF col;     /* 色块颜色 */
    const wchar_t* const* opts;
    int   nopts;
    int   pad;        /* 内边距 / 圆角等微调 */
};

/* ---------------- 交互状态 ---------------- */
struct UiState {
    int   focus;       /* 焦点控件 id */
    int   hot;         /* 悬停控件 id */
    int   press;       /* 按下中的控件 id */
    int   dragId;      /* 正在拖动的滑杆 id */
    BOOL  editing;     /* 数值框正在键盘输入 */
    int   editId;
    wchar_t buf[24];
    int   bufLen;
    BOOL  bufAll;      /* 首次输入覆盖原值 */
    float scroll;      /* 竖向滚动量（DIP） */
    float contentH;    /* 内容总高（DIP） */
    float viewH;       /* 可视高（DIP） */
    BOOL  caretOn;
    BOOL  listOpen;
};
extern UiState g_ui;

/* ---------------- 生命周期 ---------------- */
BOOL  UiInit(void);                        /* 建 D2D/DWrite 工厂 */
void  UiShut(void);
void  UiBindHost(HWND h);                  /* 绑定承载窗口 */
void  UiSetDpi(int dpi);                   /* 渲染目标按新 DPI 重设 */
void  UiResize(int pxW, int pxH);          /* 客户区像素尺寸变了 */
void  UiPaint(HWND h);                     /* WM_PAINT 里调 */
void  UiInvalidate(void);
float UiClientWDip(void);
float UiClientHDip(void);
float UiTextWidth(const wchar_t* s, int style);   /* 单行不换行宽度（DIP），排版/自适应用 */

/* ---------------- 输入（页面窗口过程转发） ---------------- */
BOOL  UiOnMouse(UINT msg, WPARAM wp, LPARAM lp);
BOOL  UiOnKey(UINT vk, BOOL shift);
BOOL  UiOnChar(wchar_t ch);

/* ---------------- 控件表 ---------------- */
void  UiReset(void);                       /* 清空，开始新一帧 */
void  UiAdd(const UiW& w);                 /* 随页面滚动的内容 */
void  UiAddFixed(const UiW& w);            /* 固定在窗口底部、不随滚动 */
int   UiCount(void);
const UiW* UiItems(void);
const UiW* UiFind(int id);
int   UiHitTest(float x, float y);         /* 客户端 DIP（不含滚动量）→ 控件 id */

/* ---------------- 模态浮层（自绘确认框） ----------------
   PageBuild() 里加进来的控件不进正文、不滚动，画在所有内容之上并叠一层遮罩；
   浮层存在时命中测试只认浮层里的控件，底下的按钮点不动。 */
void  UiAddOverlay(const UiW& w);          /* PageBuild 期间调用 */
BOOL  UiOverlayActive(void);

/* 让页面把当前状态重新描述进控件表 */
void PageBuild(void);
/* 页面回调（settings.cpp 实现） */
void PageNumSet(int id, int v);
void PageSegSet(int id, int idx);
void PageTag(int id, int idx);
void PageToggle(int id);
void PageSlide(int id, int v);
void PageAct(int id);

/* ---------------- 下拉列表（自绘弹出窗） ---------------- */
/* pxTop 传下拉框自身的顶边（像素，客户区坐标），pxComboH 是它的高度：
   列表会在"下拉框正下方"和"下拉框正上方"之间自动挑一个放得下的位置。 */
void UiOpenList(int id, int pxLeft, int pxTop, int pxComboH, int pxWidth, int pxMaxH,
                const wchar_t* const* items, int n, int sel);
void UiCloseList(void);
BOOL UiListIsOpen(void);
BOOL UiListKey(UINT vk);                   /* 列表打开时由属主窗转发键盘 */

/* ---------------- 自绘弹出菜单（托盘右键） ---------------- */
typedef struct {
    const wchar_t* text;     /* NULL = 分隔线 */
    int   id;                /* 0 = 不可点（只作提示文字） */
    int   checked;           /* 画左侧对勾 */
    int   dis;               /* 置灰 */
} UiMenuItem;

/* 在屏幕像素坐标处弹出自绘菜单，返回点击的命令 id（Esc / 点外面返回 0） */
int UiMenuShow(HWND owner, int pxLeft, int pxTop, const UiMenuItem* items, int n);
BOOL UiMenuIsOpen(void);

/* ---------------- 小工具 ---------------- */
D2D1_COLOR_F UiCol(unsigned rgb, float a);
void UiTextRaw(const wchar_t* s, float x, float y, float w, float h,
               int style, int align, unsigned rgb, float a);
