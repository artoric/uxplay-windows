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
#define TIMER_HIDE_OSD       3
#define TIMER_HIDE_MASK      4

#define CURSOR_HIDE_DELAY_MS 2500
#define OSD_HIDE_DELAY_MS    1500
#define MASK_HIDE_DELAY_MS   150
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
    HWND osd_hwnd;
    bool osd_visible;
    HWND mask_hwnd;
    bool mask_visible;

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

static int scale_px(HWND hwnd, int px_at_96) {
    UINT dpi = get_window_dpi(hwnd);
    int v = (int)(((long long)px_at_96 * (long long)dpi + 48) / 96);
    return (v < 1) ? 1 : v;
}

static float clamp_float(float v, float lo, float hi) {
    if (v < lo) return lo;
    if (v > hi) return hi;
    return v;
}

static float rounded_rect_coverage(float px, float py, float x0, float y0, float x1, float y1, float r) {
    float cx = 0.5f * (x0 + x1);
    float cy = 0.5f * (y0 + y1);
    float hw = 0.5f * (x1 - x0);
    float hh = 0.5f * (y1 - y0);
    if (r > hw) r = hw;
    if (r > hh) r = hh;
    float dx = fabsf(px - cx) - (hw - r);
    float dy = fabsf(py - cy) - (hh - r);
    float ox = (dx > 0.0f) ? dx : 0.0f;
    float oy = (dy > 0.0f) ? dy : 0.0f;
    float out_dist = sqrtf(ox * ox + oy * oy);
    float in_dist = (dx > dy) ? dx : dy;
    if (in_dist > 0.0f) in_dist = 0.0f;
    float dist = out_dist + in_dist - r;
    return clamp_float(0.5f - dist, 0.0f, 1.0f);
}

static void blend_pixel_premul(uint32_t *dst, uint8_t r, uint8_t g, uint8_t b, float alpha_f) {
    if (alpha_f <= 0.0f) return;
    if (alpha_f > 1.0f) alpha_f = 1.0f;

    uint32_t dp = *dst;
    float da = (float)((dp >> 24) & 0xFF) / 255.0f;
    float dr = (float)((dp >> 16) & 0xFF) / 255.0f;
    float dg = (float)((dp >> 8) & 0xFF) / 255.0f;
    float db = (float)(dp & 0xFF) / 255.0f;

    float sr = ((float)r / 255.0f) * alpha_f;
    float sg = ((float)g / 255.0f) * alpha_f;
    float sb = ((float)b / 255.0f) * alpha_f;
    float inv = 1.0f - alpha_f;

    float oa = alpha_f + da * inv;
    float or_ = sr + dr * inv;
    float og = sg + dg * inv;
    float ob = sb + db * inv;

    uint32_t ia = (uint32_t)lroundf(clamp_float(oa, 0.0f, 1.0f) * 255.0f);
    uint32_t ir = (uint32_t)lroundf(clamp_float(or_, 0.0f, 1.0f) * 255.0f);
    uint32_t ig = (uint32_t)lroundf(clamp_float(og, 0.0f, 1.0f) * 255.0f);
    uint32_t ib = (uint32_t)lroundf(clamp_float(ob, 0.0f, 1.0f) * 255.0f);
    *dst = (ia << 24) | (ir << 16) | (ig << 8) | ib;
}

static LRESULT CALLBACK osd_wndproc(HWND hwnd, UINT uMsg, WPARAM wParam, LPARAM lParam) {
    switch (uMsg) {
    case WM_NCHITTEST:
        return HTTRANSPARENT;
    case WM_MOUSEACTIVATE:
        return MA_NOACTIVATE;
    case WM_ERASEBKGND:
        return 1;
    default:
        break;
    }
    return DefWindowProcW(hwnd, uMsg, wParam, lParam);
}

