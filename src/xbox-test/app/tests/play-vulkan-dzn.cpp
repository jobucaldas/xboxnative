// SPDX-License-Identifier: GPL-3.0-or-later
// Owned fixture: a guest EXE that runs the Vulkan startup path a Vulkan game
// takes (issue #177, milestone 2). It loads vulkan-1.dll by name,
// which Play serves from the launcher's runtime directory with the Khronos
// loader built from pinned source, creates an instance with VK_KHR_surface and
// VK_KHR_win32_surface, enumerates physical devices (Mesa's dzn, Vulkan on
// D3D12, must answer at least one), creates a win32 surface on a guest HWND the
// launcher maps to its CoreWindow, creates a device, a swap chain, a render
// pass and framebuffers, then clears each acquired image and presents it.
//
// Stages are reported so a failure names the first missing piece:
//   exit 42  a frame was presented ("PLAY-VULKAN-DZN PASS frame-presented")
//   exit 43  instance, physical device and surface worked, but vkCreateDevice
//            failed: BLOCKED with the reason, never a pass. Off-device this is
//            Wine's vkd3d, whose DXIL parser rejects the shader model dzn emits
//            (it reports SM 6.0 as its highest and dzn's meta shaders do not
//            parse); the console's D3D12 is a different implementation.
//   other    a stage before that failed.
//
// The Vulkan ABI is hand-declared: mingw-w64 ships no vulkan.h, and the fixture
// must not depend on the loader's own headers (it is a guest, not a driver).
#include <windows.h>
#include <stdint.h>

// The fixture links /nodefaultlib (no CRT), so it writes its stage lines with
// WriteFile and formats the few numbers it reports by hand. Zero-initialising
// or copying the Vulkan structs makes the compiler emit memset/memcpy, so both
// are provided here (built with -fno-builtin so these loops are not turned
// back into calls).
extern "C" void* memset(void* dest, int value, size_t count) {
    volatile unsigned char* p = static_cast<volatile unsigned char*>(dest);
    while (count--) *p++ = static_cast<unsigned char>(value);
    return dest;
}
extern "C" void* memcpy(void* dest, const void* src, size_t count) {
    volatile unsigned char* d = static_cast<volatile unsigned char*>(dest);
    const volatile unsigned char* s = static_cast<const volatile unsigned char*>(src);
    while (count--) *d++ = *s++;
    return dest;
}
static bool strEq(const char* a, const char* b) {
    while (*a && *a == *b) { ++a; ++b; }
    return *a == *b;
}
static void emit(const char* text) {
    DWORD written = 0;
    HANDLE out = GetStdHandle(STD_OUTPUT_HANDLE);
    if (out && out != INVALID_HANDLE_VALUE) WriteFile(out, text, (DWORD)lstrlenA(text), &written, nullptr);
    // The console has no stdout handle, so a stage line written only there is
    // lost and a failed run names no stage. Play routes this to the launch
    // probe log, which is the same record the verifier reads.
    OutputDebugStringA(text);
}
static char* append(char* p, const char* text) {
    while (*text) *p++ = *text++;
    return p;
}
static char* appendInt(char* p, int32_t value) {
    char digits[12]; int n = 0;
    uint32_t v = value < 0 ? (uint32_t)(-(int64_t)value) : (uint32_t)value;
    if (value < 0) *p++ = '-';
    do { digits[n++] = char('0' + v % 10u); v /= 10u; } while (v);
    while (n) *p++ = digits[--n];
    return p;
}
static char* appendUInt(char* p, uint32_t value) {
    char digits[12]; int n = 0;
    do { digits[n++] = char('0' + value % 10u); value /= 10u; } while (value);
    while (n) *p++ = digits[--n];
    return p;
}
static char* appendHex(char* p, uint32_t value) {
    static const char hex[] = "0123456789abcdef";
    *p++ = '0'; *p++ = 'x';
    bool started = false;
    for (int shift = 28; shift >= 0; shift -= 4) {
        uint32_t digit = (value >> shift) & 0xfu;
        if (digit || started || shift == 0) { *p++ = hex[digit]; started = true; }
    }
    return p;
}

