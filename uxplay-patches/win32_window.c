#ifdef _WIN32

#ifndef UNICODE
#define UNICODE
#endif
#ifndef _UNICODE
#define _UNICODE
#endif

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif

#include <windows.h>
#include <windowsx.h>
#include <math.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "win32_window.h"

#define WM_APP_CREATE_HOST   (WM_APP + 1)
#define WM_APP_DESTROY_HOST  (WM_APP + 2)
#define WM_APP_VIDEO_SIZE    (WM_APP + 3)
#define WM_APP_HOOK_CHILDREN (WM_APP + 4)

#define TIMER_HIDE_CURSOR    1
#define TIMER_HOOK_CHILDREN  2

#define CURSOR_HIDE_DELAY_MS 2500
#define MIN_SHORT_SIDE_PX    240

#define IDM_FULLSCREEN       1001
#define IDM_BORDERLESS       1002
#define IDM_TOPMOST          1003
#define IDM_AUTORESIZE       1004
#define IDM_OPACITY_100      1005
#define IDM_OPACITY_85       1006
#define IDM_OPACITY_70       1007
#define IDM_OPACITY_55       1008
#define IDM_RESET_SIZE       1009
#define IDM_CLOSE            1010
#define IDM_AUTO_LANDSCAPE_FS 1011
#define IDM_LANDSCAPE_FILL   1012
#define IDM_VOL_MUTE         1013
#define IDM_VOL_25           1014
#define IDM_VOL_50           1015
#define IDM_VOL_75           1016
#define IDM_VOL_100          1017
#define IDM_VOL_150          1018
#define IDM_VOL_200          1019

#define PROP_CHILD_ORIG      L"UXPLAY_CHILD_ORIG"
#define PROP_CHILD_UNICODE   L"UXPLAY_CHILD_UNICODE"

#define STYLE_BORDERED   (WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN | WS_CLIPSIBLINGS)
#define STYLE_BORDERLESS (WS_POPUP | WS_CLIPCHILDREN | WS_CLIPSIBLINGS)

typedef struct {
    CRITICAL_SECTION cs;
    INIT_ONCE init_once;
    HANDLE ready_evt;
    HANDLE ui_thread;
    DWORD ui_thread_id;
    HWND ctrl_hwnd;
    HWND host_hwnd;

    bool startup_borderless;
    bool startup_topmost;
    bool startup_auto_resize;
    bool startup_auto_landscape_fs;
    bool startup_landscape_fill;
    int startup_volume_pct;
    bool configured_once;

    bool borderless;
    bool topmost;
    bool auto_resize;
    bool auto_landscape_fs;
    bool landscape_fill;
    bool fullscreen;
    bool auto_fs_active;
    bool pending_resize_on_exit_fs;
    bool debug_enabled;
    int opacity_pct;
    int volume_pct;
    bool volume_muted;
    int wheel_accum;

    win32_transform_cb_t transform_cb;
    win32_volume_cb_t volume_cb;
    bool applied_transform_valid;
    bool applied_cover;
    float applied_sx;
    float applied_sy;

    int video_w;
    int video_h;
    int last_applied_w;
    int last_applied_h;
    int last_orient;
    bool has_real_video_size;

    int saved_portrait_h;
    int saved_landscape_w;
    bool has_saved_center;
    int saved_cx;
    int saved_cy;
    RECT fs_restore_rect;
    bool has_fs_restore_rect;

    bool cursor_hidden;
    bool in_context_menu;
    bool rbutton_down;
    POINT last_cursor_pos;

    bool drag_pending;
    POINT drag_start_pt;

    char server_name[256];
} Win32State;

static Win32State g_state = { 0 };

static BOOL CALLBACK init_cs_once(PINIT_ONCE once, PVOID param, PVOID *ctx) {
    (void)once;
    (void)param;
    (void)ctx;
    InitializeCriticalSection(&g_state.cs);
    g_state.auto_resize = true;
    g_state.startup_auto_resize = true;
    g_state.auto_landscape_fs = true;
    g_state.startup_auto_landscape_fs = true;
    g_state.landscape_fill = true;
    g_state.startup_landscape_fill = true;
    g_state.opacity_pct = 100;
    g_state.startup_volume_pct = 50;
    g_state.volume_pct = 50;
    g_state.volume_muted = false;
    g_state.wheel_accum = 0;
    g_state.video_w = 1280;
    g_state.video_h = 720;
    return TRUE;
}

static void ensure_cs_init(void) {
    InitOnceExecuteOnce(&g_state.init_once, init_cs_once, NULL, NULL);
}

static void win32_log(const char *fmt, ...) {
    if (!g_state.debug_enabled) {
        return;
    }
    va_list ap;
    va_start(ap, fmt);
    printf("[win32_window] ");
    vprintf(fmt, ap);
    printf("\n");
    va_end(ap);
    fflush(stdout);
}

static void enable_per_monitor_dpi(void) {
    HMODULE user32 = GetModuleHandleW(L"user32.dll");
    if (user32) {
        typedef BOOL (WINAPI *PFN_SetProcessDpiAwarenessContext)(HANDLE);
        PFN_SetProcessDpiAwarenessContext pSetDpiCtx =
            (PFN_SetProcessDpiAwarenessContext)(void *)GetProcAddress(
                user32, "SetProcessDpiAwarenessContext");
        if (pSetDpiCtx) {
            /* DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2 = (HANDLE)-4 */
            if (pSetDpiCtx((HANDLE)(INT_PTR)-4)) {
                return;
            }
        }
        typedef BOOL (WINAPI *PFN_SetProcessDPIAware)(void);
        PFN_SetProcessDPIAware pSetDpiAware =
            (PFN_SetProcessDPIAware)(void *)GetProcAddress(
                user32, "SetProcessDPIAware");
        if (pSetDpiAware) {
            pSetDpiAware();
        }
    }
}

static UINT get_window_dpi(HWND hwnd) {
    HMODULE user32 = GetModuleHandleW(L"user32.dll");
    if (user32 && hwnd) {
        typedef UINT (WINAPI *PFN_GetDpiForWindow)(HWND);
        PFN_GetDpiForWindow pGetDpi =
            (PFN_GetDpiForWindow)(void *)GetProcAddress(user32, "GetDpiForWindow");
        if (pGetDpi) {
            UINT dpi = pGetDpi(hwnd);
            if (dpi > 0) {
                return dpi;
            }
        }
    }
    return 96;
}

static int clamp_int(int v, int lo, int hi) {
    if (hi < lo) {
        return lo;
    }
    if (v < lo) {
        return lo;
    }
    if (v > hi) {
        return hi;
    }
    return v;
}

static DWORD current_windowed_style(void) {
    return g_state.borderless ? STYLE_BORDERLESS : STYLE_BORDERED;
}

static void get_monitor_rects(HWND hwnd, RECT *work_rc, RECT *mon_rc) {
    HMONITOR mon = NULL;
    if (hwnd && IsWindow(hwnd)) {
        mon = MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST);
    } else if (g_state.has_saved_center) {
        POINT pt = { g_state.saved_cx, g_state.saved_cy };
        mon = MonitorFromPoint(pt, MONITOR_DEFAULTTONEAREST);
    } else {
        POINT pt = { 0, 0 };
        mon = MonitorFromPoint(pt, MONITOR_DEFAULTTOPRIMARY);
    }
    MONITORINFO mi;
    ZeroMemory(&mi, sizeof(mi));
    mi.cbSize = sizeof(mi);
    if (GetMonitorInfoW(mon, &mi)) {
        if (work_rc) *work_rc = mi.rcWork;
        if (mon_rc) *mon_rc = mi.rcMonitor;
    } else {
        RECT fallback = { 0, 0, GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN) };
        if (work_rc) *work_rc = fallback;
        if (mon_rc) *mon_rc = fallback;
    }
}

