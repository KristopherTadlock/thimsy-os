#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES3/gl3.h>
#include <stdio.h>
int main(void) {
    PFNEGLGETPLATFORMDISPLAYEXTPROC gpd = (PFNEGLGETPLATFORMDISPLAYEXTPROC)eglGetProcAddress("eglGetPlatformDisplayEXT");
    EGLDisplay d = gpd(EGL_PLATFORM_SURFACELESS_MESA, EGL_DEFAULT_DISPLAY, NULL); EGLint a = 0, b = 0, n = 0;
    if (!eglInitialize(d, &a, &b)) { printf("eglInitialize: 0x%x\n", eglGetError()); return 1; }
    printf("EGL %d.%d, %s\n", a, b, eglQueryString(d, EGL_VERSION)); eglBindAPI(EGL_OPENGL_ES_API);
    const EGLint ca[] = {EGL_RENDERABLE_TYPE, EGL_OPENGL_ES3_BIT, EGL_SURFACE_TYPE, EGL_PBUFFER_BIT, EGL_NONE}, xa[] = {EGL_CONTEXT_CLIENT_VERSION, 3, EGL_NONE};
    EGLConfig c; eglChooseConfig(d, ca, &c, 1, &n); if (!n) { printf("no config\n"); return 1; }
    EGLContext x = eglCreateContext(d, c, EGL_NO_CONTEXT, xa);
    if (!eglMakeCurrent(d, EGL_NO_SURFACE, EGL_NO_SURFACE, x)) { printf("eglMakeCurrent: 0x%x\n", eglGetError()); return 1; }
    printf("%s | %s\n", (const char *)glGetString(GL_RENDERER), (const char *)glGetString(GL_VERSION)); return 0;
}
