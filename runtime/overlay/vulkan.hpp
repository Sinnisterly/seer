// Part of overlay.cpp: drawing on Vulkan.
//
// vkCreateDevice is hooked as soon as the game loads Vulkan, and the present, acquire and
// swap chain functions once the game has its device. When Seer is too late for that, a
// throwaway device gives the addresses, which the game's own device shares. A swap chain can
// not be asked for its format or size, so one made before the hooks is reported "out of date"
// once. Games answer that by making a new one, as they do when their window is resized.

#define VK_FNS(F)                                                                                                                       \
    F(CreateInstance) F(EnumeratePhysicalDevices) F(GetPhysicalDeviceProperties) F(GetPhysicalDeviceQueueFamilyProperties)              \
    F(CreateDevice) F(DestroyDevice) F(GetDeviceProcAddr) F(GetDeviceQueue) F(GetSwapchainImagesKHR) F(CreateRenderPass)                \
    F(DestroyRenderPass) F(CreateCommandPool) F(DestroyCommandPool) F(AllocateCommandBuffers) F(CreateImageView) F(DestroyImageView)    \
    F(CreateFramebuffer) F(DestroyFramebuffer) F(CreateFence) F(DestroyFence) F(WaitForFences) F(ResetFences) F(CreateSemaphore)        \
    F(DestroySemaphore) F(BeginCommandBuffer) F(EndCommandBuffer) F(CmdBeginRenderPass) F(CmdEndRenderPass) F(QueueSubmit)

struct
{
#define F(n) PFN_vk##n n = nullptr;
    VK_FNS(F)
#undef F
} vk;

struct VkGpu
{
    VkPhysicalDevice gpu;
    std::vector<VkQueueFamilyProperties> families;
    PFN_vkVoidFunction driver;  // a function overlays like Steam's leave alone, so it tells drivers apart
};
VkInstance g_vk_instance = VK_NULL_HANDLE;  // the game's, or Seer's own after vk_probe()
std::vector<VkGpu> g_vk_gpus;
std::map<VkDevice, VkGpu> g_vk_devices;  // the game's, when Seer saw them being made. families has only the ones the game uses.

// Overlays such as Steam's, OBS's and Overwolf's are part of every instance and device. Some
// crash when two are made at once, so Seer's never overlap with the game's.
std::recursive_mutex g_vk_making;
std::atomic<ULONGLONG> g_vk_made{ 0 };  // when the game last made one, or when the hooks went in
thread_local bool t_vk_probe = false;

struct VkChain { VkDevice dev; VkFormat format; VkExtent2D size; };
std::map<VkSwapchainKHR, VkChain> g_vk_chains;  // the ones seen being made. These are guarded by g_draw_mutex.
std::set<VkSwapchainKHR> g_vk_nudged;           // the ones reported out of date
std::atomic<bool> g_vk_failed{ false };
std::atomic<ULONGLONG> g_vk_asked{ 0 };         // when the first one was

constexpr uint32_t kVkImages = 8;
struct
{
    VkDevice dev;
    VkQueue queue;
    uint32_t family;
    VkSwapchainKHR chain;
    VkFormat format;
    VkExtent2D size;
    VkRenderPass pass;
    VkCommandPool pool;
    bool imgui;
    uint32_t count;
    struct Image { VkImageView view; VkFramebuffer fb; VkCommandBuffer cmd; VkFence fence; VkSemaphore done; } image[kVkImages];
} gvk{};

bool vk_srgb(VkFormat f) { return f == VK_FORMAT_B8G8R8A8_SRGB || f == VK_FORMAT_R8G8B8A8_SRGB || f == VK_FORMAT_A8B8G8R8_SRGB_PACK32; }

// Everything made for one swap chain, once the GPU is done with it.
void vk_release_chain()
{
    for (auto& i : gvk.image) {
        if (i.fence) vk.WaitForFences(gvk.dev, 1, &i.fence, VK_TRUE, 1000000000ull);
        if (i.fb) vk.DestroyFramebuffer(gvk.dev, i.fb, nullptr);
        if (i.view) vk.DestroyImageView(gvk.dev, i.view, nullptr);
        if (i.fence) vk.DestroyFence(gvk.dev, i.fence, nullptr);
        if (i.done) vk.DestroySemaphore(gvk.dev, i.done, nullptr);
        i = {};
    }
    if (gvk.pool) vk.DestroyCommandPool(gvk.dev, gvk.pool, nullptr);
    gvk.pool = VK_NULL_HANDLE;
    gvk.chain = VK_NULL_HANDLE;
    gvk.count = 0;
}