static void get_frame_overhead(DWORD style, DWORD ex_style, int *out_dw, int *out_dh) {
    RECT r = { 0, 0, 1000, 1000 };
    if (AdjustWindowRectEx(&r, style, FALSE, ex_style)) {
        *out_dw = (r.right - r.left) - 1000;
        *out_dh = (r.bottom - r.top) - 1000;
    } else {
        *out_dw = 0;
        *out_dh = 0;
    }
}

static void update_saved_geometry(HWND hwnd) {
    if (!hwnd || !IsWindow(hwnd) || g_state.fullscreen || IsIconic(hwnd)) {
        return;
    }
    RECT wr, cr;
    if (!GetWindowRect(hwnd, &wr) || !GetClientRect(hwnd, &cr)) {
        return;
    }
    int cw = cr.right - cr.left;
    int ch = cr.bottom - cr.top;
    if (cw <= 0 || ch <= 0) {
        return;
    }
    g_state.saved_cx = (wr.left + wr.right) / 2;
    g_state.saved_cy = (wr.top + wr.bottom) / 2;
    g_state.has_saved_center = true;

    if (ch > cw) {
        g_state.saved_portrait_h = ch;
    } else {
        g_state.saved_landscape_w = cw;
    }
}

static void compute_rect_for_client(
    HWND hwnd, DWORD style, DWORD ex_style,
    int cw, int ch, bool recenter_on_monitor, RECT *out_rc)
{
    RECT work;
    get_monitor_rects(hwnd, &work, NULL);
    int work_w = work.right - work.left;
    int work_h = work.bottom - work.top;

    int fw = 0, fh = 0;
    get_frame_overhead(style, ex_style, &fw, &fh);

    int max_cw = work_w - fw;
    int max_ch = work_h - fh;
    if (max_cw < MIN_SHORT_SIDE_PX) max_cw = MIN_SHORT_SIDE_PX;
    if (max_ch < MIN_SHORT_SIDE_PX) max_ch = MIN_SHORT_SIDE_PX;

    if (cw > max_cw || ch > max_ch) {
        double s1 = (double)max_cw / (double)cw;
        double s2 = (double)max_ch / (double)ch;
        double s = (s1 < s2) ? s1 : s2;
        cw = (int)lround((double)cw * s);
        ch = (int)lround((double)ch * s);
    }

    int short_side = (cw < ch) ? cw : ch;
    if (short_side > 0 && short_side < MIN_SHORT_SIDE_PX) {
        double s = (double)MIN_SHORT_SIDE_PX / (double)short_side;
        int ncw = (int)lround((double)cw * s);
        int nch = (int)lround((double)ch * s);
        if (ncw <= max_cw && nch <= max_ch) {
            cw = ncw;
            ch = nch;
        }
    }

    int ow = cw + fw;
    int oh = ch + fh;

    int cx, cy;
    if (!recenter_on_monitor && g_state.has_saved_center) {
        cx = g_state.saved_cx;
        cy = g_state.saved_cy;
    } else if (!recenter_on_monitor && hwnd && IsWindow(hwnd)) {
        RECT cur;
        GetWindowRect(hwnd, &cur);
        cx = (cur.left + cur.right) / 2;
        cy = (cur.top + cur.bottom) / 2;
    } else {
        cx = (work.left + work.right) / 2;
        cy = (work.top + work.bottom) / 2;
    }

    int left = cx - ow / 2;
    int top = cy - oh / 2;
    left = clamp_int(left, work.left, work.right - ow);
    top = clamp_int(top, work.top, work.bottom - oh);

    out_rc->left = left;
    out_rc->top = top;
    out_rc->right = left + ow;
    out_rc->bottom = top + oh;
}

static void apply_size_for_orientation(
    HWND hwnd, bool use_saved_size, bool recenter_on_monitor)
{
    int vw, vh;
    EnterCriticalSection(&g_state.cs);
    vw = g_state.video_w;
    vh = g_state.video_h;
    LeaveCriticalSection(&g_state.cs);

    if (vw <= 0 || vh <= 0) {
        vw = 1280;
        vh = 720;
    }

    RECT work;
    get_monitor_rects(hwnd, &work, NULL);
    int max_w = ((work.right - work.left) * 82) / 100;
    int max_h = ((work.bottom - work.top) * 82) / 100;

    int cw = 0, ch = 0;
    bool portrait = (vh > vw);

    if (use_saved_size && portrait && g_state.saved_portrait_h > 0) {
        ch = g_state.saved_portrait_h;
        cw = (int)lround((double)ch * (double)vw / (double)vh);
    } else if (use_saved_size && !portrait && g_state.saved_landscape_w > 0) {
        cw = g_state.saved_landscape_w;
        ch = (int)lround((double)cw * (double)vh / (double)vw);
    } else {
        double s1 = (double)max_w / (double)vw;
        double s2 = (double)max_h / (double)vh;
        double s = (s1 < s2) ? s1 : s2;
        cw = (int)lround((double)vw * s);
        ch = (int)lround((double)vh * s);
    }

    DWORD style = current_windowed_style();
    DWORD ex_style = hwnd ? (DWORD)GetWindowLongPtrW(hwnd, GWL_EXSTYLE) : 0;
    RECT rc;
    compute_rect_for_client(hwnd, style, ex_style, cw, ch, recenter_on_monitor, &rc);

    if (hwnd && IsWindow(hwnd)) {
        SetWindowPos(
            hwnd,
            g_state.topmost ? HWND_TOPMOST : HWND_NOTOPMOST,
            rc.left, rc.top, rc.right - rc.left, rc.bottom - rc.top,
            SWP_NOACTIVATE);
        g_state.saved_cx = (rc.left + rc.right) / 2;
        g_state.saved_cy = (rc.top + rc.bottom) / 2;
        g_state.has_saved_center = true;
    }

    g_state.last_applied_w = vw;
    g_state.last_applied_h = vh;
}

static void apply_opacity(HWND hwnd, int pct) {
    g_state.opacity_pct = pct;
    if (!hwnd || !IsWindow(hwnd)) {
        return;
    }
    LONG_PTR ex = GetWindowLongPtrW(hwnd, GWL_EXSTYLE);
    if (pct >= 100) {
        SetWindowLongPtrW(hwnd, GWL_EXSTYLE, ex & ~WS_EX_LAYERED);
    } else {
        SetWindowLongPtrW(hwnd, GWL_EXSTYLE, ex | WS_EX_LAYERED);
        BYTE alpha = (BYTE)clamp_int((pct * 255) / 100, 64, 255);
        SetLayeredWindowAttributes(hwnd, 0, alpha, LWA_ALPHA);
    }
}