static LRESULT CALLBACK mask_wndproc(HWND hwnd, UINT uMsg, WPARAM wParam, LPARAM lParam) {
    switch (uMsg) {
    case WM_NCHITTEST:
        return HTTRANSPARENT;
    case WM_MOUSEACTIVATE:
        return MA_NOACTIVATE;
    default:
        break;
    }
    return DefWindowProcW(hwnd, uMsg, wParam, lParam);
}

static HWND ensure_osd_window(HWND host) {
    if (g_state.osd_hwnd && IsWindow(g_state.osd_hwnd)) {
        return g_state.osd_hwnd;
    }
    if (!host || !IsWindow(host)) {
        return NULL;
    }
    HINSTANCE hinst = GetModuleHandleW(NULL);
    WNDCLASSEXW wc;
    ZeroMemory(&wc, sizeof(wc));
    if (!GetClassInfoExW(hinst, L"UxPlayVolumeOsd", &wc)) {
        wc.cbSize = sizeof(wc);
        wc.lpfnWndProc = osd_wndproc;
        wc.hInstance = hinst;
        wc.lpszClassName = L"UxPlayVolumeOsd";
        RegisterClassExW(&wc);
    }
    g_state.osd_hwnd = CreateWindowExW(
        WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW,
        L"UxPlayVolumeOsd",
        L"",
        WS_POPUP,
        0, 0, 1, 1,
        host, NULL, hinst, NULL);
    return g_state.osd_hwnd;
}

static HWND ensure_mask_window(HWND host) {
    if (g_state.mask_hwnd && IsWindow(g_state.mask_hwnd)) {
        return g_state.mask_hwnd;
    }
    if (!host || !IsWindow(host)) {
        return NULL;
    }
    HINSTANCE hinst = GetModuleHandleW(NULL);
    WNDCLASSEXW wc;
    ZeroMemory(&wc, sizeof(wc));
    if (!GetClassInfoExW(hinst, L"UxPlayBlackMask", &wc)) {
        wc.cbSize = sizeof(wc);
        wc.lpfnWndProc = mask_wndproc;
        wc.hInstance = hinst;
        wc.hbrBackground = (HBRUSH)GetStockObject(BLACK_BRUSH);
        wc.lpszClassName = L"UxPlayBlackMask";
        RegisterClassExW(&wc);
    }
    g_state.mask_hwnd = CreateWindowExW(
        WS_EX_TRANSPARENT | WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW,
        L"UxPlayBlackMask",
        L"",
        WS_POPUP,
        0, 0, 1, 1,
        host, NULL, hinst, NULL);
    return g_state.mask_hwnd;
}

static void hide_volume_osd(HWND host) {
    if (host && IsWindow(host)) {
        KillTimer(host, TIMER_HIDE_OSD);
    }
    if (g_state.osd_hwnd && IsWindow(g_state.osd_hwnd)) {
        ShowWindow(g_state.osd_hwnd, SW_HIDE);
    }
    g_state.osd_visible = false;
}

static void destroy_overlay_windows(HWND host) {
    if (host && IsWindow(host)) {
        KillTimer(host, TIMER_HIDE_OSD);
        KillTimer(host, TIMER_HIDE_MASK);
    }
    if (g_state.osd_hwnd && IsWindow(g_state.osd_hwnd)) {
        DestroyWindow(g_state.osd_hwnd);
    }
    g_state.osd_hwnd = NULL;
    g_state.osd_visible = false;

    if (g_state.mask_hwnd && IsWindow(g_state.mask_hwnd)) {
        DestroyWindow(g_state.mask_hwnd);
    }
    g_state.mask_hwnd = NULL;
    g_state.mask_visible = false;
}