void vk_release()
{
    if (!gvk.dev) return;
    vk_release_chain();
    if (gvk.imgui) ImGui_ImplVulkan_Shutdown();
    if (gvk.pass) vk.DestroyRenderPass(gvk.dev, gvk.pass, nullptr);
    gvk = {};
    g_inited = false;
    g_backend = NONE;
}

// The game's window: the one the swap chain has the size of, else its largest.
HWND vk_window(VkExtent2D size)
{
    struct Find { VkExtent2D size; HWND w; LONG area; } f{ size, nullptr, 0 };
    EnumWindows([](HWND w, LPARAM p) -> BOOL {
        auto& f = *reinterpret_cast<Find*>(p);
        DWORD pid = 0;
        RECT r{};
        GetWindowThreadProcessId(w, &pid);
        if (pid != GetCurrentProcessId() || !IsWindowVisible(w) || !GetClientRect(w, &r)) return TRUE;
        bool same = (uint32_t)r.right == f.size.width && (uint32_t)r.bottom == f.size.height;
        LONG area = same ? LONG_MAX : r.right * r.bottom;
        if (area > f.area) { f.w = w; f.area = area; }
        return TRUE;
    }, reinterpret_cast<LPARAM>(&f));
    return f.w;
}

// The graphics card and queue family behind the game's device and queue. Vulkan has no call
// for either, so compare drivers, and ask the device for its queues until one matches.
const VkGpu* vk_find_gpu(VkDevice dev, VkQueue queue, uint32_t& family)
{
    auto find = [&](const VkGpu& g) {
        for (uint32_t f = 0; f < g.families.size(); f++) {
            if (!(g.families[f].queueFlags & VK_QUEUE_GRAPHICS_BIT)) continue;
            for (uint32_t i = 0; i < g.families[f].queueCount; i++) {
                VkQueue q = VK_NULL_HANDLE;
                // The game may not have made this queue, and some drivers crash on that.
                if (!guarded([&] { vk.GetDeviceQueue(dev, f, i, &q); }).ok || !q) break;
                if (q == queue) { family = f; return true; }
            }
        }
        return false;
    };
    if (auto it = g_vk_devices.find(dev); it != g_vk_devices.end()) return find(it->second) ? &it->second : nullptr;
    auto driver = vk.GetDeviceProcAddr(dev, "vkCmdSetScissor");
    for (bool any : { false, true })
        for (auto& g : g_vk_gpus)
            if ((g.driver == driver) != any && find(g)) return &g;
    return nullptr;
}

bool vk_make_device(const VkChain& c, VkQueue queue)
{
    uint32_t family = 0;
    const VkGpu* gpu = vk_find_gpu(c.dev, queue, family);
    HWND w = vk_window(c.size);
    if (!gpu || !w || !attach_window(w)) return false;
    gvk.dev = c.dev;
    gvk.queue = queue;
    gvk.family = family;
    gvk.format = c.format;

    // Draws over the finished frame, which is ready to present before and after.
    VkAttachmentDescription a{};
    a.format = c.format;
    a.samples = VK_SAMPLE_COUNT_1_BIT;
    a.loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
    a.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    a.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    a.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    a.initialLayout = a.finalLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
    VkAttachmentReference ref{ 0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL };
    VkSubpassDescription sub{};
    sub.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
    sub.colorAttachmentCount = 1;
    sub.pColorAttachments = &ref;
    VkSubpassDependency dep{};
    dep.srcSubpass = VK_SUBPASS_EXTERNAL;
    dep.srcStageMask = dep.dstStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
    dep.dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
    VkRenderPassCreateInfo rp{ VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO };
    rp.attachmentCount = rp.subpassCount = rp.dependencyCount = 1;
    rp.pAttachments = &a;
    rp.pSubpasses = &sub;
    rp.pDependencies = &dep;
    if (vk.CreateRenderPass(c.dev, &rp, nullptr, &gvk.pass) != VK_SUCCESS) return false;

    auto load = [](const char* name, void* dll) { return reinterpret_cast<PFN_vkVoidFunction>(GetProcAddress(static_cast<HMODULE>(dll), name)); };
    if (!ImGui_ImplVulkan_LoadFunctions(VK_API_VERSION_1_0, load, GetModuleHandleW(L"vulkan-1.dll"))) return false;
    ImGui_ImplVulkan_InitInfo info{};
    info.ApiVersion = VK_API_VERSION_1_0;
    info.Instance = g_vk_instance;
    info.PhysicalDevice = gpu->gpu;
    info.Device = c.dev;
    info.QueueFamily = family;
    info.Queue = queue;
    info.RenderPass = gvk.pass;
    info.MinImageCount = 2;
    info.ImageCount = kVkImages;
    info.DescriptorPoolSize = 16;
    return gvk.imgui = ImGui_ImplVulkan_Init(&info);
}

