/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Thimsy OS contributors
 *
 * Black Frame Insertion's shell (parity item 15): live settings, one black dumb buffer per CRTC
 * size, solo black commits (layer/CTM/gamma), held flips, synthetic dropped-frame events, and the
 * pause-gate-style fallback hold for a game that never calls drmHandleEvent. Cadence decisions are
 * core/bfi.c. No refresh gate anywhere: 59.96 Hz runs the same rule as 120 Hz.
 */
#define _GNU_SOURCE
#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>
#include <drm_fourcc.h>
#include "shell/hook.h"

static int s_bfi_on;
int tp_bfi_on_fast(void) { return __atomic_load_n(&s_bfi_on, __ATOMIC_ACQUIRE); }

void tp_bfi_publish_settings(const ts_store* store) {
    tp_bfi_settings s = tp_bfi_parse(ts_store_get(store, "persist.gammaos.bfi.enable"),
                                     ts_store_get(store, "persist.gammaos.bfi.mode"),
                                     ts_store_get(store, "persist.gammaos.bfi.black_floor"));
    __atomic_store_n(&s_bfi_on, s.enabled, __ATOMIC_RELEASE);
}

static int menu_up_locked(void) {
    return tp_g.menu.want_shown || tp_g.menu.pause_on || tp_g.menu.plane >= 0 || tp_g.menu.rescue_connected;
}
static int64_t refresh_period_locked(void) {
    if (tp_g.have_setcrtc && tp_g.setcrtc_mode.vrefresh > 0) return 1000000000LL / tp_g.setcrtc_mode.vrefresh;
    if (tp_g.shade.frame_period_ns > 0) return tp_g.shade.frame_period_ns;
    if (tp_g.menu.frame_period_ns > 0) return tp_g.menu.frame_period_ns;
    return 16666667;
}
static void wake_thread(void) { if (tp_g.wake_fd >= 0) { uint64_t v=1; ssize_t r=write(tp_g.wake_fd,&v,sizeof(v)); (void)r; } }

static void queue_event_locked(void* ud, uint32_t crtc, int64_t due) {
    if (tp_g.bfi_event_count >= 16) { tp_g.bfi_fallback_hold = 1; return; }
    tp_g.bfi_events[tp_g.bfi_event_count].user_data = ud;
    tp_g.bfi_events[tp_g.bfi_event_count].crtc_id = crtc;
    tp_g.bfi_events[tp_g.bfi_event_count].due_ns = due;
    tp_g.bfi_events[tp_g.bfi_event_count].sequence = ++tp_g.bfi_sequence;
    tp_g.bfi_event_count++;
}
static void drop_pending_locked(int64_t event_ns) {
    if (tp_g.bfi_pending.kind == 0) return;
    if (tp_g.bfi_pending.flags & (DRM_MODE_PAGE_FLIP_EVENT)) queue_event_locked(tp_g.bfi_pending.user_data, tp_g.bfi_pending.crtc_id, event_ns);
    if (tp_g.bfi_pending.req && tp_real.drmModeAtomicFree) tp_real.drmModeAtomicFree(tp_g.bfi_pending.req);
    memset(&tp_g.bfi_pending, 0, sizeof(tp_g.bfi_pending));
}

