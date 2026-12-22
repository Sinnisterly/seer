// VulkanGame.exe: a fake game that draws with Vulkan, to test the in-game overlay.
// Usage: VulkanGame.exe <seconds> [srgb] [early|late] [stubborn] [shot.bmp]
// It clears the screen to one color, resizes at a third of the time and makes a new device
// at two thirds. Before each change and at the end it prints how many pixels on the screen
// are not its color, so those are the overlay's.
// early: waits before touching Vulkan, so Seer can hook first. late: loads Seer (named
// winmm.dll) two seconds after it started drawing. stubborn: never makes a new
// swap chain, whatever Vulkan says. Exit code 1: no Vulkan here. 2: a Vulkan call failed.
#define VK_USE_PLATFORM_WIN32_KHR
#define VK_NO_PROTOTYPES
#include <windows.h>
#include <vulkan/vulkan.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

#undef CreateSemaphore  // a Windows macro

static LRESULT CALLBACK proc(HWND h, UINT m, WPARAM w, LPARAM l) { return DefWindowProcW(h, m, w, l); }

#define FNS(F)                                                                                                                      \
    F(CreateInstance) F(EnumeratePhysicalDevices) F(CreateDevice) F(DestroyDevice) F(GetDeviceQueue) F(CreateWin32SurfaceKHR)       \
    F(GetPhysicalDeviceSurfaceCapabilitiesKHR) F(GetPhysicalDeviceSurfaceSupportKHR) F(CreateSwapchainKHR) F(DestroySwapchainKHR)   \
    F(GetSwapchainImagesKHR) F(CreateCommandPool) F(DestroyCommandPool) F(AllocateCommandBuffers) F(BeginCommandBuffer)             \
    F(EndCommandBuffer) F(CmdPipelineBarrier) F(CmdClearColorImage) F(CreateSemaphore) F(DestroySemaphore) F(AcquireNextImageKHR)   \
    F(QueueSubmit) F(QueuePresentKHR) F(QueueWaitIdle) F(DeviceWaitIdle)
#define F(n) static PFN_vk##n n;
FNS(F)
#undef F

#define CHECK(x) do { VkResult r_ = (x); if (r_ != VK_SUCCESS) { printf("%s failed: %d\n", #x, r_); fflush(stdout); return 2; } } while (0)

static VkInstance g_instance;
static VkPhysicalDevice g_gpu;
static VkSurfaceKHR g_surface;
static VkDevice g_dev;
static VkQueue g_queue;
static VkSwapchainKHR g_chain;
static VkCommandPool g_pool;
static VkSemaphore g_got, g_drawn;
static std::vector<VkImage> g_images;
static VkFormat g_format = VK_FORMAT_B8G8R8A8_UNORM;

static int make_chain()
{
    VkSurfaceCapabilitiesKHR caps;
    CHECK(GetPhysicalDeviceSurfaceCapabilitiesKHR(g_gpu, g_surface, &caps));
    VkSwapchainCreateInfoKHR c{ VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR };
    c.surface = g_surface;
    c.minImageCount = caps.minImageCount < 2 ? 2 : caps.minImageCount;
    c.imageFormat = g_format;
    c.imageColorSpace = VK_COLOR_SPACE_SRGB_NONLINEAR_KHR;
    c.imageExtent = caps.currentExtent;
    c.imageArrayLayers = 1;
    c.imageUsage = VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    c.preTransform = caps.currentTransform;
    c.compositeAlpha = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR;
    c.presentMode = VK_PRESENT_MODE_FIFO_KHR;
    c.oldSwapchain = g_chain;
    VkSwapchainKHR old = g_chain;
    CHECK(CreateSwapchainKHR(g_dev, &c, nullptr, &g_chain));
    if (old) DestroySwapchainKHR(g_dev, old, nullptr);
    uint32_t n = 0;
    CHECK(GetSwapchainImagesKHR(g_dev, g_chain, &n, nullptr));
    g_images.resize(n);
    CHECK(GetSwapchainImagesKHR(g_dev, g_chain, &n, g_images.data()));
    printf("swap chain %ux%u, %u images\n", c.imageExtent.width, c.imageExtent.height, n);
    return 0;
}

