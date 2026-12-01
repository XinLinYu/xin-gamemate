#include "overlay_vulkan.h"
#include "overlay_vulkan_shaders.h"
#include "overlay_candidate_bitmap.h"
#include <vulkan/vulkan.h>
#include <vulkan/vk_layer.h>
#include <array>
#include <memory>
#include <mutex>
#include <string_view>
#include <unordered_map>
#include <vector>

using namespace gamemate::overlay;
namespace {
template<class T> void* Key(T value) { return value ? *reinterpret_cast<void**>(value) : nullptr; }
void Require(VkResult result) { if (result != VK_SUCCESS) throw result; }
#define DEVICE_FUNCTIONS(X) \
  X(DestroyDevice) X(GetDeviceQueue) X(GetDeviceQueue2) X(CreateSwapchainKHR) X(DestroySwapchainKHR) X(GetSwapchainImagesKHR) X(QueuePresentKHR) X(QueueSubmit) X(DeviceWaitIdle) \
  X(CreateShaderModule) X(DestroyShaderModule) X(CreateRenderPass) X(DestroyRenderPass) X(CreatePipelineLayout) X(DestroyPipelineLayout) X(CreateGraphicsPipelines) X(DestroyPipeline) \
  X(CreateDescriptorSetLayout) X(DestroyDescriptorSetLayout) X(CreateDescriptorPool) X(DestroyDescriptorPool) X(AllocateDescriptorSets) X(UpdateDescriptorSets) X(CreateSampler) X(DestroySampler) \
  X(CreateImage) X(DestroyImage) X(GetImageMemoryRequirements) X(AllocateMemory) X(FreeMemory) X(BindImageMemory) X(CreateImageView) X(DestroyImageView) \
  X(CreateBuffer) X(DestroyBuffer) X(GetBufferMemoryRequirements) X(BindBufferMemory) X(MapMemory) X(UnmapMemory) \
  X(CreateCommandPool) X(DestroyCommandPool) X(AllocateCommandBuffers) X(FreeCommandBuffers) X(ResetCommandBuffer) X(BeginCommandBuffer) X(EndCommandBuffer) \
  X(CreateFramebuffer) X(DestroyFramebuffer) X(CreateFence) X(DestroyFence) X(WaitForFences) X(ResetFences) X(CreateSemaphore) X(DestroySemaphore) \
  X(CmdPipelineBarrier) X(CmdCopyBufferToImage) X(CmdCopyImageToBuffer) X(CmdBeginRenderPass) X(CmdEndRenderPass) X(CmdBindPipeline) X(CmdSetViewport) X(CmdSetScissor) X(CmdBindVertexBuffers) X(CmdBindDescriptorSets) X(CmdPushConstants) X(CmdDraw)
struct Instance {
  VkInstance handle = VK_NULL_HANDLE;
  PFN_vkGetInstanceProcAddr next = nullptr;
  std::unordered_map<VkSurfaceKHR, HWND> surfaces;
};
struct Swap;
struct Device {
  VkDevice handle = VK_NULL_HANDLE;
  VkPhysicalDevice physical = VK_NULL_HANDLE;
  std::shared_ptr<Instance> instance;
  PFN_vkGetDeviceProcAddr next = nullptr;
  PFN_vkSetDeviceLoaderData set_loader_data = nullptr;
  VkPhysicalDeviceMemoryProperties memory{};
  std::vector<VkQueueFamilyProperties> families;
  std::unordered_map<VkQueue, uint32_t> queues;
  std::unordered_map<VkSwapchainKHR, std::shared_ptr<Swap>> swaps;
  std::mutex render;
#define DECLARE(name) PFN_vk##name name = nullptr;
  DEVICE_FUNCTIONS(DECLARE)
#undef DECLARE
  uint32_t Memory(uint32_t bits, VkMemoryPropertyFlags flags) {
    for (uint32_t i = 0; i < memory.memoryTypeCount; ++i)
      if ((bits & (1u << i)) && (memory.memoryTypes[i].propertyFlags & flags) == flags) return i;
    throw VK_ERROR_FEATURE_NOT_PRESENT;
  }
  uint32_t MemoryReadback(uint32_t bits) {
    constexpr VkMemoryPropertyFlags kCached = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT | VK_MEMORY_PROPERTY_HOST_CACHED_BIT;
    for (uint32_t i = 0; i < memory.memoryTypeCount; ++i)
      if ((bits & (1u << i)) && (memory.memoryTypes[i].propertyFlags & kCached) == kCached) return i;
    return Memory(bits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
  }
  void LoaderData(void* object) { if (set_loader_data) Require(set_loader_data(handle, object)); else *reinterpret_cast<void**>(object) = Key(handle); }
};
std::mutex objects;
std::unordered_map<void*, std::shared_ptr<Instance>> instances;
std::unordered_map<void*, std::shared_ptr<Device>> devices;
template<class T> std::shared_ptr<Instance> FindInstance(T handle) { std::lock_guard lock(objects); const auto it = instances.find(Key(handle)); return it == instances.end() ? nullptr : it->second; }
template<class T> std::shared_ptr<Device> FindDevice(T handle) { std::lock_guard lock(objects); const auto it = devices.find(Key(handle)); return it == devices.end() ? nullptr : it->second; }
struct Texture {
  VkImage image = VK_NULL_HANDLE; VkDeviceMemory memory = VK_NULL_HANDLE; VkImageView view = VK_NULL_HANDLE;
  bool uploaded = false;
};
struct Frame {
  VkCommandBuffer command = VK_NULL_HANDLE;
  VkFence fence = VK_NULL_HANDLE; VkSemaphore complete = VK_NULL_HANDLE;
  VkBuffer staging = VK_NULL_HANDLE; VkDeviceMemory memory = VK_NULL_HANDLE; void* mapped = nullptr;
  VkFramebuffer framebuffer = VK_NULL_HANDLE;
  Texture texture;
  VkDescriptorSet descriptor = VK_NULL_HANDLE;
  int width = 0, height = 0; LONG generation = -1, recorded_generation = -1, candidate_generation = -2, recorded_candidate_generation = -2;
  bool candidate_light = false;
};
struct Vertex { float x, y, u, v; uint32_t color; };
struct Swap {
  Device* owner;
  VkSwapchainKHR handle = VK_NULL_HANDLE; HWND window = nullptr;
  VkFormat format = VK_FORMAT_UNDEFINED; VkExtent2D extent{};
  VkImageUsageFlags usage = 0; VkSwapchainCreateFlagsKHR flags = 0;
  VkSharingMode sharing = VK_SHARING_MODE_EXCLUSIVE; std::vector<uint32_t> sharing_families;
  bool exclusive = false, failed = false;
  std::vector<VkImage> images; std::vector<VkImageView> views;
  std::vector<Frame> frames;
  VkRenderPass pass = VK_NULL_HANDLE; VkPipelineLayout layout = VK_NULL_HANDLE; VkPipeline pipeline = VK_NULL_HANDLE;
  VkDescriptorSetLayout descriptor_layout = VK_NULL_HANDLE; VkDescriptorPool descriptors = VK_NULL_HANDLE;
  VkSampler sampler = VK_NULL_HANDLE; VkCommandPool commands = VK_NULL_HANDLE;
  uint32_t family = UINT32_MAX;
  explicit Swap(Device* value) : owner(value) {}
  void FreeTexture(Texture& texture) {
    auto& d = *owner;
    if (texture.view) d.DestroyImageView(d.handle, texture.view, nullptr);
    if (texture.image) d.DestroyImage(d.handle, texture.image, nullptr);
    if (texture.memory) d.FreeMemory(d.handle, texture.memory, nullptr);
    texture = {};
  }
  void ResetGraphics() {
    auto& d = *owner;
    if (commands) d.DeviceWaitIdle(d.handle);
    for (auto& f : frames) {
      FreeTexture(f.texture);
      if (f.mapped) d.UnmapMemory(d.handle, f.memory);
      if (f.staging) d.DestroyBuffer(d.handle, f.staging, nullptr);
      if (f.memory) d.FreeMemory(d.handle, f.memory, nullptr);
      if (f.framebuffer) d.DestroyFramebuffer(d.handle, f.framebuffer, nullptr);
      if (f.fence) d.DestroyFence(d.handle, f.fence, nullptr);
      if (f.complete) d.DestroySemaphore(d.handle, f.complete, nullptr);
    }
    if (commands) d.DestroyCommandPool(d.handle, commands, nullptr);
    if (pipeline) d.DestroyPipeline(d.handle, pipeline, nullptr);
    if (layout) d.DestroyPipelineLayout(d.handle, layout, nullptr);
    if (pass) d.DestroyRenderPass(d.handle, pass, nullptr);
    if (descriptors) d.DestroyDescriptorPool(d.handle, descriptors, nullptr);
    if (sampler) d.DestroySampler(d.handle, sampler, nullptr);
    if (descriptor_layout) d.DestroyDescriptorSetLayout(d.handle, descriptor_layout, nullptr);
    for (auto view : views) if (view) d.DestroyImageView(d.handle, view, nullptr);
    frames.clear(); views.clear(); images.clear(); pass = VK_NULL_HANDLE; layout = VK_NULL_HANDLE; pipeline = VK_NULL_HANDLE; descriptor_layout = VK_NULL_HANDLE; descriptors = VK_NULL_HANDLE; sampler = VK_NULL_HANDLE; commands = VK_NULL_HANDLE; family = UINT32_MAX; failed = false;
  }
  ~Swap() { ResetGraphics(); }
  void Initialize(uint32_t queue_family) {
    auto& d = *owner;
    if (failed) ResetGraphics();
    if (family != UINT32_MAX) { if (family != queue_family) throw VK_ERROR_FEATURE_NOT_PRESENT; return; }
    if (pass || commands || descriptors) ResetGraphics();
    if (!(usage & VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT) || (flags & VK_SWAPCHAIN_CREATE_PROTECTED_BIT_KHR) || !(d.families[queue_family].queueFlags & VK_QUEUE_GRAPHICS_BIT)) throw VK_ERROR_FEATURE_NOT_PRESENT;
    uint32_t count = 0; Require(d.GetSwapchainImagesKHR(d.handle, handle, &count, nullptr)); images.resize(count);
    Require(d.GetSwapchainImagesKHR(d.handle, handle, &count, images.data())); frames.resize(count); views.resize(count);
    VkAttachmentDescription attachment{}; attachment.format = format; attachment.samples = VK_SAMPLE_COUNT_1_BIT;
    attachment.loadOp = VK_ATTACHMENT_LOAD_OP_LOAD; attachment.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    attachment.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE; attachment.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    attachment.initialLayout = attachment.finalLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
    VkAttachmentReference color{0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
    VkSubpassDescription subpass{}; subpass.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS; subpass.colorAttachmentCount = 1; subpass.pColorAttachments = &color;
    VkSubpassDependency dependency{VK_SUBPASS_EXTERNAL, 0, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, VK_ACCESS_MEMORY_WRITE_BIT, VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, 0};
    VkRenderPassCreateInfo render{VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO}; render.attachmentCount = 1; render.pAttachments = &attachment; render.subpassCount = 1; render.pSubpasses = &subpass; render.dependencyCount = 1; render.pDependencies = &dependency;
    Require(d.CreateRenderPass(d.handle, &render, nullptr, &pass));
    VkDescriptorSetLayoutBinding binding{0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr};
    VkDescriptorSetLayoutCreateInfo descriptor{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO}; descriptor.bindingCount = 1; descriptor.pBindings = &binding;
    Require(d.CreateDescriptorSetLayout(d.handle, &descriptor, nullptr, &descriptor_layout));
    VkPushConstantRange constants{VK_SHADER_STAGE_VERTEX_BIT, 0, 4 * sizeof(float)};
    VkPipelineLayoutCreateInfo pipeline_layout{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO}; pipeline_layout.setLayoutCount = 1; pipeline_layout.pSetLayouts = &descriptor_layout; pipeline_layout.pushConstantRangeCount = 1; pipeline_layout.pPushConstantRanges = &constants;
    Require(d.CreatePipelineLayout(d.handle, &pipeline_layout, nullptr, &layout));
    VkShaderModule vertex = VK_NULL_HANDLE, fragment = VK_NULL_HANDLE;
    try {
      VkShaderModuleCreateInfo shader{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO}; shader.codeSize = sizeof(__glsl_shader_vert_spv); shader.pCode = __glsl_shader_vert_spv;
      Require(d.CreateShaderModule(d.handle, &shader, nullptr, &vertex)); shader.codeSize = sizeof(__glsl_shader_frag_spv); shader.pCode = __glsl_shader_frag_spv;
      Require(d.CreateShaderModule(d.handle, &shader, nullptr, &fragment));
      const VkPipelineShaderStageCreateInfo stages[]{{VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_VERTEX_BIT, vertex, "main", nullptr}, {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_FRAGMENT_BIT, fragment, "main", nullptr}};
      VkVertexInputBindingDescription stream{0, sizeof(Vertex), VK_VERTEX_INPUT_RATE_VERTEX};
      const VkVertexInputAttributeDescription attributes[]{{0, 0, VK_FORMAT_R32G32_SFLOAT, 0}, {1, 0, VK_FORMAT_R32G32_SFLOAT, 8}, {2, 0, VK_FORMAT_R8G8B8A8_UNORM, 16}};
      VkPipelineVertexInputStateCreateInfo input{VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO}; input.vertexBindingDescriptionCount = 1; input.pVertexBindingDescriptions = &stream; input.vertexAttributeDescriptionCount = 3; input.pVertexAttributeDescriptions = attributes;
      VkPipelineInputAssemblyStateCreateInfo assembly{VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO}; assembly.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
      VkPipelineViewportStateCreateInfo viewport{VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO}; viewport.viewportCount = viewport.scissorCount = 1;
      VkPipelineRasterizationStateCreateInfo raster{VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO}; raster.polygonMode = VK_POLYGON_MODE_FILL; raster.cullMode = VK_CULL_MODE_NONE; raster.lineWidth = 1;
      VkPipelineMultisampleStateCreateInfo samples{VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO}; samples.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
      VkPipelineColorBlendAttachmentState blend{}; blend.blendEnable = VK_TRUE; blend.srcColorBlendFactor = blend.srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE; blend.dstColorBlendFactor = blend.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA; blend.colorBlendOp = blend.alphaBlendOp = VK_BLEND_OP_ADD; blend.colorWriteMask = 15;
      VkPipelineColorBlendStateCreateInfo blending{VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO}; blending.attachmentCount = 1; blending.pAttachments = &blend;
      const VkDynamicState dynamic_states[]{VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
      VkPipelineDynamicStateCreateInfo dynamic{VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO}; dynamic.dynamicStateCount = 2; dynamic.pDynamicStates = dynamic_states;
      VkGraphicsPipelineCreateInfo create{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO}; create.stageCount = 2; create.pStages = stages; create.pVertexInputState = &input; create.pInputAssemblyState = &assembly; create.pViewportState = &viewport; create.pRasterizationState = &raster; create.pMultisampleState = &samples; create.pColorBlendState = &blending; create.pDynamicState = &dynamic; create.layout = layout; create.renderPass = pass;
      Require(d.CreateGraphicsPipelines(d.handle, VK_NULL_HANDLE, 1, &create, nullptr, &pipeline));
    } catch (...) { if (vertex) d.DestroyShaderModule(d.handle, vertex, nullptr); if (fragment) d.DestroyShaderModule(d.handle, fragment, nullptr); throw; }
    d.DestroyShaderModule(d.handle, vertex, nullptr); d.DestroyShaderModule(d.handle, fragment, nullptr);
    VkDescriptorPoolSize size{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, count};
    VkDescriptorPoolCreateInfo pool{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO}; pool.maxSets = count; pool.poolSizeCount = 1; pool.pPoolSizes = &size;
    Require(d.CreateDescriptorPool(d.handle, &pool, nullptr, &descriptors));
    VkSamplerCreateInfo sampling{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO}; sampling.magFilter = sampling.minFilter = VK_FILTER_LINEAR; sampling.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST; sampling.addressModeU = sampling.addressModeV = sampling.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    Require(d.CreateSampler(d.handle, &sampling, nullptr, &sampler));
    VkCommandPoolCreateInfo command_pool{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO}; command_pool.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT; command_pool.queueFamilyIndex = queue_family;
    Require(d.CreateCommandPool(d.handle, &command_pool, nullptr, &commands));
    for (uint32_t i = 0; i < count; ++i) {
      auto& f = frames[i];
      VkImageViewCreateInfo view{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO}; view.image = images[i]; view.viewType = VK_IMAGE_VIEW_TYPE_2D; view.format = format; view.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
      Require(d.CreateImageView(d.handle, &view, nullptr, &views[i]));
      VkFramebufferCreateInfo framebuffer{VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO}; framebuffer.renderPass = pass; framebuffer.attachmentCount = 1; framebuffer.pAttachments = &views[i]; framebuffer.width = extent.width; framebuffer.height = extent.height; framebuffer.layers = 1;
      Require(d.CreateFramebuffer(d.handle, &framebuffer, nullptr, &f.framebuffer));
      VkCommandBufferAllocateInfo allocate{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO}; allocate.commandPool = commands; allocate.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY; allocate.commandBufferCount = 1;
      Require(d.AllocateCommandBuffers(d.handle, &allocate, &f.command)); d.LoaderData(f.command);
      VkFenceCreateInfo fence{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO}; fence.flags = VK_FENCE_CREATE_SIGNALED_BIT; Require(d.CreateFence(d.handle, &fence, nullptr, &f.fence));
      VkSemaphoreCreateInfo semaphore{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO}; Require(d.CreateSemaphore(d.handle, &semaphore, nullptr, &f.complete));
      VkDescriptorSetAllocateInfo set{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO}; set.descriptorPool = descriptors; set.descriptorSetCount = 1; set.pSetLayouts = &descriptor_layout;
      Require(d.AllocateDescriptorSets(d.handle, &set, &f.descriptor));
    }
    family = queue_family;
  }
  bool Record(uint32_t index, Shared& shared) {
    auto& d = *owner; auto& f = frames.at(index);
    Require(d.WaitForFences(d.handle, 1, &f.fence, VK_TRUE, 1000000000));
    RECT client{}; if (!GetClientRect(window, &client) || client.right <= 0 || client.bottom <= 0) return false;
    Candidates candidates; LONG candidate_generation = -1;
    if (!Read(shared.collapsed) && Read(shared.interactive) && Read(shared.ime_active)) ReadCandidates(shared, candidates, &candidate_generation);
    const UINT dpi = GetDpiForWindow(window); const auto candidate_bounds = CandidateBounds(shared, candidates, dpi, client);
    const int candidate_width = candidates.count ? candidate_bounds.right - candidate_bounds.left : 0, candidate_height = candidates.count ? candidate_bounds.bottom - candidate_bounds.top : 0;
    if (InterlockedCompareExchange(&shared.frame_lock, 1, 0)) return false;
    const int browser_width = shared.width, browser_height = shared.height;
    if (!ValidSize(browser_width, browser_height)) { InterlockedExchange(&shared.frame_lock, 0); return false; }
    const int width = std::max({browser_width, candidate_width, kCursorSize * kCursorCount}), height = browser_height + candidate_height + kCursorSize;
    const LONG generation = Read(shared.frame_number);
    const bool candidate_light = Read(shared.ime_light_theme) != 0;
    const bool candidate_theme_changed = candidate_width > 0 && candidate_height > 0 && f.candidate_light != candidate_light;
    const bool resized = f.width != width || f.height != height;
    try {
      if (resized) {
        FreeTexture(f.texture);
        if (f.mapped) { d.UnmapMemory(d.handle, f.memory); f.mapped = nullptr; }
        if (f.staging) { d.DestroyBuffer(d.handle, f.staging, nullptr); f.staging = VK_NULL_HANDLE; }
        if (f.memory) { d.FreeMemory(d.handle, f.memory, nullptr); f.memory = VK_NULL_HANDLE; }
        VkImageCreateInfo image{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO}; image.imageType = VK_IMAGE_TYPE_2D; image.format = VK_FORMAT_B8G8R8A8_UNORM; image.extent = {static_cast<uint32_t>(width), static_cast<uint32_t>(height), 1}; image.mipLevels = image.arrayLayers = 1; image.samples = VK_SAMPLE_COUNT_1_BIT; image.usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
        Require(d.CreateImage(d.handle, &image, nullptr, &f.texture.image));
        VkMemoryRequirements requirements{}; d.GetImageMemoryRequirements(d.handle, f.texture.image, &requirements);
        VkMemoryAllocateInfo allocation{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO}; allocation.allocationSize = requirements.size; allocation.memoryTypeIndex = d.Memory(requirements.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
        Require(d.AllocateMemory(d.handle, &allocation, nullptr, &f.texture.memory)); Require(d.BindImageMemory(d.handle, f.texture.image, f.texture.memory, 0));
        VkImageViewCreateInfo view{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO}; view.image = f.texture.image; view.viewType = VK_IMAGE_VIEW_TYPE_2D; view.format = image.format; view.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        Require(d.CreateImageView(d.handle, &view, nullptr, &f.texture.view));
        VkBufferCreateInfo buffer{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO}; buffer.size = static_cast<VkDeviceSize>(width) * height * 4 + 18 * sizeof(Vertex); buffer.usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_VERTEX_BUFFER_BIT;
        Require(d.CreateBuffer(d.handle, &buffer, nullptr, &f.staging)); d.GetBufferMemoryRequirements(d.handle, f.staging, &requirements);
        allocation.allocationSize = requirements.size; allocation.memoryTypeIndex = d.Memory(requirements.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
        Require(d.AllocateMemory(d.handle, &allocation, nullptr, &f.memory)); Require(d.BindBufferMemory(d.handle, f.staging, f.memory, 0)); Require(d.MapMemory(d.handle, f.memory, 0, VK_WHOLE_SIZE, 0, &f.mapped));
        VkDescriptorImageInfo texture{sampler, f.texture.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
        VkWriteDescriptorSet write{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET}; write.dstSet = f.descriptor; write.descriptorCount = 1; write.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER; write.pImageInfo = &texture; d.UpdateDescriptorSets(d.handle, 1, &write, 0, nullptr);
        f.width = width; f.height = height; f.generation = -1; f.candidate_generation = -2;
      }
      if (f.generation != generation || f.candidate_generation != candidate_generation || candidate_theme_changed) {
        for (int row = 0; row < browser_height; ++row) std::memcpy(static_cast<unsigned char*>(f.mapped) + static_cast<size_t>(row) * width * 4, shared.pixels + static_cast<size_t>(row) * browser_width * 4, static_cast<size_t>(browser_width) * 4);
        if (candidate_width > 0 && candidate_height > 0) {
          const auto bitmap = CandidateBitmap(candidates, dpi, candidate_width, candidate_height, candidate_light); if (bitmap.empty()) throw VK_ERROR_OUT_OF_HOST_MEMORY;
          for (int row = 0; row < candidate_height; ++row) std::memcpy(static_cast<unsigned char*>(f.mapped) + static_cast<size_t>(browser_height + row) * width * 4, bitmap.data() + static_cast<size_t>(row) * candidate_width * 4, static_cast<size_t>(candidate_width) * 4);
          f.candidate_light = candidate_light;
        }
        for (int kind = 0; kind < kCursorCount; ++kind) {
          auto* dst = static_cast<unsigned char*>(f.mapped) +
              (static_cast<size_t>(browser_height + candidate_height) * width + static_cast<size_t>(kind * kCursorSize)) * 4;
          PaintCursorGlyph(kind, dst, width * 4);
        }
      }
    } catch (...) { InterlockedExchange(&shared.frame_lock, 0); throw; }
    InterlockedExchange(&shared.frame_lock, 0);
    const bool upload = f.generation != generation || f.candidate_generation != candidate_generation || candidate_theme_changed;
    f.recorded_generation = generation;
    f.recorded_candidate_generation = candidate_generation;
    const float left = static_cast<float>(shared.left), top = static_cast<float>(shared.top);
    const float visible_width = static_cast<float>(Read(shared.collapsed) ? std::min<LONG>(browser_width, Read(shared.entry_size)) : browser_width);
    const float visible_height = static_cast<float>(Read(shared.collapsed) ? std::min<LONG>(browser_height, Read(shared.entry_size)) : browser_height);
    const uint32_t opacity = Read(shared.collapsed) ? 255 : static_cast<uint32_t>(std::clamp(Read(shared.opacity), 30L, 100L) * 255 / 100);
    const uint32_t tint = opacity * 0x01010101u;
    const float right = left + visible_width, bottom = top + visible_height, u = visible_width / width, v = visible_height / height;
    std::vector<Vertex> vertices{{left, top, 0, 0, tint}, {right, top, u, 0, tint}, {right, bottom, u, v, tint}, {left, top, 0, 0, tint}, {right, bottom, u, v, tint}, {left, bottom, 0, v, tint}};
    const auto quad = [&](float x, float y, float w, float h, float source_y) {
      const float u = w / width, top = source_y / height, bottom = (source_y + h) / height;
      vertices.insert(vertices.end(), {{x, y, 0, top, ~0u}, {x + w, y, u, top, ~0u}, {x + w, y + h, u, bottom, ~0u}, {x, y, 0, top, ~0u}, {x + w, y + h, u, bottom, ~0u}, {x, y + h, 0, bottom, ~0u}});
    };
    if (candidate_width && candidate_height) quad(static_cast<float>(candidate_bounds.left), static_cast<float>(candidate_bounds.top), static_cast<float>(candidate_width), static_cast<float>(candidate_height), static_cast<float>(browser_height));
    CURSORINFO cursor{sizeof(cursor)};
    if (!Read(shared.collapsed) && Read(shared.interactive) && GetCursorInfo(&cursor) && !(cursor.flags & CURSOR_SHOWING)) {
      POINT point{}; GetCursorPos(&point); ScreenToClient(window, &point);
      const LONG kind = std::clamp(Read(shared.cursor_kind), 0L, static_cast<LONG>(kCursorCount - 1));
      const float dim = static_cast<float>(MulDiv(kCursorSize, static_cast<int>(dpi ? dpi : 96), 96));
      const float ratio = dim / static_cast<float>(kCursorSize);
      const POINT hot = CursorHotspot(kind);
      const float cx = static_cast<float>(point.x) - static_cast<float>(hot.x) * ratio;
      const float cy = static_cast<float>(point.y) - static_cast<float>(hot.y) * ratio;
      const float u0 = static_cast<float>(kind * kCursorSize) / static_cast<float>(width);
      const float u1 = static_cast<float>((kind + 1) * kCursorSize) / static_cast<float>(width);
      const float v0 = static_cast<float>(browser_height + candidate_height) / static_cast<float>(height);
      const float v1 = static_cast<float>(browser_height + candidate_height + kCursorSize) / static_cast<float>(height);
      vertices.insert(vertices.end(), {
          {cx, cy, u0, v0, ~0u}, {cx + dim, cy, u1, v0, ~0u}, {cx + dim, cy + dim, u1, v1, ~0u},
          {cx, cy, u0, v0, ~0u}, {cx + dim, cy + dim, u1, v1, ~0u}, {cx, cy + dim, u0, v1, ~0u}});
    }
    const VkDeviceSize offset = static_cast<VkDeviceSize>(width) * height * 4;
    std::memcpy(static_cast<unsigned char*>(f.mapped) + offset, vertices.data(), vertices.size() * sizeof(Vertex));
    Require(d.ResetCommandBuffer(f.command, 0)); VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO}; begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT; Require(d.BeginCommandBuffer(f.command, &begin));
    if (upload) {
      VkImageMemoryBarrier barrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER}; barrier.srcAccessMask = f.texture.uploaded ? VK_ACCESS_SHADER_READ_BIT : 0; barrier.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT; barrier.oldLayout = f.texture.uploaded ? VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL : VK_IMAGE_LAYOUT_UNDEFINED; barrier.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL; barrier.srcQueueFamilyIndex = barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED; barrier.image = f.texture.image; barrier.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
      d.CmdPipelineBarrier(f.command, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 1, &barrier);
      VkBufferImageCopy copy{}; copy.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}; copy.imageExtent = {static_cast<uint32_t>(width), static_cast<uint32_t>(height), 1}; d.CmdCopyBufferToImage(f.command, f.staging, f.texture.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &copy);
      barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT; barrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT; barrier.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL; barrier.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
      d.CmdPipelineBarrier(f.command, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0, 0, nullptr, 0, nullptr, 1, &barrier);
    }
    VkRenderPassBeginInfo render{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO}; render.renderPass = pass; render.framebuffer = f.framebuffer; render.renderArea.extent = extent; d.CmdBeginRenderPass(f.command, &render, VK_SUBPASS_CONTENTS_INLINE);
    const VkViewport viewport{0, 0, static_cast<float>(extent.width), static_cast<float>(extent.height), 0, 1}; const VkRect2D scissor{{0, 0}, extent};
    d.CmdSetViewport(f.command, 0, 1, &viewport); d.CmdSetScissor(f.command, 0, 1, &scissor); d.CmdBindPipeline(f.command, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline); d.CmdBindVertexBuffers(f.command, 0, 1, &f.staging, &offset); d.CmdBindDescriptorSets(f.command, VK_PIPELINE_BIND_POINT_GRAPHICS, layout, 0, 1, &f.descriptor, 0, nullptr);
    const float constants[]{2.0f / client.right, 2.0f / client.bottom, -1, -1}; d.CmdPushConstants(f.command, layout, VK_SHADER_STAGE_VERTEX_BIT, 0, sizeof(constants), constants); d.CmdDraw(f.command, static_cast<uint32_t>(vertices.size()), 1, 0, 0); d.CmdEndRenderPass(f.command); Require(d.EndCommandBuffer(f.command));
    // Mark the texture only after submission, not merely after recording.
    return true;
  }
  // Captures the clean swapchain image BEFORE overlay rendering. Returns true if wait_semaphores were consumed.
  bool CaptureCleanFrame(VkQueue queue, uint32_t index, Shared& shared, LONG request_id,
                         uint32_t wait_count, const VkSemaphore* waits) {
    auto& d = *owner;
    CapturePixelFormat capture_fmt = CapturePixelFormat::Bgra8;
    size_t bpp = 4;
    switch (format) {
      case VK_FORMAT_B8G8R8A8_UNORM:
      case VK_FORMAT_B8G8R8A8_SRGB:
        capture_fmt = CapturePixelFormat::Bgra8; bpp = 4; break;
      case VK_FORMAT_R8G8B8A8_UNORM:
      case VK_FORMAT_R8G8B8A8_SRGB:
        capture_fmt = CapturePixelFormat::Rgba8; bpp = 4; break;
      case VK_FORMAT_A2B10G10R10_UNORM_PACK32:
        capture_fmt = CapturePixelFormat::Rgb10A2; bpp = 4; break;
      case VK_FORMAT_R16G16B16A16_SFLOAT:
        capture_fmt = CapturePixelFormat::Rgba16F; bpp = 8; break;
      default:
        InterlockedExchange(&shared.capture_width, 0);
        InterlockedExchange(&shared.capture_height, 0);
        InterlockedExchange(&shared.capture_error, static_cast<LONG>(VK_ERROR_FORMAT_NOT_SUPPORTED));
        InterlockedExchange(&shared.capture_done, request_id);
        return false;
    }
    if (!(usage & VK_IMAGE_USAGE_TRANSFER_SRC_BIT) || !d.CmdCopyImageToBuffer || index >= images.size() || !extent.width || !extent.height) {
      InterlockedExchange(&shared.capture_width, 0);
      InterlockedExchange(&shared.capture_height, 0);
      InterlockedExchange(&shared.capture_error, static_cast<LONG>(VK_ERROR_FEATURE_NOT_PRESENT));
      InterlockedExchange(&shared.capture_done, request_id);
      return false;
    }
    VkBuffer buf = VK_NULL_HANDLE;
    VkDeviceMemory mem = VK_NULL_HANDLE;
    VkCommandBuffer cmd = VK_NULL_HANDLE;
    VkFence fence = VK_NULL_HANDLE;
    void* mapped = nullptr;
    bool consumed_waits = false;
    LONG err = 0;
    int out_w = 0, out_h = 0;
    const auto cleanup = [&]() {
      if (mapped && mem) d.UnmapMemory(d.handle, mem);
      if (fence) d.DestroyFence(d.handle, fence, nullptr);
      if (cmd && commands && d.FreeCommandBuffers) d.FreeCommandBuffers(d.handle, commands, 1, &cmd);
      if (buf) d.DestroyBuffer(d.handle, buf, nullptr);
      if (mem) d.FreeMemory(d.handle, mem, nullptr);
    };
    try {
      const VkDeviceSize byte_size = static_cast<VkDeviceSize>(extent.width) * extent.height * bpp;
      VkBufferCreateInfo bci{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
      bci.size = byte_size;
      bci.usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT;
      Require(d.CreateBuffer(d.handle, &bci, nullptr, &buf));
      VkMemoryRequirements reqs{};
      d.GetBufferMemoryRequirements(d.handle, buf, &reqs);
      VkMemoryAllocateInfo mai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
      mai.allocationSize = reqs.size;
      mai.memoryTypeIndex = d.MemoryReadback(reqs.memoryTypeBits);
      Require(d.AllocateMemory(d.handle, &mai, nullptr, &mem));
      Require(d.BindBufferMemory(d.handle, buf, mem, 0));

      VkCommandBufferAllocateInfo cbai{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
      cbai.commandPool = commands; cbai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY; cbai.commandBufferCount = 1;
      Require(d.AllocateCommandBuffers(d.handle, &cbai, &cmd));
      d.LoaderData(cmd);

      VkFenceCreateInfo fci{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
      Require(d.CreateFence(d.handle, &fci, nullptr, &fence));

      VkCommandBufferBeginInfo bi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
      bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
      Require(d.BeginCommandBuffer(cmd, &bi));

      VkImageMemoryBarrier to_src{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
      to_src.srcAccessMask = VK_ACCESS_MEMORY_WRITE_BIT;
      to_src.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
      to_src.oldLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
      to_src.newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
      to_src.srcQueueFamilyIndex = to_src.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
      to_src.image = images[index];
      to_src.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
      d.CmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 1, &to_src);

      VkBufferImageCopy region{};
      region.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
      region.imageExtent = {extent.width, extent.height, 1};
      d.CmdCopyImageToBuffer(cmd, images[index], VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, buf, 1, &region);

      VkImageMemoryBarrier to_present = to_src;
      to_present.srcAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
      to_present.dstAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT;
      to_present.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
      to_present.newLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
      d.CmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0, nullptr, 0, nullptr, 1, &to_present);
      Require(d.EndCommandBuffer(cmd));

      std::vector<VkPipelineStageFlags> stages(wait_count, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT);
      VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO};
      submit.waitSemaphoreCount = wait_count;
      submit.pWaitSemaphores = wait_count ? waits : nullptr;
      submit.pWaitDstStageMask = wait_count ? stages.data() : nullptr;
      submit.commandBufferCount = 1;
      submit.pCommandBuffers = &cmd;
      Require(d.QueueSubmit(queue, 1, &submit, fence));
      consumed_waits = true;
      Require(d.WaitForFences(d.handle, 1, &fence, VK_TRUE, 1000000000));

      Require(d.MapMemory(d.handle, mem, 0, byte_size, 0, &mapped));
      const bool wrote = WriteCaptureFrame(shared.capture_mapping, mapped,
          static_cast<int>(extent.width), static_cast<int>(extent.height),
          static_cast<size_t>(extent.width) * bpp, capture_fmt, out_w, out_h);
      if (!wrote) err = E_HANDLE;
    } catch (VkResult r) {
      err = static_cast<LONG>(r < 0 ? r : E_FAIL);
    } catch (...) {
      err = E_FAIL;
    }
    cleanup();
    InterlockedExchange(&shared.capture_width, err == 0 ? out_w : 0);
    InterlockedExchange(&shared.capture_height, err == 0 ? out_h : 0);
    InterlockedExchange(&shared.capture_error, err);
    InterlockedExchange(&shared.capture_done, request_id);
    return consumed_waits;
  }
};
struct FrameLease { Shared* shared = BeginVulkanFrame(); ~FrameLease() { EndVulkanFrame(); } };
struct PresentationLease {
  bool active = false;
  void Activate() { if (!active) { BeginVulkanPresentation(); active = true; } }
  ~PresentationLease() { if (active) EndVulkanPresentation(); }
};
}

namespace gamemate::overlay {
bool VulkanLayerLoaded() { std::lock_guard lock(objects); return !instances.empty(); }
void VulkanHostDisconnected() {
  std::vector<std::shared_ptr<Device>> snapshot;
  { std::lock_guard lock(objects); for (const auto& [key, device] : devices) snapshot.push_back(device); }
  for (const auto& device : snapshot) {
    std::lock_guard render(device->render);
    for (const auto& [handle, swap] : device->swaps) for (auto& frame : swap->frames) { frame.generation = -1; frame.candidate_generation = -2; }
  }
}
}

extern "C" {
__declspec(dllexport) VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL vkGetInstanceProcAddr(VkInstance, const char*);
__declspec(dllexport) VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL vkGetDeviceProcAddr(VkDevice, const char*);
VKAPI_ATTR VkResult VKAPI_CALL vkCreateInstance(const VkInstanceCreateInfo* info, const VkAllocationCallbacks* allocator, VkInstance* output) {
  auto* link = reinterpret_cast<VkLayerInstanceCreateInfo*>(const_cast<void*>(info->pNext));
  while (link && (link->sType != VK_STRUCTURE_TYPE_LOADER_INSTANCE_CREATE_INFO || link->function != VK_LAYER_LINK_INFO)) link = reinterpret_cast<VkLayerInstanceCreateInfo*>(const_cast<void*>(link->pNext));
  if (!link) return VK_ERROR_INITIALIZATION_FAILED;
  const auto next = link->u.pLayerInfo->pfnNextGetInstanceProcAddr; const auto create = reinterpret_cast<PFN_vkCreateInstance>(next(nullptr, "vkCreateInstance")); link->u.pLayerInfo = link->u.pLayerInfo->pNext;
  bool created = false;
  try {
    auto state = std::make_shared<Instance>(); const VkResult result = create(info, allocator, output); if (result != VK_SUCCESS) return result;
    created = true;
    state->handle = *output; state->next = next; std::lock_guard lock(objects); instances[Key(*output)] = state; return result;
  } catch (...) { if (created) { reinterpret_cast<PFN_vkDestroyInstance>(next(*output, "vkDestroyInstance"))(*output, allocator); *output = VK_NULL_HANDLE; } return VK_ERROR_OUT_OF_HOST_MEMORY; }
}
VKAPI_ATTR void VKAPI_CALL vkDestroyInstance(VkInstance handle, const VkAllocationCallbacks* allocator) {
  const auto state = FindInstance(handle); if (!state) return;
  { std::lock_guard lock(objects); instances.erase(Key(handle)); }
  reinterpret_cast<PFN_vkDestroyInstance>(state->next(handle, "vkDestroyInstance"))(handle, allocator);
}
VKAPI_ATTR VkResult VKAPI_CALL vkCreateDevice(VkPhysicalDevice physical, const VkDeviceCreateInfo* info, const VkAllocationCallbacks* allocator, VkDevice* output) {
  const auto instance = FindInstance(physical); if (!instance) return VK_ERROR_INITIALIZATION_FAILED;
  auto* link = reinterpret_cast<VkLayerDeviceCreateInfo*>(const_cast<void*>(info->pNext)); PFN_vkSetDeviceLoaderData callback = nullptr;
  for (auto* item = link; item; item = reinterpret_cast<VkLayerDeviceCreateInfo*>(const_cast<void*>(item->pNext))) if (item->sType == VK_STRUCTURE_TYPE_LOADER_DEVICE_CREATE_INFO && item->function == VK_LOADER_DATA_CALLBACK) callback = item->u.pfnSetDeviceLoaderData;
  while (link && (link->sType != VK_STRUCTURE_TYPE_LOADER_DEVICE_CREATE_INFO || link->function != VK_LAYER_LINK_INFO)) link = reinterpret_cast<VkLayerDeviceCreateInfo*>(const_cast<void*>(link->pNext));
  if (!link) return VK_ERROR_INITIALIZATION_FAILED;
  const auto next = link->u.pLayerInfo->pfnNextGetDeviceProcAddr; const auto create = reinterpret_cast<PFN_vkCreateDevice>(link->u.pLayerInfo->pfnNextGetInstanceProcAddr(instance->handle, "vkCreateDevice")); link->u.pLayerInfo = link->u.pLayerInfo->pNext;
  bool created = false;
  try {
    auto state = std::make_shared<Device>(); state->physical = physical; state->instance = instance; state->next = next; state->set_loader_data = callback;
    const VkResult result = create(physical, info, allocator, output); if (result != VK_SUCCESS) return result; state->handle = *output;
    created = true;
#define LOAD(name) state->name = reinterpret_cast<PFN_vk##name>(next(*output, "vk" #name));
    DEVICE_FUNCTIONS(LOAD)
#undef LOAD
    reinterpret_cast<PFN_vkGetPhysicalDeviceMemoryProperties>(instance->next(instance->handle, "vkGetPhysicalDeviceMemoryProperties"))(physical, &state->memory);
    const auto properties = reinterpret_cast<PFN_vkGetPhysicalDeviceQueueFamilyProperties>(instance->next(instance->handle, "vkGetPhysicalDeviceQueueFamilyProperties"));
    uint32_t count = 0; properties(physical, &count, nullptr); state->families.resize(count); properties(physical, &count, state->families.data());
    for (uint32_t i = 0; i < info->queueCreateInfoCount; ++i) {
      const auto& requested = info->pQueueCreateInfos[i]; if (requested.flags) continue;
      for (uint32_t j = 0; j < requested.queueCount; ++j) { VkQueue queue = VK_NULL_HANDLE; state->GetDeviceQueue(*output, requested.queueFamilyIndex, j, &queue); state->LoaderData(queue); state->queues[queue] = requested.queueFamilyIndex; }
    }
    std::lock_guard lock(objects); devices[Key(*output)] = state; return result;
  } catch (...) { if (created) { reinterpret_cast<PFN_vkDestroyDevice>(next(*output, "vkDestroyDevice"))(*output, allocator); *output = VK_NULL_HANDLE; } return VK_ERROR_OUT_OF_HOST_MEMORY; }
}
VKAPI_ATTR void VKAPI_CALL vkDestroyDevice(VkDevice handle, const VkAllocationCallbacks* allocator) {
  const auto state = FindDevice(handle); if (!state) return;
  {
    std::lock_guard render(state->render); decltype(state->swaps) retired;
    { std::lock_guard lock(objects); retired.swap(state->swaps); devices.erase(Key(handle)); }
    retired.clear();
  }
  state->DestroyDevice(handle, allocator);
}
VKAPI_ATTR VkResult VKAPI_CALL vkCreateWin32SurfaceKHR(VkInstance handle, const VkWin32SurfaceCreateInfoKHR* info, const VkAllocationCallbacks* allocator, VkSurfaceKHR* output) {
  const auto state = FindInstance(handle); const auto create = reinterpret_cast<PFN_vkCreateWin32SurfaceKHR>(state->next(handle, "vkCreateWin32SurfaceKHR"));
  const auto result = create(handle, info, allocator, output);
  if (result == VK_SUCCESS) try { std::lock_guard lock(objects); state->surfaces[*output] = info->hwnd; }
  catch (...) { reinterpret_cast<PFN_vkDestroySurfaceKHR>(state->next(handle, "vkDestroySurfaceKHR"))(handle, *output, allocator); *output = VK_NULL_HANDLE; return VK_ERROR_OUT_OF_HOST_MEMORY; }
  return result;
}
VKAPI_ATTR void VKAPI_CALL vkDestroySurfaceKHR(VkInstance handle, VkSurfaceKHR surface, const VkAllocationCallbacks* allocator) {
  const auto state = FindInstance(handle); { std::lock_guard lock(objects); state->surfaces.erase(surface); }
  reinterpret_cast<PFN_vkDestroySurfaceKHR>(state->next(handle, "vkDestroySurfaceKHR"))(handle, surface, allocator);
}
VKAPI_ATTR VkResult VKAPI_CALL vkCreateSwapchainKHR(VkDevice handle, const VkSwapchainCreateInfoKHR* info, const VkAllocationCallbacks* allocator, VkSwapchainKHR* output) {
  const auto state = FindDevice(handle); auto create = *info;
  VkSurfaceCapabilitiesKHR capabilities{};
  const auto surface = reinterpret_cast<PFN_vkGetPhysicalDeviceSurfaceCapabilitiesKHR>(state->instance->next(state->instance->handle, "vkGetPhysicalDeviceSurfaceCapabilitiesKHR"));
  const bool added_transfer_src = surface && surface(state->physical, info->surface, &capabilities) == VK_SUCCESS &&
      !(info->imageUsage & VK_IMAGE_USAGE_TRANSFER_SRC_BIT) && (capabilities.supportedUsageFlags & VK_IMAGE_USAGE_TRANSFER_SRC_BIT);
  if (surface && (capabilities.supportedUsageFlags & VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT)) create.imageUsage |= VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
  if (added_transfer_src) create.imageUsage |= VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
  VkResult result = state->CreateSwapchainKHR(handle, &create, allocator, output);
  if (result != VK_SUCCESS && added_transfer_src) {
    create.imageUsage &= ~VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
    result = state->CreateSwapchainKHR(handle, &create, allocator, output);
  }
  if (result != VK_SUCCESS) return result;
  try {
  auto swap = std::make_shared<Swap>(state.get()); swap->handle = *output; swap->format = info->imageFormat; swap->extent = info->imageExtent; swap->usage = create.imageUsage; swap->flags = info->flags; swap->sharing = info->imageSharingMode;
  if (info->queueFamilyIndexCount && info->pQueueFamilyIndices) swap->sharing_families.assign(info->pQueueFamilyIndices, info->pQueueFamilyIndices + info->queueFamilyIndexCount);
  std::lock_guard lock(objects); const auto found = state->instance->surfaces.find(info->surface); if (found != state->instance->surfaces.end()) swap->window = found->second; state->swaps[*output] = swap; return result;
  } catch (...) { state->DestroySwapchainKHR(handle, *output, allocator); *output = VK_NULL_HANDLE; return VK_ERROR_OUT_OF_HOST_MEMORY; }
}
VKAPI_ATTR void VKAPI_CALL vkDestroySwapchainKHR(VkDevice handle, VkSwapchainKHR swap, const VkAllocationCallbacks* allocator) {
  const auto state = FindDevice(handle);
  { std::lock_guard render(state->render); std::shared_ptr<Swap> retired; { std::lock_guard lock(objects); const auto it = state->swaps.find(swap); if (it != state->swaps.end()) { retired = std::move(it->second); state->swaps.erase(it); } } retired.reset(); }
  state->DestroySwapchainKHR(handle, swap, allocator);
}
VKAPI_ATTR VkResult VKAPI_CALL vkQueuePresentKHR(VkQueue queue, const VkPresentInfoKHR* info) {
  const auto device = FindDevice(queue); FrameLease lease; auto* shared = lease.shared;
  if (!shared || !Read(shared->alive) || !Read(shared->visible) || GetForegroundWindow() != reinterpret_cast<HWND>(shared->target_window)) return device->QueuePresentKHR(queue, info);
  std::lock_guard render(device->render);
  PresentationLease presentation_scope;
  VkPresentInfoKHR present = *info; VkSemaphore last_signal = VK_NULL_HANDLE;
  bool consumed_initial_waits = false;
  std::shared_ptr<Swap> drawing;
  try {
    for (uint32_t i = 0; i < info->swapchainCount; ++i) {
      std::shared_ptr<Swap> swap;
      { std::lock_guard lock(objects); const auto it = device->swaps.find(info->pSwapchains[i]); if (it != device->swaps.end()) swap = it->second; }
      if (!swap || swap->window != reinterpret_cast<HWND>(shared->target_window)) continue;
      drawing = swap;
      // Vulkan WSI can itself call DXGI Present. Only the outer presentation
      // owner draws; observing the driver's inner API is not an API switch.
      presentation_scope.Activate();
      InterlockedExchange(&shared->vulkan_runtime, 1); InterlockedExchange(&shared->vulkan_layer, 1);
      const auto found_queue = device->queues.find(queue);
      if (found_queue == device->queues.end()) throw VK_ERROR_FEATURE_NOT_PRESENT;
      const auto family = found_queue->second;
      InterlockedIncrement(&shared->present_calls); InterlockedExchange(&shared->api, 100); swap->Initialize(family);
      const LONG capture_req = Read(shared->capture_request);
      if (capture_req != 0 && capture_req != Read(shared->capture_done)) {
        const uint32_t cap_wait_count = last_signal ? 1 : (consumed_initial_waits ? 0 : info->waitSemaphoreCount);
        const auto cap_waits = last_signal ? &last_signal : (consumed_initial_waits ? nullptr : info->pWaitSemaphores);
        if (swap->CaptureCleanFrame(queue, info->pImageIndices[i], *shared, capture_req, cap_wait_count, cap_waits)) {
          last_signal = VK_NULL_HANDLE;
          consumed_initial_waits = true;
        }
      }
      if (!swap->Record(info->pImageIndices[i], *shared)) continue;
      auto& frame = swap->frames[info->pImageIndices[i]];
      const uint32_t wait_count = last_signal ? 1 : (consumed_initial_waits ? 0 : info->waitSemaphoreCount);
      const auto waits = last_signal ? &last_signal : (consumed_initial_waits ? nullptr : info->pWaitSemaphores);
      std::vector<VkPipelineStageFlags> stages(wait_count, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT);
      VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO}; submit.waitSemaphoreCount = wait_count; submit.pWaitSemaphores = waits; submit.pWaitDstStageMask = stages.data(); submit.commandBufferCount = 1; submit.pCommandBuffers = &frame.command; submit.signalSemaphoreCount = 1; submit.pSignalSemaphores = &frame.complete;
      Require(device->ResetFences(device->handle, 1, &frame.fence)); Require(device->QueueSubmit(queue, 1, &submit, frame.fence));
      last_signal = frame.complete; consumed_initial_waits = true; frame.texture.uploaded = true; frame.generation = frame.recorded_generation; frame.candidate_generation = frame.recorded_candidate_generation;
      InterlockedExchange(&shared->api, 100); InterlockedExchange(&shared->fullscreen, swap->exclusive ? 1 : 0); InterlockedIncrement(&shared->presents);
    }
  } catch (VkResult result) { if (drawing) drawing->failed = true; InterlockedExchange(&shared->render_error, static_cast<LONG>(result < 0 ? result : E_FAIL)); }
    catch (...) { if (drawing) drawing->failed = true; InterlockedExchange(&shared->render_error, E_FAIL); }
  if (last_signal) { present.waitSemaphoreCount = 1; present.pWaitSemaphores = &last_signal; }
  else if (consumed_initial_waits) { present.waitSemaphoreCount = 0; present.pWaitSemaphores = nullptr; }
  // pNext, pResults, swapchains and their original image indices are preserved.
  return device->QueuePresentKHR(queue, &present);
}
VKAPI_ATTR VkResult VKAPI_CALL vkAcquireFullScreenExclusiveModeEXT(VkDevice handle, VkSwapchainKHR swap) {
  const auto state = FindDevice(handle); const auto fn = reinterpret_cast<PFN_vkAcquireFullScreenExclusiveModeEXT>(state->next(handle, "vkAcquireFullScreenExclusiveModeEXT"));
  const auto result = fn(handle, swap); if (result == VK_SUCCESS) { std::lock_guard lock(objects); const auto it = state->swaps.find(swap); if (it != state->swaps.end()) it->second->exclusive = true; } return result;
}
VKAPI_ATTR VkResult VKAPI_CALL vkReleaseFullScreenExclusiveModeEXT(VkDevice handle, VkSwapchainKHR swap) {
  const auto state = FindDevice(handle); const auto fn = reinterpret_cast<PFN_vkReleaseFullScreenExclusiveModeEXT>(state->next(handle, "vkReleaseFullScreenExclusiveModeEXT"));
  const auto result = fn(handle, swap); if (result == VK_SUCCESS) { std::lock_guard lock(objects); const auto it = state->swaps.find(swap); if (it != state->swaps.end()) it->second->exclusive = false; } return result;
}
__declspec(dllexport) VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL vkGetDeviceProcAddr(VkDevice handle, const char* name) {
  const auto state = FindDevice(handle); const auto next = state ? state->next(handle, name) : nullptr;
  if (!next) return nullptr;
#define PROC(fn) if (std::string_view(name) == #fn) return reinterpret_cast<PFN_vkVoidFunction>(fn);
  PROC(vkGetDeviceProcAddr) PROC(vkDestroyDevice) PROC(vkCreateSwapchainKHR) PROC(vkDestroySwapchainKHR) PROC(vkQueuePresentKHR) PROC(vkAcquireFullScreenExclusiveModeEXT) PROC(vkReleaseFullScreenExclusiveModeEXT)
#undef PROC
  return next;
}
__declspec(dllexport) VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL vkGetInstanceProcAddr(VkInstance handle, const char* name) {
#define PROC(fn) if (std::string_view(name) == #fn) return reinterpret_cast<PFN_vkVoidFunction>(fn);
  PROC(vkGetInstanceProcAddr) PROC(vkGetDeviceProcAddr) PROC(vkCreateInstance) PROC(vkDestroyInstance) PROC(vkCreateDevice) PROC(vkDestroyDevice) PROC(vkCreateWin32SurfaceKHR) PROC(vkDestroySurfaceKHR) PROC(vkCreateSwapchainKHR) PROC(vkDestroySwapchainKHR) PROC(vkQueuePresentKHR) PROC(vkAcquireFullScreenExclusiveModeEXT) PROC(vkReleaseFullScreenExclusiveModeEXT)
#undef PROC
  const auto state = FindInstance(handle); return state ? state->next(handle, name) : nullptr;
}
VKAPI_ATTR VkResult VKAPI_CALL vkNegotiateLoaderLayerInterfaceVersion(VkNegotiateLayerInterface* info) {
  if (!info || info->loaderLayerInterfaceVersion < 1) return VK_ERROR_INITIALIZATION_FAILED;
  info->loaderLayerInterfaceVersion = std::min(info->loaderLayerInterfaceVersion, 2u); info->pfnGetInstanceProcAddr = vkGetInstanceProcAddr; info->pfnGetDeviceProcAddr = vkGetDeviceProcAddr; info->pfnGetPhysicalDeviceProcAddr = nullptr; return VK_SUCCESS;
}
}