static void apply_topmost(HWND hwnd, bool topmost) {
    g_state.topmost = topmost;
    if (!hwnd || !IsWindow(hwnd)) {
        return;
    }
    SetWindowPos(
        hwnd,
        topmost ? HWND_TOPMOST : HWND_NOTOPMOST,
        0, 0, 0, 0,
        SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
}

static void apply_borderless(HWND hwnd, bool borderless) {
    g_state.borderless = borderless;
    if (!hwnd || !IsWindow(hwnd) || g_state.fullscreen) {
        return;
    }
    RECT cr;
    GetClientRect(hwnd, &cr);
    int cw = cr.right - cr.left;
    int ch = cr.bottom - cr.top;
    if (cw < MIN_SHORT_SIDE_PX) cw = 640;
    if (ch < MIN_SHORT_SIDE_PX) ch = 360;

    DWORD new_style = current_windowed_style();
    DWORD ex_style = (DWORD)GetWindowLongPtrW(hwnd, GWL_EXSTYLE);
    SetWindowLongPtrW(hwnd, GWL_STYLE, (LONG_PTR)(new_style | WS_VISIBLE));

    RECT rc;
    compute_rect_for_client(hwnd, new_style, ex_style, cw, ch, false, &rc);
    SetWindowPos(
        hwnd,
        g_state.topmost ? HWND_TOPMOST : HWND_NOTOPMOST,
        rc.left, rc.top, rc.right - rc.left, rc.bottom - rc.top,
        SWP_FRAMECHANGED | SWP_NOACTIVATE | SWP_SHOWWINDOW);
    update_saved_geometry(hwnd);
}

static void apply_sink_transform(HWND hwnd) {
    win32_transform_cb_t cb = NULL;
    int vw = 0, vh = 0;
    EnterCriticalSection(&g_state.cs);
    cb = g_state.transform_cb;
    vw = g_state.video_w;
    vh = g_state.video_h;
    LeaveCriticalSection(&g_state.cs);

    if (!cb) {
        return;
    }

    bool cover = false;
    float sx = 1.0f;
    float sy = 1.0f;

    if (hwnd && IsWindow(hwnd) && g_state.fullscreen && g_state.landscape_fill &&
        vw > vh && vw > 0 && vh > 0) {
        RECT cr = { 0, 0, 0, 0 };
        int dw = 0, dh = 0;
        if (GetClientRect(hwnd, &cr)) {
            dw = cr.right - cr.left;
            dh = cr.bottom - cr.top;
        }
        if (dw <= 0 || dh <= 0) {
            RECT mon_rc;
            get_monitor_rects(hwnd, NULL, &mon_rc);
            dw = mon_rc.right - mon_rc.left;
            dh = mon_rc.bottom - mon_rc.top;
        }
        if (dw > 0 && dh > 0) {
            double video_ar = (double)vw / (double)vh;
            double disp_ar = (double)dw / (double)dh;
            if (video_ar > disp_ar * 1.01) {
                cover = true;
                sx = (float)(video_ar / disp_ar);
                sy = 1.0f;
            }
        }
    }

    if (g_state.applied_transform_valid &&
        g_state.applied_cover == cover &&
        fabsf(g_state.applied_sx - sx) < 0.0005f &&
        fabsf(g_state.applied_sy - sy) < 0.0005f) {
        return;
    }

    g_state.applied_transform_valid = true;
    g_state.applied_cover = cover;
    g_state.applied_sx = sx;
    g_state.applied_sy = sy;

    win32_log("sink_transform cover=%d sx=%.4f sy=%.4f video=%dx%d fs=%d fill=%d",
        cover ? 1 : 0, sx, sy, vw, vh,
        g_state.fullscreen ? 1 : 0, g_state.landscape_fill ? 1 : 0);
    cb(cover, sx, sy);
}

static void set_fullscreen(HWND hwnd, bool enable) {
    if (!hwnd || !IsWindow(hwnd) || g_state.fullscreen == enable) {
        return;
    }

    if (enable) {
        if (!IsIconic(hwnd)) {
            GetWindowRect(hwnd, &g_state.fs_restore_rect);
            g_state.has_fs_restore_rect = true;
            update_saved_geometry(hwnd);
        }
        g_state.fullscreen = true;
        g_state.pending_resize_on_exit_fs = false;
        g_state.cursor_hidden = false;

        RECT mon_rc;
        get_monitor_rects(hwnd, NULL, &mon_rc);

        SetWindowLongPtrW(hwnd, GWL_STYLE, (LONG_PTR)(STYLE_BORDERLESS | WS_VISIBLE));
        SetWindowPos(
            hwnd,
            g_state.topmost ? HWND_TOPMOST : HWND_TOP,
            mon_rc.left, mon_rc.top,
            mon_rc.right - mon_rc.left,
            mon_rc.bottom - mon_rc.top,
            SWP_FRAMECHANGED | SWP_SHOWWINDOW);
        BringWindowToTop(hwnd);
        SetForegroundWindow(hwnd);
        SetTimer(hwnd, TIMER_HIDE_CURSOR, CURSOR_HIDE_DELAY_MS, NULL);
        win32_log("set_fullscreen enable=1 mon=(%ld,%ld,%ld,%ld)",
            mon_rc.left, mon_rc.top, mon_rc.right, mon_rc.bottom);
        apply_sink_transform(hwnd);
    } else {
        KillTimer(hwnd, TIMER_HIDE_CURSOR);
        g_state.fullscreen = false;
        g_state.auto_fs_active = false;
        win32_log("set_fullscreen enable=0");
        if (g_state.cursor_hidden) {
            g_state.cursor_hidden = false;
            SetCursor(LoadCursorW(NULL, IDC_ARROW));
        }

        DWORD style = current_windowed_style();
        SetWindowLongPtrW(hwnd, GWL_STYLE, (LONG_PTR)(style | WS_VISIBLE));

        if (g_state.pending_resize_on_exit_fs) {
            g_state.pending_resize_on_exit_fs = false;
            apply_size_for_orientation(hwnd, true, false);
            SetWindowPos(
                hwnd,
                g_state.topmost ? HWND_TOPMOST : HWND_NOTOPMOST,
                0, 0, 0, 0,
                SWP_NOMOVE | SWP_NOSIZE | SWP_FRAMECHANGED | SWP_SHOWWINDOW);
        } else if (g_state.has_fs_restore_rect) {
            RECT r = g_state.fs_restore_rect;
            SetWindowPos(
                hwnd,
                g_state.topmost ? HWND_TOPMOST : HWND_NOTOPMOST,
                r.left, r.top, r.right - r.left, r.bottom - r.top,
                SWP_FRAMECHANGED | SWP_SHOWWINDOW);
        } else {
            apply_size_for_orientation(hwnd, true, true);
            SetWindowPos(
                hwnd,
                g_state.topmost ? HWND_TOPMOST : HWND_NOTOPMOST,
                0, 0, 0, 0,
                SWP_NOMOVE | SWP_NOSIZE | SWP_FRAMECHANGED | SWP_SHOWWINDOW);
        }
        apply_sink_transform(hwnd);
    }
}

static LRESULT CALLBACK child_wndproc(HWND hwnd, UINT uMsg, WPARAM wParam, LPARAM lParam) {
    WNDPROC orig = (WNDPROC)GetPropW(hwnd, PROP_CHILD_ORIG);
    BOOL is_unicode = (BOOL)(INT_PTR)GetPropW(hwnd, PROP_CHILD_UNICODE);

    if (uMsg == WM_NCHITTEST) {
        return HTTRANSPARENT;
    }
    if (uMsg == WM_CONTEXTMENU) {
        return 0;
    }

    if (uMsg == WM_NCDESTROY) {
        RemovePropW(hwnd, PROP_CHILD_ORIG);
        RemovePropW(hwnd, PROP_CHILD_UNICODE);
        if (orig) {
            if (is_unicode) {
                SetWindowLongPtrW(hwnd, GWLP_WNDPROC, (LONG_PTR)orig);
                return CallWindowProcW(orig, hwnd, uMsg, wParam, lParam);
            } else {
                SetWindowLongPtrA(hwnd, GWLP_WNDPROC, (LONG_PTR)orig);
                return CallWindowProcA(orig, hwnd, uMsg, wParam, lParam);
            }
        }
        return DefWindowProcW(hwnd, uMsg, wParam, lParam);
    }

    if (orig) {
        return is_unicode
            ? CallWindowProcW(orig, hwnd, uMsg, wParam, lParam)
            : CallWindowProcA(orig, hwnd, uMsg, wParam, lParam);
    }
    return DefWindowProcW(hwnd, uMsg, wParam, lParam);
}

static BOOL CALLBACK enum_child_hook_proc(HWND child, LPARAM lParam) {
    (void)lParam;
    DWORD child_tid = GetWindowThreadProcessId(child, NULL);
    if (child_tid == GetCurrentThreadId()) {
        if (GetPropW(child, PROP_CHILD_ORIG) == NULL) {
            BOOL uni = IsWindowUnicode(child);
            WNDPROC orig = uni
                ? (WNDPROC)GetWindowLongPtrW(child, GWLP_WNDPROC)
                : (WNDPROC)GetWindowLongPtrA(child, GWLP_WNDPROC);
            if (orig && orig != child_wndproc) {
                SetPropW(child, PROP_CHILD_ORIG, (HANDLE)orig);
                SetPropW(child, PROP_CHILD_UNICODE, (HANDLE)(INT_PTR)(uni ? 1 : 0));
                if (uni) {
                    SetWindowLongPtrW(child, GWLP_WNDPROC, (LONG_PTR)child_wndproc);
                } else {
                    SetWindowLongPtrA(child, GWLP_WNDPROC, (LONG_PTR)child_wndproc);
                }
            }
        }
    } else {
        EnableWindow(child, FALSE);
    }
    return TRUE;
}

static void hook_child_windows(HWND hwnd) {
    if (hwnd && IsWindow(hwnd)) {
        EnumChildWindows(hwnd, enum_child_hook_proc, 0);
    }
}

static void update_window_title(HWND hwnd) {
    if (!hwnd || !IsWindow(hwnd)) {
        return;
    }
    char sname[256];
    int pct = 50;
    bool muted = false;
    EnterCriticalSection(&g_state.cs);
    memcpy(sname, g_state.server_name, sizeof(sname));
    sname[sizeof(sname) - 1] = '\0';
    pct = g_state.volume_pct;
    muted = g_state.volume_muted;
    LeaveCriticalSection(&g_state.cs);

    wchar_t base[300];
    if (sname[0] != '\0') {
        wchar_t wsname[256];
        int n = MultiByteToWideChar(CP_UTF8, 0, sname, -1, wsname, 256);
        if (n > 0) {
            swprintf(base, sizeof(base) / sizeof(base[0]), L"UxPlay - %ls", wsname);
        } else {
            wcscpy(base, L"UxPlay");
        }
    } else {
        wcscpy(base, L"UxPlay");
    }

    wchar_t title[340];
    if (muted || pct == 0) {
        swprintf(title, sizeof(title) / sizeof(title[0]), L"%ls [Muted]", base);
    } else {
        swprintf(title, sizeof(title) / sizeof(title[0]), L"%ls [Vol: %d%%]", base, pct);
    }
    SetWindowTextW(hwnd, title);
}

static void apply_volume(HWND hwnd) {
    win32_volume_cb_t cb = NULL;
    int pct = 50;
    bool muted = false;
    EnterCriticalSection(&g_state.cs);
    cb = g_state.volume_cb;
    pct = g_state.volume_pct;
    muted = g_state.volume_muted;
    LeaveCriticalSection(&g_state.cs);

    if (cb) {
        cb((float)pct / 100.0f, muted);
    }
    update_window_title(hwnd);
    win32_log("volume=%d%% muted=%d", pct, muted ? 1 : 0);
}

static void show_context_menu(HWND hwnd, int x, int y) {
    if (g_state.in_context_menu) {
        return;
    }
    g_state.rbutton_down = false;

    HMENU menu = CreatePopupMenu();
    HMENU vol_menu = CreatePopupMenu();
    HMENU opacity_menu = CreatePopupMenu();
    if (!menu || !vol_menu || !opacity_menu) {
        if (menu) DestroyMenu(menu);
        if (vol_menu) DestroyMenu(vol_menu);
        if (opacity_menu) DestroyMenu(opacity_menu);
        return;
    }

    int cur_vol = 50;
    bool cur_muted = false;
    EnterCriticalSection(&g_state.cs);
    cur_vol = g_state.volume_pct;
    cur_muted = g_state.volume_muted;
    LeaveCriticalSection(&g_state.cs);

    AppendMenuW(vol_menu,
        MF_STRING | ((cur_muted || cur_vol == 0) ? MF_CHECKED : 0),
        IDM_VOL_MUTE, L"Mute");
    AppendMenuW(vol_menu, MF_SEPARATOR, 0, NULL);
    AppendMenuW(vol_menu,
        MF_STRING | ((!cur_muted && cur_vol == 25) ? MF_CHECKED : 0),
        IDM_VOL_25, L"25%");
    AppendMenuW(vol_menu,
        MF_STRING | ((!cur_muted && cur_vol == 50) ? MF_CHECKED : 0),
        IDM_VOL_50, L"50% (Default)");
    AppendMenuW(vol_menu,
        MF_STRING | ((!cur_muted && cur_vol == 75) ? MF_CHECKED : 0),
        IDM_VOL_75, L"75%");
    AppendMenuW(vol_menu,
        MF_STRING | ((!cur_muted && cur_vol == 100) ? MF_CHECKED : 0),
        IDM_VOL_100, L"100%");
    AppendMenuW(vol_menu,
        MF_STRING | ((!cur_muted && cur_vol == 150) ? MF_CHECKED : 0),
        IDM_VOL_150, L"150%");
    AppendMenuW(vol_menu,
        MF_STRING | ((!cur_muted && cur_vol == 200) ? MF_CHECKED : 0),
        IDM_VOL_200, L"200%");

    wchar_t vol_label[64];
    if (cur_muted || cur_vol == 0) {
        wcscpy(vol_label, L"Volume (Muted)");
    } else {
        swprintf(vol_label, sizeof(vol_label) / sizeof(vol_label[0]), L"Volume (%d%%)", cur_vol);
    }

    AppendMenuW(opacity_menu,
        MF_STRING | (g_state.opacity_pct == 100 ? MF_CHECKED : 0),
        IDM_OPACITY_100, L"100% (Opaque)");
    AppendMenuW(opacity_menu,
        MF_STRING | (g_state.opacity_pct == 85 ? MF_CHECKED : 0),
        IDM_OPACITY_85, L"85%");
    AppendMenuW(opacity_menu,
        MF_STRING | (g_state.opacity_pct == 70 ? MF_CHECKED : 0),
        IDM_OPACITY_70, L"70%");
    AppendMenuW(opacity_menu,
        MF_STRING | (g_state.opacity_pct == 55 ? MF_CHECKED : 0),
        IDM_OPACITY_55, L"55%");

    AppendMenuW(menu, MF_STRING | (g_state.fullscreen ? MF_CHECKED : 0),
        IDM_FULLSCREEN, L"Fullscreen (Alt+Enter)");
    AppendMenuW(menu, MF_STRING | (g_state.borderless ? MF_CHECKED : 0),
        IDM_BORDERLESS, L"Borderless Window");
    AppendMenuW(menu, MF_STRING | (g_state.topmost ? MF_CHECKED : 0),
        IDM_TOPMOST, L"Always on Top");
    AppendMenuW(menu, MF_STRING | (g_state.auto_resize ? MF_CHECKED : 0),
        IDM_AUTORESIZE, L"Auto-Resize on Rotation");
    AppendMenuW(menu, MF_STRING | (g_state.auto_landscape_fs ? MF_CHECKED : 0),
        IDM_AUTO_LANDSCAPE_FS, L"Auto-Fullscreen on Landscape");
    AppendMenuW(menu, MF_STRING | (g_state.landscape_fill ? MF_CHECKED : 0),
        IDM_LANDSCAPE_FILL, L"Fill Landscape Fullscreen");
    AppendMenuW(menu, MF_POPUP, (UINT_PTR)vol_menu, vol_label);
    AppendMenuW(menu, MF_POPUP, (UINT_PTR)opacity_menu, L"Opacity");
    AppendMenuW(menu, MF_SEPARATOR, 0, NULL);
    AppendMenuW(menu, MF_STRING, IDM_RESET_SIZE, L"Reset Window Size");
    AppendMenuW(menu, MF_SEPARATOR, 0, NULL);
    AppendMenuW(menu, MF_STRING, IDM_CLOSE, L"Close Window");

    g_state.in_context_menu = true;
    KillTimer(hwnd, TIMER_HIDE_CURSOR);
    if (g_state.cursor_hidden) {
        g_state.cursor_hidden = false;
        SetCursor(LoadCursorW(NULL, IDC_ARROW));
    }

    SetForegroundWindow(hwnd);
    UINT cmd = (UINT)TrackPopupMenu(
        menu,
        TPM_LEFTBUTTON | TPM_RETURNCMD | TPM_NONOTIFY,
        x, y, 0, hwnd, NULL);

    g_state.in_context_menu = false;
    DestroyMenu(menu);
    PostMessageW(hwnd, WM_NULL, 0, 0);
    win32_log("context_menu cmd=%u", cmd);

    switch (cmd) {
    case IDM_FULLSCREEN:
        set_fullscreen(hwnd, !g_state.fullscreen);
        break;
    case IDM_BORDERLESS:
        apply_borderless(hwnd, !g_state.borderless);
        break;
    case IDM_TOPMOST:
        apply_topmost(hwnd, !g_state.topmost);
        break;
    case IDM_AUTORESIZE:
        g_state.auto_resize = !g_state.auto_resize;
        break;
    case IDM_AUTO_LANDSCAPE_FS:
        g_state.auto_landscape_fs = !g_state.auto_landscape_fs;
        if (!g_state.auto_landscape_fs && g_state.fullscreen && g_state.auto_fs_active) {
            set_fullscreen(hwnd, false);
        }
        break;
    case IDM_LANDSCAPE_FILL:
        g_state.landscape_fill = !g_state.landscape_fill;
        apply_sink_transform(hwnd);
        break;
    case IDM_VOL_MUTE:
        EnterCriticalSection(&g_state.cs);
        g_state.volume_muted = !g_state.volume_muted;
        if (!g_state.volume_muted && g_state.volume_pct == 0) {
            g_state.volume_pct = 50;
        }
        LeaveCriticalSection(&g_state.cs);
        apply_volume(hwnd);
        break;
    case IDM_VOL_25:
    case IDM_VOL_50:
    case IDM_VOL_75:
    case IDM_VOL_100:
    case IDM_VOL_150:
    case IDM_VOL_200: {
        static const int kVolPresets[] = { 25, 50, 75, 100, 150, 200 };
        int preset = kVolPresets[cmd - IDM_VOL_25];
        EnterCriticalSection(&g_state.cs);
        g_state.volume_muted = false;
        g_state.volume_pct = preset;
        LeaveCriticalSection(&g_state.cs);
        apply_volume(hwnd);
        break;
    }
    case IDM_OPACITY_100:
        apply_opacity(hwnd, 100);
        break;
    case IDM_OPACITY_85:
        apply_opacity(hwnd, 85);
        break;
    case IDM_OPACITY_70:
        apply_opacity(hwnd, 70);
        break;
    case IDM_OPACITY_55:
        apply_opacity(hwnd, 55);
        break;
    case IDM_RESET_SIZE:
        if (g_state.fullscreen) {
            set_fullscreen(hwnd, false);
        }
        {
            int vw, vh;
            EnterCriticalSection(&g_state.cs);
            vw = g_state.video_w;
            vh = g_state.video_h;
            LeaveCriticalSection(&g_state.cs);
            if (vh > vw) {
                g_state.saved_portrait_h = 0;
            } else {
                g_state.saved_landscape_w = 0;
            }
        }
        apply_size_for_orientation(hwnd, false, true);
        break;
    case IDM_CLOSE:
        PostMessageW(hwnd, WM_CLOSE, 0, 0);
        break;
    default:
        break;
    }

    if (g_state.fullscreen) {
        SetTimer(hwnd, TIMER_HIDE_CURSOR, CURSOR_HIDE_DELAY_MS, NULL);
    }
}

static void handle_wm_sizing(HWND hwnd, WPARAM edge, RECT *rc) {
    if (g_state.fullscreen || !rc) {
        return;
    }
    int vw, vh;
    EnterCriticalSection(&g_state.cs);
    vw = g_state.video_w;
    vh = g_state.video_h;
    LeaveCriticalSection(&g_state.cs);
    if (vw <= 0 || vh <= 0) {
        return;
    }

    DWORD style = (DWORD)GetWindowLongPtrW(hwnd, GWL_STYLE);
    DWORD ex_style = (DWORD)GetWindowLongPtrW(hwnd, GWL_EXSTYLE);
    int fw = 0, fh = 0;
    get_frame_overhead(style, ex_style, &fw, &fh);

    int cw = (rc->right - rc->left) - fw;
    int ch = (rc->bottom - rc->top) - fh;
    int min_cw = (vw < vh) ? MIN_SHORT_SIDE_PX : (int)lround((double)MIN_SHORT_SIDE_PX * vw / vh);
    int min_ch = (vh < vw) ? MIN_SHORT_SIDE_PX : (int)lround((double)MIN_SHORT_SIDE_PX * vh / vw);
    if (cw < min_cw) cw = min_cw;
    if (ch < min_ch) ch = min_ch;

    double aspect = (double)vw / (double)vh;
    if (edge == WMSZ_TOP || edge == WMSZ_BOTTOM) {
        cw = (int)lround((double)ch * aspect);
    } else if (edge == WMSZ_LEFT || edge == WMSZ_RIGHT) {
        ch = (int)lround((double)cw / aspect);
    } else {
        int alt_ch = (int)lround((double)cw / aspect);
        int alt_cw = (int)lround((double)ch * aspect);
        if (abs(alt_ch - ch) <= abs(alt_cw - cw)) {
            ch = alt_ch;
        } else {
            cw = alt_cw;
        }
    }

    int ow = cw + fw;
    int oh = ch + fh;

    if (edge == WMSZ_LEFT || edge == WMSZ_TOPLEFT || edge == WMSZ_BOTTOMLEFT) {
        rc->left = rc->right - ow;
    } else {
        rc->right = rc->left + ow;
    }

    if (edge == WMSZ_TOP || edge == WMSZ_TOPLEFT || edge == WMSZ_TOPRIGHT) {
        rc->top = rc->bottom - oh;
    } else {
        rc->bottom = rc->top + oh;
    }
}

static void handle_mouse_wheel(HWND hwnd, int delta) {
    if (delta == 0) {
        return;
    }
    int steps = 0;
    EnterCriticalSection(&g_state.cs);
    g_state.wheel_accum += delta;
    steps = g_state.wheel_accum / WHEEL_DELTA;
    if (steps != 0) {
        g_state.wheel_accum -= steps * WHEEL_DELTA;
        if (steps > 0 && g_state.volume_muted) {
            g_state.volume_muted = false;
            if (g_state.volume_pct == 0) {
                g_state.volume_pct = 5 * steps;
            } else {
                g_state.volume_pct += 5 * steps;
            }
        } else {
            g_state.volume_pct += 5 * steps;
        }
        if (g_state.volume_pct < 0) {
            g_state.volume_pct = 0;
        } else if (g_state.volume_pct > 200) {
            g_state.volume_pct = 200;
        }
    }
    LeaveCriticalSection(&g_state.cs);

    if (steps != 0) {
        apply_volume(hwnd);
    }
}

static LRESULT CALLBACK host_wndproc(HWND hwnd, UINT uMsg, WPARAM wParam, LPARAM lParam) {
    switch (uMsg) {
    case WM_NCHITTEST: {
        if (g_state.fullscreen) {
            return HTCLIENT;
        }
        if (g_state.borderless) {
            RECT wr;
            GetWindowRect(hwnd, &wr);
            POINT pt = { GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam) };
            UINT dpi = get_window_dpi(hwnd);
            int margin = (int)((8 * dpi) / 96);
            if (margin < 6) margin = 6;

            bool left = (pt.x >= wr.left && pt.x < wr.left + margin);
            bool right = (pt.x <= wr.right && pt.x > wr.right - margin);
            bool top = (pt.y >= wr.top && pt.y < wr.top + margin);
            bool bottom = (pt.y <= wr.bottom && pt.y > wr.bottom - margin);

            if (top && left) return HTTOPLEFT;
            if (top && right) return HTTOPRIGHT;
            if (bottom && left) return HTBOTTOMLEFT;
            if (bottom && right) return HTBOTTOMRIGHT;
            if (left) return HTLEFT;
            if (right) return HTRIGHT;
            if (top) return HTTOP;
            if (bottom) return HTBOTTOM;
            return HTCLIENT;
        }
        break;
    }
    case WM_LBUTTONDOWN:
        if (!g_state.fullscreen && g_state.borderless) {
            g_state.drag_pending = true;
            g_state.drag_start_pt.x = GET_X_LPARAM(lParam);
            g_state.drag_start_pt.y = GET_Y_LPARAM(lParam);
            SetCapture(hwnd);
        }
        return 0;
    case WM_LBUTTONUP:
    case WM_CAPTURECHANGED:
        if (uMsg == WM_CAPTURECHANGED) {
            g_state.rbutton_down = false;
        }
        if (g_state.drag_pending) {
            g_state.drag_pending = false;
            if (uMsg == WM_LBUTTONUP && GetCapture() == hwnd) {
                ReleaseCapture();
            }
        }
        return 0;
    case WM_CANCELMODE:
    case WM_KILLFOCUS:
        g_state.rbutton_down = false;
        break;
    case WM_MOUSEMOVE: {
        if (g_state.drag_pending && (wParam & MK_LBUTTON)) {
            int dx = abs(GET_X_LPARAM(lParam) - g_state.drag_start_pt.x);
            int dy = abs(GET_Y_LPARAM(lParam) - g_state.drag_start_pt.y);
            if (dx >= GetSystemMetrics(SM_CXDRAG) || dy >= GetSystemMetrics(SM_CYDRAG)) {
                g_state.drag_pending = false;
                ReleaseCapture();
                SendMessageW(hwnd, WM_NCLBUTTONDOWN, HTCAPTION, 0);
                return 0;
            }
        }
        if (g_state.fullscreen && !g_state.in_context_menu) {
            POINT cur;
            GetCursorPos(&cur);
            if (cur.x != g_state.last_cursor_pos.x || cur.y != g_state.last_cursor_pos.y) {
                g_state.last_cursor_pos = cur;
                if (g_state.cursor_hidden) {
                    g_state.cursor_hidden = false;
                    SetCursor(LoadCursorW(NULL, IDC_ARROW));
                }
                SetTimer(hwnd, TIMER_HIDE_CURSOR, CURSOR_HIDE_DELAY_MS, NULL);
            }
        }
        return 0;
    }
    case WM_LBUTTONDBLCLK:
        g_state.drag_pending = false;
        if (GetCapture() == hwnd) {
            ReleaseCapture();
        }
        set_fullscreen(hwnd, !g_state.fullscreen);
        return 0;
    case WM_RBUTTONDOWN:
        g_state.rbutton_down = true;
        return 0;
    case WM_RBUTTONUP: {
        bool was_down = g_state.rbutton_down;
        g_state.rbutton_down = false;
        if (was_down && !g_state.in_context_menu) {
            POINT pt = { GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam) };
            ClientToScreen(hwnd, &pt);
            show_context_menu(hwnd, pt.x, pt.y);
        }
        return 0;
    }
    case WM_CONTEXTMENU:
        if ((HWND)wParam != hwnd) {
            return 0;
        }
        if (GET_X_LPARAM(lParam) == -1 && GET_Y_LPARAM(lParam) == -1) {
            if (!g_state.in_context_menu) {
                RECT cr;
                GetClientRect(hwnd, &cr);
                POINT pt = { (cr.left + cr.right) / 2, (cr.top + cr.bottom) / 2 };
                ClientToScreen(hwnd, &pt);
                show_context_menu(hwnd, pt.x, pt.y);
            }
            return 0;
        }
        break;
    case WM_MOUSEWHEEL:
        handle_mouse_wheel(hwnd, GET_WHEEL_DELTA_WPARAM(wParam));
        return 0;
    case WM_SIZING:
        handle_wm_sizing(hwnd, wParam, (RECT *)lParam);
        return TRUE;
    case WM_EXITSIZEMOVE:
        update_saved_geometry(hwnd);
        return 0;
    case WM_SETCURSOR:
        if (LOWORD(lParam) == HTCLIENT && g_state.fullscreen && g_state.cursor_hidden && !g_state.in_context_menu) {
            SetCursor(NULL);
            return TRUE;
        }
        break;
    case WM_TIMER:
        if (wParam == TIMER_HIDE_CURSOR) {
            KillTimer(hwnd, TIMER_HIDE_CURSOR);
            if (g_state.fullscreen && !g_state.in_context_menu) {
                g_state.cursor_hidden = true;
                POINT cur;
                GetCursorPos(&cur);
                if (WindowFromPoint(cur) == hwnd || GetParent(WindowFromPoint(cur)) == hwnd) {
                    SetCursor(NULL);
                }
            }
            return 0;
        } else if (wParam == TIMER_HOOK_CHILDREN) {
            KillTimer(hwnd, TIMER_HOOK_CHILDREN);
            hook_child_windows(hwnd);
            return 0;
        }
        break;
    case WM_KEYDOWN:
        if (wParam == VK_ESCAPE && g_state.fullscreen) {
            set_fullscreen(hwnd, false);
            return 0;
        }
        break;
    case WM_SYSKEYDOWN:
        if (wParam == VK_RETURN && (lParam & (1 << 29))) {
            set_fullscreen(hwnd, !g_state.fullscreen);
            return 0;
        }
        break;
    case WM_SYSCHAR:
        if (wParam == VK_RETURN) {
            return 0;
        }
        break;
    case WM_APP_HOOK_CHILDREN:
        hook_child_windows(hwnd);
        SetTimer(hwnd, TIMER_HOOK_CHILDREN, 200, NULL);
        apply_sink_transform(hwnd);
        return 0;
    case WM_APP_VIDEO_SIZE: {
        int vw = (int)wParam;
        int vh = (int)lParam;
        if (vw <= 0 || vh <= 0) {
            return 0;
        }
        int new_orient = (vh > vw) ? 1 : 2;
        int prev_orient = g_state.last_orient;

        if (prev_orient == new_orient && g_state.last_applied_w > 0 && g_state.last_applied_h > 0) {
            double old_ar = (double)g_state.last_applied_w / (double)g_state.last_applied_h;
            double new_ar = (double)vw / (double)vh;
            if (fabs(new_ar - old_ar) / old_ar < 0.025) {
                g_state.last_applied_w = vw;
                g_state.last_applied_h = vh;
                apply_sink_transform(hwnd);
                return 0;
            }
        }

        g_state.last_orient = new_orient;
        win32_log("video_size %dx%d orient=%d->%d fs=%d auto_fs=%d",
            vw, vh, prev_orient, new_orient,
            g_state.fullscreen ? 1 : 0, g_state.auto_fs_active ? 1 : 0);

        if (g_state.auto_landscape_fs && new_orient == 2 && prev_orient != 2 && !g_state.fullscreen) {
            set_fullscreen(hwnd, true);
            g_state.auto_fs_active = true;
            g_state.pending_resize_on_exit_fs = true;
            g_state.last_applied_w = vw;
            g_state.last_applied_h = vh;
            apply_sink_transform(hwnd);
            return 0;
        }

        if (new_orient == 1 && g_state.fullscreen && g_state.auto_fs_active) {
            g_state.auto_fs_active = false;
            g_state.pending_resize_on_exit_fs = true;
            set_fullscreen(hwnd, false);
            return 0;
        }

        if (g_state.fullscreen) {
            g_state.pending_resize_on_exit_fs = true;
            g_state.last_applied_w = vw;
            g_state.last_applied_h = vh;
            apply_sink_transform(hwnd);
        } else if (g_state.auto_resize) {
            apply_size_for_orientation(hwnd, true, false);
            apply_sink_transform(hwnd);
        }
        return 0;
    }
    case WM_CLOSE:
        update_saved_geometry(hwnd);
        KillTimer(hwnd, TIMER_HIDE_CURSOR);
        KillTimer(hwnd, TIMER_HOOK_CHILDREN);
        g_state.fullscreen = false;
        g_state.auto_fs_active = false;
        g_state.cursor_hidden = false;
        g_state.last_orient = 0;
        g_state.last_applied_w = 0;
        g_state.last_applied_h = 0;
        g_state.has_real_video_size = false;
        g_state.applied_transform_valid = false;
        DestroyWindow(hwnd);
        if (g_state.host_hwnd == hwnd) {
            g_state.host_hwnd = NULL;
        }
        return 0;
    case WM_DESTROY:
        KillTimer(hwnd, TIMER_HIDE_CURSOR);
        KillTimer(hwnd, TIMER_HOOK_CHILDREN);
        if (g_state.host_hwnd == hwnd) {
            g_state.host_hwnd = NULL;
        }
        return 0;
    default:
        break;
    }
    return DefWindowProcW(hwnd, uMsg, wParam, lParam);
}