extern "C" {
typedef int32_t VkResult;
typedef uint32_t VkFlags;
typedef uint64_t VkDeviceSize;
typedef struct VkInstance_T* VkInstance;
typedef struct VkPhysicalDevice_T* VkPhysicalDevice;
typedef struct VkDevice_T* VkDevice;
typedef struct VkQueue_T* VkQueue;
typedef struct VkSurfaceKHR_T* VkSurfaceKHR;
typedef struct VkSwapchainKHR_T* VkSwapchainKHR;
typedef struct VkCommandBuffer_T* VkCommandBuffer;
typedef struct VkSemaphore_T* VkSemaphore;
typedef struct VkFence_T* VkFence;
typedef struct VkImage_T* VkImage;
typedef struct VkImageView_T* VkImageView;
typedef struct VkRenderPass_T* VkRenderPass;
typedef struct VkFramebuffer_T* VkFramebuffer;
typedef struct VkCommandPool_T* VkCommandPool;
typedef struct VkAllocationCallbacks VkAllocationCallbacks;

enum { VK_SUCCESS=0, VK_TIMEOUT=2, VK_INCOMPLETE=5, VK_ERROR_INITIALIZATION_FAILED=-3, VK_ERROR_INCOMPATIBLE_DRIVER=-9, VK_SUBOPTIMAL_KHR=1000001003 };
enum {
    VK_STRUCTURE_TYPE_APPLICATION_INFO=0, VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO=1,
    VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO=2, VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO=3,
    VK_STRUCTURE_TYPE_SUBMIT_INFO=4, VK_STRUCTURE_TYPE_FENCE_CREATE_INFO=8,
    VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO=9, VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO=15,
    VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO=37, VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO=38,
    VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO=39, VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO=40,
    VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO=42, VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO=43,
    VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER=45,
    VK_STRUCTURE_TYPE_WIN32_SURFACE_CREATE_INFO_KHR=1000009000,
    VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR=1000001000,
    VK_STRUCTURE_TYPE_PRESENT_INFO_KHR=1000001003,
};
enum { VK_API_VERSION_1_0=(1u<<22)|(0u<<12)|0u };
enum { VK_QUEUE_GRAPHICS_BIT=0x1 };
enum { VK_PRESENT_MODE_IMMEDIATE_KHR=0, VK_PRESENT_MODE_MAILBOX_KHR=1, VK_PRESENT_MODE_FIFO_KHR=2, VK_PRESENT_MODE_FIFO_RELAXED_KHR=3 };
enum { VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR=0x1, VK_COMPOSITE_ALPHA_INHERIT_BIT_KHR=0x8 };
enum { VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT=0x10 };
enum { VK_SHARING_MODE_EXCLUSIVE=0 };
enum { VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR=0x1 };
enum { VK_IMAGE_LAYOUT_UNDEFINED=0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL=2,
       VK_IMAGE_LAYOUT_PRESENT_SRC_KHR=1000001002 };
enum { VK_ATTACHMENT_LOAD_OP_CLEAR=1, VK_ATTACHMENT_STORE_OP_STORE=0 };
enum { VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT=0x100 };
enum { VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT=0x400 };
enum { VK_IMAGE_ASPECT_COLOR_BIT=0x1 };
enum { VK_IMAGE_VIEW_TYPE_2D=1 };
enum { VK_COMPONENT_SWIZZLE_IDENTITY=0, VK_COMPONENT_SWIZZLE_R=1, VK_COMPONENT_SWIZZLE_G=2,
       VK_COMPONENT_SWIZZLE_B=3, VK_COMPONENT_SWIZZLE_A=4 };
enum { VK_SAMPLE_COUNT_1_BIT=1 };
enum { VK_PIPELINE_BIND_POINT_GRAPHICS=0 };
enum { VK_COMMAND_BUFFER_LEVEL_PRIMARY=0 };
enum { VK_SUBPASS_CONTENTS_INLINE=0 };

typedef struct VkApplicationInfo_ {
    int32_t sType; const void* pNext; const char* pApplicationName; uint32_t applicationVersion;
    const char* pEngineName; uint32_t engineVersion; uint32_t apiVersion;
} VkApplicationInfo;
typedef struct VkInstanceCreateInfo_ {
    int32_t sType; const void* pNext; VkFlags flags;
    const VkApplicationInfo* pApplicationInfo;
    uint32_t enabledLayerCount; const char* const* ppEnabledLayerNames;
    uint32_t enabledExtensionCount; const char* const* ppEnabledExtensionNames;
} VkInstanceCreateInfo;
// Only the prefix is read; the buffer is sized for the whole struct the driver writes.
typedef struct VkPhysicalDeviceProperties_ {
    uint32_t apiVersion, driverVersion, vendorID, deviceID; int32_t deviceType;
    char deviceName[256]; uint8_t pipelineCacheUUID[16];
    uint8_t limitsAndSparse[532];   // VkPhysicalDeviceLimits + VkSparseProperties
} VkPhysicalDeviceProperties;
typedef struct VkExtent3D_ { uint32_t width, height, depth; } VkExtent3D;
typedef struct VkQueueFamilyProperties_ {
    VkFlags queueFlags; uint32_t queueCount, timestampValidBits; VkExtent3D minImageTransferGranularity;
} VkQueueFamilyProperties;
typedef struct VkWin32SurfaceCreateInfoKHR_ {
    int32_t sType; const void* pNext; VkFlags flags; HINSTANCE hinstance; HWND hwnd;
} VkWin32SurfaceCreateInfoKHR;
typedef struct VkExtent2D_ { uint32_t width, height; } VkExtent2D;
typedef struct VkSurfaceCapabilitiesKHR_ {
    uint32_t minImageCount, maxImageCount;
    VkExtent2D currentExtent, minImageExtent, maxImageExtent;
    uint32_t maxImageArrayLayers;
    VkFlags supportedTransforms, currentTransform, supportedCompositeAlpha, supportedUsageFlags;
} VkSurfaceCapabilitiesKHR;
typedef struct VkSurfaceFormatKHR_ { int32_t format, colorSpace; } VkSurfaceFormatKHR;
typedef struct VkDeviceQueueCreateInfo_ {
    int32_t sType; const void* pNext; VkFlags flags;
    uint32_t queueFamilyIndex, queueCount; const float* pQueuePriorities;
} VkDeviceQueueCreateInfo;
typedef struct VkDeviceCreateInfo_ {
    int32_t sType; const void* pNext; VkFlags flags;
    uint32_t queueCreateInfoCount; const VkDeviceQueueCreateInfo* pQueueCreateInfos;
    uint32_t enabledLayerCount; const char* const* ppEnabledLayerNames;
    uint32_t enabledExtensionCount; const char* const* ppEnabledExtensionNames;
    const void* pEnabledFeatures;
} VkDeviceCreateInfo;
typedef struct VkSwapchainCreateInfoKHR_ {
    int32_t sType; const void* pNext; VkFlags flags; VkSurfaceKHR surface;
    uint32_t minImageCount; int32_t imageFormat, imageColorSpace; VkExtent2D imageExtent;
    uint32_t imageArrayLayers; VkFlags imageUsage; int32_t imageSharingMode;
    uint32_t queueFamilyIndexCount; const uint32_t* pQueueFamilyIndices;
    int32_t preTransform, compositeAlpha, presentMode; VkFlags clipped; VkSwapchainKHR oldSwapchain;
} VkSwapchainCreateInfoKHR;
typedef struct VkComponentMapping_ { int32_t r, g, b, a; } VkComponentMapping;
typedef struct VkImageSubresourceRange_ {
    VkFlags aspectMask; uint32_t baseMipLevel, levelCount, baseArrayLayer, layerCount;
} VkImageSubresourceRange;
typedef struct VkImageViewCreateInfo_ {
    int32_t sType; const void* pNext; VkFlags flags; VkImage image;
    int32_t viewType, format; VkComponentMapping components; VkImageSubresourceRange subresourceRange;
} VkImageViewCreateInfo;
typedef struct VkAttachmentDescription_ {
    VkFlags flags; int32_t format, samples, loadOp, storeOp, stencilLoadOp, stencilStoreOp;
    int32_t initialLayout, finalLayout;
} VkAttachmentDescription;
typedef struct VkAttachmentReference_ { uint32_t attachment; int32_t layout; } VkAttachmentReference;
typedef struct VkSubpassDescription_ {
    VkFlags flags; int32_t pipelineBindPoint;
    uint32_t inputAttachmentCount; const VkAttachmentReference* pInputAttachments;
    uint32_t colorAttachmentCount; const VkAttachmentReference* pColorAttachments;
    const VkAttachmentReference* pResolveAttachments; const VkAttachmentReference* pDepthStencilAttachment;
    uint32_t preserveAttachmentCount; const uint32_t* pPreserveAttachments;
} VkSubpassDescription;
typedef struct VkRenderPassCreateInfo_ {
    int32_t sType; const void* pNext; VkFlags flags;
    uint32_t attachmentCount; const VkAttachmentDescription* pAttachments;
    uint32_t subpassCount; const VkSubpassDescription* pSubpasses;
    uint32_t dependencyCount; const void* pDependencies;
} VkRenderPassCreateInfo;
typedef struct VkFramebufferCreateInfo_ {
    int32_t sType; const void* pNext; VkFlags flags; VkRenderPass renderPass;
    uint32_t attachmentCount; const VkImageView* pAttachments; uint32_t width, height, layers;
} VkFramebufferCreateInfo;
typedef struct VkCommandPoolCreateInfo_ {
    int32_t sType; const void* pNext; VkFlags flags; uint32_t queueFamilyIndex;
} VkCommandPoolCreateInfo;
typedef struct VkCommandBufferAllocateInfo_ {
    int32_t sType; const void* pNext; VkCommandPool commandPool; int32_t level;
    uint32_t commandBufferCount;
} VkCommandBufferAllocateInfo;
typedef struct VkCommandBufferBeginInfo_ {
    int32_t sType; const void* pNext; VkFlags flags; const void* pInheritanceInfo;
} VkCommandBufferBeginInfo;
typedef struct VkClearValue_ {
    union { struct { float r, g, b, a; } color; struct { float d; uint32_t s; } ds; };
} VkClearValue;
typedef struct VkRect2D_ { int32_t x, y; VkExtent2D extent; } VkRect2D;
typedef struct VkRenderPassBeginInfo_ {
    int32_t sType; const void* pNext; VkRenderPass renderPass; VkFramebuffer framebuffer;
    VkRect2D renderArea; uint32_t clearValueCount; const VkClearValue* pClearValues;
} VkRenderPassBeginInfo;
typedef struct VkImageMemoryBarrier_ {
    int32_t sType; const void* pNext; VkFlags srcAccessMask, dstAccessMask;
    int32_t oldLayout, newLayout; uint32_t srcQueueFamilyIndex, dstQueueFamilyIndex;
    VkImage image; VkImageSubresourceRange subresourceRange;
} VkImageMemoryBarrier;
typedef struct VkSubmitInfo_ {
    int32_t sType; const void* pNext;
    uint32_t waitSemaphoreCount; const VkSemaphore* pWaitSemaphores; const VkFlags* pWaitDstStageMask;
    uint32_t commandBufferCount; const VkCommandBuffer* pCommandBuffers;
    uint32_t signalSemaphoreCount; const VkSemaphore* pSignalSemaphores;
} VkSubmitInfo;
typedef struct VkPresentInfoKHR_ {
    int32_t sType; const void* pNext;
    uint32_t waitSemaphoreCount; const VkSemaphore* pWaitSemaphores;
    uint32_t swapchainCount; const VkSwapchainKHR* pSwapchains; const uint32_t* pImageIndices;
    VkResult* pResults;
} VkPresentInfoKHR;
typedef struct VkFenceCreateInfo_ { int32_t sType; const void* pNext; VkFlags flags; } VkFenceCreateInfo;
typedef struct VkSemaphoreCreateInfo_ { int32_t sType; const void* pNext; VkFlags flags; } VkSemaphoreCreateInfo;
typedef struct VkExtensionProperties_ { char extensionName[256]; uint32_t specVersion; } VkExtensionProperties;

typedef void* (__stdcall *PFN_vkGetInstanceProcAddr)(VkInstance, const char*);
typedef VkResult (__stdcall *PFN_vkEnumerateInstanceExtensionProperties)(const char*,uint32_t*,VkExtensionProperties*);
typedef VkResult (__stdcall *PFN_vkEnumerateDeviceExtensionProperties)(VkPhysicalDevice,const char*,uint32_t*,VkExtensionProperties*);
typedef VkResult (__stdcall *PFN_vkCreateInstance)(const VkInstanceCreateInfo*,const VkAllocationCallbacks*,VkInstance*);
typedef void (__stdcall *PFN_vkDestroyInstance)(VkInstance,const VkAllocationCallbacks*);
typedef VkResult (__stdcall *PFN_vkEnumeratePhysicalDevices)(VkInstance,uint32_t*,VkPhysicalDevice*);
typedef void (__stdcall *PFN_vkGetPhysicalDeviceProperties)(VkPhysicalDevice,VkPhysicalDeviceProperties*);
typedef void (__stdcall *PFN_vkGetPhysicalDeviceQueueFamilyProperties)(VkPhysicalDevice,uint32_t*,VkQueueFamilyProperties*);
typedef VkResult (__stdcall *PFN_vkCreateWin32SurfaceKHR)(VkInstance,const VkWin32SurfaceCreateInfoKHR*,const VkAllocationCallbacks*,VkSurfaceKHR*);
typedef void (__stdcall *PFN_vkDestroySurfaceKHR)(VkInstance,VkSurfaceKHR,const VkAllocationCallbacks*);
typedef VkResult (__stdcall *PFN_vkGetPhysicalDeviceSurfaceSupportKHR)(VkPhysicalDevice,uint32_t,VkSurfaceKHR,uint32_t*);
typedef VkResult (__stdcall *PFN_vkGetPhysicalDeviceSurfaceCapabilitiesKHR)(VkPhysicalDevice,VkSurfaceKHR,VkSurfaceCapabilitiesKHR*);
typedef VkResult (__stdcall *PFN_vkGetPhysicalDeviceSurfaceFormatsKHR)(VkPhysicalDevice,VkSurfaceKHR,uint32_t*,VkSurfaceFormatKHR*);
typedef VkResult (__stdcall *PFN_vkGetPhysicalDeviceSurfacePresentModesKHR)(VkPhysicalDevice,VkSurfaceKHR,uint32_t*,int32_t*);
typedef VkResult (__stdcall *PFN_vkCreateDevice)(VkPhysicalDevice,const VkDeviceCreateInfo*,const VkAllocationCallbacks*,VkDevice*);
typedef void (__stdcall *PFN_vkDestroyDevice)(VkDevice,const VkAllocationCallbacks*);
typedef VkResult (__stdcall *PFN_vkDeviceWaitIdle)(VkDevice);
typedef void (__stdcall *PFN_vkGetDeviceQueue)(VkDevice,uint32_t,uint32_t,VkQueue*);
typedef VkResult (__stdcall *PFN_vkCreateSwapchainKHR)(VkDevice,const VkSwapchainCreateInfoKHR*,const VkAllocationCallbacks*,VkSwapchainKHR*);
typedef void (__stdcall *PFN_vkDestroySwapchainKHR)(VkDevice,VkSwapchainKHR,const VkAllocationCallbacks*);
typedef VkResult (__stdcall *PFN_vkGetSwapchainImagesKHR)(VkDevice,VkSwapchainKHR,uint32_t*,VkImage*);
typedef VkResult (__stdcall *PFN_vkCreateImageView)(VkDevice,const VkImageViewCreateInfo*,const VkAllocationCallbacks*,VkImageView*);
typedef void (__stdcall *PFN_vkDestroyImageView)(VkDevice,VkImageView,const VkAllocationCallbacks*);
typedef VkResult (__stdcall *PFN_vkCreateRenderPass)(VkDevice,const VkRenderPassCreateInfo*,const VkAllocationCallbacks*,VkRenderPass*);
typedef void (__stdcall *PFN_vkDestroyRenderPass)(VkDevice,VkRenderPass,const VkAllocationCallbacks*);
typedef VkResult (__stdcall *PFN_vkCreateFramebuffer)(VkDevice,const VkFramebufferCreateInfo*,const VkAllocationCallbacks*,VkFramebuffer*);
typedef void (__stdcall *PFN_vkDestroyFramebuffer)(VkDevice,VkFramebuffer,const VkAllocationCallbacks*);
typedef VkResult (__stdcall *PFN_vkCreateCommandPool)(VkDevice,const VkCommandPoolCreateInfo*,const VkAllocationCallbacks*,VkCommandPool*);
typedef void (__stdcall *PFN_vkDestroyCommandPool)(VkDevice,VkCommandPool,const VkAllocationCallbacks*);
typedef VkResult (__stdcall *PFN_vkAllocateCommandBuffers)(VkDevice,const VkCommandBufferAllocateInfo*,VkCommandBuffer*);
typedef VkResult (__stdcall *PFN_vkBeginCommandBuffer)(VkCommandBuffer,const VkCommandBufferBeginInfo*);
typedef void (__stdcall *PFN_vkCmdPipelineBarrier)(VkCommandBuffer,VkFlags,VkFlags,VkFlags,uint32_t,const void*,uint32_t,const void*,uint32_t,const VkImageMemoryBarrier*);
typedef void (__stdcall *PFN_vkCmdBeginRenderPass)(VkCommandBuffer,const VkRenderPassBeginInfo*,int32_t);
typedef void (__stdcall *PFN_vkCmdEndRenderPass)(VkCommandBuffer);
typedef VkResult (__stdcall *PFN_vkEndCommandBuffer)(VkCommandBuffer);
typedef VkResult (__stdcall *PFN_vkResetCommandPool)(VkDevice,VkCommandPool,VkFlags);
typedef VkResult (__stdcall *PFN_vkQueueSubmit)(VkQueue,uint32_t,const VkSubmitInfo*,VkFence);
typedef VkResult (__stdcall *PFN_vkQueueWaitIdle)(VkQueue);
typedef VkResult (__stdcall *PFN_vkAcquireNextImageKHR)(VkDevice,VkSwapchainKHR,uint64_t,VkSemaphore,VkFence,uint32_t*);
typedef VkResult (__stdcall *PFN_vkQueuePresentKHR)(VkQueue,const VkPresentInfoKHR*);
typedef VkResult (__stdcall *PFN_vkCreateSemaphore)(VkDevice,const VkSemaphoreCreateInfo*,const VkAllocationCallbacks*,VkSemaphore*);
typedef void (__stdcall *PFN_vkDestroySemaphore)(VkDevice,VkSemaphore,const VkAllocationCallbacks*);
typedef VkResult (__stdcall *PFN_vkCreateFence)(VkDevice,const VkFenceCreateInfo*,const VkAllocationCallbacks*,VkFence*);
typedef void (__stdcall *PFN_vkDestroyFence)(VkDevice,VkFence,const VkAllocationCallbacks*);
typedef VkResult (__stdcall *PFN_vkWaitForFences)(VkDevice,uint32_t,const VkFence*,uint32_t,uint64_t);
typedef VkResult (__stdcall *PFN_vkResetFences)(VkDevice,uint32_t,const VkFence*);

static LRESULT CALLBACK wndproc(HWND h, UINT m, WPARAM w, LPARAM l) { return DefWindowProcW(h, m, w, l); }

// A relocation keeps the entry point reachable for the linker's /include, as
// the other Play fixtures do.
int vk_dzn_anchor;
void* vk_relocation = &vk_dzn_anchor;

static int fail(int code, const char* stage, VkResult result) {
    char line[192]; char* p = append(line, "PLAY-VULKAN-DZN FAIL ");
    p = append(p, stage); p = append(p, " result="); p = appendInt(p, result);
    p = append(p, "\n"); *p = 0;
    emit(line);
    return code;
}

static void probeInstanceExtensions(HMODULE loader, PFN_vkGetInstanceProcAddr gipa) {
    auto enumInst = (PFN_vkEnumerateInstanceExtensionProperties)gipa(nullptr, "vkEnumerateInstanceExtensionProperties");
    if (!enumInst)
        enumInst = (PFN_vkEnumerateInstanceExtensionProperties)GetProcAddress(loader, "vkEnumerateInstanceExtensionProperties");
    uint32_t extCount = 0;
    bool hasDebugUtils = false;
    uint32_t reported = 0;
    const char* status = "failed";
    if (enumInst) {
        VkResult r = enumInst(nullptr, &extCount, nullptr);
        if (r == VK_SUCCESS && extCount == 0) {
            status = "ok";
        } else if ((r == VK_SUCCESS || r == VK_INCOMPLETE) && extCount > 0) {
            VkExtensionProperties* props = (VkExtensionProperties*)VirtualAlloc(
                nullptr, (SIZE_T)extCount * sizeof(VkExtensionProperties),
                MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
            if (props) {
                uint32_t read = extCount;
                r = enumInst(nullptr, &read, props);
                if (r == VK_SUCCESS || r == VK_INCOMPLETE) {
                    reported = read;
                    status = (r == VK_SUCCESS) ? "ok" : "incomplete";
                    for (uint32_t i = 0; i < read; ++i) {
                        if (strEq(props[i].extensionName, "VK_EXT_debug_utils"))
                            hasDebugUtils = true;
                    }
                }
                VirtualFree(props, 0, MEM_RELEASE);
            } else {
                reported = extCount;
            }
        }
    }
    const bool complete = strEq(status, "ok");
    char line[224];
    char* p = append(line, "PLAY-VULKAN-DZN STAGE instance-extensions status=");
    p = append(p, status);
    p = append(p, " count=");
    p = appendUInt(p, reported);
    p = append(p, " VK_EXT_debug_utils=");
    p = append(p, hasDebugUtils ? "yes" : (complete ? "no" : "unknown"));
    p = append(p, "\n");
    *p = 0;
    emit(line);
}

static void probeDeviceExtensions(VkInstance instance, VkPhysicalDevice physical, PFN_vkGetInstanceProcAddr gipa) {
    auto enumDev = (PFN_vkEnumerateDeviceExtensionProperties)gipa(instance, "vkEnumerateDeviceExtensionProperties");
    uint32_t extCount = 0;
    uint32_t reported = 0;
    bool hasSwapchain = false;
    bool hasMemoryBudget = false;
    bool hasMemoryPriority = false;
    bool hasConservativeRast = false;
    bool hasScalarBlockLayout = false;
    const char* status = "failed";
    if (enumDev) {
        VkResult r = enumDev(physical, nullptr, &extCount, nullptr);
        if (r == VK_SUCCESS && extCount == 0) {
            status = "ok";
        } else if ((r == VK_SUCCESS || r == VK_INCOMPLETE) && extCount > 0) {
            VkExtensionProperties* props = (VkExtensionProperties*)VirtualAlloc(
                nullptr, (SIZE_T)extCount * sizeof(VkExtensionProperties),
                MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
            if (props) {
                uint32_t read = extCount;
                r = enumDev(physical, nullptr, &read, props);
                if (r == VK_SUCCESS || r == VK_INCOMPLETE) {
                    reported = read;
                    status = (r == VK_SUCCESS) ? "ok" : "incomplete";
                    for (uint32_t i = 0; i < read; ++i) {
                        const char* name = props[i].extensionName;
                        if (strEq(name, "VK_KHR_swapchain")) hasSwapchain = true;
                        else if (strEq(name, "VK_EXT_memory_budget")) hasMemoryBudget = true;
                        else if (strEq(name, "VK_EXT_memory_priority")) hasMemoryPriority = true;
                        else if (strEq(name, "VK_EXT_conservative_rasterization")) hasConservativeRast = true;
                        else if (strEq(name, "VK_EXT_scalar_block_layout")) hasScalarBlockLayout = true;
                    }
                }
                VirtualFree(props, 0, MEM_RELEASE);
            } else {
                reported = extCount;
            }
        }
    }
    const bool complete = strEq(status, "ok");
    auto flagStr = [&](bool present) -> const char* { return present ? "yes" : (complete ? "no" : "unknown"); };
    char line[352];
    char* p = append(line, "PLAY-VULKAN-DZN STAGE device-extensions status=");
    p = append(p, status);
    p = append(p, " count=");
    p = appendUInt(p, reported);
    p = append(p, " VK_KHR_swapchain="); p = append(p, flagStr(hasSwapchain));
    p = append(p, " VK_EXT_memory_budget="); p = append(p, flagStr(hasMemoryBudget));
    p = append(p, " VK_EXT_memory_priority="); p = append(p, flagStr(hasMemoryPriority));
    p = append(p, " VK_EXT_conservative_rasterization="); p = append(p, flagStr(hasConservativeRast));
    p = append(p, " VK_EXT_scalar_block_layout="); p = append(p, flagStr(hasScalarBlockLayout));
    p = append(p, "\n");
    *p = 0;
    emit(line);
}

static char* appendPresentMode(char* p, int32_t mode) {
    switch (mode) {
    case VK_PRESENT_MODE_IMMEDIATE_KHR: return append(p, "IMMEDIATE(0)");
    case VK_PRESENT_MODE_MAILBOX_KHR: return append(p, "MAILBOX(1)");
    case VK_PRESENT_MODE_FIFO_KHR: return append(p, "FIFO(2)");
    case VK_PRESENT_MODE_FIFO_RELAXED_KHR: return append(p, "FIFO_RELAXED(3)");
    default:
        p = append(p, "UNKNOWN(");
        p = appendInt(p, mode);
        return append(p, ")");
    }
}

static VkExtent2D computeSwapchainExtent(const VkSurfaceCapabilitiesKHR& caps, uint32_t fallbackW, uint32_t fallbackH) {
    VkExtent2D ext = caps.currentExtent;
    if (ext.width == 0xFFFFFFFFu || ext.height == 0xFFFFFFFFu || ext.width == 0 || ext.height == 0) {
        ext.width = fallbackW;
        ext.height = fallbackH;
    }
    if (ext.width < caps.minImageExtent.width) ext.width = caps.minImageExtent.width;
    if (ext.width > caps.maxImageExtent.width) ext.width = caps.maxImageExtent.width;
    if (ext.height < caps.minImageExtent.height) ext.height = caps.minImageExtent.height;
    if (ext.height > caps.maxImageExtent.height) ext.height = caps.maxImageExtent.height;
    return ext;
}

struct FrameDispatch {
    VkDevice device;
    VkQueue queue;
    VkRenderPass renderPass;
    VkCommandPool pool;
    VkCommandBuffer commandBuffer;
    VkSemaphore acquired;
    VkFence fence;
    PFN_vkAcquireNextImageKHR acquireNextImage;
    PFN_vkResetCommandPool resetCommandPool;
    PFN_vkBeginCommandBuffer beginCommandBuffer;
    PFN_vkCmdPipelineBarrier cmdPipelineBarrier;
    PFN_vkCmdBeginRenderPass cmdBeginRenderPass;
    PFN_vkCmdEndRenderPass cmdEndRenderPass;
    PFN_vkEndCommandBuffer endCommandBuffer;
    PFN_vkQueueSubmit queueSubmit;
    PFN_vkWaitForFences waitForFences;
    PFN_vkResetFences resetFences;
    PFN_vkQueuePresentKHR queuePresent;
};

static int presentClearedFrames(
    const FrameDispatch& fn, VkSwapchainKHR swapchain, const VkImage* images,
    const VkFramebuffer* framebuffers, VkExtent2D extent,
    float r, float g, float b, float a,
    bool resetFirst, const char* stageName, int failBase)
{
    for (int frame = 0; frame < 2; ++frame) {
        uint32_t index = 0;
        VkResult result = fn.acquireNextImage(fn.device, swapchain, 1000000000ull, fn.acquired, nullptr, &index);
        if (result != VK_SUCCESS && result != VK_SUBOPTIMAL_KHR)
            return fail(failBase, "vkAcquireNextImageKHR", result);
        // The pool has no VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT, so the command buffer cannot be
        // reset individually; resetting the pool is what returns it to the initial state. Without this the
        // second vkBeginCommandBuffer is called on an executable buffer, which the runtime refuses.
        if (resetFirst || frame > 0) {
            result = fn.resetCommandPool(fn.device, fn.pool, 0);
            if (result != VK_SUCCESS) return fail(failBase, "vkResetCommandPool", result);
        }
        VkCommandBufferBeginInfo beginInfo{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO, nullptr, 0, nullptr};
        result = fn.beginCommandBuffer(fn.commandBuffer, &beginInfo);
        if (result != VK_SUCCESS) return fail(failBase, "vkBeginCommandBuffer", result);
        VkImageSubresourceRange range{VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        VkImageMemoryBarrier toColor{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, nullptr, 0,
            VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, VK_IMAGE_LAYOUT_UNDEFINED,
            VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, 0, 0, images[index], range};
        fn.cmdPipelineBarrier(fn.commandBuffer, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
                              VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, 0, 0, nullptr, 0, nullptr, 1, &toColor);
        VkClearValue clear{};
        clear.color.r = r; clear.color.g = g; clear.color.b = b; clear.color.a = a;
        VkRenderPassBeginInfo beginPass{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO, nullptr, fn.renderPass,
            framebuffers[index], {0, 0, extent}, 1, &clear};
        fn.cmdBeginRenderPass(fn.commandBuffer, &beginPass, VK_SUBPASS_CONTENTS_INLINE);
        fn.cmdEndRenderPass(fn.commandBuffer);
        result = fn.endCommandBuffer(fn.commandBuffer);
        if (result != VK_SUCCESS) return fail(failBase, "vkEndCommandBuffer", result);
        VkFlags waitStage = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
        VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO, nullptr, 1, &fn.acquired, &waitStage, 1, &fn.commandBuffer, 0, nullptr};
        result = fn.queueSubmit(fn.queue, 1, &submit, fn.fence);
        if (result != VK_SUCCESS) return fail(failBase + 1, "vkQueueSubmit", result);
        result = fn.waitForFences(fn.device, 1, &fn.fence, 1, 1000000000ull);
        if (result != VK_SUCCESS) return fail(failBase + 1, "vkWaitForFences", result);
        fn.resetFences(fn.device, 1, &fn.fence);
        VkPresentInfoKHR present{VK_STRUCTURE_TYPE_PRESENT_INFO_KHR, nullptr, 0, nullptr, 1, &swapchain, &index, nullptr};
        result = fn.queuePresent(fn.queue, &present);
        if (result != VK_SUCCESS && result != VK_SUBOPTIMAL_KHR)
            return fail(failBase + 1, "vkQueuePresentKHR", result);
        char line[160]; char* p = append(line, "PLAY-VULKAN-DZN STAGE ");
        p = append(p, stageName); p = append(p, " index=");
        p = appendUInt(p, index); p = append(p, " frame="); p = appendInt(p, frame);
        p = append(p, "\n"); *p = 0; emit(line);
    }
    return 0;
}

int vk_dzn_entry() {
    // A guest window, the way a Vulkan game creates one; the launcher's DXGI
    // adapter maps it to its CoreWindow for the swap chain.
    WNDCLASSEXW cls{sizeof cls};
    cls.lpfnWndProc = wndproc; cls.hInstance = GetModuleHandleW(nullptr); cls.lpszClassName = L"play-vulkan-dzn";
    if (!RegisterClassExW(&cls)) return fail(10, "RegisterClassExW", (VkResult)GetLastError());
    HWND window = CreateWindowExW(0, cls.lpszClassName, L"play-vulkan-dzn", WS_OVERLAPPEDWINDOW,
                                  0, 0, 640, 480, nullptr, nullptr, cls.hInstance, nullptr);
    if (!window) return fail(10, "CreateWindowExW", (VkResult)GetLastError());

    HMODULE loader = LoadLibraryW(L"vulkan-1.dll");
    if (!loader) return fail(11, "LoadLibraryW(vulkan-1.dll)", 0);
    auto gipa = (PFN_vkGetInstanceProcAddr)GetProcAddress(loader, "vkGetInstanceProcAddr");
    if (!gipa) return fail(11, "GetProcAddress(vkGetInstanceProcAddr)", 0);
    // The loader exports the global and instance commands directly; with a null
    // instance vkGetInstanceProcAddr is only required to answer the globals.
    auto createInstance = (PFN_vkCreateInstance)GetProcAddress(loader, "vkCreateInstance");
    auto enumerate = (PFN_vkEnumeratePhysicalDevices)GetProcAddress(loader, "vkEnumeratePhysicalDevices");
    if (!createInstance || !enumerate) return fail(11, "GetProcAddress(global commands)", createInstance ? 1 : 0);

    const char* extensions[] = {"VK_KHR_surface", "VK_KHR_win32_surface"};
    VkApplicationInfo app{VK_STRUCTURE_TYPE_APPLICATION_INFO, nullptr, "play-vulkan-dzn", 1, "play", 1, VK_API_VERSION_1_0};
    VkInstanceCreateInfo instanceInfo{VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO, nullptr, 0, &app, 0, nullptr, 2, extensions};
    VkInstance instance = nullptr;
    VkResult result = createInstance(&instanceInfo, nullptr, &instance);
    if (result != VK_SUCCESS || !instance) return fail(12, "vkCreateInstance", result);
    emit("PLAY-VULKAN-DZN STAGE instance-created\n");
    probeInstanceExtensions(loader, gipa);

    uint32_t count = 0;
    result = enumerate(instance, &count, nullptr);
    if (result != VK_SUCCESS || !count) return fail(13, "vkEnumeratePhysicalDevices", result);
    VkPhysicalDevice devices[8]{};
    uint32_t listed = count < 8 ? count : 8;
    result = enumerate(instance, &listed, devices);
    if (result != VK_SUCCESS || !listed) return fail(13, "vkEnumeratePhysicalDevices(array)", result);
    VkPhysicalDevice physical = devices[0];
    VkPhysicalDeviceProperties properties{};
    auto getProperties = (PFN_vkGetPhysicalDeviceProperties)gipa(instance, "vkGetPhysicalDeviceProperties");
    if (!getProperties) return 13;
    getProperties(physical, &properties);
    {char line[384]; char* p = append(line, "PLAY-VULKAN-DZN STAGE physical-device count=");
     p = appendUInt(p, listed); p = append(p, " api="); p = appendHex(p, properties.apiVersion);
     p = append(p, " driver="); p = appendHex(p, properties.driverVersion);
     p = append(p, " name=\""); p = append(p, properties.deviceName); p = append(p, "\"\n"); *p = 0; emit(line);}
    probeDeviceExtensions(instance, physical, gipa);

    auto createSurface = (PFN_vkCreateWin32SurfaceKHR)gipa(instance, "vkCreateWin32SurfaceKHR");
    auto surfaceSupport = (PFN_vkGetPhysicalDeviceSurfaceSupportKHR)gipa(instance, "vkGetPhysicalDeviceSurfaceSupportKHR");
    auto queueFamilies = (PFN_vkGetPhysicalDeviceQueueFamilyProperties)gipa(instance, "vkGetPhysicalDeviceQueueFamilyProperties");
    auto surfaceCaps = (PFN_vkGetPhysicalDeviceSurfaceCapabilitiesKHR)gipa(instance, "vkGetPhysicalDeviceSurfaceCapabilitiesKHR");
    auto surfaceFormats = (PFN_vkGetPhysicalDeviceSurfaceFormatsKHR)gipa(instance, "vkGetPhysicalDeviceSurfaceFormatsKHR");
    auto presentModes = (PFN_vkGetPhysicalDeviceSurfacePresentModesKHR)gipa(instance, "vkGetPhysicalDeviceSurfacePresentModesKHR");
    auto createDevice = (PFN_vkCreateDevice)gipa(instance, "vkCreateDevice");
    if (!createSurface || !surfaceSupport || !queueFamilies || !surfaceCaps || !surfaceFormats || !presentModes || !createDevice)
        return 14;

    VkWin32SurfaceCreateInfoKHR surfaceInfo{VK_STRUCTURE_TYPE_WIN32_SURFACE_CREATE_INFO_KHR, nullptr, 0,
                                            GetModuleHandleW(nullptr), window};
    VkSurfaceKHR surface = nullptr;
    result = createSurface(instance, &surfaceInfo, nullptr, &surface);
    if (result != VK_SUCCESS || !surface) return fail(15, "vkCreateWin32SurfaceKHR", result);
    {char line[192]; char* p = append(line, "PLAY-VULKAN-DZN STAGE win32-surface-created hwnd=");
     p = appendUInt(p, (uint32_t)(uintptr_t)window); p = append(p, "\n"); *p = 0; emit(line);}

    uint32_t familyCount = 0;
    queueFamilies(physical, &familyCount, nullptr);
    if (!familyCount) return 16;
    VkQueueFamilyProperties families[16]{};
    uint32_t familiesRead = familyCount < 16 ? familyCount : 16;
    queueFamilies(physical, &familiesRead, families);
    uint32_t family = UINT32_MAX;
    for (uint32_t i = 0; i < familiesRead; ++i) {
        uint32_t supported = 0;
        if (families[i].queueFlags & VK_QUEUE_GRAPHICS_BIT &&
            surfaceSupport(physical, i, surface, &supported) == VK_SUCCESS && supported) { family = i; break; }
    }
    if (family == UINT32_MAX) return 16;
    {char line[160]; char* p = append(line, "PLAY-VULKAN-DZN STAGE queue-family index=");
     p = appendUInt(p, family); p = append(p, " count="); p = appendUInt(p, families[family].queueCount);
     p = append(p, "\n"); *p = 0; emit(line);}

    VkSurfaceCapabilitiesKHR caps{};
    result = surfaceCaps(physical, surface, &caps);
    if (result != VK_SUCCESS) return fail(17, "vkGetPhysicalDeviceSurfaceCapabilitiesKHR", result);
    uint32_t formatCount = 0;
    result = surfaceFormats(physical, surface, &formatCount, nullptr);
    if (result != VK_SUCCESS || !formatCount) return fail(17, "vkGetPhysicalDeviceSurfaceFormatsKHR", result);
    VkSurfaceFormatKHR formats[16]{};
    uint32_t formatsRead = formatCount < 16 ? formatCount : 16;
    surfaceFormats(physical, surface, &formatsRead, formats);
    VkSurfaceFormatKHR chosen = formats[0];
    for (uint32_t i = 0; i < formatsRead; ++i)
        if (formats[i].format == 44 /* VK_FORMAT_B8G8R8A8_UNORM */) { chosen = formats[i]; break; }
    {char line[256]; char* p = append(line, "PLAY-VULKAN-DZN STAGE surface formats=");
     p = appendUInt(p, formatsRead); p = append(p, " chosen="); p = appendInt(p, chosen.format);
     p = append(p, " minImages="); p = appendUInt(p, caps.minImageCount);
     p = append(p, " maxImages="); p = appendUInt(p, caps.maxImageCount);
     p = append(p, " extent="); p = appendUInt(p, caps.currentExtent.width);
     p = append(p, "x"); p = appendUInt(p, caps.currentExtent.height); p = append(p, "\n"); *p = 0; emit(line);}
    {char line[256]; char* p = append(line, "PLAY-VULKAN-DZN STAGE surface-caps minExtent=");
     p = appendUInt(p, caps.minImageExtent.width); p = append(p, "x"); p = appendUInt(p, caps.minImageExtent.height);
     p = append(p, " maxExtent="); p = appendUInt(p, caps.maxImageExtent.width);
     p = append(p, "x"); p = appendUInt(p, caps.maxImageExtent.height);
     p = append(p, " transforms="); p = appendHex(p, caps.supportedTransforms);
     p = append(p, " compositeAlpha="); p = appendHex(p, caps.supportedCompositeAlpha);
     p = append(p, " usage="); p = appendHex(p, caps.supportedUsageFlags);
     p = append(p, "\n"); *p = 0; emit(line);}

    uint32_t modeCount = 0;
    result = presentModes(physical, surface, &modeCount, nullptr);
    if (result != VK_SUCCESS || !modeCount) return fail(17, "vkGetPhysicalDeviceSurfacePresentModesKHR", result);
    int32_t modes[16]{};
    uint32_t modesRead = modeCount < 16 ? modeCount : 16;
    result = presentModes(physical, surface, &modesRead, modes);
    if (result != VK_SUCCESS && result != VK_INCOMPLETE)
        return fail(17, "vkGetPhysicalDeviceSurfacePresentModesKHR(array)", result);
    bool hasFifo = false;
    {char line[384]; char* p = append(line, "PLAY-VULKAN-DZN STAGE present-modes count=");
     p = appendUInt(p, modesRead); p = append(p, " modes=");
     for (uint32_t i = 0; i < modesRead; ++i) {
         if (modes[i] == VK_PRESENT_MODE_FIFO_KHR) hasFifo = true;
         if ((p - line) < 330) {
             if (i > 0) *p++ = ',';
             p = appendPresentMode(p, modes[i]);
         }
     }
     p = append(p, "\n"); *p = 0; emit(line);}
    if (!hasFifo) return fail(17, "vkGetPhysicalDeviceSurfacePresentModesKHR(missing FIFO)", 0);

    float priority = 1.0f;
    VkDeviceQueueCreateInfo queueInfo{VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, nullptr, 0, family, 1, &priority};
    const char* deviceExtensions[] = {"VK_KHR_swapchain"};
    VkDeviceCreateInfo deviceInfo{VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, nullptr, 0, 1, &queueInfo,
                                  0, nullptr, 1, deviceExtensions, nullptr};
    VkDevice device = nullptr;
    result = createDevice(physical, &deviceInfo, nullptr, &device);
    if (result != VK_SUCCESS || !device) {
        // The host's D3D12 refused dzn's device: everything up to the surface
        // worked, so this is a host limit, reported and never counted as a pass.
        {char line[224]; char* p = append(line, "PLAY-VULKAN-DZN BLOCKED device-creation result=");
         p = appendInt(p, result);
         p = append(p, " (the host D3D12 rejected dzn's device; off-device this is Wine's vkd3d DXIL parser, not the console)\n");
         *p = 0; emit(line);}
        return 43;
    }
    auto getDeviceQueue = (PFN_vkGetDeviceQueue)gipa(instance, "vkGetDeviceQueue");
    VkQueue queue = nullptr;
    getDeviceQueue(device, family, 0, &queue);
    {char line[192]; char* p = append(line, "PLAY-VULKAN-DZN STAGE device-created queue=");
     p = appendUInt(p, (uint32_t)(uintptr_t)queue); p = append(p, "\n"); *p = 0; emit(line);}

    auto createSwapchain = (PFN_vkCreateSwapchainKHR)gipa(instance, "vkCreateSwapchainKHR");
    auto destroySwapchain = (PFN_vkDestroySwapchainKHR)gipa(instance, "vkDestroySwapchainKHR");
    auto getImages = (PFN_vkGetSwapchainImagesKHR)gipa(instance, "vkGetSwapchainImagesKHR");
    auto createImageView = (PFN_vkCreateImageView)gipa(instance, "vkCreateImageView");
    auto destroyImageView = (PFN_vkDestroyImageView)gipa(instance, "vkDestroyImageView");
    auto createRenderPass = (PFN_vkCreateRenderPass)gipa(instance, "vkCreateRenderPass");
    auto destroyRenderPass = (PFN_vkDestroyRenderPass)gipa(instance, "vkDestroyRenderPass");
    auto createFramebuffer = (PFN_vkCreateFramebuffer)gipa(instance, "vkCreateFramebuffer");
    auto destroyFramebuffer = (PFN_vkDestroyFramebuffer)gipa(instance, "vkDestroyFramebuffer");
    auto createCommandPool = (PFN_vkCreateCommandPool)gipa(instance, "vkCreateCommandPool");
    auto destroyCommandPool = (PFN_vkDestroyCommandPool)gipa(instance, "vkDestroyCommandPool");
    auto allocateCommandBuffers = (PFN_vkAllocateCommandBuffers)gipa(instance, "vkAllocateCommandBuffers");
    auto beginCommandBuffer = (PFN_vkBeginCommandBuffer)gipa(instance, "vkBeginCommandBuffer");
    auto cmdPipelineBarrier = (PFN_vkCmdPipelineBarrier)gipa(instance, "vkCmdPipelineBarrier");
    auto cmdBeginRenderPass = (PFN_vkCmdBeginRenderPass)gipa(instance, "vkCmdBeginRenderPass");
    auto cmdEndRenderPass = (PFN_vkCmdEndRenderPass)gipa(instance, "vkCmdEndRenderPass");
    auto endCommandBuffer = (PFN_vkEndCommandBuffer)gipa(instance, "vkEndCommandBuffer");
    auto resetCommandPool = (PFN_vkResetCommandPool)gipa(instance, "vkResetCommandPool");
    auto queueSubmit = (PFN_vkQueueSubmit)gipa(instance, "vkQueueSubmit");
    auto queueWaitIdle = (PFN_vkQueueWaitIdle)gipa(instance, "vkQueueWaitIdle");
    auto acquireNextImage = (PFN_vkAcquireNextImageKHR)gipa(instance, "vkAcquireNextImageKHR");
    auto queuePresent = (PFN_vkQueuePresentKHR)gipa(instance, "vkQueuePresentKHR");
    auto createSemaphore = (PFN_vkCreateSemaphore)gipa(instance, "vkCreateSemaphore");
    auto destroySemaphore = (PFN_vkDestroySemaphore)gipa(instance, "vkDestroySemaphore");
    auto createFence = (PFN_vkCreateFence)gipa(instance, "vkCreateFence");
    auto destroyFence = (PFN_vkDestroyFence)gipa(instance, "vkDestroyFence");
    auto waitForFences = (PFN_vkWaitForFences)gipa(instance, "vkWaitForFences");
    auto resetFences = (PFN_vkResetFences)gipa(instance, "vkResetFences");
    auto deviceWaitIdle = (PFN_vkDeviceWaitIdle)gipa(instance, "vkDeviceWaitIdle");
    auto destroyDevice = (PFN_vkDestroyDevice)gipa(instance, "vkDestroyDevice");
    auto destroySurface = (PFN_vkDestroySurfaceKHR)gipa(instance, "vkDestroySurfaceKHR");
    auto destroyInstance = (PFN_vkDestroyInstance)gipa(instance, "vkDestroyInstance");

    VkSwapchainKHR swapchain = nullptr;
    VkRenderPass renderPass = nullptr;
    VkImageView views[8]{};
    VkFramebuffer framebuffers[8]{};
    VkCommandPool pool = nullptr;
    VkCommandBuffer commandBuffer = nullptr;
    VkSemaphore acquired = nullptr;
    VkFence fence = nullptr;

    auto cleanup = [&]() {
        if (device && deviceWaitIdle) deviceWaitIdle(device);
        if (fence && destroyFence) { destroyFence(device, fence, nullptr); fence = nullptr; }
        if (acquired && destroySemaphore) { destroySemaphore(device, acquired, nullptr); acquired = nullptr; }
        if (pool && destroyCommandPool) { destroyCommandPool(device, pool, nullptr); pool = nullptr; }
        for (uint32_t i = 0; i < 8; ++i) {
            if (framebuffers[i] && destroyFramebuffer) { destroyFramebuffer(device, framebuffers[i], nullptr); framebuffers[i] = nullptr; }
            if (views[i] && destroyImageView) { destroyImageView(device, views[i], nullptr); views[i] = nullptr; }
        }
        if (renderPass && destroyRenderPass) { destroyRenderPass(device, renderPass, nullptr); renderPass = nullptr; }
        if (swapchain && destroySwapchain) { destroySwapchain(device, swapchain, nullptr); swapchain = nullptr; }
        if (device && destroyDevice) { destroyDevice(device, nullptr); device = nullptr; }
        if (surface && destroySurface) { destroySurface(instance, surface, nullptr); surface = nullptr; }
        if (instance && destroyInstance) { destroyInstance(instance, nullptr); instance = nullptr; }
        DestroyWindow(window);
        UnregisterClassW(cls.lpszClassName, cls.hInstance);
    };

    if (!createSwapchain || !destroySwapchain || !getImages || !createImageView || !destroyImageView ||
        !createRenderPass || !createFramebuffer || !destroyFramebuffer ||
        !createCommandPool || !allocateCommandBuffers || !beginCommandBuffer || !cmdPipelineBarrier ||
        !cmdBeginRenderPass || !cmdEndRenderPass || !endCommandBuffer || !resetCommandPool ||
        !queueSubmit || !queueWaitIdle ||
        !acquireNextImage || !queuePresent || !createSemaphore || !createFence || !waitForFences || !resetFences) {
        cleanup();
        return 18;
    }

    VkExtent2D extent = computeSwapchainExtent(caps, 640, 480);
    int32_t compositeAlpha = (caps.supportedCompositeAlpha & VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR) ?
                             VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR : VK_COMPOSITE_ALPHA_INHERIT_BIT_KHR;
    VkSwapchainCreateInfoKHR swapchainInfo{VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR, nullptr, 0, surface,
        caps.minImageCount, chosen.format, chosen.colorSpace, extent, 1, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT,
        VK_SHARING_MODE_EXCLUSIVE, 0, nullptr, VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR, compositeAlpha,
        VK_PRESENT_MODE_FIFO_KHR, 1, nullptr};
    result = createSwapchain(device, &swapchainInfo, nullptr, &swapchain);
    if (result != VK_SUCCESS || !swapchain) { cleanup(); return fail(19, "vkCreateSwapchainKHR", result); }
    uint32_t imageCount = 0;
    result = getImages(device, swapchain, &imageCount, nullptr);
    if (result != VK_SUCCESS || !imageCount) { cleanup(); return fail(19, "vkGetSwapchainImagesKHR", result); }
    VkImage images[8]{};
    uint32_t imagesRead = imageCount < 8 ? imageCount : 8;
    result = getImages(device, swapchain, &imagesRead, images);
    if (result != VK_SUCCESS || !imagesRead) { cleanup(); return fail(19, "vkGetSwapchainImagesKHR(array)", result); }
    // The driver indexes its images by the DXGI back buffer index, so a
    // swapchain that reports fewer images than were asked for is presenting
    // through a buffer it does not track. Report both counts and refuse the
    // shortfall here rather than at the first acquire.
    if (imagesRead < swapchainInfo.minImageCount) {
        cleanup();
        return fail(19, "vkGetSwapchainImagesKHR(fewer than requested)", (VkResult)imagesRead);
    }
    {char line[192]; char* p = append(line, "PLAY-VULKAN-DZN STAGE swapchain images=");
     p = appendUInt(p, imagesRead); p = append(p, " requested="); p = appendUInt(p, swapchainInfo.minImageCount);
     p = append(p, "\n"); *p = 0; emit(line);}

    VkAttachmentDescription attachment{0, chosen.format, VK_SAMPLE_COUNT_1_BIT,
        VK_ATTACHMENT_LOAD_OP_CLEAR, VK_ATTACHMENT_STORE_OP_STORE, 0, 0,
        VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR};
    VkAttachmentReference reference{0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
    VkSubpassDescription subpass{0, VK_PIPELINE_BIND_POINT_GRAPHICS, 0, nullptr, 1, &reference, nullptr, nullptr, 0, nullptr};
    VkRenderPassCreateInfo renderPassInfo{VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO, nullptr, 0,
                                          1, &attachment, 1, &subpass, 0, nullptr};

    result = createRenderPass(device, &renderPassInfo, nullptr, &renderPass);
    if (result != VK_SUCCESS || !renderPass) { cleanup(); return fail(20, "vkCreateRenderPass", result); }

    for (uint32_t i = 0; i < imagesRead; ++i) {
        VkImageViewCreateInfo viewInfo{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, nullptr, 0, images[i],
            VK_IMAGE_VIEW_TYPE_2D, chosen.format,
            {VK_COMPONENT_SWIZZLE_IDENTITY, VK_COMPONENT_SWIZZLE_IDENTITY,
             VK_COMPONENT_SWIZZLE_IDENTITY, VK_COMPONENT_SWIZZLE_IDENTITY},
            {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
        result = createImageView(device, &viewInfo, nullptr, &views[i]);
        if (result != VK_SUCCESS || !views[i]) { cleanup(); return fail(21, "vkCreateImageView", result); }
        VkFramebufferCreateInfo framebufferInfo{VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO, nullptr, 0,
            renderPass, 1, &views[i], extent.width, extent.height, 1};
        result = createFramebuffer(device, &framebufferInfo, nullptr, &framebuffers[i]);
        if (result != VK_SUCCESS || !framebuffers[i]) { cleanup(); return fail(21, "vkCreateFramebuffer", result); }
    }

    VkCommandPoolCreateInfo poolInfo{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO, nullptr, 0, family};
    result = createCommandPool(device, &poolInfo, nullptr, &pool);
    if (result != VK_SUCCESS || !pool) { cleanup(); return fail(22, "vkCreateCommandPool", result); }
    VkCommandBufferAllocateInfo allocateInfo{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, nullptr,
                                             pool, VK_COMMAND_BUFFER_LEVEL_PRIMARY, 1};
    result = allocateCommandBuffers(device, &allocateInfo, &commandBuffer);
    if (result != VK_SUCCESS || !commandBuffer) { cleanup(); return fail(22, "vkAllocateCommandBuffers", result); }
    VkSemaphoreCreateInfo semaphoreInfo{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO, nullptr, 0};
    result = createSemaphore(device, &semaphoreInfo, nullptr, &acquired);
    if (result != VK_SUCCESS || !acquired) { cleanup(); return fail(22, "vkCreateSemaphore", result); }
    VkFenceCreateInfo fenceInfo{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO, nullptr, 0};
    result = createFence(device, &fenceInfo, nullptr, &fence);
    if (result != VK_SUCCESS || !fence) { cleanup(); return fail(22, "vkCreateFence", result); }

    FrameDispatch frameDispatch{
        device, queue, renderPass, pool, commandBuffer, acquired, fence,
        acquireNextImage, resetCommandPool, beginCommandBuffer, cmdPipelineBarrier,
        cmdBeginRenderPass, cmdEndRenderPass, endCommandBuffer, queueSubmit,
        waitForFences, resetFences, queuePresent
    };
    int frameErr = presentClearedFrames(frameDispatch, swapchain, images, framebuffers, extent,
                                        0.10f, 0.45f, 0.85f, 1.0f, false, "frame-presented", 23);
    if (frameErr) { cleanup(); return frameErr; }

    result = queueWaitIdle(queue);
    if (result != VK_SUCCESS) { cleanup(); return fail(25, "vkQueueWaitIdle", result); }

    // Resize stage: destroy the first swapchain before creating the replacement
    // because Play's CoreWindow only allows one DXGI swapchain at a time, then
    // resize the guest HWND, verify the extent actually changed, and present 2
    // more frames cleared to a distinct colour.
    const VkExtent2D oldExtent = extent;
    for (uint32_t i = 0; i < imagesRead; ++i) {
        if (framebuffers[i]) { destroyFramebuffer(device, framebuffers[i], nullptr); framebuffers[i] = nullptr; }
        if (views[i]) { destroyImageView(device, views[i], nullptr); views[i] = nullptr; }
    }
    destroySwapchain(device, swapchain, nullptr);
    swapchain = nullptr;
    imagesRead = 0;

    if (!SetWindowPos(window, nullptr, 0, 0, 800, 600, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE)) {
        cleanup(); return fail(26, "SetWindowPos", (VkResult)GetLastError());
    }
    VkSurfaceCapabilitiesKHR caps2{};
    result = surfaceCaps(physical, surface, &caps2);
    if (result != VK_SUCCESS) { cleanup(); return fail(26, "vkGetPhysicalDeviceSurfaceCapabilitiesKHR(resize)", result); }
    VkExtent2D newExtent = computeSwapchainExtent(caps2, 800, 600);
    if (newExtent.width == oldExtent.width && newExtent.height == oldExtent.height) {
        char line[192];
        char* p = append(line, "PLAY-VULKAN-DZN FAIL swapchain resize extent unchanged old=");
        p = appendUInt(p, oldExtent.width); p = append(p, "x"); p = appendUInt(p, oldExtent.height);
        p = append(p, " new="); p = appendUInt(p, newExtent.width); p = append(p, "x"); p = appendUInt(p, newExtent.height);
        p = append(p, "\n"); *p = 0; emit(line);
        cleanup();
        return 26;
    }
    int32_t compositeAlpha2 = (caps2.supportedCompositeAlpha & VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR) ?
                              VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR : VK_COMPOSITE_ALPHA_INHERIT_BIT_KHR;
    VkSwapchainCreateInfoKHR resizeSwapchainInfo{VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR, nullptr, 0, surface,
        caps2.minImageCount, chosen.format, chosen.colorSpace, newExtent, 1, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT,
        VK_SHARING_MODE_EXCLUSIVE, 0, nullptr, VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR, compositeAlpha2,
        VK_PRESENT_MODE_FIFO_KHR, 1, nullptr};
    result = createSwapchain(device, &resizeSwapchainInfo, nullptr, &swapchain);
    if (result != VK_SUCCESS || !swapchain) { cleanup(); return fail(26, "vkCreateSwapchainKHR(resize)", result); }
    extent = newExtent;

    uint32_t newImageCount = 0;
    result = getImages(device, swapchain, &newImageCount, nullptr);
    if (result != VK_SUCCESS || !newImageCount) { cleanup(); return fail(27, "vkGetSwapchainImagesKHR(resize)", result); }
    uint32_t newImagesRead = newImageCount < 8 ? newImageCount : 8;
    result = getImages(device, swapchain, &newImagesRead, images);
    if (result != VK_SUCCESS || !newImagesRead) { cleanup(); return fail(27, "vkGetSwapchainImagesKHR(resize,array)", result); }
    if (newImagesRead < resizeSwapchainInfo.minImageCount) {
        cleanup(); return fail(27, "vkGetSwapchainImagesKHR(resize,fewer than requested)", (VkResult)newImagesRead);
    }
    imagesRead = newImagesRead;

    for (uint32_t i = 0; i < imagesRead; ++i) {
        VkImageViewCreateInfo viewInfo{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, nullptr, 0, images[i],
            VK_IMAGE_VIEW_TYPE_2D, chosen.format,
            {VK_COMPONENT_SWIZZLE_IDENTITY, VK_COMPONENT_SWIZZLE_IDENTITY,
             VK_COMPONENT_SWIZZLE_IDENTITY, VK_COMPONENT_SWIZZLE_IDENTITY},
            {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
        result = createImageView(device, &viewInfo, nullptr, &views[i]);
        if (result != VK_SUCCESS || !views[i]) { cleanup(); return fail(27, "vkCreateImageView(resize)", result); }
        VkFramebufferCreateInfo framebufferInfo{VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO, nullptr, 0,
            renderPass, 1, &views[i], extent.width, extent.height, 1};
        result = createFramebuffer(device, &framebufferInfo, nullptr, &framebuffers[i]);
        if (result != VK_SUCCESS || !framebuffers[i]) { cleanup(); return fail(27, "vkCreateFramebuffer(resize)", result); }
    }
    {char line[192]; char* p = append(line, "PLAY-VULKAN-DZN STAGE swapchain-resized from=");
     p = appendUInt(p, oldExtent.width); p = append(p, "x"); p = appendUInt(p, oldExtent.height);
     p = append(p, " extent="); p = appendUInt(p, extent.width); p = append(p, "x"); p = appendUInt(p, extent.height);
     p = append(p, " images="); p = appendUInt(p, imagesRead); p = append(p, "\n"); *p = 0; emit(line);}

    frameErr = presentClearedFrames(frameDispatch, swapchain, images, framebuffers, extent,
                                    0.15f, 0.75f, 0.30f, 1.0f, true, "resize-frame-presented", 28);
    if (frameErr) { cleanup(); return frameErr; }

    result = queueWaitIdle(queue);
    if (result != VK_SUCCESS) { cleanup(); return fail(30, "vkQueueWaitIdle(resize)", result); }

    cleanup();
    emit("PLAY-VULKAN-DZN PASS frame-presented\n");
    return 42;
}
}
