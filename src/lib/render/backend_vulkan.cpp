// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2026 The MiyovUI Authors
//
// miyov-render VULKAN backend (Linux: X11 and Wayland surfaces).
//
// * The Vulkan loader is opened with dlopen at canvas creation, so binaries
//   start on systems without Vulkan and fall back to Blend2D.
// * One pipeline draws every primitive as an instanced quad; the fragment
//   shader computes analytic coverage (rounded-rect SDF, erf-based Gaussian
//   shadow, linear gradient). Shapes and gradient stops live in host-visible
//   storage buffers, two frames in flight.
// * Dirty rects: drawing goes to a persistent offscreen image with the
//   scissor set to (damage & clip), so pixels outside the damage keep the
//   previous frame. The image is then copied to the acquired swap chain image
//   and presented with FIFO (vsync), which paces animation to the display
//   refresh (120 Hz on a 120 Hz monitor).
// * AUTO uses Vulkan only on a real GPU. Before touching the loader it
//   checks /dev/dri for a render node bound to a kernel GPU driver that has
//   a Vulkan driver (see hardware_gpu_present), so VMs such as VirtualBox
//   (vmwgfx) and containers never load the Vulkan driver stack at all. Then
//   it rejects CPU implementations (lavapipe, llvmpipe, SwiftShader): with
//   them, Blend2D is faster and uses far less memory (an empty lavapipe
//   device alone holds 17-21 MB of private memory).

#include "render_impl.hpp"

#if defined(MIYOV_HAVE_VULKAN)

#define VK_NO_PROTOTYPES
#if defined(MIYOV_HAVE_X11)
#include <X11/Xlib.h>
#define VK_USE_PLATFORM_XLIB_KHR
#endif
#if defined(MIYOV_HAVE_WAYLAND)
struct wl_display;
struct wl_surface;
#define VK_USE_PLATFORM_WAYLAND_KHR
#endif
#include <vulkan/vulkan.h>

#include "shaders/shapes_spv.h"

#include <dirent.h>
#include <dlfcn.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <limits>
#include <iterator>
#include <string>
#include <unordered_map>

namespace miyov::render {
namespace {

constexpr uint32_t kFramesInFlight = 2;
constexpr uint64_t kFenceTimeoutNs = 2'000'000'000ULL; // 2 s

struct alignas(16) GpuShape {
    float quad[4];
    float rect[4];
    float radii[4];
    float color[4];
    float params[4]; // kind, sigma, first stop, stop count
    float grad[4];
};
static_assert(sizeof(GpuShape) == 96, "std430 layout");

struct GpuStop {
    float color[4];
    float offset[4];
};
static_assert(sizeof(GpuStop) == 32, "std430 layout");

enum ShapeKind : uint32_t { kSolid = 0, kShadow = 1, kGradient = 2, kImage = 3 };

// Glyph atlas pages and other mv_image_view images live in one host-visible
// storage buffer ("image arena", binding 2) that the fragment shader reads
// bytes from. Images only ever grow by appending (atlas pages are
// append-only), so in-flight frames never see their pixels change.
struct ImageSlot {
    uint64_t version = 0;
    uint32_t offset = 0; // bytes, 4-aligned
    uint32_t bytes = 0;
    int32_t width = 0;
    int32_t height = 0;
    int32_t stride = 0;
    uint32_t format = 0;
    uint64_t last_frame = 0;
};
constexpr VkDeviceSize kArenaResetBytes = 16U * 1024U * 1024U;
// 64 MB = 2^24 words: every word offset is exact as a float.
constexpr VkDeviceSize kArenaMaxBytes = 64U * 1024U * 1024U;


struct Batch {
    bool clear = false;
    VkRect2D scissor{};
    VkClearValue clear_value{};
    uint32_t first = 0;
    uint32_t count = 0;
};

// clang-format off
#define MV_VK_INSTANCE_FUNCS(X)                       \
    X(vkDestroyInstance)                              \
    X(vkEnumeratePhysicalDevices)                     \
    X(vkGetPhysicalDeviceProperties)                  \
    X(vkGetPhysicalDeviceQueueFamilyProperties)       \
    X(vkGetPhysicalDeviceMemoryProperties)            \
    X(vkGetPhysicalDeviceSurfaceSupportKHR)           \
    X(vkGetPhysicalDeviceSurfaceCapabilitiesKHR)      \
    X(vkGetPhysicalDeviceSurfaceFormatsKHR)           \
    X(vkEnumerateDeviceExtensionProperties)           \
    X(vkDestroySurfaceKHR)                            \
    X(vkCreateDevice)                                 \
    X(vkGetDeviceProcAddr)

#define MV_VK_DEVICE_FUNCS(X)                         \
    X(vkDestroyDevice) X(vkGetDeviceQueue) X(vkDeviceWaitIdle)                         \
    X(vkCreateSwapchainKHR) X(vkDestroySwapchainKHR) X(vkGetSwapchainImagesKHR)       \
    X(vkAcquireNextImageKHR) X(vkQueuePresentKHR) X(vkQueueSubmit)                    \
    X(vkCreateImage) X(vkDestroyImage) X(vkGetImageMemoryRequirements)                \
    X(vkBindImageMemory) X(vkCreateImageView) X(vkDestroyImageView)                   \
    X(vkAllocateMemory) X(vkFreeMemory) X(vkMapMemory) X(vkUnmapMemory)               \
    X(vkCreateBuffer) X(vkDestroyBuffer) X(vkGetBufferMemoryRequirements)             \
    X(vkBindBufferMemory) X(vkCreateRenderPass) X(vkDestroyRenderPass)                \
    X(vkCreateFramebuffer) X(vkDestroyFramebuffer) X(vkCreateShaderModule)            \
    X(vkDestroyShaderModule) X(vkCreateDescriptorSetLayout)                           \
    X(vkDestroyDescriptorSetLayout) X(vkCreatePipelineLayout)                         \
    X(vkDestroyPipelineLayout) X(vkCreateGraphicsPipelines) X(vkDestroyPipeline)      \
    X(vkCreateDescriptorPool) X(vkDestroyDescriptorPool) X(vkAllocateDescriptorSets)  \
    X(vkUpdateDescriptorSets) X(vkCreateCommandPool) X(vkDestroyCommandPool)          \
    X(vkAllocateCommandBuffers) X(vkResetCommandBuffer) X(vkBeginCommandBuffer)       \
    X(vkEndCommandBuffer) X(vkCmdBeginRenderPass) X(vkCmdEndRenderPass)               \
    X(vkCmdBindPipeline) X(vkCmdBindDescriptorSets) X(vkCmdPushConstants)             \
    X(vkCmdSetViewport) X(vkCmdSetScissor) X(vkCmdDraw) X(vkCmdClearAttachments)      \
    X(vkCmdPipelineBarrier) X(vkCmdCopyImage) X(vkCreateSemaphore)                    \
    X(vkDestroySemaphore) X(vkCreateFence) X(vkDestroyFence) X(vkWaitForFences)       \
    X(vkResetFences)
// clang-format on

struct HostBuffer {
    VkBuffer buffer = VK_NULL_HANDLE;
    VkDeviceMemory memory = VK_NULL_HANDLE;
    void *mapped = nullptr;
    VkDeviceSize capacity = 0;
};

struct FrameSlot {
    VkCommandBuffer cmd = VK_NULL_HANDLE;
    VkFence fence = VK_NULL_HANDLE;
    VkSemaphore image_available = VK_NULL_HANDLE;
    VkDescriptorSet set = VK_NULL_HANDLE;
    HostBuffer shapes;
    HostBuffer stops;
    bool set_dirty = true;
};

class VulkanBackend final : public Backend {
  public:
    VulkanBackend(const mv_surface_desc &s, bool allow_cpu) : surface_desc_(s), allow_cpu_(allow_cpu) {}
    ~VulkanBackend() override { destroy_all(); }

    mv_result init();

    uint32_t kind() const override { return MV_RENDER_BACKEND_VULKAN; }
    const char *description() const override { return description_.c_str(); }
    bool transparent() const override {
        return composite_alpha_ == VK_COMPOSITE_ALPHA_PRE_MULTIPLIED_BIT_KHR;
    }
    mv_result resize(const mv_surface_desc &s) override;
    mv_result begin_frame(const mv_irect &damage) override;
    mv_result end_frame(const mv_irect &damage) override;
    void set_clip(const mv_irect &c) override { clip_ = c; }
    mv_result clear(const mv_color &color) override;
    mv_result fill_rounded_rect(const mv_rect &r, const mv_corner_radii &radii,
                                const mv_color &color) override;
    mv_result fill_linear_gradient(const mv_rect &r, mv_point start, mv_point end,
                                   const StopList &stops) override;
    mv_result draw_shadow(const mv_rect &r, const mv_corner_radii &radii, float sigma, mv_point offset,
                          const mv_color &color) override;
    mv_result draw_image_quads(const mv_image_view &image, const mv_image_quad *quads, size_t count,
                               const mv_color &color) override;
    void trim() override;

