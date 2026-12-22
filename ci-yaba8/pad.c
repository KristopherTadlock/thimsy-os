/* pad NAME PHYS: a uinput Xbox 360 pad with that phys; stdin lines "d CODE" "u CODE" "q". */
#include <fcntl.h>
#include <linux/uinput.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>
static int fd;
static void ev(int t, int c, int v) { struct input_event e; memset(&e,0,sizeof e); e.type=t; e.code=c; e.value=v; if (write(fd,&e,sizeof e)<0) perror("write"); }
int main(int argc, char** argv) {
  if (argc < 3) return 2;
  fd = open("/dev/uinput", O_WRONLY | O_NONBLOCK);
  if (fd < 0) { perror("uinput"); return 1; }
  ioctl(fd, UI_SET_EVBIT, EV_KEY); ioctl(fd, UI_SET_EVBIT, EV_ABS);
  int keys[] = {304,305,307,308,310,311,314,315,316,317,318};
  for (unsigned i=0;i<sizeof keys/sizeof *keys;i++) ioctl(fd, UI_SET_KEYBIT, keys[i]);
  int axes[] = {0,1,2,3,4,5,16,17};
  for (unsigned i=0;i<8;i++) { struct uinput_abs_setup a; memset(&a,0,sizeof a); a.code=axes[i];
    a.absinfo.minimum = axes[i]>=16?-1:(axes[i]==2||axes[i]==5)?0:-32768; a.absinfo.maximum = axes[i]>=16?1:(axes[i]==2||axes[i]==5)?255:32767;
    ioctl(fd, UI_SET_ABSBIT, axes[i]); ioctl(fd, UI_ABS_SETUP, &a); }
  ioctl(fd, UI_SET_PHYS, argv[2]);
  struct uinput_setup s; memset(&s,0,sizeof s); s.id.bustype=3; s.id.vendor=0x045e; s.id.product=0x028e; s.id.version=0x114; snprintf(s.name,sizeof s.name,"%s",argv[1]);
  if (ioctl(fd, UI_DEV_SETUP, &s) || ioctl(fd, UI_DEV_CREATE)) { perror("create"); return 1; }
  char l[64]; int c;
  while (fgets(l,sizeof l,stdin)) { if (l[0]=='q') break; if (sscanf(l+1,"%d",&c)==1) { ev(EV_KEY,c,l[0]=='d'); ev(EV_SYN,0,0); } }
  ioctl(fd, UI_DEV_DESTROY); return 0;
}
