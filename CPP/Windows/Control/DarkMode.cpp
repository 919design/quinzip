// Shared Windows theme for the QuinZip file manager, dialogs and SFX UI.
#include "StdAfx.h"

#include "DarkMode.h"
#include <commctrl.h>
#include <dwmapi.h>
#include <uxtheme.h>

#ifndef TBCDRF_USECDCOLORS
#define TBCDRF_USECDCOLORS 0x00800000
#endif

namespace NDarkMode {

static const COLORREF kWindow = RGB(25, 27, 31);
static const COLORREF kSurface = RGB(34, 37, 43);
static const COLORREF kField = RGB(46, 50, 58);
static const COLORREF kHover = RGB(57, 63, 74);
static const COLORREF kDivider = RGB(68, 73, 82);
static const COLORREF kText = RGB(235, 238, 243);
static const COLORREF kMuted = RGB(167, 176, 190);
static const COLORREF kAccent = RGB(105, 178, 254);

typedef BOOL (WINAPI *AllowWindowFn)(HWND, BOOL);
static AllowWindowFn g_AllowWindow;

static bool Initialize()
{
  HIGHCONTRASTW hc = {};
  hc.cbSize = sizeof(hc);
  if (SystemParametersInfoW(SPI_GETHIGHCONTRAST, sizeof(hc), &hc, 0)
      && (hc.dwFlags & HCF_HIGHCONTRASTON))
    return false;

  // UxTheme ordinal 135 changed signature in Windows 10, version 1903.
  // Only opt in to native dark popups and controls on compatible builds.
  typedef LONG (WINAPI *GetVersionFn)(OSVERSIONINFOW *);
  const GetVersionFn getVersion = Z7_GET_PROC_ADDRESS(GetVersionFn,
      GetModuleHandleW(L"ntdll.dll"), "RtlGetVersion");
  OSVERSIONINFOW version = {};
  version.dwOSVersionInfoSize = sizeof(version);
  if (!getVersion || getVersion(&version) != 0 || version.dwBuildNumber < 18362)
    return false;
  const HMODULE theme = GetModuleHandleW(L"uxtheme.dll");
  typedef int (WINAPI *SetModeFn)(int);
  const SetModeFn setMode = Z7_GET_PROC_ADDRESS(SetModeFn, theme, MAKEINTRESOURCEA(135));
  g_AllowWindow = Z7_GET_PROC_ADDRESS(AllowWindowFn, theme, MAKEINTRESOURCEA(133));
  if (!setMode || !g_AllowWindow)
    return false;
  setMode(2); // ForceDark
  return true;
}

bool Enabled()
{
  static const bool enabled = Initialize();
  return enabled;
}

static bool IsClass(HWND wnd, const wchar_t *name)
{
  wchar_t actual[64];
  return GetClassNameW(wnd, actual, 64) && lstrcmpiW(actual, name) == 0;
}

static HBRUSH Brush(HDC dc, COLORREF color)
{
  SetDCBrushColor(dc, color);
  return (HBRUSH)GetStockObject(DC_BRUSH);
}

static void Fill(HDC dc, const RECT &r, COLORREF color)
{
  FillRect(dc, &r, Brush(dc, color));
}

static void Text(HDC dc, RECT r, const wchar_t *text, COLORREF color, UINT flags)
{
  SetBkMode(dc, TRANSPARENT);
  SetTextColor(dc, color);
  DrawTextW(dc, text, -1, &r, flags | DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS);
}

// Keep the original controls for input, layout, accessibility and keyboard navigation.
static void PaintBar(HWND wnd, HDC dc, bool tabs)
{
  const int saved = SaveDC(dc);
  const HFONT font = (HFONT)SendMessageW(wnd, WM_GETFONT, 0, 0);
  if (font) SelectObject(dc, font);
  RECT r;
  GetClientRect(wnd, &r);
  Fill(dc, r, kSurface);
  if (tabs)
  {
    const int selected = TabCtrl_GetCurSel(wnd);
    const int count = TabCtrl_GetItemCount(wnd);
    for (int i = 0; i < count; i++)
    {
      wchar_t label[256] = {};
      TCITEMW item = {};
      item.mask = TCIF_TEXT;
      item.pszText = label;
      item.cchTextMax = 256;
      if (!TabCtrl_GetItemRect(wnd, i, &r) ||
          !SendMessageW(wnd, TCM_GETITEMW, (WPARAM)i, (LPARAM)&item))
        continue;
      if (i == selected)
      {
        Fill(dc, r, kHover);
        RECT line = r;
        line.top = r.bottom - 2;
        Fill(dc, line, kAccent);
        if (GetFocus() == wnd) DrawFocusRect(dc, &r);
      }
      Text(dc, r, label, kText, DT_CENTER);
    }
  }
  else
  {
    const int count = (int)SendMessageW(wnd, SB_GETPARTS, 0, 0);
    for (int i = 0; i < count; i++)
    {
      if (!SendMessageW(wnd, SB_GETRECT, (WPARAM)i, (LPARAM)&r)) continue;
      RECT line = r;
      line.right = line.left + 1;
      if (i) Fill(dc, line, kDivider);
      const LRESULT len = SendMessageW(wnd, SB_GETTEXTLENGTHW, (WPARAM)i, 0);
      wchar_t label[512] = {};
      if (LOWORD(len) >= 512 || (HIWORD(len) & SBT_OWNERDRAW)) continue;
      SendMessageW(wnd, SB_GETTEXTW, (WPARAM)i, (LPARAM)label);
      r.left += 7;
      Text(dc, r, label, kText, DT_NOPREFIX);
    }
  }
  RestoreDC(dc, saved);
}

// These menu-bar messages are sent by the Windows 10/11 theme renderer.
// Keep popup menus and all input handling with the native menu implementation.
struct MenuDraw
{
  HMENU menu;
  HDC dc;
  DWORD flags;
};

struct MenuItemDraw
{
  DRAWITEMSTRUCT item;
  MenuDraw bar;
  int position;
};

static void DrawMenuLabel(const MenuItemDraw &info)
{
  wchar_t label[128] = {};
  MENUITEMINFOW item = {};
  item.cbSize = sizeof(item);
  item.fMask = MIIM_STRING;
  item.dwTypeData = label;
  item.cch = 127;
  GetMenuItemInfoW(info.bar.menu, (UINT)info.position, TRUE, &item);
  const HDC dc = info.bar.dc;
  const int saved = SaveDC(dc);
  const UINT state = info.item.itemState;
  const RECT &r = info.item.rcItem;
  Fill(dc, r, (state & (ODS_HOTLIGHT | ODS_SELECTED)) ? kHover : kSurface);
  Text(dc, r, label, (state & ODS_DISABLED) ? kMuted : kText,
      DT_CENTER | ((state & ODS_NOACCEL) ? DT_HIDEPREFIX : 0));
  RestoreDC(dc, saved);
}

static void PaintGroup(HWND wnd, HDC dc)
{
  const int saved = SaveDC(dc);
  const HFONT font = (HFONT)SendMessageW(wnd, WM_GETFONT, 0, 0);
  if (font) SelectObject(dc, font);
  wchar_t label[256];
  const int length = GetWindowTextW(wnd, label, 256);
  SIZE size = {};
  GetTextExtentPoint32W(dc, label, length, &size);
  RECT rect;
  GetClientRect(wnd, &rect);
  rect.top = size.cy / 2;
  FrameRect(dc, &rect, Brush(dc, kDivider));
  if (length)
  {
    RECT caption = { 8, 0, 16 + size.cx, size.cy };
    Fill(dc, caption, kSurface);
    Text(dc, caption, label, kText, DT_CENTER);
  }
  RestoreDC(dc, saved);
}

enum ControlKind { Control, Container, Status, Tabs, Group, Main };

static LRESULT CALLBACK ThemeProc(HWND wnd, UINT msg, WPARAM wp, LPARAM lp,
    UINT_PTR id, DWORD_PTR kind)
{
  switch (msg)
  {
    case WM_NCPAINT:
    case WM_NCACTIVATE:
      if (kind == Main)
      {
        // Windows paints a light one-pixel line below the menu after drawing its items.
        const LRESULT result = DefSubclassProc(wnd, msg, wp, lp);
        RECT window;
        POINT client = { 0, 0 };
        if (GetMenu(wnd) && GetWindowRect(wnd, &window) && ClientToScreen(wnd, &client))
        {
          const HDC dc = GetWindowDC(wnd);
          if (dc)
          {
            const LONG left = client.x - window.left;
            const LONG top = client.y - window.top;
            RECT line = { left, top - 1, window.right - window.left - left, top };
            Fill(dc, line, kDivider);
            ReleaseDC(wnd, dc);
          }
        }
        return result;
      }
      break;
    case 0x91: // WM_UAHDRAWMENU
      if (kind == Main && lp)
      {
        MENUBARINFO bar = {};
        bar.cbSize = sizeof(bar);
        RECT window;
        if (GetMenuBarInfo(wnd, OBJID_MENU, 0, &bar) && GetWindowRect(wnd, &window))
        {
          OffsetRect(&bar.rcBar, -window.left, -window.top);
          bar.rcBar.bottom++;
          Fill(((MenuDraw *)lp)->dc, bar.rcBar, kSurface);
          return TRUE;
        }
      }
      break;
    case 0x92: // WM_UAHDRAWMENUITEM
      if (kind == Main && lp)
      {
        DrawMenuLabel(*(const MenuItemDraw *)lp);
        return TRUE;
      }
      break;
    case WM_NCDESTROY:
      RemoveWindowSubclass(wnd, ThemeProc, id);
      break;
    case WM_ERASEBKGND:
      if (kind != Control && kind != Group)
      {
        RECT rect;
        GetClientRect(wnd, &rect);
        Fill((HDC)wp, rect, kSurface);
        return TRUE;
      }
      break;
    case WM_PAINT:
    case WM_PRINTCLIENT:
      if (kind == Status || kind == Tabs || kind == Group)
      {
        PAINTSTRUCT ps;
        const HDC dc = msg == WM_PAINT ? BeginPaint(wnd, &ps) : (HDC)wp;
        if (kind == Group) PaintGroup(wnd, dc);
        else PaintBar(wnd, dc, kind == Tabs);
        if (msg == WM_PAINT) EndPaint(wnd, &ps);
        return 0;
      }
      break;
    case WM_CTLCOLORDLG:
    case WM_CTLCOLORSTATIC:
    case WM_CTLCOLORBTN:
    case WM_CTLCOLOREDIT:
    case WM_CTLCOLORLISTBOX:
    {
      const HDC dc = (HDC)wp;
      const COLORREF bg = msg == WM_CTLCOLOREDIT || msg == WM_CTLCOLORLISTBOX ||
          IsClass((HWND)lp, L"Edit") ? kField : kSurface;
      SetTextColor(dc, IsWindowEnabled((HWND)lp) ? kText : kMuted);
      SetBkColor(dc, bg);
      return (LRESULT)Brush(dc, bg);
    }
    case WM_NOTIFY:
      if (lp && ((NMHDR *)lp)->code == NM_CUSTOMDRAW)
      {
        const NMCUSTOMDRAW &draw = *(const NMCUSTOMDRAW *)lp;
        if (IsClass(draw.hdr.hwndFrom, TOOLBARCLASSNAMEW))
        {
          if (draw.dwDrawStage == CDDS_PREPAINT)
          {
            Fill(draw.hdc, draw.rc, kSurface);
            return CDRF_NOTIFYITEMDRAW;
          }
          if (draw.dwDrawStage == CDDS_ITEMPREPAINT)
          {
            NMTBCUSTOMDRAW &tb = *(NMTBCUSTOMDRAW *)lp;
            tb.clrText = kText;
            tb.clrHighlightHotTrack = kHover;
            return TBCDRF_USECDCOLORS | TBCDRF_HILITEHOTTRACK | TBCDRF_NOEDGES;
          }
        }
        if (IsClass(draw.hdr.hwndFrom, WC_HEADERW))
        {
          if (draw.dwDrawStage == CDDS_PREPAINT) return CDRF_NOTIFYITEMDRAW;
          if (draw.dwDrawStage == CDDS_ITEMPREPAINT)
          {
            SetTextColor(draw.hdc, kText);
            return CDRF_NEWFONT;
          }
        }
      }
      break;
  }
  return DefSubclassProc(wnd, msg, wp, lp);
}

static BOOL CALLBACK ThemeControl(HWND wnd, LPARAM)
{
  DWORD_PTR kind = Control;
  if (GetWindowSubclass(wnd, ThemeProc, 1, &kind)) return TRUE;
  g_AllowWindow(wnd, TRUE);
  if (!(GetWindowLongW(wnd, GWL_STYLE) & WS_CHILD))
  {
    const BOOL dark = TRUE;
    if (FAILED(DwmSetWindowAttribute(wnd, 20, &dark, sizeof(dark))))
      DwmSetWindowAttribute(wnd, 19, &dark, sizeof(dark));
    // Windows 11 caption and caption-text colors.
    DwmSetWindowAttribute(wnd, 35, &kSurface, sizeof(kSurface));
    DwmSetWindowAttribute(wnd, 36, &kText, sizeof(kText));
  }
  if (IsClass(wnd, WC_LISTVIEWW))
  {
    SetWindowTheme(wnd, L"DarkMode_Explorer", NULL);
    ListView_SetBkColor(wnd, kWindow);
    ListView_SetTextBkColor(wnd, kWindow);
    ListView_SetTextColor(wnd, kText);
    const HWND tip = ListView_GetToolTips(wnd);
    if (tip) SetWindowTheme(tip, L"DarkMode_Explorer", NULL);
  }
  else if (IsClass(wnd, WC_HEADERW))
    SetWindowTheme(wnd, L"ItemsView", NULL);
  else if (IsClass(wnd, STATUSCLASSNAMEW)) kind = Status;
  else if (IsClass(wnd, WC_TABCONTROLW)) kind = Tabs;
  else if (IsClass(wnd, PROGRESS_CLASSW))
  {
    SetWindowTheme(wnd, L"", L"");
    SendMessageW(wnd, PBM_SETBKCOLOR, 0, kField);
    SendMessageW(wnd, PBM_SETBARCOLOR, 0, kAccent);
  }
  else if (IsClass(wnd, L"Edit"))
    SetWindowTheme(wnd, L"DarkMode_CFD", NULL);
  else if (IsClass(wnd, L"ComboBox"))
  {
    SetWindowTheme(wnd, L"DarkMode_CFD", NULL);
    COMBOBOXINFO info = {};
    info.cbSize = sizeof(info);
    if (GetComboBoxInfo(wnd, &info) && info.hwndList)
      SetWindowTheme(info.hwndList, L"DarkMode_Explorer", NULL);
  }
  else if (IsClass(wnd, REBARCLASSNAMEW))
  {
    SetWindowTheme(wnd, L"", L"");
    SendMessageW(wnd, RB_SETBKCOLOR, 0, kSurface);
    REBARBANDINFOW band = {};
    band.cbSize = sizeof(band);
    band.fMask = RBBIM_COLORS;
    band.clrBack = kSurface;
    band.clrFore = kText;
    const int count = (int)SendMessageW(wnd, RB_GETBANDCOUNT, 0, 0);
    for (int i = 0; i < count; i++)
      SendMessageW(wnd, RB_SETBANDINFOW, (WPARAM)i, (LPARAM)&band);
  }
  else if (IsClass(wnd, TOOLBARCLASSNAMEW))
  {
    SetWindowTheme(wnd, L"", L"");
    const HWND tip = (HWND)SendMessageW(wnd, TB_GETTOOLTIPS, 0, 0);
    if (tip) SetWindowTheme(tip, L"DarkMode_Explorer", NULL);
  }
  else if (IsClass(wnd, L"Button") && (GetWindowLongW(wnd, GWL_STYLE) & BS_TYPEMASK) == BS_GROUPBOX)
    kind = Group;
  else if (IsClass(wnd, L"Button") || IsClass(wnd, L"ListBox") || IsClass(wnd, UPDOWN_CLASSW))
    SetWindowTheme(wnd, L"DarkMode_Explorer", NULL);
  else if (IsClass(wnd, L"QuinZip::FM"))
    kind = Main;
  else if (IsClass(wnd, L"#32770") || IsClass(wnd, L"QuinZip::Panel"))
    kind = Container;
  else if (!IsClass(wnd, WC_COMBOBOXEXW))
    return TRUE;
  SetWindowSubclass(wnd, ThemeProc, 1, kind);
  return TRUE;
}

void Apply(HWND window)
{
  if (!window || !Enabled()) return;
  ThemeControl(window, 0);
  EnumChildWindows(window, ThemeControl, 0);
}

}