  private:
    mv_result upload_image(const mv_image_view &image, ImageSlot *&out);
    mv_result grow_arena(VkDeviceSize bytes);
    void reset_arena();
    bool load_loader();
    mv_result create_instance();
    mv_result create_surface();
    mv_result pick_device();
    mv_result create_device();
    mv_result create_pipeline();
    mv_result create_frames();
    mv_result create_swapchain();
    mv_result create_offscreen();
    void destroy_swapchain();
    void destroy_offscreen();
    void destroy_all();
    mv_result ensure_buffer(HostBuffer &buf, VkDeviceSize bytes, bool &grown);
    void destroy_buffer(HostBuffer &buf);
    int32_t find_memory(uint32_t type_bits, VkMemoryPropertyFlags flags) const;
    void push_shape(const GpuShape &shape);
    mv_result record_and_submit(uint32_t image_index);

    mv_surface_desc surface_desc_;
    bool allow_cpu_;
    std::string description_ = "vulkan";

    void *lib_ = nullptr;
    PFN_vkGetInstanceProcAddr vkGetInstanceProcAddr = nullptr;
    PFN_vkCreateInstance vkCreateInstance = nullptr;
    PFN_vkEnumerateInstanceExtensionProperties vkEnumerateInstanceExtensionProperties = nullptr;
#if defined(MIYOV_HAVE_X11)
    PFN_vkCreateXlibSurfaceKHR vkCreateXlibSurfaceKHR = nullptr;
#endif
#if defined(MIYOV_HAVE_WAYLAND)
    PFN_vkCreateWaylandSurfaceKHR vkCreateWaylandSurfaceKHR = nullptr;
#endif
#define MV_DECLARE(name) PFN_##name name = nullptr;
    MV_VK_INSTANCE_FUNCS(MV_DECLARE)
    MV_VK_DEVICE_FUNCS(MV_DECLARE)
#undef MV_DECLARE

    VkInstance instance_ = VK_NULL_HANDLE;
    VkSurfaceKHR surface_ = VK_NULL_HANDLE;
    VkPhysicalDevice physical_ = VK_NULL_HANDLE;
    VkPhysicalDeviceMemoryProperties memory_props_{};
    uint32_t queue_family_ = 0;
    VkDevice device_ = VK_NULL_HANDLE;
    VkQueue queue_ = VK_NULL_HANDLE;

    VkSurfaceFormatKHR format_{};
    VkCompositeAlphaFlagBitsKHR composite_alpha_ = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR;
    VkSwapchainKHR swapchain_ = VK_NULL_HANDLE;
    VkExtent2D swap_extent_{0, 0};
    std::vector<VkImage> swap_images_;
    std::vector<VkSemaphore> render_finished_; // one per swap chain image
    bool swapchain_dirty_ = false;

    VkImage offscreen_ = VK_NULL_HANDLE;
    VkDeviceMemory offscreen_memory_ = VK_NULL_HANDLE;
    VkImageView offscreen_view_ = VK_NULL_HANDLE;
    VkFramebuffer framebuffer_ = VK_NULL_HANDLE;
    bool offscreen_fresh_ = true;

    VkRenderPass render_pass_ = VK_NULL_HANDLE;
    VkDescriptorSetLayout set_layout_ = VK_NULL_HANDLE;
    VkPipelineLayout pipeline_layout_ = VK_NULL_HANDLE;
    VkPipeline pipeline_ = VK_NULL_HANDLE;
    VkDescriptorPool descriptor_pool_ = VK_NULL_HANDLE;
    VkCommandPool command_pool_ = VK_NULL_HANDLE;
    std::array<FrameSlot, kFramesInFlight> frames_{};
    uint32_t frame_ = 0;

    // Per-frame recording.
    std::vector<GpuShape> shapes_;
    std::vector<GpuStop> stops_;
    std::vector<Batch> batches_;
    mv_irect clip_{0, 0, 0, 0};

