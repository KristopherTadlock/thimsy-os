/* Temporary CI probe (removed before merge): SDL's Vulkan surface on KMSDRM, and the OpenGL ES
   window after it. probe [frames] ; the environment picks the case. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <dlfcn.h>
#include <fcntl.h>
#include <unistd.h>
#include <xf86drm.h>
#include <xf86drmMode.h>
#ifdef USE_SDL3
#include <SDL3/SDL.h>
#include <SDL3/SDL_vulkan.h>
#else
#include <SDL2/SDL.h>
#include <SDL2/SDL_vulkan.h>
#endif
#define VK_NO_PROTOTYPES
#include <vulkan/vulkan.h>
#define SAY(...) (printf(__VA_ARGS__), printf("\n"), fflush(stdout))
#define F(n) PFN_##n n = (PFN_##n)gipa(inst, #n)
#define CK(e) do { VkResult r_ = (e); if (r_ != VK_SUCCESS && r_ != VK_SUBOPTIMAL_KHR) { SAY("VK FAIL %s = %d", #e, r_); return 1; } } while (0)

static SDL_Window *window(const char *t, int w, int h, unsigned long long flags)
{
#ifdef USE_SDL3
    return SDL_CreateWindow(t, w, h, flags);
#else
    return SDL_CreateWindow(t, 0, 0, w, h, (Uint32)flags);
#endif
}

#include "pic.h"

/* What a late program destroys after its window. */
static struct { VkDevice dev; VkSwapchainKHR sc; VkSemaphore sa, sr; VkFence fe; VkCommandPool pool; } g;
static void finish(VkInstance inst, PFN_vkGetInstanceProcAddr gipa)
{
    F(vkDeviceWaitIdle); F(vkDestroySwapchainKHR); F(vkDestroyDevice); F(vkDestroySemaphore); F(vkDestroyFence); F(vkDestroyCommandPool);
    vkDeviceWaitIdle(g.dev); vkDestroySwapchainKHR(g.dev, g.sc, 0); vkDestroySemaphore(g.dev, g.sa, 0); vkDestroySemaphore(g.dev, g.sr, 0);
    vkDestroyFence(g.dev, g.fe, 0); vkDestroyCommandPool(g.dev, g.pool, 0); vkDestroyDevice(g.dev, 0);
}

