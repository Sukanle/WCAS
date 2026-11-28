#include "common.h"
#include "scene.h"
#include "vk_shaders.h"

#include <SDL3/SDL.h>
#include <SDL3/SDL_vulkan.h>
#define VOLK_IMPLEMENTATION
#include <volk.h>

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <memory>
#include <mutex>
#include <vector>

namespace demo {
namespace {

bool check(VkResult result, const char *what) {
    if (result == VK_SUCCESS) return true;
    std::fprintf(stderr, "Vulkan: %s failed (%d)\n", what, static_cast<int>(result));
    return false;
}


struct VulkanContext {
    VkInstance instance = VK_NULL_HANDLE;
    VkPhysicalDevice physical = VK_NULL_HANDLE;
    VkDevice device = VK_NULL_HANDLE;
    VkQueue queue = VK_NULL_HANDLE;
    uint32_t queue_family = 0;

    ~VulkanContext() {
        if (device != VK_NULL_HANDLE) {
            vkDeviceWaitIdle(device);
            vkDestroyDevice(device, nullptr);
        }
        if (instance != VK_NULL_HANDLE) vkDestroyInstance(instance, nullptr);
    }
};

bool create_context_instance(VulkanContext &ctx) {
    Uint32 count = 0;
    const char * const *extensions = SDL_Vulkan_GetInstanceExtensions(&count);
    if (extensions == nullptr) {
        std::fprintf(stderr, "Vulkan: SDL_Vulkan_GetInstanceExtensions failed: %s\n", SDL_GetError());
        return false;
    }

    VkApplicationInfo app{};
    app.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO;
    app.pApplicationName = "WCAS demo";
    app.apiVersion = VK_API_VERSION_1_1;

    VkInstanceCreateInfo info{};
    info.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO;
    info.pApplicationInfo = &app;
    info.enabledExtensionCount = count;
    info.ppEnabledExtensionNames = extensions;
    if (!check(vkCreateInstance(&info, nullptr, &ctx.instance), "vkCreateInstance")) return false;
    volkLoadInstance(ctx.instance);
    return true;
}

bool pick_context_device(VulkanContext &ctx, SDL_Window *window) {
    VkSurfaceKHR probe = VK_NULL_HANDLE;
    if (!SDL_Vulkan_CreateSurface(window, ctx.instance, nullptr, &probe)) {
        std::fprintf(stderr, "Vulkan: SDL_Vulkan_CreateSurface failed: %s\n", SDL_GetError());
        return false;
    }

    uint32_t count = 0;
    bool ok = check(vkEnumeratePhysicalDevices(ctx.instance, &count, nullptr), "vkEnumeratePhysicalDevices");
    if (ok && count == 0) {
        std::fprintf(stderr, "Vulkan: no physical device\n");
        ok = false;
    }
    std::vector<VkPhysicalDevice> devices(count);
    if (ok) vkEnumeratePhysicalDevices(ctx.instance, &count, devices.data());

    if (ok) {
        for (VkPhysicalDevice device : devices) {
            uint32_t family_count = 0;
            vkGetPhysicalDeviceQueueFamilyProperties(device, &family_count, nullptr);
            std::vector<VkQueueFamilyProperties> families(family_count);
            vkGetPhysicalDeviceQueueFamilyProperties(device, &family_count, families.data());
            for (uint32_t i = 0; i < family_count; ++i) {
                VkBool32 present = VK_FALSE;
                vkGetPhysicalDeviceSurfaceSupportKHR(device, i, probe, &present);
                if ((families[i].queueFlags & VK_QUEUE_GRAPHICS_BIT) != 0 && present == VK_TRUE) {
                    ctx.physical = device;
                    ctx.queue_family = i;
                    vkDestroySurfaceKHR(ctx.instance, probe, nullptr);
                    return true;
                }
            }
        }
        std::fprintf(stderr, "Vulkan: no graphics+present queue\n");
        ok = false;
    }
    vkDestroySurfaceKHR(ctx.instance, probe, nullptr);
    return ok;
}

bool create_context_device(VulkanContext &ctx) {
    const float priority = 1.0f;
    VkDeviceQueueCreateInfo queue_info{};
    queue_info.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO;
    queue_info.queueFamilyIndex = ctx.queue_family;
    queue_info.queueCount = 1;
    queue_info.pQueuePriorities = &priority;

    const char *extensions[] = {VK_KHR_SWAPCHAIN_EXTENSION_NAME};
    VkDeviceCreateInfo info{};
    info.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO;
    info.queueCreateInfoCount = 1;
    info.pQueueCreateInfos = &queue_info;
    info.enabledExtensionCount = 1;
    info.ppEnabledExtensionNames = extensions;
    if (!check(vkCreateDevice(ctx.physical, &info, nullptr, &ctx.device), "vkCreateDevice")) return false;
    volkLoadDevice(ctx.device);
    vkGetDeviceQueue(ctx.device, ctx.queue_family, 0, &ctx.queue);
    return true;
}

std::shared_ptr<VulkanContext> get_context(SDL_Window *window) {
    static std::mutex mutex;
    static std::weak_ptr<VulkanContext> weak;
    std::lock_guard lock(mutex);
    if (auto existing = weak.lock()) return existing;
    auto context = std::make_shared<VulkanContext>();
    if (volkInitialize() != VK_SUCCESS) {
        std::fprintf(stderr, "Vulkan: no loader available\n");
        return nullptr;
    }
    if (!create_context_instance(*context)
        || !pick_context_device(*context, window)
        || !create_context_device(*context))
        return nullptr;
    weak = context;
    return context;
}

class VkRenderer final : public Renderer {
public:
    explicit VkRenderer(Window &window)
        : _window(window) {}
    ~VkRenderer() override;