static void compute_osd_position(HWND host, int osd_w, int osd_h, POINT *out_pt) {
    RECT cr = { 0, 0, 0, 0 };
    GetClientRect(host, &cr);
    int cw = cr.right - cr.left;
    int margin = scale_px(host, 24);
    POINT pt = { 0, 0 };
    if (cw >= osd_w + margin * 2) {
        pt.x = cr.right - margin - osd_w;
    } else {
        pt.x = (cw - osd_w) / 2;
    }
    pt.y = margin;
    ClientToScreen(host, &pt);
    RECT work;
    get_monitor_rects(host, &work, NULL);
    pt.x = clamp_int((int)pt.x, work.left, work.right - osd_w);
    pt.y = clamp_int((int)pt.y, work.top, work.bottom - osd_h);
    *out_pt = pt;
}

static void reposition_volume_osd(HWND host) {
    if (!g_state.osd_visible || !g_state.osd_hwnd || !IsWindow(g_state.osd_hwnd)) {
        return;
    }
    RECT rc = { 0, 0, 0, 0 };
    if (!GetWindowRect(g_state.osd_hwnd, &rc)) {
        return;
    }
    int osd_w = rc.right - rc.left;
    int osd_h = rc.bottom - rc.top;
    POINT pt;
    compute_osd_position(host, osd_w, osd_h, &pt);
    SetWindowPos(
        g_state.osd_hwnd,
        g_state.topmost ? HWND_TOPMOST : HWND_TOP,
        pt.x, pt.y, 0, 0,
        SWP_NOSIZE | SWP_NOACTIVATE);
}