static int present(VkInstance inst, PFN_vkGetInstanceProcAddr gipa, VkSurfaceKHR surf, int frames)
{
    F(vkEnumeratePhysicalDevices); F(vkGetPhysicalDeviceSurfaceSupportKHR); F(vkGetPhysicalDeviceSurfaceCapabilitiesKHR);
    F(vkGetPhysicalDeviceSurfaceFormatsKHR); F(vkCreateDevice); F(vkGetDeviceQueue); F(vkCreateSwapchainKHR);
    F(vkGetSwapchainImagesKHR); F(vkCreateCommandPool); F(vkAllocateCommandBuffers); F(vkBeginCommandBuffer);
    F(vkEndCommandBuffer); F(vkCmdPipelineBarrier); F(vkAcquireNextImageKHR); F(vkQueueSubmit);
    F(vkQueuePresentKHR); F(vkQueueWaitIdle);
    F(vkCreateSemaphore); F(vkCreateBuffer); F(vkGetBufferMemoryRequirements); F(vkAllocateMemory); F(vkBindBufferMemory); F(vkMapMemory); F(vkCmdCopyBufferToImage); F(vkDestroyBuffer); F(vkFreeMemory); F(vkDeviceWaitIdle); F(vkCreateFence); F(vkWaitForFences); F(vkResetFences); F(vkResetCommandBuffer);
    VkPhysicalDevice gpu; uint32_t one = 1, nf = 16, ni = 8; VkBool32 ok = 0;
    VkSurfaceCapabilitiesKHR caps; VkSurfaceFormatKHR fmt[16]; VkDevice dev; VkQueue q; VkSwapchainKHR sc;
    VkImage img[8]; VkCommandPool pool; VkCommandBuffer cb; VkSemaphore sa, sr; VkFence fe; float prio = 1; int i;
    const char *ext[] = { "VK_KHR_swapchain" };
    { VkResult r = vkEnumeratePhysicalDevices(inst, &one, &gpu); if (r != VK_SUCCESS && r != VK_INCOMPLETE) return 1; }
    CK(vkGetPhysicalDeviceSurfaceSupportKHR(gpu, 0, surf, &ok)); if (!ok) { SAY("no surface support"); return 1; }
    CK(vkGetPhysicalDeviceSurfaceCapabilitiesKHR(gpu, surf, &caps));
    SAY("surface %ux%u, transform %u, min images %u", caps.currentExtent.width, caps.currentExtent.height, caps.currentTransform, caps.minImageCount);
    vkGetPhysicalDeviceSurfaceFormatsKHR(gpu, surf, &nf, fmt);
    { uint32_t k = 0; while (k < nf && fmt[k].format != VK_FORMAT_B8G8R8A8_UNORM && fmt[k].format != VK_FORMAT_B8G8R8A8_SRGB) k++; if (k == nf) { SAY("no BGRA surface"); return 1; } fmt[0] = fmt[k]; }
    VkDeviceQueueCreateInfo qi = { VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, 0, 0, 0, 1, &prio };
    VkDeviceCreateInfo di = { VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, 0, 0, 1, &qi, 0, 0, 1, ext, 0 };
    SAY("%s", "next: vkCreateDevice"); CK(vkCreateDevice(gpu, &di, 0, &dev)); vkGetDeviceQueue(dev, 0, 0, &q);
    VkSwapchainCreateInfoKHR si = { VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR };
    si.surface = surf; si.minImageCount = caps.minImageCount < 3 ? 3 : caps.minImageCount; si.imageFormat = fmt[0].format; si.imageColorSpace = fmt[0].colorSpace;
    si.imageExtent = caps.currentExtent; si.imageArrayLayers = 1; si.imageUsage = VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    si.preTransform = VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR; si.compositeAlpha = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR;
    si.presentMode = VK_PRESENT_MODE_FIFO_KHR; si.clipped = 1;
    SAY("%s", "next: vkCreateSwapchainKHR"); CK(vkCreateSwapchainKHR(dev, &si, 0, &sc));
    vkGetSwapchainImagesKHR(dev, sc, &ni, img); SAY("swapchain: %u images, format %d", ni, si.imageFormat);
    VkCommandPoolCreateInfo pi = { VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO, 0, VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT, 0 };
    CK(vkCreateCommandPool(dev, &pi, 0, &pool));
    VkCommandBufferAllocateInfo ai = { VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, 0, pool, VK_COMMAND_BUFFER_LEVEL_PRIMARY, 1 };
    CK(vkAllocateCommandBuffers(dev, &ai, &cb));
    VkSemaphoreCreateInfo sci = { VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO }; VkFenceCreateInfo fci = { VK_STRUCTURE_TYPE_FENCE_CREATE_INFO };
    vkCreateSemaphore(dev, &sci, 0, &sa); vkCreateSemaphore(dev, &sci, 0, &sr); vkCreateFence(dev, &fci, 0, &fe);
    const int pw = caps.currentExtent.width, ph = caps.currentExtent.height; VkBuffer buf; VkDeviceMemory mem; VkMemoryRequirements mr; void *map; uint32_t *px;
    VkBufferCreateInfo bci = { VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, 0, 0, (VkDeviceSize)pw * ph * 8, VK_BUFFER_USAGE_TRANSFER_SRC_BIT, VK_SHARING_MODE_EXCLUSIVE };
    CK(vkCreateBuffer(dev, &bci, 0, &buf)); vkGetBufferMemoryRequirements(dev, buf, &mr);
    VkMemoryAllocateInfo mai = { VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, 0, mr.size, 0 }; /* lavapipe's one type */
    CK(vkAllocateMemory(dev, &mai, 0, &mem)); CK(vkBindBufferMemory(dev, buf, mem, 0)); CK(vkMapMemory(dev, mem, 0, VK_WHOLE_SIZE, 0, &map)); px = map;
    for (i = 0; i < pw * ph * 2; i++) px[i] = 0xff000000u | picture(i % pw, (i / pw) % ph, pw, ph, i / (pw * ph));
    Uint64 t0 = SDL_GetTicks();
    for (i = 0; i < frames; i++) {
        uint32_t ix;
        VkImageSubresourceRange rg = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
        VkCommandBufferBeginInfo bi = { VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO };
        VkPipelineStageFlags st = VK_PIPELINE_STAGE_TRANSFER_BIT;
        CK(vkAcquireNextImageKHR(dev, sc, 3000000000ull, sa, 0, &ix));
        vkResetCommandBuffer(cb, 0); vkBeginCommandBuffer(cb, &bi);
        VkImageMemoryBarrier b = { VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, 0, 0, VK_ACCESS_TRANSFER_WRITE_BIT, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_QUEUE_FAMILY_IGNORED, VK_QUEUE_FAMILY_IGNORED, img[ix], rg };
        vkCmdPipelineBarrier(cb, st, st, 0, 0, 0, 0, 0, 1, &b);
        VkBufferImageCopy bc = { (VkDeviceSize)pw * ph * 4 * (i & 1), 0, 0, { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 }, { 0, 0, 0 }, { pw, ph, 1 } };
        vkCmdCopyBufferToImage(cb, buf, img[ix], VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &bc);
        b.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT; b.dstAccessMask = 0; b.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL; b.newLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
        vkCmdPipelineBarrier(cb, st, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, 0, 0, 0, 0, 0, 1, &b);
        vkEndCommandBuffer(cb);
        VkSubmitInfo s = { VK_STRUCTURE_TYPE_SUBMIT_INFO, 0, 1, &sa, &st, 1, &cb, 1, &sr };
        CK(vkQueueSubmit(q, 1, &s, fe));
        VkPresentInfoKHR p = { VK_STRUCTURE_TYPE_PRESENT_INFO_KHR, 0, 1, &sr, 1, &sc, &ix, 0 };
        CK(vkQueuePresentKHR(q, &p));
        CK(vkWaitForFences(dev, 1, &fe, 1, 3000000000ull)); vkResetFences(dev, 1, &fe);
    }
    SAY("presented %d Vulkan frames in %d ms", frames, (int)(SDL_GetTicks() - t0));
    if (getenv("PROBE_STATE")) { fflush(stdout); system("grep -h -E 'crtc=|fb=[1-9]|size=|src-pos|crtc-pos|allocated by|mode:' /sys/kernel/debug/dri/*/state | head -20"); }
    if (!getenv("PROBE_NOPIC")) { usleep(400000); shows("vulkan", pw, ph, (frames - 1) & 1); }
    vkDeviceWaitIdle(dev); vkDestroyBuffer(dev, buf, 0); vkFreeMemory(dev, mem, 0);
    g.dev = dev; g.sc = sc; g.sa = sa; g.sr = sr; g.fe = fe; g.pool = pool;
    /* Every queued picture shown: one that fails because its swapchain goes makes Mesa set the mode again. */
    if (getenv("PROBE_SETTLE") && !getenv("PROBE_LATE")) usleep(300000);
    if (!getenv("PROBE_LATE")) finish(inst, gipa);
    return 0;
}