bool vk_make_chain(VkSwapchainKHR sc, const VkChain& c)
{
    VkImage images[kVkImages];
    uint32_t n = 0;
    if (vk.GetSwapchainImagesKHR(c.dev, sc, &n, nullptr) != VK_SUCCESS || !n || n > kVkImages) return false;
    if (vk.GetSwapchainImagesKHR(c.dev, sc, &n, images) != VK_SUCCESS) return false;
    VkCommandPoolCreateInfo pool{ VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO };
    pool.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
    pool.queueFamilyIndex = gvk.family;
    if (vk.CreateCommandPool(c.dev, &pool, nullptr, &gvk.pool) != VK_SUCCESS) return false;
    for (uint32_t i = 0; i < n; i++) {
        auto& m = gvk.image[i];
        VkImageViewCreateInfo view{ VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO };
        view.image = images[i];
        view.viewType = VK_IMAGE_VIEW_TYPE_2D;
        view.format = c.format;
        view.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
        if (vk.CreateImageView(c.dev, &view, nullptr, &m.view) != VK_SUCCESS) return false;
        VkFramebufferCreateInfo fb{ VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO };
        fb.renderPass = gvk.pass;
        fb.attachmentCount = fb.layers = 1;
        fb.pAttachments = &m.view;
        fb.width = c.size.width;
        fb.height = c.size.height;
        VkCommandBufferAllocateInfo cmd{ VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO };
        cmd.commandPool = gvk.pool;
        cmd.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
        cmd.commandBufferCount = 1;
        VkFenceCreateInfo fence{ VK_STRUCTURE_TYPE_FENCE_CREATE_INFO, nullptr, VK_FENCE_CREATE_SIGNALED_BIT };
        VkSemaphoreCreateInfo sem{ VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO };
        if (vk.CreateFramebuffer(c.dev, &fb, nullptr, &m.fb) != VK_SUCCESS || vk.AllocateCommandBuffers(c.dev, &cmd, &m.cmd) != VK_SUCCESS
            || vk.CreateFence(c.dev, &fence, nullptr, &m.fence) != VK_SUCCESS || vk.CreateSemaphore(c.dev, &sem, nullptr, &m.done) != VK_SUCCESS)
            return false;
    }
    gvk.chain = sc;
    gvk.size = c.size;
    gvk.count = n;
    return true;
}