int tp_bfi_refresh_locked(void) {
    uint32_t gen; int changed = 0;
    pthread_mutex_lock(&tp_g.settings_lock); gen = tp_g.settings_gen; pthread_mutex_unlock(&tp_g.settings_lock);
    if (!tp_g.bfi_started) { tp_bfi_init(&tp_g.bfi, refresh_period_locked()); tp_g.bfi_started = 1; tp_g.bfi_settings_used = gen + 1; }
    if (gen != tp_g.bfi_settings_used) {
        /* Frame-path store copy may lag; staged store is authoritative under settings_lock. */
        ts_store staged; pthread_mutex_lock(&tp_g.settings_lock); staged = tp_g.store_staged; pthread_mutex_unlock(&tp_g.settings_lock);
        tp_bfi_settings s = tp_bfi_parse(ts_store_get(&staged,"persist.gammaos.bfi.enable"), ts_store_get(&staged,"persist.gammaos.bfi.mode"), ts_store_get(&staged,"persist.gammaos.bfi.black_floor"));
        changed = s.enabled != tp_g.bfi_settings.enabled || s.mode != tp_g.bfi_settings.mode || s.black_floor != tp_g.bfi_settings.black_floor;
        tp_g.bfi_settings = s; tp_g.bfi_settings_used = gen;
        tp_bfi_set_enabled(&tp_g.bfi, s.enabled, tp_now_ns());
        if (changed) wake_thread();
    }
    tp_bfi_set_periods(&tp_g.bfi, refresh_period_locked(), tp_g.bfi.content_period_ns);
    tp_bfi_set_menu_up(&tp_g.bfi, menu_up_locked(), tp_now_ns());
    return tp_g.bfi_settings.enabled && !tp_g.bfi.disabled_for_launch && !menu_up_locked();
}