static VkInstance instance(PFN_vkGetInstanceProcAddr gipa, SDL_Window *w)
{
    PFN_vkCreateInstance vkCreateInstance = (PFN_vkCreateInstance)gipa(0, "vkCreateInstance");
    VkInstance inst = 0; const char *names[16]; Uint32 n = 16, i; VkResult r;
#ifdef USE_SDL3
    const char *const *l = SDL_Vulkan_GetInstanceExtensions(&n); (void)w;
    for (i = 0; l && i < n; i++) names[i] = l[i];
#else
    if (!SDL_Vulkan_GetInstanceExtensions(w, &n, names)) n = 0;
#endif
    for (i = 0; i < n; i++) SAY("extension %s", names[i]);
    VkApplicationInfo a = { VK_STRUCTURE_TYPE_APPLICATION_INFO, 0, "probe", 1, "probe", 1, VK_API_VERSION_1_1 };
    VkInstanceCreateInfo ci = { VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO, 0, 0, &a, 0, 0, n, names };
    if (getenv("PROBE_KHR_ONLY")) ci.enabledExtensionCount = 2;
    r = vkCreateInstance(&ci, 0, &inst);
    if (r) SAY("vkCreateInstance = %d", r);
    return r ? 0 : inst;
}

static int surface(SDL_Window *w, VkInstance inst, VkSurfaceKHR *s)
{
#ifdef USE_SDL3
    return SDL_Vulkan_CreateSurface(w, inst, NULL, s);
#else
    return SDL_Vulkan_CreateSurface(w, inst, s) == SDL_TRUE;
#endif
}