    bool init() override;
    void resize(int width, int height) override;
    void draw(const RenderFrame &frame) override;
    void present() override {}

private:
    bool create_swapchain();
    bool create_render_pass();
    bool create_depth();
    bool create_framebuffers();
    bool create_pipeline();
    bool create_buffers();
    bool create_descriptors();
    bool create_commands();
    void destroy_swapchain();
    bool recreate_swapchain();
    uint32_t find_memory(uint32_t type_bits, VkMemoryPropertyFlags properties) const;
    bool create_host_buffer(
        VkDeviceSize size, VkBufferUsageFlags usage, VkBuffer &buffer, VkDeviceMemory &memory, void *&mapped) const;

    Window &_window;
    std::shared_ptr<VulkanContext> _context;
    VkSurfaceKHR _surface = VK_NULL_HANDLE;

    VkSwapchainKHR _swapchain = VK_NULL_HANDLE;
    VkFormat _swapchain_format = VK_FORMAT_B8G8R8A8_UNORM;
    VkExtent2D _extent{};
    std::vector<VkImage> _images;
    std::vector<VkImageView> _views;
    std::vector<VkFramebuffer> _framebuffers;

    VkRenderPass _render_pass = VK_NULL_HANDLE;
    VkImage _depth_image = VK_NULL_HANDLE;
    VkDeviceMemory _depth_memory = VK_NULL_HANDLE;
    VkImageView _depth_view = VK_NULL_HANDLE;

    VkDescriptorSetLayout _descriptor_layout = VK_NULL_HANDLE;
    VkPipelineLayout _pipeline_layout = VK_NULL_HANDLE;
    VkPipeline _pipeline = VK_NULL_HANDLE;
    VkDescriptorPool _descriptor_pool = VK_NULL_HANDLE;
    VkDescriptorSet _descriptor_set = VK_NULL_HANDLE;

    VkBuffer _vertex_buffer = VK_NULL_HANDLE;
    VkDeviceMemory _vertex_memory = VK_NULL_HANDLE;
    void *_vertex_mapped = nullptr;
    VkBuffer _index_buffer = VK_NULL_HANDLE;
    VkDeviceMemory _index_memory = VK_NULL_HANDLE;
    void *_index_mapped = nullptr;
    VkBuffer _uniform_buffer = VK_NULL_HANDLE;
    VkDeviceMemory _uniform_memory = VK_NULL_HANDLE;
    void *_uniform_mapped = nullptr;