static int make_device()
{
    float one = 1;
    const char* ext[] = { VK_KHR_SWAPCHAIN_EXTENSION_NAME };
    VkDeviceQueueCreateInfo q{ VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, nullptr, 0, 0, 1, &one };
    VkDeviceCreateInfo d{ VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO };
    d.queueCreateInfoCount = d.enabledExtensionCount = 1;
    d.pQueueCreateInfos = &q;
    d.ppEnabledExtensionNames = ext;
    CHECK(CreateDevice(g_gpu, &d, nullptr, &g_dev));
    GetDeviceQueue(g_dev, 0, 0, &g_queue);
    VkCommandPoolCreateInfo p{ VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO, nullptr, VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT, 0 };
    CHECK(CreateCommandPool(g_dev, &p, nullptr, &g_pool));
    VkSemaphoreCreateInfo s{ VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO };
    CHECK(CreateSemaphore(g_dev, &s, nullptr, &g_got));
    CHECK(CreateSemaphore(g_dev, &s, nullptr, &g_drawn));
    return make_chain();
}

static void drop_device()
{
    DeviceWaitIdle(g_dev);
    DestroySemaphore(g_dev, g_got, nullptr);
    DestroySemaphore(g_dev, g_drawn, nullptr);
    DestroyCommandPool(g_dev, g_pool, nullptr);
    DestroySwapchainKHR(g_dev, g_chain, nullptr);
    g_chain = VK_NULL_HANDLE;
    DestroyDevice(g_dev, nullptr);
}

static int frame(bool stubborn)
{
    uint32_t i = 0;
    VkResult r = AcquireNextImageKHR(g_dev, g_chain, UINT64_MAX, g_got, VK_NULL_HANDLE, &i);
    if (r == VK_ERROR_OUT_OF_DATE_KHR) return stubborn ? 0 : (DeviceWaitIdle(g_dev), make_chain());
    if (r != VK_SUBOPTIMAL_KHR) CHECK(r);
    static VkCommandBuffer cmd;
    VkCommandBufferAllocateInfo a{ VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, nullptr, g_pool, VK_COMMAND_BUFFER_LEVEL_PRIMARY, 1 };
    static VkCommandPool from;
    if (from != g_pool) { CHECK(AllocateCommandBuffers(g_dev, &a, &cmd)); from = g_pool; }
    VkCommandBufferBeginInfo b{ VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO, nullptr, VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT };
    CHECK(BeginCommandBuffer(cmd, &b));
    VkImageMemoryBarrier m{ VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER };
    m.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    m.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    m.srcQueueFamilyIndex = m.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    m.image = g_images[i];
    m.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
    CmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 1, &m);
    VkClearColorValue green{ { 0.f, 1.f, 0.f, 1.f } };
    CmdClearColorImage(cmd, m.image, m.newLayout, &green, 1, &m.subresourceRange);
    m.srcAccessMask = m.dstAccessMask;
    m.dstAccessMask = 0;
    m.oldLayout = m.newLayout;
    m.newLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
    CmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, 0, 0, nullptr, 0, nullptr, 1, &m);
    CHECK(EndCommandBuffer(cmd));
    VkPipelineStageFlags stage = VK_PIPELINE_STAGE_TRANSFER_BIT;
    VkSubmitInfo s{ VK_STRUCTURE_TYPE_SUBMIT_INFO, nullptr, 1, &g_got, &stage, 1, &cmd, 1, &g_drawn };
    CHECK(QueueSubmit(g_queue, 1, &s, VK_NULL_HANDLE));
    VkPresentInfoKHR p{ VK_STRUCTURE_TYPE_PRESENT_INFO_KHR, nullptr, 1, &g_drawn, 1, &g_chain, &i };
    r = QueuePresentKHR(g_queue, &p);
    QueueWaitIdle(g_queue);
    if (r == VK_ERROR_OUT_OF_DATE_KHR) return stubborn ? 0 : (DeviceWaitIdle(g_dev), make_chain());
    if (r != VK_SUBOPTIMAL_KHR) CHECK(r);
    return 0;
}

// What is really on the screen, with the menu's rectangle and its colors in it.
static void look(HWND w, const char* when, const char* file)
{
    RECT r;
    POINT at{ 0, 0 };
    GetClientRect(w, &r);
    ClientToScreen(w, &at);
    HDC screen = GetDC(nullptr), mem = CreateCompatibleDC(screen);
    BITMAPINFO bi{ { sizeof(BITMAPINFOHEADER), r.right, -r.bottom, 1, 32, BI_RGB } };
    DWORD* px = nullptr;
    HBITMAP bmp = CreateDIBSection(mem, &bi, DIB_RGB_COLORS, (void**)&px, nullptr, 0);
    SelectObject(mem, bmp);
    BitBlt(mem, 0, 0, r.right, r.bottom, screen, at.x, at.y, SRCCOPY);
    GdiFlush();
    int other = 0;
    for (LONG i = 0; i < r.right * r.bottom; i++) other += (px[i] & 0xFFFFFF) != 0x00FF00;
    printf("%s: %d of %ld pixels are not the game's\n", when, other, r.right * r.bottom);
    if (file) {
        BITMAPFILEHEADER h{ 0x4D42, 0, 0, 0, sizeof(BITMAPFILEHEADER) + sizeof(BITMAPINFOHEADER) };
        if (FILE* f = fopen(file, "wb")) {
            fwrite(&h, sizeof h, 1, f);
            fwrite(&bi.bmiHeader, sizeof(BITMAPINFOHEADER), 1, f);
            fwrite(px, 4, r.right * r.bottom, f);
            fclose(f);
        }
    }
    DeleteDC(mem);
    DeleteObject(bmp);
    ReleaseDC(nullptr, screen);
    fflush(stdout);
}