static int g_w = 640, g_h = 480;
static int gles(int frames);

static int vulkan(int frames, int ww, int wh)
{
    SDL_Window *w = window("vk", ww, wh, SDL_WINDOW_VULKAN); VkInstance inst; VkSurfaceKHR s = 0; int rc = 1, x = 0, y = 0;
    if (!w) { SAY("NO VULKAN WINDOW: %s", SDL_GetError()); return 2; }
    PFN_vkGetInstanceProcAddr gipa = (PFN_vkGetInstanceProcAddr)SDL_Vulkan_GetVkGetInstanceProcAddr();
    inst = instance(gipa, w);
    if (inst) {
        F(vkDestroySurfaceKHR); F(vkDestroyInstance);
        SDL_ClearError();
        if (surface(w, inst, &s)) {
            SDL_GetWindowSize(w, &x, &y); SAY("VULKAN SURFACE, window %dx%d", x, y);
            rc = present(inst, gipa, s, frames); if (!getenv("PROBE_LATE")) vkDestroySurfaceKHR(inst, s, 0);
            if (!rc && getenv("PROBE_TWICE")) {
                s = 0; SAY("second surface, same instance");
                if (surface(w, inst, &s)) { rc = present(inst, gipa, s, frames); vkDestroySurfaceKHR(inst, s, 0); }
                else { SAY("NO SECOND SURFACE: %s", SDL_GetError()); rc = 1; }
                SDL_DestroyWindow(w); w = window("vk2", ww, wh, SDL_WINDOW_VULKAN); s = 0; SAY("second window, same instance");
                if (w && surface(w, inst, &s)) { rc |= present(inst, gipa, s, frames); vkDestroySurfaceKHR(inst, s, 0); }
                else { SAY("NO THIRD SURFACE: %s", SDL_GetError()); rc = 1; }
                /* an OpenGL ES window while the instance, and its event thread, live */
                if (w) SDL_DestroyWindow(w);
                w = NULL; rc |= gles(20);
            }
            if (!rc && getenv("PROBE_LATE")) {
                if (getenv("PROBE_LATE")[0] == 'q') SDL_Quit(); else SDL_DestroyWindow(w);
                w = NULL; SAY("window gone, the swapchain alive"); usleep(100000);
                finish(inst, gipa); vkDestroySurfaceKHR(inst, s, 0); SAY("swapchain gone");
            }
        } else SAY("NO VULKAN SURFACE: %s", SDL_GetError());
        vkDestroyInstance(inst, 0); SAY("instance gone");
    }
    if (w) SDL_DestroyWindow(w);
    return rc;
}

static int gles(int frames)
{
    SDL_Window *w = window("gl", g_w, g_h, SDL_WINDOW_OPENGL); SDL_Renderer *r; int i;
    if (!w) { SAY("NO GLES WINDOW: %s", SDL_GetError()); return 1; }
#ifdef USE_SDL3
    r = SDL_CreateRenderer(w, "opengles2");
#else
    SDL_SetHint(SDL_HINT_RENDER_DRIVER, "opengles2"); r = SDL_CreateRenderer(w, -1, SDL_RENDERER_ACCELERATED);
#endif
    if (!r) { SAY("NO GLES RENDERER: %s", SDL_GetError()); return 1; }
    {
        SDL_Texture *t = SDL_CreateTexture(r, SDL_PIXELFORMAT_XRGB8888, SDL_TEXTUREACCESS_STREAMING, g_w, g_h); uint32_t *px = malloc(g_w * g_h * 4);
        for (i = 0; i < g_w * g_h; i++) px[i] = 0xff000000u | picture(i % g_w, i / g_w, g_w, g_h, 0);
        SDL_UpdateTexture(t, NULL, px, g_w * 4); free(px);
#ifdef USE_SDL3
        SDL_SetTextureScaleMode(t, SDL_SCALEMODE_NEAREST);
        for (i = 0; i < frames; i++) { SDL_RenderClear(r); SDL_RenderTexture(r, t, NULL, NULL); SDL_RenderPresent(r); }
#else
        for (i = 0; i < frames; i++) { SDL_RenderClear(r); SDL_RenderCopy(r, t, NULL, NULL); SDL_RenderPresent(r); }
#endif
        if (!getenv("PROBE_NOPIC")) { usleep(200000); shows("gles", g_w, g_h, 0); }
    }
    SAY("presented %d GLES frames", frames);
    SDL_DestroyRenderer(r); SDL_DestroyWindow(w); return 0;
}

