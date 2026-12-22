#include <vulkan/vulkan.h>
#include <stdio.h>
#include <string.h>
int main(void) {
    uint32_t v = 0, n = 0, i; vkEnumerateInstanceVersion(&v);
    printf("loader: Vulkan %u.%u.%u\n", VK_VERSION_MAJOR(v), VK_VERSION_MINOR(v), VK_VERSION_PATCH(v));
    VkExtensionProperties e[64]; n = 64; VkResult r = vkEnumerateInstanceExtensionProperties(NULL, &n, e); int disp = 0;
    printf("instance extensions (%d, from the drivers): ", r); for (i = 0; i < n; ++i) { printf("%s ", e[i].extensionName); disp |= !strcmp(e[i].extensionName, "VK_KHR_display"); }
    VkInstanceCreateInfo c = {VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO}; VkInstance in = VK_NULL_HANDLE;
    r = vkCreateInstance(&c, NULL, &in); printf("\nvkCreateInstance: %d\n", r); if (r) return 1;
    n = 0; r = vkEnumeratePhysicalDevices(in, &n, NULL); printf("vkEnumeratePhysicalDevices: %d, %u devices\n", r, n);
    vkDestroyInstance(in, NULL); return disp ? 0 : 1;
}
