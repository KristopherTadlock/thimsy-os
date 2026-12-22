#include <SDL2/SDL.h>
#include <stdio.h>
#include <string.h>
int main(void) {
    SDL_version v; SDL_GetVersion(&v); int kms = 0;
    printf("SDL %d.%d.%d, video:", v.major, v.minor, v.patch);
    for (int i = 0; i < SDL_GetNumVideoDrivers(); ++i) { printf(" %s", SDL_GetVideoDriver(i)); kms |= !strcasecmp(SDL_GetVideoDriver(i), "KMSDRM"); }
    printf("; audio:"); for (int i = 0; i < SDL_GetNumAudioDrivers(); ++i) printf(" %s", SDL_GetAudioDriver(i));
    printf("\nkmsdrm here: %s\n", SDL_VideoInit("KMSDRM") ? SDL_GetError() : "started");
    printf("dummy, pads: %s\n", (SDL_SetHint(SDL_HINT_VIDEODRIVER, "dummy"), SDL_Init(SDL_INIT_VIDEO | SDL_INIT_GAMECONTROLLER)) ? SDL_GetError() : "started");
    SDL_Quit(); return kms ? 0 : 1;
}