static HWND create_host_window_on_ui(int init_w, int init_h) {
    if (g_state.host_hwnd && IsWindow(g_state.host_hwnd)) {
        KillTimer(g_state.host_hwnd, TIMER_HIDE_CURSOR);
        KillTimer(g_state.host_hwnd, TIMER_HOOK_CHILDREN);
        DestroyWindow(g_state.host_hwnd);
        g_state.host_hwnd = NULL;
    }

    HINSTANCE hinst = GetModuleHandleW(NULL);
    WNDCLASSEXW wc;
    ZeroMemory(&wc, sizeof(wc));
    if (!GetClassInfoExW(hinst, L"UxPlayVideoHost", &wc)) {
        wc.cbSize = sizeof(wc);
        wc.style = CS_HREDRAW | CS_VREDRAW | CS_DBLCLKS;
        wc.lpfnWndProc = host_wndproc;
        wc.hInstance = hinst;
        wc.hIcon = LoadIconW(NULL, IDI_APPLICATION);
        wc.hCursor = LoadCursorW(NULL, IDC_ARROW);
        wc.hbrBackground = (HBRUSH)GetStockObject(BLACK_BRUSH);
        wc.lpszClassName = L"UxPlayVideoHost";
        RegisterClassExW(&wc);
    }

    wchar_t title[300];
    char sname[256];
    int vw = 1280, vh = 720;
    bool has_real = false;
    EnterCriticalSection(&g_state.cs);
    if (init_w > 0 && init_h > 0) {
        g_state.video_w = init_w;
        g_state.video_h = init_h;
        g_state.has_real_video_size = true;
    }
    vw = g_state.video_w;
    vh = g_state.video_h;
    has_real = g_state.has_real_video_size;
    memcpy(sname, g_state.server_name, sizeof(sname));
    sname[sizeof(sname) - 1] = '\0';
    LeaveCriticalSection(&g_state.cs);

    if (sname[0] != '\0') {
        wchar_t wsname[256];
        int n = MultiByteToWideChar(CP_UTF8, 0, sname, -1, wsname, 256);
        if (n > 0) {
            swprintf(title, sizeof(title) / sizeof(title[0]), L"UxPlay - %ls", wsname);
        } else {
            wcscpy(title, L"UxPlay");
        }
    } else {
        wcscpy(title, L"UxPlay");
    }

    DWORD style = current_windowed_style();
    HWND hwnd = CreateWindowExW(
        0,
        L"UxPlayVideoHost",
        title,
        style,
        CW_USEDEFAULT, CW_USEDEFAULT, 640, 360,
        NULL, NULL, hinst, NULL);

    if (!hwnd) {
        return NULL;
    }

    g_state.host_hwnd = hwnd;
    g_state.drag_pending = false;
    g_state.rbutton_down = false;
    g_state.cursor_hidden = false;
    g_state.applied_transform_valid = false;
    g_state.last_orient = has_real ? ((vh > vw) ? 1 : 2) : 0;
    update_window_title(hwnd);

    if (g_state.opacity_pct < 100) {
        apply_opacity(hwnd, g_state.opacity_pct);
    }

    if (g_state.fullscreen) {
        /* Force initial windowed restore rect before entering fullscreen */
        g_state.fullscreen = false;
        g_state.auto_fs_active = false;
        apply_size_for_orientation(hwnd, true, !g_state.has_saved_center);
        GetWindowRect(hwnd, &g_state.fs_restore_rect);
        g_state.has_fs_restore_rect = true;
        set_fullscreen(hwnd, true);
    } else if (g_state.auto_landscape_fs && has_real && g_state.last_orient == 2) {
        apply_size_for_orientation(hwnd, true, !g_state.has_saved_center);
        GetWindowRect(hwnd, &g_state.fs_restore_rect);
        g_state.has_fs_restore_rect = true;
        set_fullscreen(hwnd, true);
        g_state.auto_fs_active = true;
        g_state.pending_resize_on_exit_fs = true;
    } else {
        apply_size_for_orientation(hwnd, true, !g_state.has_saved_center);
        ShowWindow(hwnd, SW_SHOW);
    }

    win32_log("create_host init=%dx%d real=%d orient=%d fs=%d auto_fs=%d",
        init_w, init_h, has_real ? 1 : 0, g_state.last_orient,
        g_state.fullscreen ? 1 : 0, g_state.auto_fs_active ? 1 : 0);

    return hwnd;
}

