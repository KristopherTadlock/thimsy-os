/* Temporary CI shim: the connector lists one mode, PANEL_MODE=480x640 or 640x480, as a handheld's panel does
   (vkms lists landscape ones only, but takes any). Below the hook, at ioctl(2). */
#define _GNU_SOURCE
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/syscall.h>
#include <unistd.h>
#include <drm.h>
#include <drm_mode.h>
int ioctl(int fd, unsigned long req, ...)
{
    va_list ap; void *arg; struct drm_mode_get_connector *c; struct drm_mode_modeinfo own[64], m = {0}; const char *e = getenv("PANEL_MODE");
    uint64_t ptr; uint32_t count; int r, w = 0, h = 0;
    va_start(ap, req); arg = va_arg(ap, void *); va_end(ap);
    if (req != DRM_IOCTL_MODE_GETCONNECTOR || !e || sscanf(e, "%dx%d", &w, &h) != 2) return (int)syscall(SYS_ioctl, fd, req, arg);
    c = arg; ptr = c->modes_ptr; count = c->count_modes;
    if (count) { c->modes_ptr = (uintptr_t)own; c->count_modes = 1; }
    r = (int)syscall(SYS_ioctl, fd, req, arg);
    c->modes_ptr = ptr;
    if (r || !c->count_modes) return r;
    c->count_modes = 1;
    m.hdisplay = w; m.hsync_start = w + 16; m.hsync_end = w + 48; m.htotal = w + 120;
    m.vdisplay = h; m.vsync_start = h + 3; m.vsync_end = h + 7; m.vtotal = h + 60;
    m.vrefresh = 60; m.clock = m.htotal * m.vtotal * 60 / 1000; m.type = DRM_MODE_TYPE_DRIVER | DRM_MODE_TYPE_PREFERRED;
    snprintf(m.name, sizeof(m.name), "%dx%d", w, h);
    if (count && ptr) memcpy((void *)(uintptr_t)ptr, &m, sizeof(m));
    return 0;
}