    HostBuffer arena_;
    VkDeviceSize arena_used_ = 0;
    std::unordered_map<uint64_t, ImageSlot> slots_;
    uint64_t frame_counter_ = 0;
};

bool VulkanBackend::load_loader() {
    lib_ = dlopen("libvulkan.so.1", RTLD_NOW | RTLD_LOCAL);
    if (lib_ == nullptr) {
        lib_ = dlopen("libvulkan.so", RTLD_NOW | RTLD_LOCAL);
    }
    if (lib_ == nullptr) {
        return false;
    }
    vkGetInstanceProcAddr =
        reinterpret_cast<PFN_vkGetInstanceProcAddr>(dlsym(lib_, "vkGetInstanceProcAddr"));
    if (vkGetInstanceProcAddr == nullptr) {
        return false;
    }
    vkCreateInstance = reinterpret_cast<PFN_vkCreateInstance>(
        vkGetInstanceProcAddr(VK_NULL_HANDLE, "vkCreateInstance"));
    vkEnumerateInstanceExtensionProperties = reinterpret_cast<PFN_vkEnumerateInstanceExtensionProperties>(
        vkGetInstanceProcAddr(VK_NULL_HANDLE, "vkEnumerateInstanceExtensionProperties"));
    return vkCreateInstance != nullptr && vkEnumerateInstanceExtensionProperties != nullptr;
}

mv_result VulkanBackend::create_instance() {
    const char *platform_ext = nullptr;
#if defined(MIYOV_HAVE_X11)
    if (surface_desc_.kind == MV_SURFACE_X11) {
        platform_ext = VK_KHR_XLIB_SURFACE_EXTENSION_NAME;
    }
#endif
#if defined(MIYOV_HAVE_WAYLAND)
    if (surface_desc_.kind == MV_SURFACE_WAYLAND) {
        platform_ext = VK_KHR_WAYLAND_SURFACE_EXTENSION_NAME;
    }
#endif
    if (platform_ext == nullptr) {
        return MV_ERROR_UNSUPPORTED;
    }
    uint32_t count = 0;
    vkEnumerateInstanceExtensionProperties(nullptr, &count, nullptr);
    std::vector<VkExtensionProperties> props(count);
    vkEnumerateInstanceExtensionProperties(nullptr, &count, props.data());
    auto has = [&](const char *name) {
        return std::any_of(props.begin(), props.end(), [name](const VkExtensionProperties &p) {
            return std::strcmp(p.extensionName, name) == 0;
        });
    };
    if (!has(VK_KHR_SURFACE_EXTENSION_NAME) || !has(platform_ext)) {
        return MV_ERROR_UNSUPPORTED;
    }
    const char *extensions[] = {VK_KHR_SURFACE_EXTENSION_NAME, platform_ext};
    VkApplicationInfo app{};
    app.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO;
    app.pApplicationName = "MiyovUI";
    app.pEngineName = "miyov-render";
    app.apiVersion = VK_API_VERSION_1_0;
    VkInstanceCreateInfo info{};
    info.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO;
    info.pApplicationInfo = &app;
    info.enabledExtensionCount = 2;
    info.ppEnabledExtensionNames = extensions;
    if (vkCreateInstance(&info, nullptr, &instance_) != VK_SUCCESS) {
        return MV_ERROR_UNSUPPORTED;
    }
#define MV_LOAD(name) name = reinterpret_cast<PFN_##name>(vkGetInstanceProcAddr(instance_, #name));
    MV_VK_INSTANCE_FUNCS(MV_LOAD)
#undef MV_LOAD
#if defined(MIYOV_HAVE_X11)
    vkCreateXlibSurfaceKHR = reinterpret_cast<PFN_vkCreateXlibSurfaceKHR>(
        vkGetInstanceProcAddr(instance_, "vkCreateXlibSurfaceKHR"));
#endif
#if defined(MIYOV_HAVE_WAYLAND)
    vkCreateWaylandSurfaceKHR = reinterpret_cast<PFN_vkCreateWaylandSurfaceKHR>(
        vkGetInstanceProcAddr(instance_, "vkCreateWaylandSurfaceKHR"));
#endif
    return vkGetDeviceProcAddr != nullptr ? MV_OK : MV_ERROR_UNSUPPORTED;
}

mv_result VulkanBackend::create_surface() {
    VkResult r = VK_ERROR_EXTENSION_NOT_PRESENT;
#if defined(MIYOV_HAVE_X11)
    if (surface_desc_.kind == MV_SURFACE_X11 && vkCreateXlibSurfaceKHR != nullptr) {
        VkXlibSurfaceCreateInfoKHR info{};
        info.sType = VK_STRUCTURE_TYPE_XLIB_SURFACE_CREATE_INFO_KHR;
        info.dpy = static_cast<Display *>(surface_desc_.native_display);
        info.window = static_cast<Window>(reinterpret_cast<uintptr_t>(surface_desc_.native_window));
        r = vkCreateXlibSurfaceKHR(instance_, &info, nullptr, &surface_);
    }
#endif
#if defined(MIYOV_HAVE_WAYLAND)
    if (surface_desc_.kind == MV_SURFACE_WAYLAND && vkCreateWaylandSurfaceKHR != nullptr) {
        VkWaylandSurfaceCreateInfoKHR info{};
        info.sType = VK_STRUCTURE_TYPE_WAYLAND_SURFACE_CREATE_INFO_KHR;
        info.display = static_cast<wl_display *>(surface_desc_.native_display);
        info.surface = static_cast<wl_surface *>(surface_desc_.native_window);
        r = vkCreateWaylandSurfaceKHR(instance_, &info, nullptr, &surface_);
    }
#endif
    return r == VK_SUCCESS ? MV_OK : MV_ERROR_UNSUPPORTED;
}

mv_result VulkanBackend::pick_device() {
    uint32_t count = 0;
    vkEnumeratePhysicalDevices(instance_, &count, nullptr);
    std::vector<VkPhysicalDevice> devices(count);
    vkEnumeratePhysicalDevices(instance_, &count, devices.data());
    int best_score = -1;
    for (VkPhysicalDevice dev : devices) {
        VkPhysicalDeviceProperties props{};
        vkGetPhysicalDeviceProperties(dev, &props);
        int score = 0;
        switch (props.deviceType) {
        case VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU: score = 4; break;
        case VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU: score = 3; break;
        case VK_PHYSICAL_DEVICE_TYPE_VIRTUAL_GPU: score = 2; break;
        case VK_PHYSICAL_DEVICE_TYPE_CPU: score = allow_cpu_ ? 1 : -1; break;
        default: score = 1; break;
        }
        if (score <= best_score) {
            continue;
        }
        uint32_t ext_count = 0;
        vkEnumerateDeviceExtensionProperties(dev, nullptr, &ext_count, nullptr);
        std::vector<VkExtensionProperties> exts(ext_count);
        vkEnumerateDeviceExtensionProperties(dev, nullptr, &ext_count, exts.data());
        const bool has_swapchain = std::any_of(exts.begin(), exts.end(), [](const VkExtensionProperties &e) {
            return std::strcmp(e.extensionName, VK_KHR_SWAPCHAIN_EXTENSION_NAME) == 0;
        });
        if (!has_swapchain) {
            continue;
        }
        uint32_t qcount = 0;
        vkGetPhysicalDeviceQueueFamilyProperties(dev, &qcount, nullptr);
        std::vector<VkQueueFamilyProperties> queues(qcount);
        vkGetPhysicalDeviceQueueFamilyProperties(dev, &qcount, queues.data());
        for (uint32_t i = 0; i < qcount; ++i) {
            VkBool32 present = VK_FALSE;
            vkGetPhysicalDeviceSurfaceSupportKHR(dev, i, surface_, &present);
            if ((queues[i].queueFlags & VK_QUEUE_GRAPHICS_BIT) != 0U && present == VK_TRUE) {
                best_score = score;
                physical_ = dev;
                queue_family_ = i;
                description_ = std::string("vulkan (") + props.deviceName + ")";
                break;
            }
        }
    }
    if (physical_ == VK_NULL_HANDLE) {
        return MV_ERROR_UNSUPPORTED;
    }
    vkGetPhysicalDeviceMemoryProperties(physical_, &memory_props_);
    return MV_OK;
}

mv_result VulkanBackend::create_device() {
    const float priority = 1.0f;
    VkDeviceQueueCreateInfo queue{};
    queue.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO;
    queue.queueFamilyIndex = queue_family_;
    queue.queueCount = 1;
    queue.pQueuePriorities = &priority;
    const char *extensions[] = {VK_KHR_SWAPCHAIN_EXTENSION_NAME};
    VkDeviceCreateInfo info{};
    info.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO;
    info.queueCreateInfoCount = 1;
    info.pQueueCreateInfos = &queue;
    info.enabledExtensionCount = 1;
    info.ppEnabledExtensionNames = extensions;
    if (vkCreateDevice(physical_, &info, nullptr, &device_) != VK_SUCCESS) {
        return MV_ERROR_UNSUPPORTED;
    }
    bool missing = false;
#define MV_LOAD(name)                                                                              \
    name = reinterpret_cast<PFN_##name>(vkGetDeviceProcAddr(device_, #name));                      \
    missing = missing || name == nullptr;
    MV_VK_DEVICE_FUNCS(MV_LOAD)
#undef MV_LOAD
    if (missing) {
        auto destroy = reinterpret_cast<PFN_vkDestroyDevice>(vkGetDeviceProcAddr(device_, "vkDestroyDevice"));
        if (destroy != nullptr) {
            destroy(device_, nullptr);
        }
        device_ = VK_NULL_HANDLE;
        return MV_ERROR_UNSUPPORTED;
    }
    vkGetDeviceQueue(device_, queue_family_, 0, &queue_);

    // Surface format: 8-bit BGRA/RGBA UNORM (blending in display space, like
    // Direct2D and Blend2D).
    uint32_t count = 0;
    vkGetPhysicalDeviceSurfaceFormatsKHR(physical_, surface_, &count, nullptr);
    std::vector<VkSurfaceFormatKHR> formats(count);
    vkGetPhysicalDeviceSurfaceFormatsKHR(physical_, surface_, &count, formats.data());
    if (formats.empty()) {
        return MV_ERROR_UNSUPPORTED;
    }
    format_ = formats[0];
    for (const VkSurfaceFormatKHR &f : formats) {
        if (f.format == VK_FORMAT_B8G8R8A8_UNORM || f.format == VK_FORMAT_R8G8B8A8_UNORM) {
            format_ = f;
            break;
        }
    }
    return MV_OK;
}

mv_result VulkanBackend::create_pipeline() {
    VkAttachmentDescription color{};
    color.format = format_.format;
    color.samples = VK_SAMPLE_COUNT_1_BIT;
    color.loadOp = VK_ATTACHMENT_LOAD_OP_LOAD; // keep pixels outside the damage
    color.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    color.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    color.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    color.initialLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    color.finalLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    VkAttachmentReference ref{0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
    VkSubpassDescription subpass{};
    subpass.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
    subpass.colorAttachmentCount = 1;
    subpass.pColorAttachments = &ref;
    VkRenderPassCreateInfo rp{};
    rp.sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO;
    rp.attachmentCount = 1;
    rp.pAttachments = &color;
    rp.subpassCount = 1;
    rp.pSubpasses = &subpass;
    if (vkCreateRenderPass(device_, &rp, nullptr, &render_pass_) != VK_SUCCESS) {
        return MV_ERROR_PLATFORM;
    }

    VkDescriptorSetLayoutBinding bindings[3]{};
    bindings[0].binding = 0;
    bindings[0].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
    bindings[0].descriptorCount = 1;
    bindings[0].stageFlags = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT;
    bindings[1].binding = 1;
    bindings[1].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
    bindings[1].descriptorCount = 1;
    bindings[1].stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
    bindings[2].binding = 2;
    bindings[2].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
    bindings[2].descriptorCount = 1;
    bindings[2].stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
    VkDescriptorSetLayoutCreateInfo dsl{};
    dsl.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
    dsl.bindingCount = 3;
    dsl.pBindings = bindings;
    if (vkCreateDescriptorSetLayout(device_, &dsl, nullptr, &set_layout_) != VK_SUCCESS) {
        return MV_ERROR_PLATFORM;
    }
    VkPushConstantRange push{VK_SHADER_STAGE_VERTEX_BIT, 0, 8};
    VkPipelineLayoutCreateInfo pl{};
    pl.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
    pl.setLayoutCount = 1;
    pl.pSetLayouts = &set_layout_;
    pl.pushConstantRangeCount = 1;
    pl.pPushConstantRanges = &push;
    if (vkCreatePipelineLayout(device_, &pl, nullptr, &pipeline_layout_) != VK_SUCCESS) {
        return MV_ERROR_PLATFORM;
    }

    auto make_module = [this](const uint32_t *code, size_t bytes, VkShaderModule &out) {
        VkShaderModuleCreateInfo info{};
        info.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO;
        info.codeSize = bytes;
        info.pCode = code;
        return vkCreateShaderModule(device_, &info, nullptr, &out) == VK_SUCCESS;
    };
    VkShaderModule vert = VK_NULL_HANDLE;
    VkShaderModule frag = VK_NULL_HANDLE;
    if (!make_module(spv::kShapesVert, sizeof(spv::kShapesVert), vert) ||
        !make_module(spv::kShapesFrag, sizeof(spv::kShapesFrag), frag)) {
        if (vert != VK_NULL_HANDLE) {
            vkDestroyShaderModule(device_, vert, nullptr);
        }
        return MV_ERROR_PLATFORM;
    }
    VkPipelineShaderStageCreateInfo stages[2]{};
    stages[0].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    stages[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
    stages[0].module = vert;
    stages[0].pName = "main";
    stages[1].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    stages[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
    stages[1].module = frag;
    stages[1].pName = "main";
    VkPipelineVertexInputStateCreateInfo vertex_input{};
    vertex_input.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO;
    VkPipelineInputAssemblyStateCreateInfo assembly{};
    assembly.sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO;
    assembly.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    VkPipelineViewportStateCreateInfo viewport{};
    viewport.sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO;
    viewport.viewportCount = 1;
    viewport.scissorCount = 1;
    VkPipelineRasterizationStateCreateInfo raster{};
    raster.sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO;
    raster.polygonMode = VK_POLYGON_MODE_FILL;
    raster.cullMode = VK_CULL_MODE_NONE;
    raster.frontFace = VK_FRONT_FACE_CLOCKWISE;
    raster.lineWidth = 1.0f;
    VkPipelineMultisampleStateCreateInfo msaa{};
    msaa.sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO;
    msaa.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
    VkPipelineColorBlendAttachmentState blend{};
    blend.blendEnable = VK_TRUE; // premultiplied source-over
    blend.srcColorBlendFactor = VK_BLEND_FACTOR_ONE;
    blend.dstColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
    blend.colorBlendOp = VK_BLEND_OP_ADD;
    blend.srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
    blend.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
    blend.alphaBlendOp = VK_BLEND_OP_ADD;
    blend.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT |
                           VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
    VkPipelineColorBlendStateCreateInfo blend_state{};
    blend_state.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO;
    blend_state.attachmentCount = 1;
    blend_state.pAttachments = &blend;
    const VkDynamicState dynamic_states[] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
    VkPipelineDynamicStateCreateInfo dynamic{};
    dynamic.sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO;
    dynamic.dynamicStateCount = 2;
    dynamic.pDynamicStates = dynamic_states;
    VkGraphicsPipelineCreateInfo info{};
    info.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO;
    info.stageCount = 2;
    info.pStages = stages;
    info.pVertexInputState = &vertex_input;
    info.pInputAssemblyState = &assembly;
    info.pViewportState = &viewport;
    info.pRasterizationState = &raster;
    info.pMultisampleState = &msaa;
    info.pColorBlendState = &blend_state;
    info.pDynamicState = &dynamic;
    info.layout = pipeline_layout_;
    info.renderPass = render_pass_;
    const VkResult r = vkCreateGraphicsPipelines(device_, VK_NULL_HANDLE, 1, &info, nullptr, &pipeline_);
    vkDestroyShaderModule(device_, vert, nullptr);
    vkDestroyShaderModule(device_, frag, nullptr);
    return r == VK_SUCCESS ? MV_OK : MV_ERROR_PLATFORM;
}

mv_result VulkanBackend::create_frames() {
    VkCommandPoolCreateInfo pool{};
    pool.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
    pool.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
    pool.queueFamilyIndex = queue_family_;
    if (vkCreateCommandPool(device_, &pool, nullptr, &command_pool_) != VK_SUCCESS) {
        return MV_ERROR_PLATFORM;
    }
    VkDescriptorPoolSize size{VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 3 * kFramesInFlight};
    VkDescriptorPoolCreateInfo dp{};
    dp.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
    dp.maxSets = kFramesInFlight;
    dp.poolSizeCount = 1;
    dp.pPoolSizes = &size;
    if (vkCreateDescriptorPool(device_, &dp, nullptr, &descriptor_pool_) != VK_SUCCESS) {
        return MV_ERROR_PLATFORM;
    }
    for (FrameSlot &f : frames_) {
        VkCommandBufferAllocateInfo cb{};
        cb.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
        cb.commandPool = command_pool_;
        cb.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
        cb.commandBufferCount = 1;
        VkFenceCreateInfo fence{};
        fence.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;
        fence.flags = VK_FENCE_CREATE_SIGNALED_BIT;
        VkSemaphoreCreateInfo sem{};
        sem.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO;
        VkDescriptorSetAllocateInfo ds{};
        ds.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
        ds.descriptorPool = descriptor_pool_;
        ds.descriptorSetCount = 1;
        ds.pSetLayouts = &set_layout_;
        bool grown = false;
        if (vkAllocateCommandBuffers(device_, &cb, &f.cmd) != VK_SUCCESS ||
            vkCreateFence(device_, &fence, nullptr, &f.fence) != VK_SUCCESS ||
            vkCreateSemaphore(device_, &sem, nullptr, &f.image_available) != VK_SUCCESS ||
            vkAllocateDescriptorSets(device_, &ds, &f.set) != VK_SUCCESS ||
            ensure_buffer(f.shapes, 64 * sizeof(GpuShape), grown) != MV_OK ||
            ensure_buffer(f.stops, 16 * sizeof(GpuStop), grown) != MV_OK) {
            return MV_ERROR_PLATFORM;
        }
    }
    bool grown = false;
    return ensure_buffer(arena_, 4096, grown) == MV_OK ? MV_OK : MV_ERROR_PLATFORM;
}

int32_t VulkanBackend::find_memory(uint32_t type_bits, VkMemoryPropertyFlags flags) const {
    for (uint32_t i = 0; i < memory_props_.memoryTypeCount; ++i) {
        if ((type_bits & (1U << i)) != 0U &&
            (memory_props_.memoryTypes[i].propertyFlags & flags) == flags) {
            return static_cast<int32_t>(i);
        }
    }
    return -1;
}

mv_result VulkanBackend::ensure_buffer(HostBuffer &buf, VkDeviceSize bytes, bool &grown) {
    if (buf.capacity >= bytes) {
        return MV_OK;
    }
    destroy_buffer(buf);
    VkDeviceSize capacity = 4096;
    while (capacity < bytes) {
        capacity *= 2;
    }
    VkBufferCreateInfo info{};
    info.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
    info.size = capacity;
    info.usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT;
    info.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    if (vkCreateBuffer(device_, &info, nullptr, &buf.buffer) != VK_SUCCESS) {
        return MV_ERROR_OUT_OF_MEMORY;
    }
    VkMemoryRequirements req{};
    vkGetBufferMemoryRequirements(device_, buf.buffer, &req);
    const int32_t type = find_memory(req.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
                                                             VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
    if (type < 0) {
        return MV_ERROR_UNSUPPORTED;
    }
    VkMemoryAllocateInfo alloc{};
    alloc.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
    alloc.allocationSize = req.size;
    alloc.memoryTypeIndex = static_cast<uint32_t>(type);
    if (vkAllocateMemory(device_, &alloc, nullptr, &buf.memory) != VK_SUCCESS ||
        vkBindBufferMemory(device_, buf.buffer, buf.memory, 0) != VK_SUCCESS ||
        vkMapMemory(device_, buf.memory, 0, VK_WHOLE_SIZE, 0, &buf.mapped) != VK_SUCCESS) {
        return MV_ERROR_OUT_OF_MEMORY;
    }
    buf.capacity = capacity;
    grown = true;
    return MV_OK;
}

void VulkanBackend::destroy_buffer(HostBuffer &buf) {
    if (buf.memory != VK_NULL_HANDLE) {
        if (buf.mapped != nullptr) {
            vkUnmapMemory(device_, buf.memory);
        }
        vkFreeMemory(device_, buf.memory, nullptr);
    }
    if (buf.buffer != VK_NULL_HANDLE) {
        vkDestroyBuffer(device_, buf.buffer, nullptr);
    }
    buf = HostBuffer{};
}

mv_result VulkanBackend::create_swapchain() {
    VkSurfaceCapabilitiesKHR caps{};
    if (vkGetPhysicalDeviceSurfaceCapabilitiesKHR(physical_, surface_, &caps) != VK_SUCCESS) {
        return MV_ERROR_PLATFORM;
    }
    VkExtent2D extent = caps.currentExtent;
    if (extent.width == std::numeric_limits<uint32_t>::max()) {
        extent.width = static_cast<uint32_t>(surface_desc_.pixel_width);
        extent.height = static_cast<uint32_t>(surface_desc_.pixel_height);
    }
    extent.width = std::clamp(extent.width, caps.minImageExtent.width, caps.maxImageExtent.width);
    extent.height = std::clamp(extent.height, caps.minImageExtent.height, caps.maxImageExtent.height);
    swap_extent_ = extent;
    if (extent.width == 0 || extent.height == 0) {
        return MV_OK; // minimized: no swap chain until it has a size
    }
    if ((caps.supportedUsageFlags & VK_IMAGE_USAGE_TRANSFER_DST_BIT) == 0U) {
        return MV_ERROR_UNSUPPORTED;
    }
    const bool transparent = (surface_desc_.flags & MV_SURFACE_FLAG_TRANSPARENT) != 0U;
    const VkCompositeAlphaFlagBitsKHR preferred[] = {
        transparent ? VK_COMPOSITE_ALPHA_PRE_MULTIPLIED_BIT_KHR : VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR,
        VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR, VK_COMPOSITE_ALPHA_INHERIT_BIT_KHR,
        VK_COMPOSITE_ALPHA_PRE_MULTIPLIED_BIT_KHR, VK_COMPOSITE_ALPHA_POST_MULTIPLIED_BIT_KHR};
    for (VkCompositeAlphaFlagBitsKHR a : preferred) {
        if ((caps.supportedCompositeAlpha & static_cast<VkCompositeAlphaFlagsKHR>(a)) != 0U) {
            composite_alpha_ = a;
            break;
        }
    }
    uint32_t image_count = std::max(caps.minImageCount, 2U);
    if (caps.maxImageCount > 0) {
        image_count = std::min(image_count, caps.maxImageCount);
    }
    VkSwapchainKHR old = swapchain_;
    VkSwapchainCreateInfoKHR info{};
    info.sType = VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR;
    info.surface = surface_;
    info.minImageCount = image_count;
    info.imageFormat = format_.format;
    info.imageColorSpace = format_.colorSpace;
    info.imageExtent = extent;
    info.imageArrayLayers = 1;
    info.imageUsage = VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    info.imageSharingMode = VK_SHARING_MODE_EXCLUSIVE;
    info.preTransform = caps.currentTransform;
    info.compositeAlpha = composite_alpha_;
    info.presentMode = VK_PRESENT_MODE_FIFO_KHR; // vsync; always supported
    info.clipped = VK_TRUE;
    info.oldSwapchain = old;
    if (vkCreateSwapchainKHR(device_, &info, nullptr, &swapchain_) != VK_SUCCESS) {
        swapchain_ = old;
        return MV_ERROR_PLATFORM;
    }
    if (old != VK_NULL_HANDLE) {
        vkDestroySwapchainKHR(device_, old, nullptr);
    }
    uint32_t count = 0;
    vkGetSwapchainImagesKHR(device_, swapchain_, &count, nullptr);
    swap_images_.resize(count);
    vkGetSwapchainImagesKHR(device_, swapchain_, &count, swap_images_.data());
    for (VkSemaphore s : render_finished_) {
        vkDestroySemaphore(device_, s, nullptr);
    }
    render_finished_.assign(count, VK_NULL_HANDLE);
    for (VkSemaphore &s : render_finished_) {
        VkSemaphoreCreateInfo sem{};
        sem.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO;
        if (vkCreateSemaphore(device_, &sem, nullptr, &s) != VK_SUCCESS) {
            return MV_ERROR_PLATFORM;
        }
    }
    swapchain_dirty_ = false;
    return MV_OK;
}

void VulkanBackend::destroy_swapchain() {
    for (VkSemaphore s : render_finished_) {
        vkDestroySemaphore(device_, s, nullptr);
    }
    render_finished_.clear();
    swap_images_.clear();
    if (swapchain_ != VK_NULL_HANDLE) {
        vkDestroySwapchainKHR(device_, swapchain_, nullptr);
        swapchain_ = VK_NULL_HANDLE;
    }
}

mv_result VulkanBackend::create_offscreen() {
    VkImageCreateInfo info{};
    info.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
    info.imageType = VK_IMAGE_TYPE_2D;
    info.format = format_.format;
    info.extent = VkExtent3D{static_cast<uint32_t>(surface_desc_.pixel_width),
                             static_cast<uint32_t>(surface_desc_.pixel_height), 1};
    info.mipLevels = 1;
    info.arrayLayers = 1;
    info.samples = VK_SAMPLE_COUNT_1_BIT;
    info.tiling = VK_IMAGE_TILING_OPTIMAL;
    info.usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
    info.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    info.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    if (vkCreateImage(device_, &info, nullptr, &offscreen_) != VK_SUCCESS) {
        return MV_ERROR_OUT_OF_MEMORY;
    }
    VkMemoryRequirements req{};
    vkGetImageMemoryRequirements(device_, offscreen_, &req);
    int32_t type = find_memory(req.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    if (type < 0) {
        type = find_memory(req.memoryTypeBits, 0);
    }
    VkMemoryAllocateInfo alloc{};
    alloc.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
    alloc.allocationSize = req.size;
    alloc.memoryTypeIndex = static_cast<uint32_t>(std::max(type, 0));
    if (type < 0 || vkAllocateMemory(device_, &alloc, nullptr, &offscreen_memory_) != VK_SUCCESS ||
        vkBindImageMemory(device_, offscreen_, offscreen_memory_, 0) != VK_SUCCESS) {
        return MV_ERROR_OUT_OF_MEMORY;
    }
    VkImageViewCreateInfo view{};
    view.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
    view.image = offscreen_;
    view.viewType = VK_IMAGE_VIEW_TYPE_2D;
    view.format = format_.format;
    view.subresourceRange = VkImageSubresourceRange{VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    if (vkCreateImageView(device_, &view, nullptr, &offscreen_view_) != VK_SUCCESS) {
        return MV_ERROR_PLATFORM;
    }
    VkFramebufferCreateInfo fb{};
    fb.sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO;
    fb.renderPass = render_pass_;
    fb.attachmentCount = 1;
    fb.pAttachments = &offscreen_view_;
    fb.width = info.extent.width;
    fb.height = info.extent.height;
    fb.layers = 1;
    if (vkCreateFramebuffer(device_, &fb, nullptr, &framebuffer_) != VK_SUCCESS) {
        return MV_ERROR_PLATFORM;
    }
    offscreen_fresh_ = true;
    return MV_OK;
}

void VulkanBackend::destroy_offscreen() {
    if (framebuffer_ != VK_NULL_HANDLE) {
        vkDestroyFramebuffer(device_, framebuffer_, nullptr);
        framebuffer_ = VK_NULL_HANDLE;
    }
    if (offscreen_view_ != VK_NULL_HANDLE) {
        vkDestroyImageView(device_, offscreen_view_, nullptr);
        offscreen_view_ = VK_NULL_HANDLE;
    }
    if (offscreen_ != VK_NULL_HANDLE) {
        vkDestroyImage(device_, offscreen_, nullptr);
        offscreen_ = VK_NULL_HANDLE;
    }
    if (offscreen_memory_ != VK_NULL_HANDLE) {
        vkFreeMemory(device_, offscreen_memory_, nullptr);
        offscreen_memory_ = VK_NULL_HANDLE;
    }
}

void VulkanBackend::destroy_all() {
    if (device_ != VK_NULL_HANDLE) {
        vkDeviceWaitIdle(device_);
        for (FrameSlot &f : frames_) {
            destroy_buffer(f.shapes);
            destroy_buffer(f.stops);
            if (f.fence != VK_NULL_HANDLE) {
                vkDestroyFence(device_, f.fence, nullptr);
            }
            if (f.image_available != VK_NULL_HANDLE) {
                vkDestroySemaphore(device_, f.image_available, nullptr);
            }
        }
        destroy_buffer(arena_);
        destroy_offscreen();
        destroy_swapchain();
        if (command_pool_ != VK_NULL_HANDLE) {
            vkDestroyCommandPool(device_, command_pool_, nullptr);
        }
        if (descriptor_pool_ != VK_NULL_HANDLE) {
            vkDestroyDescriptorPool(device_, descriptor_pool_, nullptr);
        }
        if (pipeline_ != VK_NULL_HANDLE) {
            vkDestroyPipeline(device_, pipeline_, nullptr);
        }
        if (pipeline_layout_ != VK_NULL_HANDLE) {
            vkDestroyPipelineLayout(device_, pipeline_layout_, nullptr);
        }
        if (set_layout_ != VK_NULL_HANDLE) {
            vkDestroyDescriptorSetLayout(device_, set_layout_, nullptr);
        }
        if (render_pass_ != VK_NULL_HANDLE) {
            vkDestroyRenderPass(device_, render_pass_, nullptr);
        }
        vkDestroyDevice(device_, nullptr);
        device_ = VK_NULL_HANDLE;
    }
    if (instance_ != VK_NULL_HANDLE) {
        if (surface_ != VK_NULL_HANDLE) {
            vkDestroySurfaceKHR(instance_, surface_, nullptr);
        }
        vkDestroyInstance(instance_, nullptr);
        instance_ = VK_NULL_HANDLE;
    }
    if (lib_ != nullptr) {
        dlclose(lib_);
        lib_ = nullptr;
    }
}

mv_result VulkanBackend::init() {
    if (surface_desc_.kind != MV_SURFACE_X11 && surface_desc_.kind != MV_SURFACE_WAYLAND) {
        return MV_ERROR_UNSUPPORTED;
    }
    if (!load_loader()) {
        return MV_ERROR_UNSUPPORTED;
    }
    mv_result r = create_instance();
    if (r == MV_OK) {
        r = create_surface();
    }
    if (r == MV_OK) {
        r = pick_device();
    }
    if (r == MV_OK) {
        r = create_device();
    }
    if (r == MV_OK) {
        r = create_pipeline();
    }
    if (r == MV_OK) {
        r = create_frames();
    }
    if (r == MV_OK) {
        r = create_swapchain();
    }
    if (r == MV_OK) {
        r = create_offscreen();
    }
    return r;
}

mv_result VulkanBackend::resize(const mv_surface_desc &s) {
    vkDeviceWaitIdle(device_);
    surface_desc_.pixel_width = s.pixel_width;
    surface_desc_.pixel_height = s.pixel_height;
    surface_desc_.dpi_scale = s.dpi_scale;
    destroy_offscreen();
    if (const mv_result r = create_offscreen(); r != MV_OK) {
        return r;
    }
    return create_swapchain();
}

mv_result VulkanBackend::begin_frame(const mv_irect &) {
    ++frame_counter_;
    if (arena_used_ > kArenaResetBytes) {
        reset_arena(); // nothing of this frame references the arena yet
    }
    shapes_.clear();
    stops_.clear();
    batches_.clear();
    return MV_OK;
}

void VulkanBackend::push_shape(const GpuShape &shape) {
    const VkRect2D scissor{{clip_.x, clip_.y},
                           {static_cast<uint32_t>(clip_.width), static_cast<uint32_t>(clip_.height)}};
    const auto index = static_cast<uint32_t>(shapes_.size());
    shapes_.push_back(shape);
    if (!batches_.empty() && !batches_.back().clear &&
        std::memcmp(&batches_.back().scissor, &scissor, sizeof(scissor)) == 0) {
        ++batches_.back().count;
        return;
    }
    Batch b;
    b.scissor = scissor;
    b.first = index;
    b.count = 1;
    batches_.push_back(b);
}

mv_result VulkanBackend::clear(const mv_color &c) {
    Batch b;
    b.clear = true;
    b.scissor = VkRect2D{{clip_.x, clip_.y},
                         {static_cast<uint32_t>(clip_.width), static_cast<uint32_t>(clip_.height)}};
    b.clear_value.color.float32[0] = c.r * c.a;
    b.clear_value.color.float32[1] = c.g * c.a;
    b.clear_value.color.float32[2] = c.b * c.a;
    b.clear_value.color.float32[3] = c.a;
    try {
        batches_.push_back(b);
    } catch (const std::bad_alloc &) {
        return MV_ERROR_OUT_OF_MEMORY;
    }
    return MV_OK;
}

mv_result VulkanBackend::fill_rounded_rect(const mv_rect &r, const mv_corner_radii &radii,
                                           const mv_color &c) {
    const float s = surface_desc_.dpi_scale;
    GpuShape shape{};
    const float x0 = r.x * s;
    const float y0 = r.y * s;
    const float w = r.width * s;
    const float h = r.height * s;
    shape.quad[0] = std::floor(x0) - 1.0f;
    shape.quad[1] = std::floor(y0) - 1.0f;
    shape.quad[2] = std::ceil(x0 + w) + 1.0f;
    shape.quad[3] = std::ceil(y0 + h) + 1.0f;
    shape.rect[0] = x0;
    shape.rect[1] = y0;
    shape.rect[2] = w;
    shape.rect[3] = h;
    shape.radii[0] = radii.top_left * s;
    shape.radii[1] = radii.top_right * s;
    shape.radii[2] = radii.bottom_right * s;
    shape.radii[3] = radii.bottom_left * s;
    shape.color[0] = c.r * c.a;
    shape.color[1] = c.g * c.a;
    shape.color[2] = c.b * c.a;
    shape.color[3] = c.a;
    shape.params[0] = static_cast<float>(kSolid);
    try {
        push_shape(shape);
    } catch (const std::bad_alloc &) {
        return MV_ERROR_OUT_OF_MEMORY;
    }
    return MV_OK;
}

mv_result VulkanBackend::fill_linear_gradient(const mv_rect &r, mv_point start, mv_point end,
                                              const StopList &stops) {
    const float s = surface_desc_.dpi_scale;
    GpuShape shape{};
    const float x0 = r.x * s;
    const float y0 = r.y * s;
    const float w = r.width * s;
    const float h = r.height * s;
    shape.quad[0] = std::floor(x0) - 1.0f;
    shape.quad[1] = std::floor(y0) - 1.0f;
    shape.quad[2] = std::ceil(x0 + w) + 1.0f;
    shape.quad[3] = std::ceil(y0 + h) + 1.0f;
    shape.rect[0] = x0;
    shape.rect[1] = y0;
    shape.rect[2] = w;
    shape.rect[3] = h;
    shape.params[0] = static_cast<float>(kGradient);
    shape.params[2] = static_cast<float>(stops_.size());
    shape.params[3] = static_cast<float>(stops.size());
    shape.grad[0] = start.x * s;
    shape.grad[1] = start.y * s;
    shape.grad[2] = end.x * s;
    shape.grad[3] = end.y * s;
    try {
        for (const mv_gradient_stop &stop : stops) {
            GpuStop g{};
            g.color[0] = stop.color.r;
            g.color[1] = stop.color.g;
            g.color[2] = stop.color.b;
            g.color[3] = stop.color.a;
            g.offset[0] = stop.offset;
            stops_.push_back(g);
        }
        push_shape(shape);
    } catch (const std::bad_alloc &) {
        return MV_ERROR_OUT_OF_MEMORY;
    }
    return MV_OK;
}

mv_result VulkanBackend::draw_shadow(const mv_rect &r, const mv_corner_radii &radii, float sigma,
                                     mv_point offset, const mv_color &c) {
    const float s = surface_desc_.dpi_scale;
    const float sig = sigma * s;
    if (sig < 0.5f) {
        return fill_rounded_rect(mv_rect{r.x + offset.x, r.y + offset.y, r.width, r.height}, radii, c);
    }
    GpuShape shape{};
    const float x0 = (r.x + offset.x) * s;
    const float y0 = (r.y + offset.y) * s;
    const float w = r.width * s;
    const float h = r.height * s;
    const float reach = 3.0f * sig + 1.0f;
    shape.quad[0] = std::floor(x0 - reach);
    shape.quad[1] = std::floor(y0 - reach);
    shape.quad[2] = std::ceil(x0 + w + reach);
    shape.quad[3] = std::ceil(y0 + h + reach);
    shape.rect[0] = x0;
    shape.rect[1] = y0;
    shape.rect[2] = w;
    shape.rect[3] = h;
    shape.radii[0] = radii.top_left * s;
    shape.radii[1] = radii.top_right * s;
    shape.radii[2] = radii.bottom_right * s;
    shape.radii[3] = radii.bottom_left * s;
    shape.color[0] = c.r * c.a;
    shape.color[1] = c.g * c.a;
    shape.color[2] = c.b * c.a;
    shape.color[3] = c.a;
    shape.params[0] = static_cast<float>(kShadow);
    shape.params[1] = sig;
    try {
        push_shape(shape);
    } catch (const std::bad_alloc &) {
        return MV_ERROR_OUT_OF_MEMORY;
    }
    return MV_OK;
}

void VulkanBackend::reset_arena() {
    vkDeviceWaitIdle(device_);
    slots_.clear();
    arena_used_ = 0;
}

void VulkanBackend::trim() {
    vkDeviceWaitIdle(device_);
    slots_.clear();
    arena_used_ = 0;
    if (arena_.capacity > 4096) {
        destroy_buffer(arena_);
        bool grown = false;
        if (ensure_buffer(arena_, 4096, grown) == MV_OK) {
            for (FrameSlot &f : frames_) {
                f.set_dirty = true;
            }
        }
    }
}

// Grows the arena keeping its contents (offsets of this frame's quads stay
// valid). Waits for the GPU: the old buffer may be in use.
mv_result VulkanBackend::grow_arena(VkDeviceSize bytes) {
    if (bytes > kArenaMaxBytes) {
        return MV_ERROR_OUT_OF_MEMORY;
    }
    HostBuffer bigger;
    bool grown = false;
    if (const mv_result r = ensure_buffer(bigger, std::max(bytes, arena_.capacity * 2), grown); r != MV_OK) {
        destroy_buffer(bigger);
        return r;
    }
    vkDeviceWaitIdle(device_);
    std::memcpy(bigger.mapped, arena_.mapped, static_cast<size_t>(arena_used_));
    destroy_buffer(arena_);
    arena_ = bigger;
    for (FrameSlot &f : frames_) {
        f.set_dirty = true;
    }
    return MV_OK;
}

mv_result VulkanBackend::upload_image(const mv_image_view &image, ImageSlot *&out) {
    const uint32_t bpp = image.format == MV_PIXEL_A8 ? 1U : 4U;
    const uint32_t row = static_cast<uint32_t>(image.width) * bpp;
    const uint32_t stride = (row + 3U) & ~3U;
    const uint64_t bytes64 = static_cast<uint64_t>(stride) * static_cast<uint64_t>(image.height);
    if (bytes64 > kArenaMaxBytes) {
        return MV_ERROR_OUT_OF_MEMORY;
    }
    const auto bytes = static_cast<uint32_t>(bytes64);
    auto it = slots_.find(image.id);
    if (it != slots_.end() && (it->second.width != image.width || it->second.height != image.height ||
                               it->second.format != image.format)) {
        slots_.erase(it); // same id, different shape: treat as new (space is reclaimed on reset)
        it = slots_.end();
    }
    if (it == slots_.end()) {
        if (arena_used_ + bytes > arena_.capacity) {
            if (const mv_result r = grow_arena(arena_used_ + bytes); r != MV_OK) {
                return r;
            }
        }
        ImageSlot slot;
        slot.offset = static_cast<uint32_t>(arena_used_);
        slot.bytes = bytes;
        slot.width = image.width;
        slot.height = image.height;
        slot.stride = static_cast<int32_t>(stride);
        slot.format = image.format;
        arena_used_ += bytes;
        it = slots_.emplace(image.id, slot).first;
    }
    ImageSlot &slot = it->second;
    if (slot.version != image.version || slot.version == 0) {
        mv_irect area{0, 0, image.width, image.height};
        if (slot.version != 0 && slot.version == image.dirty_base_version) {
            const int32_t x0 = std::clamp(image.dirty.x, 0, image.width);
            const int32_t y0 = std::clamp(image.dirty.y, 0, image.height);
            const int32_t x1 = std::clamp(image.dirty.x + image.dirty.width, x0, image.width);
            const int32_t y1 = std::clamp(image.dirty.y + image.dirty.height, y0, image.height);
            area = mv_irect{x0, y0, x1 - x0, y1 - y0};
        }
        auto *base = static_cast<uint8_t *>(arena_.mapped) + slot.offset;
        for (int32_t y = area.y; y < area.y + area.height; ++y) {
            std::memcpy(base + static_cast<size_t>(y) * stride + static_cast<size_t>(area.x) * bpp,
                        image.pixels + static_cast<intptr_t>(y) * image.stride +
                            static_cast<intptr_t>(area.x) * bpp,
                        static_cast<size_t>(area.width) * bpp);
        }
        slot.version = image.version;
    }
    slot.last_frame = frame_counter_;
    out = &slot;
    return MV_OK;
}

mv_result VulkanBackend::draw_image_quads(const mv_image_view &image, const mv_image_quad *quads,
                                          size_t count, const mv_color &c) {
    try {
        ImageSlot *slot = nullptr;
        if (const mv_result r = upload_image(image, slot); r != MV_OK) {
            return r;
        }
        GpuShape shape{};
        // LCD pages are drawn as grayscale here: per-channel coverage needs
        // dual-source blending, which this pipeline does not use.
        if (image.format == MV_PIXEL_RGBA8_PREMUL) {
            shape.color[0] = shape.color[1] = shape.color[2] = shape.color[3] = c.a;
        } else {
            shape.color[0] = c.r * c.a;
            shape.color[1] = c.g * c.a;
            shape.color[2] = c.b * c.a;
            shape.color[3] = c.a;
        }
        shape.params[0] = static_cast<float>(kImage);
        shape.params[1] = static_cast<float>(image.format);
        shape.params[2] = static_cast<float>(slot->offset / 4U);
        shape.params[3] = static_cast<float>(slot->stride);
        for (size_t i = 0; i < count; ++i) {
            const mv_image_quad &q = quads[i];
            if (q.width <= 0 || q.height <= 0) {
                continue;
            }
            const auto x0 = static_cast<float>(q.dst_x);
            const auto y0 = static_cast<float>(q.dst_y);
            shape.quad[0] = x0;
            shape.quad[1] = y0;
            shape.quad[2] = x0 + static_cast<float>(q.width);
            shape.quad[3] = y0 + static_cast<float>(q.height);
            shape.rect[0] = x0;
            shape.rect[1] = y0;
            shape.rect[2] = static_cast<float>(q.width);
            shape.rect[3] = static_cast<float>(q.height);
            shape.grad[0] = static_cast<float>(q.src_x);
            shape.grad[1] = static_cast<float>(q.src_y);
            push_shape(shape);
        }
    } catch (const std::bad_alloc &) {
        return MV_ERROR_OUT_OF_MEMORY;
    }
    return MV_OK;
}

mv_result VulkanBackend::record_and_submit(uint32_t image_index) {
    FrameSlot &f = frames_[frame_];
    bool grown_shapes = false;
    bool grown_stops = false;
    const size_t shape_bytes = std::max<size_t>(1, shapes_.size()) * sizeof(GpuShape);
    const size_t stop_bytes = std::max<size_t>(1, stops_.size()) * sizeof(GpuStop);
    if (ensure_buffer(f.shapes, shape_bytes, grown_shapes) != MV_OK ||
        ensure_buffer(f.stops, stop_bytes, grown_stops) != MV_OK) {
        return MV_ERROR_OUT_OF_MEMORY;
    }
    if (!shapes_.empty()) {
        std::memcpy(f.shapes.mapped, shapes_.data(), shapes_.size() * sizeof(GpuShape));
    }
    if (!stops_.empty()) {
        std::memcpy(f.stops.mapped, stops_.data(), stops_.size() * sizeof(GpuStop));
    }
    if (f.set_dirty || grown_shapes || grown_stops) {
        VkDescriptorBufferInfo infos[3] = {{f.shapes.buffer, 0, VK_WHOLE_SIZE},
                                           {f.stops.buffer, 0, VK_WHOLE_SIZE},
                                           {arena_.buffer, 0, VK_WHOLE_SIZE}};
        VkWriteDescriptorSet writes[3]{};
        for (uint32_t i = 0; i < 3; ++i) {
            writes[i].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
            writes[i].dstSet = f.set;
            writes[i].dstBinding = i;
            writes[i].descriptorCount = 1;
            writes[i].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
            writes[i].pBufferInfo = &infos[i];
        }
        vkUpdateDescriptorSets(device_, 3, writes, 0, nullptr);
        f.set_dirty = false;
    }

    VkCommandBuffer cmd = f.cmd;
    vkResetCommandBuffer(cmd, 0);
    VkCommandBufferBeginInfo begin{};
    begin.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
    begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    vkBeginCommandBuffer(cmd, &begin);

    const VkImageSubresourceRange range{VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    auto barrier = [&](VkImage image, VkImageLayout from, VkImageLayout to, VkAccessFlags src_access,
                       VkAccessFlags dst_access, VkPipelineStageFlags src_stage,
                       VkPipelineStageFlags dst_stage) {
        VkImageMemoryBarrier b{};
        b.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
        b.srcAccessMask = src_access;
        b.dstAccessMask = dst_access;
        b.oldLayout = from;
        b.newLayout = to;
        b.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        b.image = image;
        b.subresourceRange = range;
        vkCmdPipelineBarrier(cmd, src_stage, dst_stage, 0, 0, nullptr, 0, nullptr, 1, &b);
    };

    const VkExtent2D off_extent{static_cast<uint32_t>(surface_desc_.pixel_width),
                                static_cast<uint32_t>(surface_desc_.pixel_height)};
    if (offscreen_fresh_) {
        barrier(offscreen_, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, 0,
                VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
                VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT);
    }
    VkRenderPassBeginInfo rp{};
    rp.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO;
    rp.renderPass = render_pass_;
    rp.framebuffer = framebuffer_;
    rp.renderArea = VkRect2D{{0, 0}, off_extent};
    vkCmdBeginRenderPass(cmd, &rp, VK_SUBPASS_CONTENTS_INLINE);
    if (offscreen_fresh_) {
        VkClearAttachment ca{};
        ca.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
        ca.colorAttachment = 0;
        VkClearRect cr{VkRect2D{{0, 0}, off_extent}, 0, 1};
        vkCmdClearAttachments(cmd, 1, &ca, 1, &cr);
        offscreen_fresh_ = false;
    }
    const VkViewport viewport{0.0f, 0.0f, static_cast<float>(off_extent.width),
                              static_cast<float>(off_extent.height), 0.0f, 1.0f};
    vkCmdSetViewport(cmd, 0, 1, &viewport);
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline_);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline_layout_, 0, 1, &f.set, 0,
                            nullptr);
    const float push[2] = {viewport.width, viewport.height};
    vkCmdPushConstants(cmd, pipeline_layout_, VK_SHADER_STAGE_VERTEX_BIT, 0, sizeof(push), push);
    for (const Batch &b : batches_) {
        if (b.scissor.extent.width == 0 || b.scissor.extent.height == 0) {
            continue;
        }
        if (b.clear) {
            VkClearAttachment ca{};
            ca.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
            ca.colorAttachment = 0;
            ca.clearValue = b.clear_value;
            VkClearRect cr{b.scissor, 0, 1};
            vkCmdClearAttachments(cmd, 1, &ca, 1, &cr);
        } else {
            vkCmdSetScissor(cmd, 0, 1, &b.scissor);
            vkCmdDraw(cmd, 6, b.count, 0, b.first);
        }
    }
    vkCmdEndRenderPass(cmd);

    if (image_index != UINT32_MAX) {
        VkImage swap = swap_images_[image_index];
        barrier(offscreen_, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, VK_ACCESS_TRANSFER_READ_BIT,
                VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT);
        barrier(swap, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 0,
                VK_ACCESS_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
                VK_PIPELINE_STAGE_TRANSFER_BIT);
        VkImageCopy copy{};
        copy.srcSubresource = VkImageSubresourceLayers{VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
        copy.dstSubresource = copy.srcSubresource;
        copy.extent = VkExtent3D{std::min(off_extent.width, swap_extent_.width),
                                 std::min(off_extent.height, swap_extent_.height), 1};
        vkCmdCopyImage(cmd, offscreen_, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, swap,
                       VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &copy);
        barrier(swap, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR,
                VK_ACCESS_TRANSFER_WRITE_BIT, 0, VK_PIPELINE_STAGE_TRANSFER_BIT,
                VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT);
        barrier(offscreen_, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                VK_ACCESS_TRANSFER_READ_BIT,
                VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
                VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT);
    }
    vkEndCommandBuffer(cmd);

    VkSubmitInfo submit{};
    submit.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
    const VkPipelineStageFlags wait_stage = VK_PIPELINE_STAGE_TRANSFER_BIT;
    if (image_index != UINT32_MAX) {
        submit.waitSemaphoreCount = 1;
        submit.pWaitSemaphores = &f.image_available;
        submit.pWaitDstStageMask = &wait_stage;
        submit.signalSemaphoreCount = 1;
        submit.pSignalSemaphores = &render_finished_[image_index];
    }
    submit.commandBufferCount = 1;
    submit.pCommandBuffers = &cmd;
    vkResetFences(device_, 1, &f.fence);
    const VkResult r = vkQueueSubmit(queue_, 1, &submit, f.fence);
    if (r == VK_ERROR_DEVICE_LOST) {
        return MV_ERROR_PLATFORM;
    }
    return r == VK_SUCCESS ? MV_OK : MV_ERROR_OUT_OF_MEMORY;
}

mv_result VulkanBackend::end_frame(const mv_irect &) {
    FrameSlot &f = frames_[frame_];
    if (vkWaitForFences(device_, 1, &f.fence, VK_TRUE, kFenceTimeoutNs) == VK_ERROR_DEVICE_LOST) {
        return MV_ERROR_PLATFORM;
    }
    if (swapchain_dirty_ || swapchain_ == VK_NULL_HANDLE) {
        vkDeviceWaitIdle(device_);
        if (const mv_result r = create_swapchain(); r != MV_OK) {
            return r;
        }
    }
    uint32_t image_index = UINT32_MAX;
    if (swapchain_ != VK_NULL_HANDLE && swap_extent_.width > 0 && swap_extent_.height > 0) {
        VkResult r = vkAcquireNextImageKHR(device_, swapchain_, kFenceTimeoutNs, f.image_available,
                                           VK_NULL_HANDLE, &image_index);
        if (r == VK_ERROR_OUT_OF_DATE_KHR) {
            vkDeviceWaitIdle(device_);
            if (create_swapchain() == MV_OK && swapchain_ != VK_NULL_HANDLE) {
                r = vkAcquireNextImageKHR(device_, swapchain_, kFenceTimeoutNs, f.image_available,
                                          VK_NULL_HANDLE, &image_index);
            }
        }
        if (r == VK_SUBOPTIMAL_KHR) {
            swapchain_dirty_ = true;
        } else if (r != VK_SUCCESS) {
            image_index = UINT32_MAX; // render into the offscreen image only
        }
    }
    const mv_result recorded = record_and_submit(image_index);
    if (recorded != MV_OK) {
        return recorded;
    }
    if (image_index != UINT32_MAX) {
        VkPresentInfoKHR present{};
        present.sType = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR;
        present.waitSemaphoreCount = 1;
        present.pWaitSemaphores = &render_finished_[image_index];
        present.swapchainCount = 1;
        present.pSwapchains = &swapchain_;
        present.pImageIndices = &image_index;
        const VkResult r = vkQueuePresentKHR(queue_, &present);
        if (r == VK_ERROR_OUT_OF_DATE_KHR || r == VK_SUBOPTIMAL_KHR) {
            swapchain_dirty_ = true;
        } else if (r == VK_ERROR_DEVICE_LOST) {
            return MV_ERROR_PLATFORM;
        }
    }
    frame_ = (frame_ + 1) % kFramesInFlight;
    return MV_OK;
}

// Kernel DRM drivers of GPUs that have a hardware Vulkan driver (Mesa
// ANV/RADV/NVK/Turnip/PanVK/v3dv/Honeykrisp/Venus, or NVIDIA's).
bool is_vulkan_capable_drm_driver(const std::string &name) {
    static const char *const kDrivers[] = {"i915",  "xe",     "amdgpu",  "nouveau",
                                           "nvidia", "nvidia-drm", "msm", "panfrost",
                                           "panthor", "v3d",  "asahi",   "virtio_gpu",
                                           "virtio-gpu"};
    return std::any_of(std::begin(kDrivers), std::end(kDrivers),
                       [&name](const char *d) { return name == d; });
}

// True when /dev/dri has a render node driven by a Vulkan-capable GPU
// driver. Reads only sysfs, so it costs nothing compared with loading the
// Vulkan loader and every installed driver.
bool hardware_gpu_present() {
    DIR *dir = opendir("/sys/class/drm");
    if (dir == nullptr) {
        return false;
    }
    bool found = false;
    while (const dirent *entry = readdir(dir)) {
        if (std::strncmp(entry->d_name, "renderD", 7) != 0) {
            continue;
        }
        const std::string link = std::string("/sys/class/drm/") + entry->d_name + "/device/driver";
        char target[512];
        const ssize_t n = readlink(link.c_str(), target, sizeof(target) - 1);
        if (n <= 0) {
            continue;
        }
        target[n] = '\0';
        const char *slash = std::strrchr(target, '/');
        if (is_vulkan_capable_drm_driver(slash != nullptr ? slash + 1 : target)) {
            found = true;
            break;
        }
    }
    closedir(dir);
    return found;
}

} // namespace

BackendResult create_vulkan_backend(const mv_surface_desc &surface, bool allow_cpu_device) {
    if (!allow_cpu_device && !hardware_gpu_present()) {
        return BackendResult{nullptr, MV_ERROR_UNSUPPORTED}; // AUTO: no GPU, no probe
    }
    auto backend = std::make_unique<VulkanBackend>(surface, allow_cpu_device);
    const mv_result r = backend->init();
    if (r != MV_OK) {
        return BackendResult{nullptr, r};
    }
    return BackendResult{std::move(backend), MV_OK};
}

} // namespace miyov::render

#else // !MIYOV_HAVE_VULKAN

namespace miyov::render {
BackendResult create_vulkan_backend(const mv_surface_desc &, bool) {
    return BackendResult{nullptr, MV_ERROR_UNSUPPORTED};
}
} // namespace miyov::render

#endif