static void read_props_locked(void) {
    drmModeObjectPropertiesPtr props; uint32_t i;
    if ((int)tp_g.crtc_id == tp_g.bfi_props_crtc && tp_g.crtc_id) return;
    tp_g.bfi_ctm_prop = tp_g.bfi_gamma_prop = 0; tp_g.bfi_gamma_size = 0; tp_g.bfi_props_crtc = (int)tp_g.crtc_id;
    if (tp_g.drm_fd < 0 || !tp_g.crtc_id) return;
    props = drmModeObjectGetProperties(tp_g.drm_fd, tp_g.crtc_id, DRM_MODE_OBJECT_CRTC);
    if (!props) return;
    for (i=0;i<props->count_props;i++) { drmModePropertyPtr p=drmModeGetProperty(tp_g.drm_fd, props->props[i]); if(!p) continue;
        if(!strcmp(p->name,"CTM")) tp_g.bfi_ctm_prop=p->prop_id;
        else if(!strcmp(p->name,"GAMMA_LUT")) tp_g.bfi_gamma_prop=p->prop_id;
        else if(!strcmp(p->name,"GAMMA_LUT_SIZE")) tp_g.bfi_gamma_size=props->prop_values[i];
        drmModeFreeProperty(p); }
    drmModeFreeObjectProperties(props);
}
static tp_bfi_mode effective_mode_locked(void) {
    read_props_locked();
    if (tp_g.bfi_settings.mode == TP_BFI_MODE_CTM && !tp_g.bfi_ctm_prop) { if(!tp_g.bfi_logged_fallback){tp_log("bfi: CTM unavailable on CRTC %u, falling back to layer",tp_g.crtc_id); tp_g.bfi_logged_fallback=1;} return TP_BFI_MODE_LAYER; }
    if (tp_g.bfi_settings.mode == TP_BFI_MODE_GAMMA && (!tp_g.bfi_gamma_prop || tp_g.bfi_gamma_size < 2)) { if(!tp_g.bfi_logged_fallback){tp_log("bfi: GAMMA_LUT unavailable on CRTC %u, falling back to layer",tp_g.crtc_id); tp_g.bfi_logged_fallback=1;} return TP_BFI_MODE_LAYER; }
    if ((tp_g.bfi_settings.mode==TP_BFI_MODE_CTM || tp_g.bfi_settings.mode==TP_BFI_MODE_GAMMA) && !(tp_g.mk.caps_atomic==1 || tp_g.mk.game_atomic)) {
        /* CTM/gamma solo commits are atomic; without atomic, layer PageFlip is the design fallback. */
        if(!tp_g.bfi_logged_fallback){tp_log("bfi: %s needs atomic commits, falling back to layer",tp_bfi_mode_name(tp_g.bfi_settings.mode)); tp_g.bfi_logged_fallback=1;}
        return TP_BFI_MODE_LAYER;
    }
    return tp_g.bfi_settings.mode;
}
static int ensure_black_locked(uint32_t w, uint32_t h) {
    struct drm_mode_create_dumb cd; struct drm_mode_map_dumb md; uint32_t handles[4]={0}, pitches[4]={0}, offsets[4]={0}; void* map; uint32_t grey, y;
    if (!w || !h || tp_g.drm_fd < 0) return 0;
    if (tp_g.bfi_black_fb && tp_g.bfi_black_w==w && tp_g.bfi_black_h==h && tp_g.bfi_black_floor_made==tp_g.bfi_settings.black_floor) return 1;
    if (tp_g.bfi_black_fb && tp_real.drmModeRmFB) tp_real.drmModeRmFB(tp_g.drm_fd, tp_g.bfi_black_fb);
    if (tp_g.bfi_black_handle) { struct drm_mode_destroy_dumb dd; memset(&dd,0,sizeof(dd)); dd.handle=tp_g.bfi_black_handle; drmIoctl(tp_g.drm_fd,DRM_IOCTL_MODE_DESTROY_DUMB,&dd); }
    tp_g.bfi_black_fb=tp_g.bfi_black_handle=0;
    memset(&cd,0,sizeof(cd)); cd.width=w; cd.height=h; cd.bpp=32;
    if (drmIoctl(tp_g.drm_fd,DRM_IOCTL_MODE_CREATE_DUMB,&cd)!=0) return 0;
    tp_g.bfi_black_handle=cd.handle; tp_g.bfi_black_w=w; tp_g.bfi_black_h=h; tp_g.bfi_black_pitch=cd.pitch;
    grey=(uint32_t)(tp_g.bfi_settings.black_floor*255.0+0.5); grey=(grey<<16)|(grey<<8)|grey;
    memset(&md,0,sizeof(md)); md.handle=cd.handle;
    if (drmIoctl(tp_g.drm_fd,DRM_IOCTL_MODE_MAP_DUMB,&md)==0 && (map=mmap(NULL,cd.size,PROT_READ|PROT_WRITE,MAP_SHARED,tp_g.drm_fd,md.offset))!=MAP_FAILED) {
        for(y=0;y<h;y++){ uint32_t* row=(uint32_t*)((char*)map+(size_t)y*cd.pitch); uint32_t x; for(x=0;x<w;x++) row[x]=grey; }
        munmap(map,cd.size);
    } else if (grey) tp_log("bfi: black buffer cannot be mapped; black floor not filled");
    handles[0]=cd.handle; pitches[0]=cd.pitch;
    if (!tp_real.drmModeAddFB2 || tp_real.drmModeAddFB2(tp_g.drm_fd,w,h,DRM_FORMAT_XRGB8888,handles,pitches,offsets,&tp_g.bfi_black_fb,0)!=0) { tp_g.bfi_black_fb=0; return 0; }
    tp_g.bfi_black_floor_made=tp_g.bfi_settings.black_floor; return 1;
}
static uint64_t s3132(double v){ if(v<0)v=0; if(v>1)v=1; return (uint64_t)(v*4294967296.0+0.5); }
static int atomic_solo_locked(uint32_t obj, uint32_t prop, uint64_t value) {
    drmModeAtomicReqPtr req; int r;
    if (!obj || !prop || !tp_real.drmModeAtomicCommit) return -EINVAL;
    req=drmModeAtomicAlloc(); if(!req) return -ENOMEM;
    if (tp_real.drmModeAtomicAddProperty(req,obj,prop,value)<0) r=-EINVAL; else r=tp_real.drmModeAtomicCommit(tp_g.drm_fd,req,DRM_MODE_ATOMIC_NONBLOCK,NULL);
    if (tp_real.drmModeAtomicFree) tp_real.drmModeAtomicFree(req); return r;
}
static int commit_black_locked(void) {
    tp_bfi_mode mode=effective_mode_locked(); int r=0;
    if (mode==TP_BFI_MODE_CTM) { struct drm_color_ctm m; uint32_t blob=0; int i; memset(&m,0,sizeof(m)); for(i=0;i<3;i++) m.matrix[i*4]=s3132(tp_g.bfi_settings.black_floor);
        if(tp_real_create_blob(tp_g.drm_fd,&m,sizeof(m),&blob)!=0) return -EINVAL; r=atomic_solo_locked(tp_g.crtc_id,tp_g.bfi_ctm_prop,blob); drmModeDestroyPropertyBlob(tp_g.drm_fd,blob); }
    else if (mode==TP_BFI_MODE_GAMMA) { int n=(int)tp_g.bfi_gamma_size,i; struct drm_color_lut* l=calloc((size_t)n,sizeof(*l)); uint32_t blob=0; if(!l)return -ENOMEM;
        for(i=0;i<n;i++){uint16_t v=(uint16_t)((double)i/(n-1)*tp_g.bfi_settings.black_floor*65535.0+0.5); l[i].red=l[i].green=l[i].blue=v;}
        if(tp_real_create_blob(tp_g.drm_fd,l,sizeof(*l)*(size_t)n,&blob)!=0){free(l);return -EINVAL;} r=atomic_solo_locked(tp_g.crtc_id,tp_g.bfi_gamma_prop,blob); drmModeDestroyPropertyBlob(tp_g.drm_fd,blob); free(l); }
    else { uint32_t w=tp_g.mk.mode_w,h=tp_g.mk.mode_h; if(tp_g.have_setcrtc){w=tp_g.setcrtc_mode.hdisplay;h=tp_g.setcrtc_mode.vdisplay;}
        if(!ensure_black_locked(w,h)) return -EINVAL;
        if ((tp_g.mk.caps_atomic==1||tp_g.mk.game_atomic) && tp_g.mk.primary && tp_g.mk.primary_props.fb_id) r=atomic_solo_locked(tp_g.mk.primary,tp_g.mk.primary_props.fb_id,tp_g.bfi_black_fb);
        else if (tp_real.drmModePageFlip) r=tp_real.drmModePageFlip(tp_g.drm_fd,tp_g.crtc_id,tp_g.bfi_black_fb,0,NULL);
        else r=-ENOSYS; }
    if (r==0) tp_g.bfi_black_on=1;
    return r;
}
static int restore_locked(void) {
    int r=0; if(!tp_g.bfi_black_on) return 0;
    /* Colour plan restoration is via tp_colour_changed_locked for CTM/gamma; layer restores last frame. */
    if (effective_mode_locked()==TP_BFI_MODE_LAYER) {
        uint32_t fb=tp_g.last_shown_fb?tp_g.last_shown_fb:tp_g.last_game_fb;
        if(fb){ if((tp_g.mk.caps_atomic==1||tp_g.mk.game_atomic)&&tp_g.mk.primary&&tp_g.mk.primary_props.fb_id) r=atomic_solo_locked(tp_g.mk.primary,tp_g.mk.primary_props.fb_id,fb);
                else if(tp_real.drmModePageFlip) r=tp_real.drmModePageFlip(tp_g.drm_fd,tp_g.crtc_id,fb,0,NULL); }
    } else {
        /* Clear scaled CTM/gamma, then re-apply Nano colour if a colour file exists. */
        if(tp_g.bfi_ctm_prop) atomic_solo_locked(tp_g.crtc_id,tp_g.bfi_ctm_prop,0);
        if(tp_g.bfi_gamma_prop) atomic_solo_locked(tp_g.crtc_id,tp_g.bfi_gamma_prop,0);
        tp_colour_changed_locked();
    }
    if(r==0) tp_g.bfi_black_on=0; return r;
}
void tp_bfi_note_content_locked(int64_t now_ns) {
    if (!tp_bfi_refresh_locked()) return;
    if (tp_g.bfi_last_flip_ns && now_ns>tp_g.bfi_last_flip_ns) tp_bfi_set_periods(&tp_g.bfi,refresh_period_locked(),now_ns-tp_g.bfi_last_flip_ns);
    tp_g.bfi_last_flip_ns=now_ns;
    if (!tp_g.bfi.started_logged) { tp_g.bfi.started_logged=1; tp_log("bfi: on, mode %s floor %.3f refresh %.2f Hz content period %lld ns (no refresh gate)",tp_bfi_mode_name(tp_g.bfi_settings.mode),tp_g.bfi_settings.black_floor,1e9/(double)refresh_period_locked(),(long long)tp_g.bfi.content_period_ns); }
    tp_g.bfi_black_on=0;
    tp_g.bfi_next_ns=now_ns+refresh_period_locked(); wake_thread();
}
static int hold_common_locked(int kind,int fd,uint32_t crtc,uint32_t fb,uint32_t flags,void* ud,drmModeAtomicReqPtr req,uint32_t plane,uint32_t fb_prop) {
    uint64_t dropped=0; int64_t dropped_ns=0; uint64_t id;
    if (!tp_bfi_on_fast() || !tp_bfi_refresh_locked()) return 0;
    if (!tp_g.bfi_black_on && tp_g.bfi_pending.kind==0) return 0; /* content refresh: show it */
    id=tp_bfi_flip(&tp_g.bfi,tp_now_ns(),&dropped,&dropped_ns);
    if (dropped) drop_pending_locked(dropped_ns);
    memset(&tp_g.bfi_pending,0,sizeof(tp_g.bfi_pending));
    tp_g.bfi_pending.kind=kind; tp_g.bfi_pending.fd=fd; tp_g.bfi_pending.crtc_id=crtc; tp_g.bfi_pending.fb_id=fb; tp_g.bfi_pending.flags=flags; tp_g.bfi_pending.user_data=ud; tp_g.bfi_pending.frame_id=id; tp_g.bfi_pending.req=req; tp_g.bfi_pending.plane=plane; tp_g.bfi_pending.fb_prop=fb_prop;
    if (tp_g.bfi_fallback_hold && !tp_g.bfi_logged_fallback) { tp_log("bfi: game does not call drmHandleEvent; holding flips (shown rate)"); tp_g.bfi_logged_fallback=1; }
    wake_thread(); return 1;
}
int tp_bfi_hold_page_flip_locked(int fd,uint32_t crtc,uint32_t fb,uint32_t flags,void* ud){ return hold_common_locked(1,fd,crtc,fb,flags,ud,NULL,0,0); }
int tp_bfi_hold_atomic_locked(int fd,drmModeAtomicReqPtr req,uint32_t flags,void* ud,uint32_t plane,uint32_t fb_prop,uint32_t game_fb){
    drmModeAtomicReqPtr dup=NULL; if(!tp_bfi_on_fast()||!tp_bfi_refresh_locked()||(!tp_g.bfi_black_on&&tp_g.bfi_pending.kind==0)) return 0;
    dup=drmModeAtomicDuplicate(req); if(!dup) return 0;
    if(!hold_common_locked(2,fd,tp_g.crtc_id,game_fb,flags,ud,dup,plane,fb_prop)){ if(tp_real.drmModeAtomicFree)tp_real.drmModeAtomicFree(dup); return 0; } return 1;
}
static int show_pending_locked(void){
    int r=0; if(tp_g.bfi_pending.kind==0) return restore_locked();
    if(tp_g.bfi_pending.kind==1) r=tp_real.drmModePageFlip?tp_real.drmModePageFlip(tp_g.bfi_pending.fd,tp_g.bfi_pending.crtc_id,tp_g.bfi_pending.fb_id,tp_g.bfi_pending.flags,tp_g.bfi_pending.user_data):-ENOSYS;
    else if(tp_g.bfi_pending.kind==2) r=tp_real.drmModeAtomicCommit?tp_real.drmModeAtomicCommit(tp_g.bfi_pending.fd,tp_g.bfi_pending.req,tp_g.bfi_pending.flags,tp_g.bfi_pending.user_data):-ENOSYS;
    if(r==0){ tp_g.last_shown_fb=tp_g.bfi_pending.fb_id; tp_g.bfi_black_on=0; tp_g.bfi_next_ns=tp_now_ns()+refresh_period_locked(); }
    if(tp_g.bfi_pending.req&&tp_real.drmModeAtomicFree)tp_real.drmModeAtomicFree(tp_g.bfi_pending.req);
    memset(&tp_g.bfi_pending,0,sizeof(tp_g.bfi_pending)); return r;
}
int64_t tp_bfi_thread_locked(int64_t now_ns){
    uint64_t frame=0; tp_bfi_show show;
    if(!tp_bfi_on_fast()){ if(tp_g.bfi_black_on) restore_locked(); return 0; }
    if(!tp_bfi_refresh_locked()){ if(tp_g.bfi_black_on) restore_locked(); if(tp_g.bfi_pending.kind) show_pending_locked(); return 0; }
    if(tp_g.bfi_next_ns==0) return 0;
    if(now_ns<tp_g.bfi_next_ns) return tp_g.bfi_next_ns;
    show=tp_bfi_vblank(&tp_g.bfi,now_ns,&frame);
    if(show==TP_BFI_SHOW_BLACK){ int r=commit_black_locked(); if(r!=0){ if(tp_bfi_note_miss(&tp_g.bfi,now_ns)){tp_log("bfi: 3 solo-commit misses in 1 s; off for this launch"); restore_locked(); if(tp_g.bfi_pending.kind)show_pending_locked(); return 0;} } tp_g.bfi_next_ns=now_ns+refresh_period_locked(); }
    else if(show==TP_BFI_SHOW_CONTENT){ show_pending_locked(); }
    else { tp_g.bfi_next_ns=0; return 0; }
    return tp_g.bfi_next_ns;
}
void tp_bfi_teardown_locked(void){
    drop_pending_locked(tp_now_ns()); tp_g.bfi_event_count=0; tp_g.bfi_black_on=0; tp_g.bfi_next_ns=0; tp_g.bfi_props_crtc=0;
    if(tp_g.drm_fd>=0){ if(tp_g.bfi_black_fb&&tp_real.drmModeRmFB)tp_real.drmModeRmFB(tp_g.drm_fd,tp_g.bfi_black_fb);
        if(tp_g.bfi_black_handle){struct drm_mode_destroy_dumb dd;memset(&dd,0,sizeof(dd));dd.handle=tp_g.bfi_black_handle;drmIoctl(tp_g.drm_fd,DRM_IOCTL_MODE_DESTROY_DUMB,&dd);} }
    tp_g.bfi_black_fb=tp_g.bfi_black_handle=0;
}
int tp_bfi_handle_event(int fd, drmEventContextPtr evctx){
    int r=0,i=0; int64_t now=tp_now_ns();
    tp_real_resolve();
    /* Deliver due synthetic events first, in queue order. */
    pthread_mutex_lock(&tp_g.lock);
    while(i<tp_g.bfi_event_count){
        if(tp_g.bfi_events[i].due_ns<=now && evctx){
            void* ud=tp_g.bfi_events[i].user_data; uint32_t crtc=tp_g.bfi_events[i].crtc_id; unsigned seq=tp_g.bfi_events[i].sequence;
            memmove(&tp_g.bfi_events[i],&tp_g.bfi_events[i+1],sizeof(tp_g.bfi_events[0])*(size_t)(tp_g.bfi_event_count-i-1)); tp_g.bfi_event_count--;
            pthread_mutex_unlock(&tp_g.lock);
            if(evctx->version>=3 && evctx->page_flip_handler2) evctx->page_flip_handler2(fd,seq,(unsigned)(now/1000000000LL),(unsigned)((now%1000000000LL)/1000),ud,crtc);
            else if(evctx->page_flip_handler) evctx->page_flip_handler(fd,seq,(unsigned)(now/1000000000LL),(unsigned)((now%1000000000LL)/1000),ud);
            pthread_mutex_lock(&tp_g.lock); continue;
        } i++;
    }
    pthread_mutex_unlock(&tp_g.lock);
    if(tp_real.drmHandleEvent) r=tp_real.drmHandleEvent(fd,evctx); else if(tp_g.bfi_event_count) tp_g.bfi_fallback_hold=1;
    return r;
}