/* One instance for every window: a, b and c are Vulkan windows of three sizes, g an OpenGL ES one. */
static int one_instance(const char *order, int frames)
{
    SDL_Window *w = window("vk", g_w, g_h, SDL_WINDOW_VULKAN); PFN_vkGetInstanceProcAddr gipa; VkInstance inst; int rc = 0;
    if (!w) { SAY("NO VULKAN WINDOW: %s", SDL_GetError()); return 1; }
    gipa = (PFN_vkGetInstanceProcAddr)SDL_Vulkan_GetVkGetInstanceProcAddr(); inst = instance(gipa, w); SDL_DestroyWindow(w);
    if (!inst) return 1;
    F(vkDestroySurfaceKHR); F(vkDestroyInstance);
    for (; *order; order++) {
        VkSurfaceKHR s = 0; int x = g_w, y = g_h;
        if (*order == 'g') { rc |= gles(20); continue; }
        w = window("vk", x, y, SDL_WINDOW_VULKAN);
        if (w && surface(w, inst, &s)) { int r = present(inst, gipa, s, frames); SAY("window %c: %d", *order, r); rc |= r; vkDestroySurfaceKHR(inst, s, 0); }
        else { SAY("NO SURFACE for %c: %s", *order, SDL_GetError()); rc = 1; }
        if (w) SDL_DestroyWindow(w);
    }
    vkDestroyInstance(inst, 0);
    return rc;
}

#ifdef USE_SDL3
#define HIDE() SDL_HideCursor()
#else
#define HIDE() SDL_ShowCursor(SDL_DISABLE)
#endif
int main(int argc, char **argv)
{
    int frames = argc > 1 ? atoi(argv[1]) : 30, vk = 0, gl = 0, ww, wh; const char *c = getenv("PROBE_ORDER"); const char *sz = getenv("PROBE_SIZE");
    if (sz) sscanf(sz, "%dx%d", &g_w, &g_h);
    ww = g_w; wh = g_h;
#ifdef USE_SDL3
    if (!SDL_Init(SDL_INIT_VIDEO)) { SAY("NO VIDEO: %s", SDL_GetError()); return 9; }
#else
    if (SDL_Init(SDL_INIT_VIDEO)) { SAY("NO VIDEO: %s", SDL_GetError()); return 9; }
#endif
    SAY("video driver %s", SDL_GetCurrentVideoDriver());
#ifdef USE_SDL3
    SDL_HideCursor();
#else
    SDL_ShowCursor(SDL_DISABLE);
#endif
    if (getenv("PROBE_LATE") || getenv("PROBE_ONE")) dlopen("libvulkan.so.1", RTLD_NOW); /* SDL_Quit unloads its own */
    if (getenv("PROBE_TWICE") || getenv("PROBE_ONE")) { /* the instance outlives a window: SDL's docs want a reference of our own */
#ifdef USE_SDL3
        if (!SDL_Vulkan_LoadLibrary(NULL)) SAY("no loader: %s", SDL_GetError());
#else
        if (SDL_Vulkan_LoadLibrary(NULL)) SAY("no loader: %s", SDL_GetError());
#endif
    }
    if (getenv("PROBE_ONE")) { vk = one_instance(getenv("PROBE_ONE"), frames); c = ""; }
    for (c = c ? c : "vg"; *c; c++) { if (*c == 'v') { vk |= vulkan(frames, ww, wh); if (getenv("PROBE_LATE") && getenv("PROBE_LATE")[0] == 'q') { SDL_Init(SDL_INIT_VIDEO); HIDE(); } } else gl |= gles(frames); }
    SDL_Quit(); vk |= g_bad_mode; SAY("RESULT vulkan=%d gles=%d", vk, gl); return gl ? 5 : vk;
}
