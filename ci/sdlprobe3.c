#include <SDL3/SDL.h>
#include <stdio.h>
int main(void) {
    int v = SDL_GetVersion(), kms = 0;
    printf("SDL %d.%d.%d, video:", SDL_VERSIONNUM_MAJOR(v), SDL_VERSIONNUM_MINOR(v), SDL_VERSIONNUM_MICRO(v));
    for (int i = 0; i < SDL_GetNumVideoDrivers(); ++i) { printf(" %s", SDL_GetVideoDriver(i)); kms |= !SDL_strcasecmp(SDL_GetVideoDriver(i), "kmsdrm"); }
    SDL_SetHint(SDL_HINT_VIDEO_DRIVER, "kmsdrm"); bool k = SDL_Init(SDL_INIT_VIDEO);
    printf("\nkmsdrm here: %s\n", k ? "started" : SDL_GetError());
    SDL_SetHint(SDL_HINT_VIDEO_DRIVER, "dummy"); bool d = SDL_Init(SDL_INIT_VIDEO | SDL_INIT_GAMEPAD);
    printf("dummy, pads: %s\n", d ? "started" : SDL_GetError());
    SDL_Quit(); return kms && d ? 0 : 1;
}