// Draws on one image. Waits for the game's own drawing, and signals done for the present.
bool vk_draw(VkQueue queue, VkSwapchainKHR sc, uint32_t index, const VkPresentInfoKHR& info, VkSemaphore& done)
{
    auto it = g_vk_chains.find(sc);
    if (it == g_vk_chains.end()) return false;
    const VkChain c = it->second;
    if (gvk.chain && gvk.chain != sc) {
        if (g_vk_chains.count(gvk.chain)) return false;  // a second window
        vk_release_chain();
    }
    if (gvk.dev && (gvk.dev != c.dev || gvk.format != c.format)) vk_release();
    if (gvk.dev && gvk.queue != queue) return false;
    if ((!gvk.dev && !vk_make_device(c, queue)) || (!gvk.chain && !vk_make_chain(sc, c))) {
        vk_release();
        g_vk_failed = true;
        log::warn("Overlay", "Could not set up ImGui on this game's Vulkan device, so the menu uses a desktop window instead");
        return false;
    }
    if (!g_inited) {
        g_backend = VULKAN;
        g_inited = true;
        self::set_graphics("vulkan", true);
        log::info("Overlay", "Drawing on Vulkan");
    }
    if (index >= gvk.count) return false;
    auto& m = gvk.image[index];
    if (vk.WaitForFences(gvk.dev, 1, &m.fence, VK_TRUE, 1000000000ull) != VK_SUCCESS) return false;

    g_rows.atlas.darken = vk_srgb(gvk.format);  // as the colors below
    if (stale_fonts()) {
        // Every earlier frame has to be done with the old texture before it is replaced.
        for (auto& i : gvk.image)
            if (i.fence) vk.WaitForFences(gvk.dev, 1, &i.fence, VK_TRUE, 1000000000ull);
        ImGui_ImplVulkan_CreateFontsTexture();
    }
    ImGui_ImplVulkan_NewFrame();
    begin_frame();
    auto* data = ImGui::GetDrawData();
    // An sRGB image brightens what is written to it, so darken the colors first.
    if (vk_srgb(gvk.format))
        for (auto* list : data->CmdLists)
            for (auto& v : list->VtxBuffer) {
                ImVec4 k = ImGui::ColorConvertU32ToFloat4(v.col);
                v.col = ImGui::ColorConvertFloat4ToU32({ powf(k.x, 2.2f), powf(k.y, 2.2f), powf(k.z, 2.2f), k.w });
            }

    VkCommandBufferBeginInfo begin{ VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO, nullptr, VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT };
    if (vk.BeginCommandBuffer(m.cmd, &begin) != VK_SUCCESS) return false;
    VkRenderPassBeginInfo rp{ VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO };
    rp.renderPass = gvk.pass;
    rp.framebuffer = m.fb;
    rp.renderArea.extent = gvk.size;
    vk.CmdBeginRenderPass(m.cmd, &rp, VK_SUBPASS_CONTENTS_INLINE);
    ImGui_ImplVulkan_RenderDrawData(data, m.cmd);
    vk.CmdEndRenderPass(m.cmd);
    if (vk.EndCommandBuffer(m.cmd) != VK_SUCCESS) return false;

    std::vector<VkPipelineStageFlags> stages(info.waitSemaphoreCount, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT);
    VkSubmitInfo submit{ VK_STRUCTURE_TYPE_SUBMIT_INFO };
    submit.waitSemaphoreCount = info.waitSemaphoreCount;
    submit.pWaitSemaphores = info.pWaitSemaphores;
    submit.pWaitDstStageMask = stages.data();
    submit.commandBufferCount = submit.signalSemaphoreCount = 1;
    submit.pCommandBuffers = &m.cmd;
    submit.pSignalSemaphores = &m.done;
    vk.ResetFences(gvk.dev, 1, &m.fence);
    if (vk.QueueSubmit(queue, 1, &submit, m.fence) != VK_SUCCESS) {
        g_vk_failed = true;  // the fence will never signal now
        return false;
    }
    done = m.done;
    return true;
}

bool vk_usable() { int b = g_backend; return !g_broken && !g_vk_failed && !t_in_present && (b == NONE || b == VULKAN); }

void vk_crashed(const GuardResult& g)
{
    g_vk_failed = true;
    crashed(g);
}

// True once for a swap chain that was made before the hooks.
bool vk_nudge(VkSwapchainKHR sc)
{
    if (!vk_usable()) return false;
    std::lock_guard lock(g_draw_mutex);
    if (g_vk_chains.count(sc) || g_vk_nudged.count(sc)) return false;
    bool now = false;
    guarded([&] { refresh(); now = anything_to_draw(); });
    if (now) g_vk_nudged.insert(sc);
    if (now && !g_vk_asked) g_vk_asked = GetTickCount64();
    return now;
}

