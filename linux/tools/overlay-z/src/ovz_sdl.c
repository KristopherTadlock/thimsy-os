/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Thimsy OS contributors
 *
 * ovz-sdl: an SDL2 test app for overlay.md section 12's checks that need a game on Thimsy's SDL
 * (Z3 rotation through the SDL_Renderer projection, Z5 a raw-GL window on Cluster0, Z7 which
 * libSDL2 the process runs).
 *
 *   ovz-sdl --renderer   draws the test card with SDL_Renderer (Z3)
 *   ovz-sdl --gl         draws it with raw GLES 2 on SDL's GL window (Z5)
 *
 * The test card is ovz-game's picture: corner markers (red top left, green top right, blue bottom
 * left, white bottom right), an arrow that points up, a moving bar and the frame number. On a
 * portrait panel the rotation contract reports a landscape window to the app (overlay.md 3.3):
 * the program prints the size it was given and whether it is landscape, and the picture shows
 * whether the panel shows it the right way up. Every second it prints its frame rate.
 */
#define _GNU_SOURCE
#include <dlfcn.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <SDL.h>
#include <SDL_opengles2.h>

#include "ovz_core.h"

static volatile sig_atomic_t g_stop;

static void on_signal(int sig) {
    (void)sig;
    g_stop = 1;
}

static void usage(void) {
    fputs("usage: ovz-sdl --renderer | --gl [--secs S] [--check Z3|Z5|Z7]\n"
          "An SDL2 test card for docs/linux/overlay.md section 12 (Z3, Z5, Z7).\n",
          stderr);
}

/* Which libSDL2 this process runs (Z7: Thimsy's, preloaded, or a port's own). */
static void print_sdl(void) {
    SDL_version linked;
    Dl_info info;
    SDL_GetVersion(&linked);
    printf("SDL %d.%d.%d (built against %d.%d.%d)", linked.major, linked.minor, linked.patch, SDL_MAJOR_VERSION,
           SDL_MINOR_VERSION, SDL_PATCHLEVEL);
    memset(&info, 0, sizeof(info));
    if (dladdr((void*)SDL_Init, &info) && info.dli_fname) printf(" from %s", info.dli_fname);
    printf("; video driver %s\n", SDL_GetCurrentVideoDriver() ? SDL_GetCurrentVideoDriver() : "(none)");
}