    VkCommandPool _command_pool = VK_NULL_HANDLE;
    VkCommandBuffer _command = VK_NULL_HANDLE;
    VkSemaphore _image_available = VK_NULL_HANDLE;
    VkSemaphore _render_finished = VK_NULL_HANDLE;
};

VkRenderer::~VkRenderer() {
    if (!_context) return;
    VkDevice device = _context->device;
    if (device != VK_NULL_HANDLE) vkDeviceWaitIdle(device);
    if (device != VK_NULL_HANDLE) {
        if (_image_available != VK_NULL_HANDLE) vkDestroySemaphore(device, _image_available, nullptr);
        if (_render_finished != VK_NULL_HANDLE) vkDestroySemaphore(device, _render_finished, nullptr);
        if (_command_pool != VK_NULL_HANDLE) vkDestroyCommandPool(device, _command_pool, nullptr);
        if (_uniform_buffer != VK_NULL_HANDLE) vkDestroyBuffer(device, _uniform_buffer, nullptr);
        if (_uniform_memory != VK_NULL_HANDLE) vkFreeMemory(device, _uniform_memory, nullptr);
        if (_index_buffer != VK_NULL_HANDLE) vkDestroyBuffer(device, _index_buffer, nullptr);
        if (_index_memory != VK_NULL_HANDLE) vkFreeMemory(device, _index_memory, nullptr);
        if (_vertex_buffer != VK_NULL_HANDLE) vkDestroyBuffer(device, _vertex_buffer, nullptr);
        if (_vertex_memory != VK_NULL_HANDLE) vkFreeMemory(device, _vertex_memory, nullptr);
        if (_descriptor_pool != VK_NULL_HANDLE) vkDestroyDescriptorPool(device, _descriptor_pool, nullptr);
        if (_pipeline != VK_NULL_HANDLE) vkDestroyPipeline(device, _pipeline, nullptr);
        if (_pipeline_layout != VK_NULL_HANDLE) vkDestroyPipelineLayout(device, _pipeline_layout, nullptr);
        if (_descriptor_layout != VK_NULL_HANDLE) vkDestroyDescriptorSetLayout(device, _descriptor_layout, nullptr);
        destroy_swapchain();
        if (_render_pass != VK_NULL_HANDLE) vkDestroyRenderPass(device, _render_pass, nullptr);
    }
    if (_surface != VK_NULL_HANDLE) vkDestroySurfaceKHR(_context->instance, _surface, nullptr);
}

bool VkRenderer::init() {
    SDL_Window *window = static_cast<SDL_Window *>(_window.native_handle());
    _context = get_context(window);
    if (!_context) return false;
    if (!SDL_Vulkan_CreateSurface(window, _context->instance, nullptr, &_surface)) {
        std::fprintf(stderr, "Vulkan: SDL_Vulkan_CreateSurface failed: %s\n", SDL_GetError());
        return false;
    }
    return create_swapchain()
        && create_render_pass()
        && create_depth()
        && create_framebuffers()
        && create_pipeline()
        && create_buffers()
        && create_descriptors()
        && create_commands();
}

uint32_t VkRenderer::find_memory(uint32_t type_bits, VkMemoryPropertyFlags properties) const {
    VkPhysicalDeviceMemoryProperties memory{};
    vkGetPhysicalDeviceMemoryProperties(_context->physical, &memory);
    for (uint32_t i = 0; i < memory.memoryTypeCount; ++i) {
        if ((type_bits & (1u << i)) != 0 && (memory.memoryTypes[i].propertyFlags & properties) == properties) return i;
    }
    return 0;
}

bool VkRenderer::create_swapchain() {
    VkSurfaceCapabilitiesKHR caps{};
    if (!check(vkGetPhysicalDeviceSurfaceCapabilitiesKHR(_context->physical, _surface, &caps), "surface capabilities"))
        return false;

    uint32_t format_count = 0;
    vkGetPhysicalDeviceSurfaceFormatsKHR(_context->physical, _surface, &format_count, nullptr);
    std::vector<VkSurfaceFormatKHR> formats(format_count);
    vkGetPhysicalDeviceSurfaceFormatsKHR(_context->physical, _surface, &format_count, formats.data());
    VkSurfaceFormatKHR chosen =
        formats.empty() ? VkSurfaceFormatKHR{VK_FORMAT_B8G8R8A8_UNORM, VK_COLOR_SPACE_SRGB_NONLINEAR_KHR} : formats[0];
    for (const auto &candidate : formats) {
        if ((candidate.format == VK_FORMAT_B8G8R8A8_UNORM || candidate.format == VK_FORMAT_R8G8B8A8_UNORM)
            && candidate.colorSpace == VK_COLOR_SPACE_SRGB_NONLINEAR_KHR) {
            chosen = candidate;
            break;
        }
    }
    _swapchain_format = chosen.format;

    uint32_t mode_count = 0;
    vkGetPhysicalDeviceSurfacePresentModesKHR(_context->physical, _surface, &mode_count, nullptr);
    std::vector<VkPresentModeKHR> modes(mode_count);
    vkGetPhysicalDeviceSurfacePresentModesKHR(_context->physical, _surface, &mode_count, modes.data());
    VkPresentModeKHR present_mode = VK_PRESENT_MODE_FIFO_KHR;
    for (VkPresentModeKHR mode : modes) {
        if (mode == VK_PRESENT_MODE_MAILBOX_KHR) {
            present_mode = mode;
            break;
        }
    }

    if (caps.currentExtent.width != UINT32_MAX) {
        _extent = caps.currentExtent;
    } else {
        _extent.width = static_cast<uint32_t>(_window.width());
        _extent.height = static_cast<uint32_t>(_window.height());
    }
    _extent.width = std::max(1u, std::min(_extent.width, caps.maxImageExtent.width));
    _extent.height = std::max(1u, std::min(_extent.height, caps.maxImageExtent.height));

    VkCompositeAlphaFlagBitsKHR alpha = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR;
    if ((caps.supportedCompositeAlpha & VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR) == 0)
        alpha = VK_COMPOSITE_ALPHA_INHERIT_BIT_KHR;

    VkSwapchainCreateInfoKHR info{};
    info.sType = VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR;
    info.surface = _surface;
    info.minImageCount = caps.minImageCount + 1;
    if (caps.maxImageCount > 0 && info.minImageCount > caps.maxImageCount) info.minImageCount = caps.maxImageCount;
    info.imageFormat = _swapchain_format;
    info.imageColorSpace = chosen.colorSpace;
    info.imageExtent = _extent;
    info.imageArrayLayers = 1;
    info.imageUsage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
    info.imageSharingMode = VK_SHARING_MODE_EXCLUSIVE;
    info.preTransform = caps.currentTransform;
    info.compositeAlpha = alpha;
    info.presentMode = present_mode;
    info.clipped = VK_TRUE;
    if (!check(vkCreateSwapchainKHR(_context->device, &info, nullptr, &_swapchain), "vkCreateSwapchainKHR"))
        return false;

    uint32_t image_count = 0;
    vkGetSwapchainImagesKHR(_context->device, _swapchain, &image_count, nullptr);
    _images.resize(image_count);
    vkGetSwapchainImagesKHR(_context->device, _swapchain, &image_count, _images.data());

    _views.resize(image_count, VK_NULL_HANDLE);
    for (uint32_t i = 0; i < image_count; ++i) {
        VkImageViewCreateInfo view{};
        view.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
        view.image = _images[i];
        view.viewType = VK_IMAGE_VIEW_TYPE_2D;
        view.format = _swapchain_format;
        view.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        if (!check(vkCreateImageView(_context->device, &view, nullptr, &_views[i]), "swapchain image view"))
            return false;
    }
    return true;
}

bool VkRenderer::create_render_pass() {
    VkAttachmentDescription attachments[2]{};
    attachments[0].format = _swapchain_format;
    attachments[0].samples = VK_SAMPLE_COUNT_1_BIT;
    attachments[0].loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
    attachments[0].storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    attachments[0].stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    attachments[0].stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    attachments[0].initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    attachments[0].finalLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
    attachments[1].format = VK_FORMAT_D32_SFLOAT;
    attachments[1].samples = VK_SAMPLE_COUNT_1_BIT;
    attachments[1].loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
    attachments[1].storeOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    attachments[1].stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    attachments[1].stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    attachments[1].initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    attachments[1].finalLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;

    VkAttachmentReference color_ref{0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
    VkAttachmentReference depth_ref{1, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL};

    VkSubpassDescription subpass{};
    subpass.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
    subpass.colorAttachmentCount = 1;
    subpass.pColorAttachments = &color_ref;
    subpass.pDepthStencilAttachment = &depth_ref;

    VkSubpassDependency dependency{};
    dependency.srcSubpass = VK_SUBPASS_EXTERNAL;
    dependency.dstSubpass = 0;
    dependency.srcStageMask =
        VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT;
    dependency.dstStageMask =
        VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT;
    dependency.dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;

    VkRenderPassCreateInfo info{};
    info.sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO;
    info.attachmentCount = 2;
    info.pAttachments = attachments;
    info.subpassCount = 1;
    info.pSubpasses = &subpass;
    info.dependencyCount = 1;
    info.pDependencies = &dependency;
    return check(vkCreateRenderPass(_context->device, &info, nullptr, &_render_pass), "vkCreateRenderPass");
}

bool VkRenderer::create_depth() {
    VkImageCreateInfo image{};
    image.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
    image.imageType = VK_IMAGE_TYPE_2D;
    image.format = VK_FORMAT_D32_SFLOAT;
    image.extent = {_extent.width, _extent.height, 1};
    image.mipLevels = 1;
    image.arrayLayers = 1;
    image.samples = VK_SAMPLE_COUNT_1_BIT;
    image.tiling = VK_IMAGE_TILING_OPTIMAL;
    image.usage = VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT;
    if (!check(vkCreateImage(_context->device, &image, nullptr, &_depth_image), "depth image")) return false;

    VkMemoryRequirements requirements{};
    vkGetImageMemoryRequirements(_context->device, _depth_image, &requirements);
    VkMemoryAllocateInfo allocate{};
    allocate.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
    allocate.allocationSize = requirements.size;
    allocate.memoryTypeIndex = find_memory(requirements.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    if (!check(vkAllocateMemory(_context->device, &allocate, nullptr, &_depth_memory), "depth memory")) return false;
    vkBindImageMemory(_context->device, _depth_image, _depth_memory, 0);

    VkImageViewCreateInfo view{};
    view.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
    view.image = _depth_image;
    view.viewType = VK_IMAGE_VIEW_TYPE_2D;
    view.format = VK_FORMAT_D32_SFLOAT;
    view.subresourceRange = {VK_IMAGE_ASPECT_DEPTH_BIT, 0, 1, 0, 1};
    return check(vkCreateImageView(_context->device, &view, nullptr, &_depth_view), "depth view");
}

bool VkRenderer::create_framebuffers() {
    _framebuffers.resize(_views.size(), VK_NULL_HANDLE);
    for (size_t i = 0; i < _views.size(); ++i) {
        VkImageView attachments[] = {_views[i], _depth_view};
        VkFramebufferCreateInfo info{};
        info.sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO;
        info.renderPass = _render_pass;
        info.attachmentCount = 2;
        info.pAttachments = attachments;
        info.width = _extent.width;
        info.height = _extent.height;
        info.layers = 1;
        if (!check(vkCreateFramebuffer(_context->device, &info, nullptr, &_framebuffers[i]), "framebuffer"))
            return false;
    }
    return true;
}

bool VkRenderer::create_pipeline() {
    VkDescriptorSetLayoutBinding binding{};
    binding.binding = 0;
    binding.descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
    binding.descriptorCount = 1;
    // The same UBO feeds the vertex stage (mvp/model) and the fragment stage
    // (camera_pos/light_dir/light_params). Omitting FRAGMENT here makes the
    // flashlight uniforms read as zero on strict drivers.
    binding.stageFlags = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT;

    VkDescriptorSetLayoutCreateInfo layout{};
    layout.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
    layout.bindingCount = 1;
    layout.pBindings = &binding;
    if (!check(
            vkCreateDescriptorSetLayout(_context->device, &layout, nullptr, &_descriptor_layout), "descriptor layout"))
        return false;

    VkPipelineLayoutCreateInfo pipeline_layout{};
    pipeline_layout.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
    pipeline_layout.setLayoutCount = 1;
    pipeline_layout.pSetLayouts = &_descriptor_layout;
    if (!check(
            vkCreatePipelineLayout(_context->device, &pipeline_layout, nullptr, &_pipeline_layout), "pipeline layout"))
        return false;

    VkShaderModule vertex = VK_NULL_HANDLE;
    VkShaderModule fragment = VK_NULL_HANDLE;
    VkShaderModuleCreateInfo shader{};
    shader.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO;
    shader.codeSize = sizeof(kVertexSpirv);
    shader.pCode = kVertexSpirv;
    if (!check(vkCreateShaderModule(_context->device, &shader, nullptr, &vertex), "vertex shader")) return false;
    shader.codeSize = sizeof(kFragmentSpirv);
    shader.pCode = kFragmentSpirv;
    if (!check(vkCreateShaderModule(_context->device, &shader, nullptr, &fragment), "fragment shader")) {
        vkDestroyShaderModule(_context->device, vertex, nullptr);
        return false;
    }

    VkPipelineShaderStageCreateInfo stages[2]{};
    stages[0].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    stages[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
    stages[0].module = vertex;
    stages[0].pName = "main";
    stages[1].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    stages[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
    stages[1].module = fragment;
    stages[1].pName = "main";

    VkVertexInputBindingDescription vertex_binding{0, sizeof(Vertex), VK_VERTEX_INPUT_RATE_VERTEX};
    VkVertexInputAttributeDescription attributes[3]{};
    attributes[0] = {0, 0, VK_FORMAT_R32G32B32_SFLOAT, 0};
    attributes[1] = {1, 0, VK_FORMAT_R32G32B32_SFLOAT, 3 * sizeof(float)};
    attributes[2] = {2, 0, VK_FORMAT_R32G32B32_SFLOAT, 6 * sizeof(float)};

    VkPipelineVertexInputStateCreateInfo vertex_input{};
    vertex_input.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO;
    vertex_input.vertexBindingDescriptionCount = 1;
    vertex_input.pVertexBindingDescriptions = &vertex_binding;
    vertex_input.vertexAttributeDescriptionCount = 3;
    vertex_input.pVertexAttributeDescriptions = attributes;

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
    raster.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;
    raster.lineWidth = 1.0f;

    VkPipelineMultisampleStateCreateInfo multisample{};
    multisample.sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO;
    multisample.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;

    VkPipelineColorBlendAttachmentState blend{};
    blend.colorWriteMask =
        VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
    VkPipelineColorBlendStateCreateInfo color_blend{};
    color_blend.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO;
    color_blend.attachmentCount = 1;
    color_blend.pAttachments = &blend;

    VkPipelineDepthStencilStateCreateInfo depth{};
    depth.sType = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO;
    depth.depthTestEnable = VK_TRUE;
    depth.depthWriteEnable = VK_TRUE;
    depth.depthCompareOp = VK_COMPARE_OP_LESS;

    VkDynamicState dynamic[] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
    VkPipelineDynamicStateCreateInfo dynamic_state{};
    dynamic_state.sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO;
    dynamic_state.dynamicStateCount = 2;
    dynamic_state.pDynamicStates = dynamic;

    VkGraphicsPipelineCreateInfo pipeline{};
    pipeline.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO;
    pipeline.stageCount = 2;
    pipeline.pStages = stages;
    pipeline.pVertexInputState = &vertex_input;
    pipeline.pInputAssemblyState = &assembly;
    pipeline.pViewportState = &viewport;
    pipeline.pRasterizationState = &raster;
    pipeline.pMultisampleState = &multisample;
    pipeline.pDepthStencilState = &depth;
    pipeline.pColorBlendState = &color_blend;
    pipeline.pDynamicState = &dynamic_state;
    pipeline.layout = _pipeline_layout;
    pipeline.renderPass = _render_pass;
    pipeline.subpass = 0;

    const VkResult result =
        vkCreateGraphicsPipelines(_context->device, VK_NULL_HANDLE, 1, &pipeline, nullptr, &_pipeline);
    vkDestroyShaderModule(_context->device, vertex, nullptr);
    vkDestroyShaderModule(_context->device, fragment, nullptr);
    return check(result, "graphics pipeline");
}

bool VkRenderer::create_host_buffer(
    VkDeviceSize size, VkBufferUsageFlags usage, VkBuffer &buffer, VkDeviceMemory &memory, void *&mapped) const {
    VkBufferCreateInfo info{};
    info.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
    info.size = size;
    info.usage = usage;
    info.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    if (!check(vkCreateBuffer(_context->device, &info, nullptr, &buffer), "buffer")) return false;

    VkMemoryRequirements requirements{};
    vkGetBufferMemoryRequirements(_context->device, buffer, &requirements);
    VkMemoryAllocateInfo allocate{};
    allocate.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
    allocate.allocationSize = requirements.size;
    allocate.memoryTypeIndex = find_memory(
        requirements.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
    if (!check(vkAllocateMemory(_context->device, &allocate, nullptr, &memory), "buffer memory")) return false;
    vkBindBufferMemory(_context->device, buffer, memory, 0);
    return check(vkMapMemory(_context->device, memory, 0, size, 0, &mapped), "buffer map");
}

bool VkRenderer::create_buffers() {
    const Mesh &mesh = scene_mesh();
    const VkDeviceSize vertex_bytes = static_cast<VkDeviceSize>(mesh.vertices.size() * sizeof(Vertex));
    const VkDeviceSize index_bytes = static_cast<VkDeviceSize>(mesh.indices.size() * sizeof(uint16_t));
    if (!create_host_buffer(
            vertex_bytes, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT, _vertex_buffer, _vertex_memory, _vertex_mapped))
        return false;
    std::memcpy(_vertex_mapped, mesh.vertices.data(), static_cast<size_t>(vertex_bytes));

    if (!create_host_buffer(index_bytes, VK_BUFFER_USAGE_INDEX_BUFFER_BIT, _index_buffer, _index_memory, _index_mapped))
        return false;
    std::memcpy(_index_mapped, mesh.indices.data(), static_cast<size_t>(index_bytes));

    return create_host_buffer(
        sizeof(Uniforms), VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT, _uniform_buffer, _uniform_memory, _uniform_mapped);
}

bool VkRenderer::create_descriptors() {
    VkDescriptorPoolSize size{VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1};
    VkDescriptorPoolCreateInfo pool{};
    pool.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
    pool.maxSets = 1;
    pool.poolSizeCount = 1;
    pool.pPoolSizes = &size;
    if (!check(vkCreateDescriptorPool(_context->device, &pool, nullptr, &_descriptor_pool), "descriptor pool"))
        return false;

    VkDescriptorSetAllocateInfo allocate{};
    allocate.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
    allocate.descriptorPool = _descriptor_pool;
    allocate.descriptorSetCount = 1;
    allocate.pSetLayouts = &_descriptor_layout;
    if (!check(vkAllocateDescriptorSets(_context->device, &allocate, &_descriptor_set), "descriptor set")) return false;

    VkDescriptorBufferInfo buffer{_uniform_buffer, 0, sizeof(Uniforms)};
    VkWriteDescriptorSet write{};
    write.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
    write.dstSet = _descriptor_set;
    write.dstBinding = 0;
    write.descriptorCount = 1;
    write.descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
    write.pBufferInfo = &buffer;
    vkUpdateDescriptorSets(_context->device, 1, &write, 0, nullptr);
    return true;
}

bool VkRenderer::create_commands() {
    VkCommandPoolCreateInfo pool{};
    pool.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
    pool.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
    pool.queueFamilyIndex = _context->queue_family;
    if (!check(vkCreateCommandPool(_context->device, &pool, nullptr, &_command_pool), "command pool")) return false;

    VkCommandBufferAllocateInfo allocate{};
    allocate.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
    allocate.commandPool = _command_pool;
    allocate.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    allocate.commandBufferCount = 1;
    if (!check(vkAllocateCommandBuffers(_context->device, &allocate, &_command), "command buffer")) return false;

    VkSemaphoreCreateInfo semaphore{};
    semaphore.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO;
    if (!check(vkCreateSemaphore(_context->device, &semaphore, nullptr, &_image_available), "image semaphore"))
        return false;
    return check(vkCreateSemaphore(_context->device, &semaphore, nullptr, &_render_finished), "render semaphore");
}

void VkRenderer::destroy_swapchain() {
    for (VkFramebuffer framebuffer : _framebuffers) {
        if (framebuffer != VK_NULL_HANDLE) vkDestroyFramebuffer(_context->device, framebuffer, nullptr);
    }
    _framebuffers.clear();
    if (_depth_view != VK_NULL_HANDLE) vkDestroyImageView(_context->device, _depth_view, nullptr);
    if (_depth_image != VK_NULL_HANDLE) vkDestroyImage(_context->device, _depth_image, nullptr);
    if (_depth_memory != VK_NULL_HANDLE) vkFreeMemory(_context->device, _depth_memory, nullptr);
    _depth_view = VK_NULL_HANDLE;
    _depth_image = VK_NULL_HANDLE;
    _depth_memory = VK_NULL_HANDLE;
    for (VkImageView view : _views) {
        if (view != VK_NULL_HANDLE) vkDestroyImageView(_context->device, view, nullptr);
    }
    _views.clear();
    _images.clear();
    if (_swapchain != VK_NULL_HANDLE) vkDestroySwapchainKHR(_context->device, _swapchain, nullptr);
    _swapchain = VK_NULL_HANDLE;
}

bool VkRenderer::recreate_swapchain() {
    if (_context->device == VK_NULL_HANDLE) return false;
    vkDeviceWaitIdle(_context->device);
    destroy_swapchain();
    return create_swapchain() && create_depth() && create_framebuffers();
}

void VkRenderer::resize(int, int) { (void)recreate_swapchain(); }

void VkRenderer::draw(const RenderFrame &frame) {
    if (_swapchain == VK_NULL_HANDLE) return;

    uint32_t image = 0;
    VkResult result =
        vkAcquireNextImageKHR(_context->device, _swapchain, UINT64_MAX, _image_available, VK_NULL_HANDLE, &image);
    if (result == VK_ERROR_OUT_OF_DATE_KHR) {
        (void)recreate_swapchain();
        return;
    }

    std::memcpy(_uniform_mapped, &frame.uniforms, sizeof(Uniforms));

    vkResetCommandBuffer(_command, 0);
    VkCommandBufferBeginInfo begin{};
    begin.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
    vkBeginCommandBuffer(_command, &begin);

    VkClearValue clears[2]{};
    clears[0].color.float32[0] = frame.clear.x;
    clears[0].color.float32[1] = frame.clear.y;
    clears[0].color.float32[2] = frame.clear.z;
    clears[0].color.float32[3] = 1.0f;
    clears[1].depthStencil.depth = 1.0f;
    clears[1].depthStencil.stencil = 0;
    VkRenderPassBeginInfo pass{};
    pass.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO;
    pass.renderPass = _render_pass;
    pass.framebuffer = _framebuffers[image];
    pass.renderArea = {
        {0, 0},
        _extent
    };
    pass.clearValueCount = 2;
    pass.pClearValues = clears;
    vkCmdBeginRenderPass(_command, &pass, VK_SUBPASS_CONTENTS_INLINE);

    VkViewport viewport{0, 0, static_cast<float>(_extent.width), static_cast<float>(_extent.height), 0, 1};
    VkRect2D scissor{
        {0, 0},
        _extent
    };
    vkCmdSetViewport(_command, 0, 1, &viewport);
    vkCmdSetScissor(_command, 0, 1, &scissor);
    vkCmdBindPipeline(_command, VK_PIPELINE_BIND_POINT_GRAPHICS, _pipeline);
    vkCmdBindDescriptorSets(
        _command, VK_PIPELINE_BIND_POINT_GRAPHICS, _pipeline_layout, 0, 1, &_descriptor_set, 0, nullptr);
    VkDeviceSize offset = 0;
    vkCmdBindVertexBuffers(_command, 0, 1, &_vertex_buffer, &offset);
    vkCmdBindIndexBuffer(_command, _index_buffer, 0, VK_INDEX_TYPE_UINT16);
    vkCmdDrawIndexed(_command, static_cast<uint32_t>(scene_mesh().indices.size()), 1, 0, 0, 0);
    vkCmdEndRenderPass(_command);
    vkEndCommandBuffer(_command);

    VkSubmitInfo submit{};
    submit.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
    VkSemaphore wait[] = {_image_available};
    VkPipelineStageFlags stages[] = {VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT};
    submit.waitSemaphoreCount = 1;
    submit.pWaitSemaphores = wait;
    submit.pWaitDstStageMask = stages;
    submit.commandBufferCount = 1;
    submit.pCommandBuffers = &_command;
    VkSemaphore signal[] = {_render_finished};
    submit.signalSemaphoreCount = 1;
    submit.pSignalSemaphores = signal;
    vkQueueSubmit(_context->queue, 1, &submit, VK_NULL_HANDLE);

    VkPresentInfoKHR present{};
    present.sType = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR;
    present.waitSemaphoreCount = 1;
    present.pWaitSemaphores = signal;
    present.swapchainCount = 1;
    present.pSwapchains = &_swapchain;
    present.pImageIndices = &image;
    result = vkQueuePresentKHR(_context->queue, &present);
    if (result == VK_ERROR_OUT_OF_DATE_KHR || result == VK_SUBOPTIMAL_KHR) (void)recreate_swapchain();
    vkQueueWaitIdle(_context->queue);
}

}   // namespace

std::unique_ptr<Renderer> create_vk_renderer(Window &window) { return std::make_unique<VkRenderer>(window); }

std::unique_ptr<Renderer> create_renderer(Api api, Window &window) {
    if (api != Api::VK) return nullptr;
    return create_vk_renderer(window);
}

}   // namespace demo
