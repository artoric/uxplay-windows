#ifndef UXPLAY_WIN32_WINDOW_H
#define UXPLAY_WIN32_WINDOW_H

#ifdef _WIN32
#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef void (*win32_transform_cb_t)(bool cover_fill, float scale_x, float scale_y);
typedef void (*win32_volume_cb_t)(float gain, bool muted);

void win32_window_set_startup_options(bool borderless, bool topmost, bool auto_resize, bool auto_landscape_fs, bool landscape_fill, int initial_volume_pct);
void win32_window_set_transform_callback(win32_transform_cb_t cb);
void win32_window_set_volume_callback(win32_volume_cb_t cb);
void win32_window_set_debug(bool enabled);
void win32_window_configure(const char *server_name, bool initial_fullscreen);
uintptr_t win32_window_acquire_hwnd(int initial_w, int initial_h);
void win32_window_post_attach(void);
void win32_window_notify_video_size(int width, int height);
void win32_window_detach(void);

#ifdef __cplusplus
}
#endif
#endif /* _WIN32 */

#endif /* UXPLAY_WIN32_WINDOW_H */
