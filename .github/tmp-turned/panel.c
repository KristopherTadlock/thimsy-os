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
#define SAY(...) (fprintf(stderr, __VA_ARGS__), fputc('\n', stderr))
#include <time.h>
#include "pic.h"
/* SHOTS="<ms>:<file>,...": what the output shows before the first flip after so long, as a PPM. */
static void shots(int fd)
{
    static int busy, taken; static struct timespec t0; struct timespec now; const char *e = getenv("SHOTS"), *m = getenv("PANEL_MODE"); int i, ms, w, h; char file[200];
    if (busy || !e || !m || sscanf(m, "%dx%d", &w, &h) != 2) return;
    clock_gettime(CLOCK_MONOTONIC, &now); if (!t0.tv_sec) t0 = now;
    for (i = 0; e && i < taken; i++) if ((e = strchr(e, ','))) e++;
    if (!e || sscanf(e, "%d:%199[^,]", &ms, file) != 2 || (now.tv_sec - t0.tv_sec) * 1000 + (now.tv_nsec - t0.tv_nsec) / 1000000 < ms) return;
    busy = 1; taken++;
    { uint32_t *px = grab(fd, w, h); FILE *f = px ? fopen(file, "wb") : 0; if (f) { fprintf(f, "P6\n%d %d\n255\n", w, h); for (i = 0; i < w * h; i++) { fputc(px[i] >> 16, f); fputc(px[i] >> 8, f); fputc(px[i], f); } fclose(f); } SAY("shot %s: %s", file, f ? "taken" : "FAILED"); free(px); }
    busy = 0;
}
int ioctl(int fd, unsigned long req, ...)
{
    va_list ap; void *arg; struct drm_mode_get_connector *c; struct drm_mode_modeinfo own[64], m = {0}; const char *e = getenv("PANEL_MODE");
    uint64_t ptr; uint32_t count; int r, w = 0, h = 0;
    va_start(ap, req); arg = va_arg(ap, void *); va_end(ap);
    if (req == DRM_IOCTL_MODE_PAGE_FLIP || (req == DRM_IOCTL_MODE_ATOMIC && (((struct drm_mode_atomic *)arg)->flags & DRM_MODE_PAGE_FLIP_EVENT))) shots(fd);
    if (req == DRM_IOCTL_MODE_ADDFB2 && getenv("FAIL_MODIFIERS") && (((struct drm_mode_fb_cmd2 *)arg)->flags & DRM_MODE_FB_MODIFIERS)) { errno = EINVAL; return -1; }
    if ((req != DRM_IOCTL_MODE_GETCONNECTOR && !(req == DRM_IOCTL_MODE_GETCRTC && getenv("PANEL_CRTC"))) || !e || sscanf(e, "%dx%d", &w, &h) != 2) return (int)syscall(SYS_ioctl, fd, req, arg);
    m.hdisplay = w; m.hsync_start = w + 16; m.hsync_end = w + 48; m.htotal = w + 120;
    m.vdisplay = h; m.vsync_start = h + 3; m.vsync_end = h + 7; m.vtotal = h + 60;
    m.vrefresh = 60; m.clock = m.htotal * m.vtotal * 60 / 1000; m.type = DRM_MODE_TYPE_DRIVER | DRM_MODE_TYPE_PREFERRED;
    snprintf(m.name, sizeof(m.name), "%dx%d", w, h);
    /* The console lit a handheld's output at the panel's mode; vkms's console has 1024x768. */
    if (req == DRM_IOCTL_MODE_GETCRTC) { r = (int)syscall(SYS_ioctl, fd, req, arg); if (!r && ((struct drm_mode_crtc *)arg)->mode_valid) ((struct drm_mode_crtc *)arg)->mode = m; return r; }
    c = arg; ptr = c->modes_ptr; count = c->count_modes;
    if (count) { c->modes_ptr = (uintptr_t)own; c->count_modes = 1; }
    r = (int)syscall(SYS_ioctl, fd, req, arg);
    c->modes_ptr = ptr;
    if (r || !c->count_modes) return r;
    c->count_modes = 1;
    if (count && ptr) memcpy((void *)(uintptr_t)ptr, &m, sizeof(m));
    return 0;
}