int main(int argc, char** argv)
{
    int seconds = argc > 1 ? atoi(argv[1]) : 12;
    bool early = false, late = false, stubborn = false;
    const char* file = nullptr;
    for (int i = 2; i < argc; i++) {
        if (!strcmp(argv[i], "srgb")) g_format = VK_FORMAT_B8G8R8A8_SRGB;
        else if (!strcmp(argv[i], "early")) early = true;
        else if (!strcmp(argv[i], "late")) late = true;
        else if (!strcmp(argv[i], "stubborn")) stubborn = true;
        else file = argv[i];
    }
    GetFileVersionInfoSizeW(L"kernel32.dll", nullptr);  // imports version.dll, which is how Seer loads
    SetProcessDPIAware();
    WNDCLASSW wc{};
    wc.lpfnWndProc = proc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = L"VulkanGame";
    RegisterClassW(&wc);
    HWND w = CreateWindowExW(WS_EX_TOPMOST, wc.lpszClassName, L"Vulkan Game", WS_OVERLAPPEDWINDOW | WS_VISIBLE, 40, 40, 900, 600, nullptr, nullptr, wc.hInstance, nullptr);

    HMODULE vk = LoadLibraryW(L"vulkan-1.dll");
    if (!vk) { printf("no Vulkan\n"); return 1; }
#define F(n) n = (PFN_vk##n)GetProcAddress(vk, "vk" #n);
    FNS(F)
#undef F
    MSG msg;
    for (ULONGLONG until = GetTickCount64() + (early ? 4000 : 0); GetTickCount64() < until; Sleep(10))
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) DispatchMessageW(&msg);
    const char* ext[] = { VK_KHR_SURFACE_EXTENSION_NAME, VK_KHR_WIN32_SURFACE_EXTENSION_NAME };
    VkInstanceCreateInfo ci{ VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO };
    ci.enabledExtensionCount = 2;
    ci.ppEnabledExtensionNames = ext;
    uint32_t n = 1;
    if (CreateInstance(&ci, nullptr, &g_instance) != VK_SUCCESS || EnumeratePhysicalDevices(g_instance, &n, &g_gpu) < 0 || !n) { printf("no Vulkan\n"); return 1; }
    VkWin32SurfaceCreateInfoKHR si{ VK_STRUCTURE_TYPE_WIN32_SURFACE_CREATE_INFO_KHR, nullptr, 0, wc.hInstance, w };
    CHECK(CreateWin32SurfaceKHR(g_instance, &si, nullptr, &g_surface));
    VkBool32 can = VK_FALSE;
    if (GetPhysicalDeviceSurfaceSupportKHR(g_gpu, 0, g_surface, &can) != VK_SUCCESS || !can) { printf("no Vulkan\n"); return 1; }
    if (int r = make_device()) return r;

    const ULONGLONG start = GetTickCount64(), total = seconds * 1000ull;
    int step = 0;
    for (ULONGLONG t = 0; t < total; t = GetTickCount64() - start) {
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) DispatchMessageW(&msg);
        if (late && t > 2000) { late = false; LoadLibraryW(L"winmm.dll"); }
        if (int r = frame(stubborn)) return r;
        if (stubborn || step == 2) continue;
        if (step == 0 && t > total / 3) {
            step = 1;
            look(w, "first", nullptr);
            SetWindowPos(w, nullptr, 0, 0, 1100, 700, SWP_NOMOVE | SWP_NOZORDER);
        } else if (step == 1 && t > total * 2 / 3) {
            step = 2;
            look(w, "resized", nullptr);
            drop_device();
            if (int r = make_device()) return r;
            printf("new device\n");
        }
    }
    look(w, "last", file);
    drop_device();
    return 0;
}