static LRESULT CALLBACK ctrl_wndproc(HWND hwnd, UINT uMsg, WPARAM wParam, LPARAM lParam) {
    switch (uMsg) {
    case WM_APP_CREATE_HOST:
        return (LRESULT)create_host_window_on_ui((int)wParam, (int)lParam);
    case WM_APP_DESTROY_HOST:
        if (g_state.host_hwnd && IsWindow(g_state.host_hwnd)) {
            update_saved_geometry(g_state.host_hwnd);
            KillTimer(g_state.host_hwnd, TIMER_HIDE_CURSOR);
            KillTimer(g_state.host_hwnd, TIMER_HOOK_CHILDREN);
            DestroyWindow(g_state.host_hwnd);
            g_state.host_hwnd = NULL;
        }
        if (g_state.auto_fs_active) {
            g_state.fullscreen = false;
            g_state.auto_fs_active = false;
        }
        g_state.last_orient = 0;
        g_state.last_applied_w = 0;
        g_state.last_applied_h = 0;
        g_state.has_real_video_size = false;
        g_state.applied_transform_valid = false;
        return 0;
    default:
        break;
    }
    return DefWindowProcW(hwnd, uMsg, wParam, lParam);
}

static DWORD WINAPI ui_thread_proc(LPVOID param) {
    (void)param;
    enable_per_monitor_dpi();

    HINSTANCE hinst = GetModuleHandleW(NULL);
    WNDCLASSEXW wc;
    ZeroMemory(&wc, sizeof(wc));
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = ctrl_wndproc;
    wc.hInstance = hinst;
    wc.lpszClassName = L"UxPlayWin32Ctrl";
    RegisterClassExW(&wc);

    g_state.ctrl_hwnd = CreateWindowExW(
        0, L"UxPlayWin32Ctrl", L"", 0,
        0, 0, 0, 0, HWND_MESSAGE, NULL, hinst, NULL);

    SetEvent(g_state.ready_evt);

    MSG msg;
    while (GetMessageW(&msg, NULL, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    return 0;
}

static void ensure_ui_thread(void) {
    ensure_cs_init();
    EnterCriticalSection(&g_state.cs);
    if (!g_state.ui_thread) {
        g_state.ready_evt = CreateEventW(NULL, TRUE, FALSE, NULL);
        g_state.ui_thread = CreateThread(
            NULL, 0, ui_thread_proc, NULL, 0, &g_state.ui_thread_id);
        LeaveCriticalSection(&g_state.cs);
        if (g_state.ready_evt) {
            WaitForSingleObject(g_state.ready_evt, INFINITE);
        }
        return;
    }
    LeaveCriticalSection(&g_state.cs);
}

void win32_window_set_startup_options(bool borderless, bool topmost, bool auto_resize, bool auto_landscape_fs, bool landscape_fill, int initial_volume_pct) {
    ensure_cs_init();
    if (initial_volume_pct < 0) initial_volume_pct = 0;
    if (initial_volume_pct > 200) initial_volume_pct = 200;
    EnterCriticalSection(&g_state.cs);
    g_state.startup_borderless = borderless;
    g_state.startup_topmost = topmost;
    g_state.startup_auto_resize = auto_resize;
    g_state.startup_auto_landscape_fs = auto_landscape_fs;
    g_state.startup_landscape_fill = landscape_fill;
    g_state.startup_volume_pct = initial_volume_pct;
    if (!g_state.configured_once) {
        g_state.borderless = borderless;
        g_state.topmost = topmost;
        g_state.auto_resize = auto_resize;
        g_state.auto_landscape_fs = auto_landscape_fs;
        g_state.landscape_fill = landscape_fill;
        g_state.volume_pct = initial_volume_pct;
        g_state.volume_muted = (initial_volume_pct == 0);
    }
    LeaveCriticalSection(&g_state.cs);
}

void win32_window_set_transform_callback(win32_transform_cb_t cb) {
    ensure_cs_init();
    EnterCriticalSection(&g_state.cs);
    g_state.transform_cb = cb;
    g_state.applied_transform_valid = false;
    LeaveCriticalSection(&g_state.cs);
}

void win32_window_set_volume_callback(win32_volume_cb_t cb) {
    ensure_cs_init();
    EnterCriticalSection(&g_state.cs);
    g_state.volume_cb = cb;
    LeaveCriticalSection(&g_state.cs);
}

void win32_window_set_debug(bool enabled) {
    ensure_cs_init();
    EnterCriticalSection(&g_state.cs);
    g_state.debug_enabled = enabled;
    LeaveCriticalSection(&g_state.cs);
}

void win32_window_configure(const char *server_name, bool initial_fullscreen) {
    ensure_cs_init();
    EnterCriticalSection(&g_state.cs);
    if (server_name) {
        strncpy(g_state.server_name, server_name, sizeof(g_state.server_name) - 1);
        g_state.server_name[sizeof(g_state.server_name) - 1] = '\0';
    } else {
        g_state.server_name[0] = '\0';
    }
    if (!g_state.configured_once) {
        g_state.borderless = g_state.startup_borderless;
        g_state.topmost = g_state.startup_topmost;
        g_state.auto_resize = g_state.startup_auto_resize;
        g_state.auto_landscape_fs = g_state.startup_auto_landscape_fs;
        g_state.landscape_fill = g_state.startup_landscape_fill;
        g_state.volume_pct = g_state.startup_volume_pct;
        g_state.volume_muted = (g_state.startup_volume_pct == 0);
        g_state.fullscreen = initial_fullscreen;
        g_state.configured_once = true;
    }
    LeaveCriticalSection(&g_state.cs);
}

uintptr_t win32_window_acquire_hwnd(int initial_w, int initial_h) {
    ensure_ui_thread();
    if (!g_state.ctrl_hwnd) {
        return 0;
    }
    LRESULT res = SendMessageW(
        g_state.ctrl_hwnd, WM_APP_CREATE_HOST,
        (WPARAM)initial_w, (LPARAM)initial_h);
    return (uintptr_t)res;
}

void win32_window_post_attach(void) {
    HWND hwnd = g_state.host_hwnd;
    if (hwnd && IsWindow(hwnd)) {
        PostMessageW(hwnd, WM_APP_HOOK_CHILDREN, 0, 0);
    }
}

void win32_window_notify_video_size(int width, int height) {
    if (width <= 0 || height <= 0) {
        return;
    }
    ensure_cs_init();
    EnterCriticalSection(&g_state.cs);
    g_state.video_w = width;
    g_state.video_h = height;
    g_state.has_real_video_size = true;
    LeaveCriticalSection(&g_state.cs);

    HWND hwnd = g_state.host_hwnd;
    if (hwnd && IsWindow(hwnd)) {
        PostMessageW(hwnd, WM_APP_VIDEO_SIZE, (WPARAM)width, (LPARAM)height);
    }
}

void win32_window_detach(void) {
    if (g_state.ctrl_hwnd && IsWindow(g_state.ctrl_hwnd)) {
        SendMessageW(g_state.ctrl_hwnd, WM_APP_DESTROY_HOST, 0, 0);
    }
}

#endif /* _WIN32 */