// One set of hooks for each driver on the PC. N is the set.
constexpr const char* kVkNames[3][6] = {
    { "overlay.vkpresent", "overlay.vkacquire", "overlay.vkacquire2", "overlay.vkcreate", "overlay.vkdestroy", "overlay.vkdevice" },
    { "overlay.vkpresent_b", "overlay.vkacquire_b", "overlay.vkacquire2_b", "overlay.vkcreate_b", "overlay.vkdestroy_b", "overlay.vkdevice_b" },
    { "overlay.vkpresent_c", "overlay.vkacquire_c", "overlay.vkacquire2_c", "overlay.vkcreate_c", "overlay.vkdestroy_c", "overlay.vkdevice_c" },
};
template <int N> struct VkHooks
{
    static inline PFN_vkQueuePresentKHR o_present = nullptr;
    static inline PFN_vkAcquireNextImageKHR o_acquire = nullptr;
    static inline PFN_vkAcquireNextImage2KHR o_acquire2 = nullptr;
    static inline PFN_vkCreateSwapchainKHR o_create = nullptr;
    static inline PFN_vkDestroySwapchainKHR o_destroy = nullptr;
    static inline PFN_vkDestroyDevice o_device = nullptr;

    static VKAPI_ATTR VkResult VKAPI_CALL present(VkQueue queue, const VkPresentInfoKHR* info)
    {
        VkSemaphore done = VK_NULL_HANDLE;
        VkPresentInfoKHR p = *info;
        g_frames = true;
        if (vk_usable()) {
            std::lock_guard lock(g_draw_mutex);
            t_in_present = true;
            auto g = guarded([&] {
                refresh();
                if (!anything_to_draw()) return;
                for (uint32_t i = 0; i < info->swapchainCount && !done; i++) vk_draw(queue, info->pSwapchains[i], info->pImageIndices[i], *info, done);
            });
            t_in_present = false;
            if (!g.ok) vk_crashed(g);
        }
        if (done) {
            p.waitSemaphoreCount = 1;
            p.pWaitSemaphores = &done;
        }
        return o_present(queue, &p);
    }

    static VKAPI_ATTR VkResult VKAPI_CALL acquire(VkDevice dev, VkSwapchainKHR sc, uint64_t timeout, VkSemaphore sem, VkFence fence, uint32_t* index)
    {
        return vk_nudge(sc) ? VK_ERROR_OUT_OF_DATE_KHR : o_acquire(dev, sc, timeout, sem, fence, index);
    }
    static VKAPI_ATTR VkResult VKAPI_CALL acquire2(VkDevice dev, const VkAcquireNextImageInfoKHR* info, uint32_t* index)
    {
        return vk_nudge(info->swapchain) ? VK_ERROR_OUT_OF_DATE_KHR : o_acquire2(dev, info, index);
    }

    static VKAPI_ATTR VkResult VKAPI_CALL create(VkDevice dev, const VkSwapchainCreateInfoKHR* info, const VkAllocationCallbacks* a, VkSwapchainKHR* out)
    {
        std::lock_guard lock(g_draw_mutex);
        if (gvk.chain && info->oldSwapchain == gvk.chain) {
            auto g = guarded([&] { vk_release_chain(); });
            if (!g.ok) vk_crashed(g);
        }
        // The overlay draws on the images, which a game that only copies to them did not ask for.
        VkSwapchainCreateInfoKHR ci = *info;
        ci.imageUsage |= VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
        VkResult r = o_create(dev, &ci, a, out);
        if (r != VK_SUCCESS && ci.imageUsage != info->imageUsage) return o_create(dev, info, a, out);
        if (r == VK_SUCCESS) g_vk_asked = 0;
        if (r == VK_SUCCESS) g_vk_chains[*out] = { dev, info->imageFormat, info->imageExtent };
        return r;
    }

    static VKAPI_ATTR void VKAPI_CALL destroy(VkDevice dev, VkSwapchainKHR sc, const VkAllocationCallbacks* a)
    {
        std::lock_guard lock(g_draw_mutex);
        if (sc && sc == gvk.chain) {
            auto g = guarded([&] { vk_release_chain(); });
            if (!g.ok) vk_crashed(g);
        }
        g_vk_chains.erase(sc);
        g_vk_nudged.erase(sc);
        o_destroy(dev, sc, a);
    }

    static VKAPI_ATTR void VKAPI_CALL device(VkDevice dev, const VkAllocationCallbacks* a)
    {
        std::lock_guard lock(g_draw_mutex);
        if (dev && dev == gvk.dev) {
            auto g = guarded([&] { vk_release(); });
            if (!g.ok) vk_crashed(g);
        }
        std::erase_if(g_vk_chains, [&](auto& c) { return c.second.dev == dev; });
        g_vk_devices.erase(dev);
        o_device(dev, a);
    }
};

struct VkAddresses { void *present, *acquire, *acquire2, *create, *destroy, *device; };

bool vk_load()
{
    HMODULE dll = GetModuleHandleW(L"vulkan-1.dll");
    if (!dll) return false;
#define F(n) if (!(vk.n = reinterpret_cast<PFN_vk##n>(GetProcAddress(dll, "vk" #n)))) return false;
    VK_FNS(F)
#undef F
    return true;
}

VkGpu vk_gpu(VkPhysicalDevice gpu, VkDevice dev)
{
    VkGpu g{ gpu, {}, vk.GetDeviceProcAddr(dev, "vkCmdSetScissor") };
    uint32_t f = 0;
    vk.GetPhysicalDeviceQueueFamilyProperties(gpu, &f, nullptr);
    g.families.resize(f);
    vk.GetPhysicalDeviceQueueFamilyProperties(gpu, &f, g.families.data());
    return g;
}