static void show_volume_osd(HWND host) {
    if (!host || !IsWindow(host) || !IsWindowVisible(host) || IsIconic(host)) {
        return;
    }
    HWND osd = ensure_osd_window(host);
    if (!osd) {
        return;
    }

    int pct = 50;
    bool muted = false;
    EnterCriticalSection(&g_state.cs);
    pct = g_state.volume_pct;
    muted = g_state.volume_muted;
    LeaveCriticalSection(&g_state.cs);

    bool is_muted = (muted || pct == 0);
    int w = scale_px(host, 224);
    int h = scale_px(host, 62);
    float radius = (float)scale_px(host, 12);
    int pad_x = scale_px(host, 16);
    int bar_h = scale_px(host, 8);
    int bar_bottom_pad = scale_px(host, 14);
    float bar_x0 = (float)pad_x;
    float bar_x1 = (float)(w - pad_x);
    float bar_y1 = (float)(h - bar_bottom_pad);
    float bar_y0 = bar_y1 - (float)bar_h;
    float bar_r = 0.5f * (float)bar_h;
    float mid_x = 0.5f * (bar_x0 + bar_x1);

    HDC screen_dc = GetDC(NULL);
    if (!screen_dc) {
        return;
    }
    HDC mem_dc = CreateCompatibleDC(screen_dc);
    HDC txt_dc = CreateCompatibleDC(screen_dc);
    if (!mem_dc || !txt_dc) {
        if (mem_dc) DeleteDC(mem_dc);
        if (txt_dc) DeleteDC(txt_dc);
        ReleaseDC(NULL, screen_dc);
        return;
    }

    BITMAPINFO bmi;
    ZeroMemory(&bmi, sizeof(bmi));
    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = w;
    bmi.bmiHeader.biHeight = -h;
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    bmi.bmiHeader.biCompression = BI_RGB;

    void *dst_bits = NULL;
    HBITMAP dst_bmp = CreateDIBSection(screen_dc, &bmi, DIB_RGB_COLORS, &dst_bits, NULL, 0);

    int txt_h = scale_px(host, 28);
    int txt_y = scale_px(host, 9);
    BITMAPINFO tbmi = bmi;
    tbmi.bmiHeader.biHeight = -txt_h;
    void *txt_bits = NULL;
    HBITMAP txt_bmp = CreateDIBSection(screen_dc, &tbmi, DIB_RGB_COLORS, &txt_bits, NULL, 0);

    if (dst_bmp && dst_bits && txt_bmp && txt_bits) {
        HGDIOBJ old_dst = SelectObject(mem_dc, dst_bmp);
        HGDIOBJ old_txt = SelectObject(txt_dc, txt_bmp);
        uint32_t *px = (uint32_t *)dst_bits;
        ZeroMemory(px, (size_t)w * (size_t)h * sizeof(uint32_t));
        ZeroMemory(txt_bits, (size_t)w * (size_t)txt_h * sizeof(uint32_t));

        float fill_norm = is_muted ? 0.0f : clamp_float((float)pct / 200.0f, 0.0f, 1.0f);
        float fill_x1 = bar_x0 + (bar_x1 - bar_x0) * fill_norm;
        float tick_hw = 0.5f * (float)scale_px(host, 1);
        if (tick_hw < 0.75f) tick_hw = 0.75f;

        for (int y = 0; y < h; ++y) {
            float fy = (float)y + 0.5f;
            for (int x = 0; x < w; ++x) {
                float fx = (float)x + 0.5f;
                uint32_t *p = &px[y * w + x];

                /* Rounded dark translucent capsule */
                float bg_cov = rounded_rect_coverage(fx, fy, 0.5f, 0.5f, (float)w - 0.5f, (float)h - 0.5f, radius);
                if (bg_cov <= 0.0f) {
                    continue;
                }
                blend_pixel_premul(p, 18, 18, 22, bg_cov * (210.0f / 255.0f));

                /* Subtle 1px light border */
                float in_cov = rounded_rect_coverage(fx, fy, 1.5f, 1.5f, (float)w - 1.5f, (float)h - 1.5f, radius - 1.0f);
                float border_cov = bg_cov - in_cov;
                if (border_cov > 0.0f) {
                    blend_pixel_premul(p, 255, 255, 255, border_cov * (38.0f / 255.0f));
                }

                /* Track background */
                float tr_cov = rounded_rect_coverage(fx, fy, bar_x0, bar_y0, bar_x1, bar_y1, bar_r);
                if (tr_cov > 0.0f) {
                    blend_pixel_premul(p, 255, 255, 255, tr_cov * (42.0f / 255.0f));

                    /* Active fill (sky-blue 0..100%, warm amber 100..200%) */
                    if (!is_muted && fx <= fill_x1 + 1.0f) {
                        float fl_cov = rounded_rect_coverage(fx, fy, bar_x0, bar_y0, fill_x1, bar_y1, bar_r) * tr_cov;
                        if (fl_cov > 0.0f) {
                            if (fx <= mid_x) {
                                blend_pixel_premul(p, 0x38, 0xBD, 0xF8, fl_cov);
                            } else {
                                blend_pixel_premul(p, 0xF5, 0x9E, 0x0B, fl_cov);
                            }
                        }
                    }
                }

                /* Midpoint 100% unity tick mark */
                if (fy >= bar_y0 - 2.0f && fy <= bar_y1 + 2.0f &&
                    fabsf(fx - mid_x) <= tick_hw) {
                    blend_pixel_premul(p, 255, 255, 255, 0.55f);
                }
            }
        }

        /* Draw grayscale anti-aliased text into scratch DIB, then alpha-composite onto destination */
        int font_h = -scale_px(host, 15);
        HFONT font = CreateFontW(
            font_h, 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE,
            DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
            ANTIALIASED_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Segoe UI");
        HGDIOBJ old_font = font ? SelectObject(txt_dc, font) : NULL;

        wchar_t label[64];
        uint8_t txt_r = 0xFF, txt_g = 0xFF, txt_b = 0xFF;
        if (is_muted) {
            wcscpy(label, L"Muted");
            txt_r = 0xF8; txt_g = 0x71; txt_b = 0x71;
        } else {
            swprintf(label, sizeof(label) / sizeof(label[0]), L"Volume %d%%", pct);
            if (pct > 100) {
                txt_r = 0xFB; txt_g = 0xBF; txt_b = 0x24;
            }
        }

        SetBkMode(txt_dc, TRANSPARENT);
        SetTextColor(txt_dc, RGB(255, 255, 255));
        RECT tr = { pad_x, 0, w - pad_x, txt_h };
        DrawTextW(txt_dc, label, -1, &tr, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
        GdiFlush();

        const uint32_t *tpx = (const uint32_t *)txt_bits;
        for (int ty = 0; ty < txt_h; ++ty) {
            int dy = txt_y + ty;
            if (dy < 0 || dy >= h) continue;
            for (int x = 0; x < w; ++x) {
                uint8_t cov = (uint8_t)((tpx[ty * w + x] >> 8) & 0xFF);
                if (cov > 0) {
                    blend_pixel_premul(&px[dy * w + x], txt_r, txt_g, txt_b, (float)cov / 255.0f);
                }
            }
        }

        if (old_font) SelectObject(txt_dc, old_font);
        if (font) DeleteObject(font);

        POINT dst_pt;
        compute_osd_position(host, w, h, &dst_pt);
        SIZE sz = { w, h };
        POINT src_pt = { 0, 0 };
        BLENDFUNCTION blend;
        blend.BlendOp = AC_SRC_OVER;
        blend.BlendFlags = 0;
        blend.SourceConstantAlpha = 255;
        blend.AlphaFormat = AC_SRC_ALPHA;

        UpdateLayeredWindow(osd, screen_dc, &dst_pt, &sz, mem_dc, &src_pt, 0, &blend, ULW_ALPHA);
        ShowWindow(osd, SW_SHOWNOACTIVATE);
        SetWindowPos(
            osd,
            g_state.topmost ? HWND_TOPMOST : HWND_TOP,
            0, 0, 0, 0,
            SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
        g_state.osd_visible = true;
        SetTimer(host, TIMER_HIDE_OSD, OSD_HIDE_DELAY_MS, NULL);

        SelectObject(txt_dc, old_txt);
        SelectObject(mem_dc, old_dst);
    }

    if (txt_bmp) DeleteObject(txt_bmp);
    if (dst_bmp) DeleteObject(dst_bmp);
    DeleteDC(txt_dc);
    DeleteDC(mem_dc);
    ReleaseDC(NULL, screen_dc);
}

static bool get_client_screen_rect(HWND host, RECT *out_rc) {
    if (!host || !IsWindow(host) || !out_rc) {
        return false;
    }
    RECT cr = { 0, 0, 0, 0 };
    if (!GetClientRect(host, &cr)) {
        return false;
    }
    if (cr.right <= cr.left || cr.bottom <= cr.top) {
        return false;
    }
    MapWindowPoints(host, NULL, (POINT *)&cr, 2);
    *out_rc = cr;
    return true;
}

static void show_transition_mask(HWND host, const RECT *screen_rc) {
    if (!host || !IsWindow(host) || !IsWindowVisible(host) || IsIconic(host) || !screen_rc) {
        return;
    }
    int mw = screen_rc->right - screen_rc->left;
    int mh = screen_rc->bottom - screen_rc->top;
    if (mw <= 0 || mh <= 0) {
        return;
    }
    HWND mask = ensure_mask_window(host);
    if (!mask) {
        return;
    }
    SetWindowPos(
        mask,
        g_state.topmost ? HWND_TOPMOST : HWND_TOP,
        screen_rc->left, screen_rc->top, mw, mh,
        SWP_NOACTIVATE | SWP_SHOWWINDOW);
    UpdateWindow(mask);
    g_state.mask_visible = true;
    if (g_state.osd_visible && g_state.osd_hwnd && IsWindow(g_state.osd_hwnd)) {
        SetWindowPos(
            g_state.osd_hwnd,
            g_state.topmost ? HWND_TOPMOST : HWND_TOP,
            0, 0, 0, 0,
            SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    }
    SetTimer(host, TIMER_HIDE_MASK, MASK_HIDE_DELAY_MS, NULL);
}

static void hide_transition_mask(HWND host) {
    if (host && IsWindow(host)) {
        KillTimer(host, TIMER_HIDE_MASK);
    }
    if (g_state.mask_hwnd && IsWindow(g_state.mask_hwnd)) {
        ShowWindow(g_state.mask_hwnd, SW_HIDE);
    }
    g_state.mask_visible = false;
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
    show_volume_osd(hwnd);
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
    case WM_MOVE:
        if (g_state.osd_visible) {
            reposition_volume_osd(hwnd);
        }
        return 0;
    case WM_SIZE:
        if (wParam == SIZE_MINIMIZED) {
            hide_volume_osd(hwnd);
            hide_transition_mask(hwnd);
        } else if (g_state.osd_visible) {
            reposition_volume_osd(hwnd);
        }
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
        } else if (wParam == TIMER_HIDE_OSD) {
            hide_volume_osd(hwnd);
            return 0;
        } else if (wParam == TIMER_HIDE_MASK) {
            hide_transition_mask(hwnd);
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
        bool orient_flipped = (prev_orient != 0 && prev_orient != new_orient);
        win32_log("video_size %dx%d orient=%d->%d fs=%d auto_fs=%d",
            vw, vh, prev_orient, new_orient,
            g_state.fullscreen ? 1 : 0, g_state.auto_fs_active ? 1 : 0);

        if (g_state.auto_landscape_fs && new_orient == 2 && prev_orient != 2 && !g_state.fullscreen) {
            RECT mon_rc = { 0, 0, 0, 0 };
            if (orient_flipped) {
                get_monitor_rects(hwnd, NULL, &mon_rc);
                show_transition_mask(hwnd, &mon_rc);
            }
            set_fullscreen(hwnd, true);
            g_state.auto_fs_active = true;
            g_state.pending_resize_on_exit_fs = true;
            g_state.last_applied_w = vw;
            g_state.last_applied_h = vh;
            apply_sink_transform(hwnd);
            if (orient_flipped) {
                show_transition_mask(hwnd, &mon_rc);
            }
            return 0;
        }

        if (new_orient == 1 && g_state.fullscreen && g_state.auto_fs_active) {
            g_state.auto_fs_active = false;
            g_state.pending_resize_on_exit_fs = true;
            set_fullscreen(hwnd, false);
            if (orient_flipped) {
                RECT cr;
                if (get_client_screen_rect(hwnd, &cr)) {
                    show_transition_mask(hwnd, &cr);
                }
            }
            return 0;
        }

        if (g_state.fullscreen) {
            g_state.pending_resize_on_exit_fs = true;
            g_state.last_applied_w = vw;
            g_state.last_applied_h = vh;
            apply_sink_transform(hwnd);
            if (orient_flipped) {
                RECT cr;
                if (get_client_screen_rect(hwnd, &cr)) {
                    show_transition_mask(hwnd, &cr);
                }
            }
        } else if (g_state.auto_resize) {
            apply_size_for_orientation(hwnd, true, false);
            apply_sink_transform(hwnd);
            if (orient_flipped) {
                RECT cr;
                if (get_client_screen_rect(hwnd, &cr)) {
                    show_transition_mask(hwnd, &cr);
                }
            }
        }
        return 0;
    }
    case WM_CLOSE:
        update_saved_geometry(hwnd);
        KillTimer(hwnd, TIMER_HIDE_CURSOR);
        KillTimer(hwnd, TIMER_HOOK_CHILDREN);
        destroy_overlay_windows(hwnd);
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
        destroy_overlay_windows(hwnd);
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
            destroy_overlay_windows(g_state.host_hwnd);
            DestroyWindow(g_state.host_hwnd);
            g_state.host_hwnd = NULL;
        } else {
            destroy_overlay_windows(NULL);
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