int main(int argc, char** argv) {
    int use_gl = -1, i, w = 0, h = 0, dw = 0, dh = 0;
    double secs = 30;
    const char* check = NULL;
    SDL_Window* win;
    SDL_Renderer* ren = NULL;
    SDL_GLContext ctx = NULL;
    ovz_rect r[OVZ_GAME_RECTS_MAX];
    uint32_t frame = 0, frames_this_second = 0;
    Uint32 start, last;
    struct sigaction sa;

    for (i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--renderer")) {
            use_gl = 0;
        } else if (!strcmp(argv[i], "--gl")) {
            use_gl = 1;
        } else if (!strcmp(argv[i], "--secs") && i + 1 < argc) {
            if (!ovz_parse_double(argv[++i], &secs) || secs <= 0) {
                usage();
                return 2;
            }
        } else if (!strcmp(argv[i], "--check") && i + 1 < argc) {
            check = argv[++i];
            if (!ovz_check_find(check)) {
                usage();
                return 2;
            }
        } else {
            usage();
            return 2;
        }
    }
    if (use_gl < 0) {
        usage();
        return 2;
    }
    if (!check) check = use_gl ? "Z5" : "Z3";
    memset(&sa, 0, sizeof(sa));
    sa.sa_handler = on_signal;
    sigaction(SIGINT, &sa, NULL);
    sigaction(SIGTERM, &sa, NULL);
    ovz_check_banner(stdout, check);

    if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_EVENTS) != 0) {
        fprintf(stderr, "ovz-sdl: SDL_Init: %s\n", SDL_GetError());
        return 1;
    }
    print_sdl();
    if (use_gl) {
        SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_ES);
        SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 2);
        SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 0);
    }
    win = SDL_CreateWindow("ovz-sdl", SDL_WINDOWPOS_UNDEFINED, SDL_WINDOWPOS_UNDEFINED, 0, 0,
                           SDL_WINDOW_FULLSCREEN_DESKTOP | (use_gl ? SDL_WINDOW_OPENGL : 0));
    if (!win) {
        fprintf(stderr, "ovz-sdl: SDL_CreateWindow: %s\n", SDL_GetError());
        SDL_Quit();
        return 1;
    }
    if (use_gl) {
        ctx = SDL_GL_CreateContext(win);
        if (!ctx) {
            fprintf(stderr, "ovz-sdl: SDL_GL_CreateContext: %s\n", SDL_GetError());
            SDL_DestroyWindow(win);
            SDL_Quit();
            return 1;
        }
        SDL_GL_SetSwapInterval(1);
        SDL_GL_GetDrawableSize(win, &dw, &dh);
        printf("GL: %s, %s\n", (const char*)glGetString(GL_RENDERER), (const char*)glGetString(GL_VERSION));
    } else {
        ren = SDL_CreateRenderer(win, -1, SDL_RENDERER_ACCELERATED | SDL_RENDERER_PRESENTVSYNC);
        if (!ren) {
            fprintf(stderr, "ovz-sdl: SDL_CreateRenderer: %s\n", SDL_GetError());
            SDL_DestroyWindow(win);
            SDL_Quit();
            return 1;
        }
        SDL_GetRendererOutputSize(ren, &dw, &dh);
    }
    SDL_GetWindowSize(win, &w, &h);
    printf("window %dx%d, drawable %dx%d: %s\n", w, h, dw, dh,
           dw >= dh ? "landscape (as the rotation contract gives every game)" : "portrait");
    printf("look: the arrow points up and the corners are red top left, green top right, blue bottom left, "
           "white bottom right; nothing is drawn sideways\n");
    fflush(stdout);

    start = last = SDL_GetTicks();
    while (!g_stop && (double)(SDL_GetTicks() - start) < secs * 1000.0) {
        SDL_Event ev;
        int n, k;
        while (SDL_PollEvent(&ev)) {
            if (ev.type == SDL_QUIT) g_stop = 1;
            if (ev.type == SDL_KEYDOWN && ev.key.keysym.sym == SDLK_ESCAPE) g_stop = 1;
        }
        n = ovz_game_rects((uint32_t)dw, (uint32_t)dh, frame, 0, r, OVZ_GAME_RECTS_MAX);
        if (n > OVZ_GAME_RECTS_MAX) n = OVZ_GAME_RECTS_MAX;
        if (use_gl) {
            glViewport(0, 0, dw, dh);
            glEnable(GL_SCISSOR_TEST);
            for (k = 0; k < n; k++) {
                glScissor(r[k].x, dh - (r[k].y + r[k].h), r[k].w, r[k].h);
                glClearColor((GLfloat)((r[k].argb >> 16) & 0xff) / 255.0f, (GLfloat)((r[k].argb >> 8) & 0xff) / 255.0f,
                             (GLfloat)(r[k].argb & 0xff) / 255.0f, 1.0f);
                glClear(GL_COLOR_BUFFER_BIT);
            }
            glDisable(GL_SCISSOR_TEST);
            SDL_GL_SwapWindow(win);
        } else {
            for (k = 0; k < n; k++) {
                SDL_Rect rect;
                rect.x = r[k].x;
                rect.y = r[k].y;
                rect.w = r[k].w;
                rect.h = r[k].h;
                SDL_SetRenderDrawColor(ren, (Uint8)(r[k].argb >> 16), (Uint8)(r[k].argb >> 8), (Uint8)r[k].argb, 255);
                SDL_RenderFillRect(ren, &rect);
            }
            SDL_RenderPresent(ren);
        }
        frame++;
        frames_this_second++;
        if (SDL_GetTicks() - last >= 1000) {
            Uint32 now = SDL_GetTicks();
            printf("t=%.0f s fps=%.1f\n", (double)(now - start) / 1000.0,
                   (double)frames_this_second * 1000.0 / (double)(now - last));
            fflush(stdout);
            frames_this_second = 0;
            last = now;
        }
    }
    printf("\nframes %u in %.1f s\n", frame, (double)(SDL_GetTicks() - start) / 1000.0);
    ovz_check_banner(stdout, check);
    printf("result: recorded; the picture and the fps are yours to judge (with ovz-sample engine for the GPU "
           "time)\n");
    if (ctx) SDL_GL_DeleteContext(ctx);
    if (ren) SDL_DestroyRenderer(ren);
    SDL_DestroyWindow(win);
    SDL_Quit();
    return 0;
}