VkAddresses vk_addresses(VkDevice dev)
{
    auto at = [&](const char* name) { return reinterpret_cast<void*>(vk.GetDeviceProcAddr(dev, name)); };
    return { at("vkQueuePresentKHR"), at("vkAcquireNextImageKHR"), at("vkAcquireNextImage2KHR"), at("vkCreateSwapchainKHR"),
             at("vkDestroySwapchainKHR"), at("vkDestroyDevice") };
}

void vk_adopt(const VkAddresses& a);

PFN_vkCreateInstance o_vk_instance = nullptr;
PFN_vkCreateDevice o_vk_make = nullptr;

VKAPI_ATTR VkResult VKAPI_CALL vk_make_instance(const VkInstanceCreateInfo* info, const VkAllocationCallbacks* a, VkInstance* out)
{
    std::lock_guard making(g_vk_making);
    VkResult r = o_vk_instance(info, a, out);
    if (!t_vk_probe) g_vk_made = GetTickCount64();
    if (!t_vk_probe && r == VK_SUCCESS) g_vk_instance = *out;
    return r;
}

VKAPI_ATTR VkResult VKAPI_CALL vk_make(VkPhysicalDevice gpu, const VkDeviceCreateInfo* info, const VkAllocationCallbacks* a, VkDevice* out)
{
    std::lock_guard making(g_vk_making);
    VkResult r = o_vk_make(gpu, info, a, out);
    if (t_vk_probe) return r;
    g_vk_made = GetTickCount64();
    if (r != VK_SUCCESS) return r;
    auto g = guarded([&] {
        auto at = vk_addresses(*out);
        if (!at.present) return;  // no swap chains, so nothing to draw on
        VkGpu known = vk_gpu(gpu, *out);
        std::vector<uint32_t> made(known.families.size());
        for (uint32_t i = 0; i < info->queueCreateInfoCount; i++)
            if (auto& q = info->pQueueCreateInfos[i]; q.queueFamilyIndex < made.size() && !q.flags) made[q.queueFamilyIndex] += q.queueCount;
        for (size_t i = 0; i < made.size(); i++) known.families[i].queueCount = made[i];
        {
            std::lock_guard lock(g_draw_mutex);
            g_vk_devices[*out] = std::move(known);
        }
        vk_adopt(at);
    });
    if (!g.ok) vk_crashed(g);
    return r;
}

// Makes a throwaway device on every graphics card, to learn where each driver's functions are.
std::vector<VkAddresses> vk_probe()
{
    std::vector<VkAddresses> out;
    const char* ie[] = { VK_KHR_SURFACE_EXTENSION_NAME };
    VkApplicationInfo app{ VK_STRUCTURE_TYPE_APPLICATION_INFO };
    app.apiVersion = VK_API_VERSION_1_0;
    VkInstanceCreateInfo ici{ VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO };
    ici.pApplicationInfo = &app;
    ici.enabledExtensionCount = 1;
    ici.ppEnabledExtensionNames = ie;
    if (vk.CreateInstance(&ici, nullptr, &g_vk_instance) != VK_SUCCESS) return out;
    VkPhysicalDevice gpus[8];
    uint32_t n = 8;
    VkResult r = vk.EnumeratePhysicalDevices(g_vk_instance, &n, gpus);
    if (r != VK_SUCCESS && r != VK_INCOMPLETE) return out;
    for (uint32_t i = 0; i < n; i++) {
        float priority = 0;
        const char* de[] = { VK_KHR_SWAPCHAIN_EXTENSION_NAME };
        VkDeviceQueueCreateInfo q{ VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO };
        q.queueCount = 1;
        q.pQueuePriorities = &priority;
        VkDeviceCreateInfo dci{ VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO };
        dci.queueCreateInfoCount = dci.enabledExtensionCount = 1;
        dci.pQueueCreateInfos = &q;
        dci.ppEnabledExtensionNames = de;
        VkDevice dev = VK_NULL_HANDLE;
        if (vk.CreateDevice(gpus[i], &dci, nullptr, &dev) != VK_SUCCESS) continue;  // no swap chains, so not what the game draws with
        VkPhysicalDeviceProperties props{};
        vk.GetPhysicalDeviceProperties(gpus[i], &props);
        // Games pick the discrete card first, so try it first too.
        g_vk_gpus.insert(props.deviceType == VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU ? g_vk_gpus.begin() : g_vk_gpus.end(), vk_gpu(gpus[i], dev));
        out.push_back(vk_addresses(dev));
        vk.DestroyDevice(dev, nullptr);
    }
    return out;
}
