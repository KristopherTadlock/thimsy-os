/* SCRATCH: does this SDL see a pad that joins and leaves after SDL_Init? Run as root with /dev/uinput.
 * NODE=1 as argv[1]: the new pad's /dev/input node is unlinked (what thimsy-padd does to a pad it hides). */
#include <SDL.h>
#include <dirent.h>
#include <fcntl.h>
#include <linux/uinput.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>
#if SDL_MAJOR_VERSION >= 3
#define ADDED SDL_EVENT_JOYSTICK_ADDED
#define REMOVED SDL_EVENT_JOYSTICK_REMOVED
#define PADNAME(w) SDL_GetJoystickNameForID(w)
#define OK(x) (x)
#else
#define ADDED SDL_JOYDEVICEADDED
#define REMOVED SDL_JOYDEVICEREMOVED
#define PADNAME(w) SDL_JoystickNameForIndex(w)
#define OK(x) ((x) == 0)
#endif
static char node[300];
static int pad(const char *name)
{
    int fd = open("/dev/uinput", O_RDWR | O_NONBLOCK);
    if (fd < 0) { perror("/dev/uinput"); exit(2); }
    struct uinput_setup s = {0};
    struct uinput_abs_setup a = {0};
    ioctl(fd, UI_SET_EVBIT, EV_KEY); ioctl(fd, UI_SET_EVBIT, EV_ABS);
    for (int b = BTN_SOUTH; b <= BTN_THUMBR; b++) ioctl(fd, UI_SET_KEYBIT, b);
    for (int c = ABS_X; c <= ABS_RZ; c++) {
        ioctl(fd, UI_SET_ABSBIT, c);
        a.code = c; a.absinfo.minimum = -32768; a.absinfo.maximum = 32767;
        ioctl(fd, UI_ABS_SETUP, &a);
    }
    s.id.bustype = BUS_VIRTUAL; s.id.vendor = 0x1209; s.id.product = 0x7470;
    snprintf(s.name, sizeof s.name, "%s", name);
    if (ioctl(fd, UI_DEV_SETUP, &s) || ioctl(fd, UI_DEV_CREATE)) { perror("uinput"); exit(2); }
    char sys[64] = "", dir[200];
    ioctl(fd, UI_GET_SYSNAME(sizeof sys), sys);
    snprintf(dir, sizeof dir, "/sys/devices/virtual/input/%s", sys);
    DIR *d = opendir(dir);
    for (struct dirent *e; d && (e = readdir(d));)
        if (!strncmp(e->d_name, "event", 5)) snprintf(node, sizeof node, "/dev/input/%s", e->d_name);
    if (d) closedir(d);
    return fd;
}
static int hear(int ms, const char *what)
{
    int added = 0, removed = 0;
    for (int t = 0; t < ms; t += 20) {
        SDL_Event e;
#if SDL_MAJOR_VERSION >= 3
        while (SDL_PollEvent(&e)) {
#else
        while (SDL_PollEvent(&e)) {
#endif
            if (e.type == ADDED) { added++; printf("    added: %s\n", PADNAME(e.jdevice.which)); }
            if (e.type == REMOVED) removed++;
        }
        SDL_Delay(20);
    }
    printf("  %s: %d added, %d removed\n", what, added, removed);
    return added * 10 + removed;
}
int main(int argc, char **argv)
{
    int unlinked = argc > 1;
    int first = pad("Thimsy test pad 1");
    SDL_Delay(500);
    SDL_SetHint("SDL_JOYSTICK_ALLOW_BACKGROUND_EVENTS", "1");
    if (!OK(SDL_Init(SDL_INIT_JOYSTICK | SDL_INIT_VIDEO))) { printf("SDL_Init: %s\n", SDL_GetError()); return 2; }
    int a = hear(1000, "at the start");
    int second = pad("Thimsy test pad 2");
    int b = hear(4000, "a second pad joins");
    int c;
    if (unlinked) {
        if (unlink(node)) perror(node);
        c = hear(4000, "its node is unlinked");
    } else {
        ioctl(second, UI_DEV_DESTROY);
        c = hear(4000, "it leaves");
    }
    SDL_Quit();
    close(second); close(first);
    int ok = a / 10 >= 1 && b == 10 && c == 1;
    printf("  RESULT %s\n", ok ? "heard" : "NOT heard");
    return !ok;
}
