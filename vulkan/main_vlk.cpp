#define GLFW_INCLUDE_VULKAN
#include <GLFW/glfw3.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <limits>
#include <stdexcept>
#include <string>
#include <vector>
#include "start_system_core.hpp"

#define VK_CHECK(expr)
    do {
        VkResult r_ = (expr);
        if (r_ != VK_SUCCESS) throw std::runtime_error(std::string(#expr) + " failed, VkResult=" + std::to_string(int(r_)));
    } while (0)

namespace {

constexpr int kFramesInFlight = 2;
constexpr uint32_t kMaxVertices = 65536;   // per frame; the scene uses ~1.6k

struct PushConstants {
    float viewProj[16];
    float params[4];
};
static_assert(sizeof(PushConstants) == 80, "must match the shader's push block");

std::vector<char> readFile(const std::string& path)
{
    std::ifstream f(path, std::ios::binary | std::ios::ate);
    if (!f) throw std::runtime_error("cannot open " + path + " (did you build the shaders?)");
    std::vector<char> data(static_cast<size_t>(f.tellg()));
    f.seekg(0);
    f.read(data.data(), static_cast<std::streamsize>(data.size()));
    return data;
}

std::string exeDir(const char* argv0) {
    std::string p = argv0;
    size_t slash = p.find_last_of('/');
    return slash == std::string::npos ? "." : p.substr(0, slash);
}

struct FrameData {
    VkCommandBuffer cmd = VK_NULL_HANDLE;
    VkSemaphore imageAvailable = VK_NULL_HANDLE;
    VkFence inFlight = VK_NULL_HANDLE;
    VkBuffer vertexBuffer = VK_NULL_HANDLE;
    VkDeviceMemory vertexMemory = VK_NULL_HANDLE;
    void* mapped = nullptr;
};

class HoloVulkan {
public:
    HoloVulkan(GLFWwindow* window, const std::string& shaderDir) : window_(window)
    {
        createInstance();
        VK_CHECK(glfwCreateWindowSurface(instance_, window_, nullptr, &surface_));
        pickPhysicalDevice();
        createDevice();
        createCommandPool();
        createSwapchain();
        createRenderPass();
        createFramebuffers();
        createPipeline(shaderDir);
        createFrames();
    }

    ~HoloVulkan() {
        if (device_) vkDeviceWaitIdle(device_);
        for (FrameData& f : frames_)
        {
            if (f.mapped) vkUnmapMemory(device_, f.vertexMemory);
            if (f.vertexBuffer) vkDestroyBuffer(device_, f.vertexBuffer, nullptr);
            if (f.vertexMemory) vkFreeMemory(device_, f.vertexMemory, nullptr);
            if (f.imageAvailable) vkDestroySemaphore(device_, f.imageAvailable, nullptr);
            if (f.inFlight) vkDestroyFence(device_, f.inFlight, nullptr);
        }
        destroyRenderFinished();
        destroySwapchainViews();
        if (pipeline_) vkDestroyPipeline(device_, pipeline_, nullptr);
        if (pipelineLayout_) vkDestroyPipelineLayout(device_, pipelineLayout_, nullptr);
        if (renderPass_) vkDestroyRenderPass(device_, renderPass_, nullptr);
        if (swapchain_) vkDestroySwapchainKHR(device_, swapchain_, nullptr);
        if (pool_) vkDestroyCommandPool(device_, pool_, nullptr);
        if (device_) vkDestroyDevice(device_, nullptr);
        if (surface_) vkDestroySurfaceKHR(instance_, surface_, nullptr);
        if (instance_) vkDestroyInstance(instance_, nullptr);
    }

    HoloVulkan(const HoloVulkan&) = delete;
    HoloVulkan& operator=(const HoloVulkan&) = delete;

    void requestResize()
    {
        resizeRequested_ = true;
    }
    float aspect() const {
        return float(extent_.width) / float(std::max(1u, extent_.height));
    }
    const char* deviceName() const {
        return deviceName_.c_str();
    }

    void drawFrame(const std::vector<Vec4>& lines, const PushConstants& pc)
    {
        FrameData& f = frames_[frameIndex_];
        VK_CHECK(vkWaitForFences(device_, 1, &f.inFlight, VK_TRUE, UINT64_MAX));
        uint32_t image = 0;
        VkResult acq = vkAcquireNextImageKHR(device_, swapchain_, UINT64_MAX, f.imageAvailable, VK_NULL_HANDLE, &image);
        if (acq == VK_ERROR_OUT_OF_DATE_KHR) { recreateSwapchain(); return; }
        if (acq != VK_SUCCESS && acq != VK_SUBOPTIMAL_KHR) throw std::runtime_error("vkAcquireNextImageKHR failed");
        VK_CHECK(vkResetFences(device_, 1, &f.inFlight));
        uint32_t count = static_cast<uint32_t>(std::min<size_t>(lines.size(), kMaxVertices));
        std::memcpy(f.mapped, lines.data(), size_t(count) * sizeof(Vec4));   // host-coherent memory
        record(f, image, count, pc);
        const VkPipelineStageFlags waitStage = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
        VkSubmitInfo submit{};
        submit.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
        submit.waitSemaphoreCount = 1;
        submit.pWaitSemaphores = &f.imageAvailable;
        submit.pWaitDstStageMask = &waitStage;
        submit.commandBufferCount = 1;
        submit.pCommandBuffers = &f.cmd;
        submit.signalSemaphoreCount = 1;
        submit.pSignalSemaphores = &renderFinished_[image];
        VK_CHECK(vkQueueSubmit(queue_, 1, &submit, f.inFlight));
        VkPresentInfoKHR present{};
        present.sType = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR;
        present.waitSemaphoreCount = 1;
        present.pWaitSemaphores = &renderFinished_[image];
        present.swapchainCount = 1;
        present.pSwapchains = &swapchain_;
        present.pImageIndices = &image;
        VkResult pr = vkQueuePresentKHR(queue_, &present);
        if (pr == VK_ERROR_OUT_OF_DATE_KHR || pr == VK_SUBOPTIMAL_KHR || resizeRequested_)
        {
            resizeRequested_ = false;
            recreateSwapchain();
        }
        else if (pr != VK_SUCCESS) {
            throw std::runtime_error("vkQueuePresentKHR failed");
        }
        frameIndex_ = (frameIndex_ + 1) % kFramesInFlight;
    }

private:
    void createInstance() {
        VkApplicationInfo app{};
        app.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO;
        app.pApplicationName = "HOLO-UI";
        app.apiVersion = VK_API_VERSION_1_1;

        uint32_t n = 0;
        const char** glfwExt = glfwGetRequiredInstanceExtensions(&n);
        if (!glfwExt) throw std::runtime_error("GLFW found no Vulkan support (is a driver installed?)");
        std::vector<const char*> exts(glfwExt, glfwExt + n);
        std::vector<const char*> layers;
        uint32_t lc = 0;
        vkEnumerateInstanceLayerProperties(&lc, nullptr);
        std::vector<VkLayerProperties> avail(lc);
        vkEnumerateInstanceLayerProperties(&lc, avail.data());
        for (const VkLayerProperties& l : avail)
            if (std::strcmp(l.layerName, "VK_LAYER_KHRONOS_validation") == 0)
            {
                layers.push_back("VK_LAYER_KHRONOS_validation");
                std::puts("[vk] validation layer enabled");
            }

        VkInstanceCreateInfo ci{};
        ci.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO;
        ci.pApplicationInfo = &app;
        ci.enabledExtensionCount = uint32_t(exts.size());
        ci.ppEnabledExtensionNames = exts.data();
        ci.enabledLayerCount = uint32_t(layers.size());
        ci.ppEnabledLayerNames = layers.data();
        VK_CHECK(vkCreateInstance(&ci, nullptr, &instance_));
    }

    static bool hasSwapchainExt(VkPhysicalDevice d) {
        uint32_t n = 0;
        vkEnumerateDeviceExtensionProperties(d, nullptr, &n, nullptr);
        std::vector<VkExtensionProperties> e(n);
        vkEnumerateDeviceExtensionProperties(d, nullptr, &n, e.data());
        for (const auto& x : e) if (std::strcmp(x.extensionName, VK_KHR_SWAPCHAIN_EXTENSION_NAME) == 0) return true;
        return false;
    }

    void pickPhysicalDevice() {
        uint32_t n = 0;
        vkEnumeratePhysicalDevices(instance_, &n, nullptr);
        if (n == 0) throw std::runtime_error("no Vulkan devices found");
        std::vector<VkPhysicalDevice> devs(n);
        vkEnumeratePhysicalDevices(instance_, &n, devs.data());
        int bestScore = -1;
        for (VkPhysicalDevice d : devs)
        {
            if (!hasSwapchainExt(d)) continue;
            uint32_t qn = 0;
            vkGetPhysicalDeviceQueueFamilyProperties(d, &qn, nullptr);
            std::vector<VkQueueFamilyProperties> qf(qn);
            vkGetPhysicalDeviceQueueFamilyProperties(d, &qn, qf.data());
            for (uint32_t i = 0; i < qn; ++i)
            {
                VkBool32 present = VK_FALSE;
                vkGetPhysicalDeviceSurfaceSupportKHR(d, i, surface_, &present);
                if (!(qf[i].queueFlags & VK_QUEUE_GRAPHICS_BIT) || !present) continue;
                VkPhysicalDeviceProperties p;
                vkGetPhysicalDeviceProperties(d, &p);
                int score = p.deviceType == VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU ? 100 : p.deviceType == VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU ? 50 : 10;
                if (score > bestScore) {
                    bestScore = score; phys_ = d; queueFamily_ = i; deviceName_ = p.deviceName;
                }
                break;
            }
        }
        if (!phys_) throw std::runtime_error("no device can draw to this window");
        std::printf("[vk] using %s\n", deviceName_.c_str());
    }

    void createDevice() {
        float prio = 1.f;
        VkDeviceQueueCreateInfo q{};
        q.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO;
        q.queueFamilyIndex = queueFamily_;
        q.queueCount = 1;
        q.pQueuePriorities = &prio;
        const char* ext = VK_KHR_SWAPCHAIN_EXTENSION_NAME;
        VkDeviceCreateInfo ci{};
        ci.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO;
        ci.queueCreateInfoCount = 1;
        ci.pQueueCreateInfos = &q;
        ci.enabledExtensionCount = 1;
        ci.ppEnabledExtensionNames = &ext;
        VK_CHECK(vkCreateDevice(phys_, &ci, nullptr, &device_));
        vkGetDeviceQueue(device_, queueFamily_, 0, &queue_);
    }

    void createCommandPool() {
        VkCommandPoolCreateInfo ci{};
        ci.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
        ci.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
        ci.queueFamilyIndex = queueFamily_;
        VK_CHECK(vkCreateCommandPool(device_, &ci, nullptr, &pool_));
    }

    void createSwapchain() {
        VkSurfaceCapabilitiesKHR caps;
        VK_CHECK(vkGetPhysicalDeviceSurfaceCapabilitiesKHR(phys_, surface_, &caps));
        uint32_t fn = 0;
        vkGetPhysicalDeviceSurfaceFormatsKHR(phys_, surface_, &fn, nullptr);
        std::vector<VkSurfaceFormatKHR> fmts(fn);
        vkGetPhysicalDeviceSurfaceFormatsKHR(phys_, surface_, &fn, fmts.data());
        VkSurfaceFormatKHR chosen = fmts[0];
        for (const auto& f : fmts)
            if (f.format == VK_FORMAT_B8G8R8A8_UNORM && f.colorSpace == VK_COLOR_SPACE_SRGB_NONLINEAR_KHR) chosen = f;
        format_ = chosen.format;
        if (caps.currentExtent.width != std::numeric_limits<uint32_t>::max()) {
            extent_ = caps.currentExtent;
        } else {
            int w = 0, h = 0;
            glfwGetFramebufferSize(window_, &w, &h);
            extent_.width = std::clamp(uint32_t(w), caps.minImageExtent.width, caps.maxImageExtent.width);
            extent_.height = std::clamp(uint32_t(h), caps.minImageExtent.height, caps.maxImageExtent.height);
        }

        uint32_t imageCount = caps.minImageCount + 1;
        if (caps.maxImageCount > 0) imageCount = std::min(imageCount, caps.maxImageCount);
        VkSwapchainCreateInfoKHR ci{};
        ci.sType = VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR;
        ci.surface = surface_;
        ci.minImageCount = imageCount;
        ci.imageFormat = format_;
        ci.imageColorSpace = chosen.colorSpace;
        ci.imageExtent = extent_;
        ci.imageArrayLayers = 1;
        ci.imageUsage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
        ci.imageSharingMode = VK_SHARING_MODE_EXCLUSIVE;
        ci.preTransform = caps.currentTransform;
        ci.compositeAlpha = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR;
        ci.presentMode = VK_PRESENT_MODE_FIFO_KHR;      // always available, vsync
        ci.clipped = VK_TRUE;
        ci.oldSwapchain = swapchain_;

        VkSwapchainKHR fresh = VK_NULL_HANDLE;
        VK_CHECK(vkCreateSwapchainKHR(device_, &ci, nullptr, &fresh));
        if (swapchain_) vkDestroySwapchainKHR(device_, swapchain_, nullptr);
        swapchain_ = fresh;

        uint32_t n = 0;
        vkGetSwapchainImagesKHR(device_, swapchain_, &n, nullptr);
        images_.resize(n);
        vkGetSwapchainImagesKHR(device_, swapchain_, &n, images_.data());

        views_.resize(n);
        for (uint32_t i = 0; i < n; ++i)
        {
            VkImageViewCreateInfo vi{};
            vi.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
            vi.image = images_[i];
            vi.viewType = VK_IMAGE_VIEW_TYPE_2D;
            vi.format = format_;
            vi.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
            VK_CHECK(vkCreateImageView(device_, &vi, nullptr, &views_[i]));
        }
        renderFinished_.resize(n);
        for (VkSemaphore& s : renderFinished_) {
            VkSemaphoreCreateInfo si{};
            si.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO;
            VK_CHECK(vkCreateSemaphore(device_, &si, nullptr, &s));
        }
    }

    void createRenderPass() {
        VkAttachmentDescription color{};
        color.format = format_;
        color.samples = VK_SAMPLE_COUNT_1_BIT;
        color.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
        color.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
        color.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
        color.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
        color.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        color.finalLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
        VkAttachmentReference ref{ 0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL };
        VkSubpassDescription sub{};
        sub.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
        sub.colorAttachmentCount = 1;
        sub.pColorAttachments = &ref;
        VkSubpassDependency dep{};
        dep.srcSubpass = VK_SUBPASS_EXTERNAL;
        dep.dstSubpass = 0;
        dep.srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
        dep.dstStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
        dep.srcAccessMask = 0;
        dep.dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
        VkRenderPassCreateInfo ci{};
        ci.sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO;
        ci.attachmentCount = 1;
        ci.pAttachments = &color;
        ci.subpassCount = 1;
        ci.pSubpasses = &sub;
        ci.dependencyCount = 1;
        ci.pDependencies = &dep;
        VK_CHECK(vkCreateRenderPass(device_, &ci, nullptr, &renderPass_));
    }

    void createFramebuffers()
    {
        framebuffers_.resize(views_.size());
        for (size_t i = 0; i < views_.size(); ++i)
        {
            VkFramebufferCreateInfo ci{};
            ci.sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO;
            ci.renderPass = renderPass_;
            ci.attachmentCount = 1;
            ci.pAttachments = &views_[i];
            ci.width = extent_.width;
            ci.height = extent_.height;
            ci.layers = 1;
            VK_CHECK(vkCreateFramebuffer(device_, &ci, nullptr, &framebuffers_[i]));
        }
    }

    VkShaderModule loadShader(const std::string& path) {
        std::vector<char> code = readFile(path);
        VkShaderModuleCreateInfo ci{};
        ci.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO;
        ci.codeSize = code.size();
        ci.pCode = reinterpret_cast<const uint32_t*>(code.data());   // vector<char> storage is suitably aligned
        VkShaderModule m = VK_NULL_HANDLE;
        VK_CHECK(vkCreateShaderModule(device_, &ci, nullptr, &m));
        return m;
    }

    void createPipeline(const std::string& shaderDir) {
        VkShaderModule vs = loadShader(shaderDir + "/holo.vert.spv");
        VkShaderModule fs = loadShader(shaderDir + "/holo.frag.spv");
        VkPipelineShaderStageCreateInfo stages[2]{};
        stages[0].sType = stages[1].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
        stages[0].stage = VK_SHADER_STAGE_VERTEX_BIT;   stages[0].module = vs; stages[0].pName = "main";
        stages[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT; stages[1].module = fs; stages[1].pName = "main";
        VkVertexInputBindingDescription bind{ 0, sizeof(Vec4), VK_VERTEX_INPUT_RATE_VERTEX };
        VkVertexInputAttributeDescription attr{ 0, 0, VK_FORMAT_R32G32B32A32_SFLOAT, 0 };
        VkPipelineVertexInputStateCreateInfo vin{};
        vin.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO;
        vin.vertexBindingDescriptionCount = 1;
        vin.pVertexBindingDescriptions = &bind;
        vin.vertexAttributeDescriptionCount = 1;
        vin.pVertexAttributeDescriptions = &attr;
        VkPipelineInputAssemblyStateCreateInfo ia{};
        ia.sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO;
        ia.topology = VK_PRIMITIVE_TOPOLOGY_LINE_LIST;
        VkPipelineViewportStateCreateInfo vp{};
        vp.sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO;
        vp.viewportCount = 1;
        vp.scissorCount = 1;
        VkPipelineRasterizationStateCreateInfo rs{};
        rs.sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO;
        rs.polygonMode = VK_POLYGON_MODE_FILL;
        rs.cullMode = VK_CULL_MODE_NONE;
        rs.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;
        rs.lineWidth = 1.0f;                          // wider lines need the wideLines feature
        VkPipelineMultisampleStateCreateInfo ms{};
        ms.sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO;
        ms.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
        VkPipelineColorBlendAttachmentState blend{};
        blend.blendEnable = VK_TRUE;
        blend.srcColorBlendFactor = VK_BLEND_FACTOR_ONE;
        blend.dstColorBlendFactor = VK_BLEND_FACTOR_ONE;
        blend.colorBlendOp = VK_BLEND_OP_ADD;
        blend.srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
        blend.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
        blend.alphaBlendOp = VK_BLEND_OP_ADD;
        blend.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
        VkPipelineColorBlendStateCreateInfo cb{};
        cb.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO;
        cb.attachmentCount = 1;
        cb.pAttachments = &blend;
        VkDynamicState dyn[] = { VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR };
        VkPipelineDynamicStateCreateInfo ds{};
        ds.sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO;
        ds.dynamicStateCount = 2;
        ds.pDynamicStates = dyn;
        VkPushConstantRange range{ VK_SHADER_STAGE_VERTEX_BIT, 0, sizeof(PushConstants) };
        VkPipelineLayoutCreateInfo pl{};
        pl.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
        pl.pushConstantRangeCount = 1;
        pl.pPushConstantRanges = &range;
        VK_CHECK(vkCreatePipelineLayout(device_, &pl, nullptr, &pipelineLayout_));
        VkGraphicsPipelineCreateInfo gp{};
        gp.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO;
        gp.stageCount = 2;
        gp.pStages = stages;
        gp.pVertexInputState = &vin;
        gp.pInputAssemblyState = &ia;
        gp.pViewportState = &vp;
        gp.pRasterizationState = &rs;
        gp.pMultisampleState = &ms;
        gp.pColorBlendState = &cb;
        gp.pDynamicState = &ds;
        gp.layout = pipelineLayout_;
        gp.renderPass = renderPass_;
        gp.subpass = 0;
        VkResult r = vkCreateGraphicsPipelines(device_, VK_NULL_HANDLE, 1, &gp, nullptr, &pipeline_);
        vkDestroyShaderModule(device_, vs, nullptr);
        vkDestroyShaderModule(device_, fs, nullptr);
        VK_CHECK(r);
    }

    uint32_t findMemoryType(uint32_t typeBits, VkMemoryPropertyFlags want) const {
        VkPhysicalDeviceMemoryProperties mp;
        vkGetPhysicalDeviceMemoryProperties(phys_, &mp);
        for (uint32_t i = 0; i < mp.memoryTypeCount; ++i)
            if ((typeBits & (1u << i)) && (mp.memoryTypes[i].propertyFlags & want) == want) return i;
        throw std::runtime_error("no suitable memory type");
    }

    void createFrames() {
        std::array<VkCommandBuffer, kFramesInFlight> cmds{};
        VkCommandBufferAllocateInfo ai{};
        ai.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
        ai.commandPool = pool_;
        ai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
        ai.commandBufferCount = kFramesInFlight;
        VK_CHECK(vkAllocateCommandBuffers(device_, &ai, cmds.data()));

        for (int i = 0; i < kFramesInFlight; ++i)
        {
            FrameData& f = frames_[i];
            f.cmd = cmds[i];
            VkSemaphoreCreateInfo si{};
            si.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO;
            VK_CHECK(vkCreateSemaphore(device_, &si, nullptr, &f.imageAvailable));
            VkFenceCreateInfo fi{};
            fi.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;
            fi.flags = VK_FENCE_CREATE_SIGNALED_BIT;   // first wait must not block
            VK_CHECK(vkCreateFence(device_, &fi, nullptr, &f.inFlight));
            VkBufferCreateInfo bi{};
            bi.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
            bi.size = VkDeviceSize(kMaxVertices) * sizeof(Vec4);
            bi.usage = VK_BUFFER_USAGE_VERTEX_BUFFER_BIT;
            bi.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
            VK_CHECK(vkCreateBuffer(device_, &bi, nullptr, &f.vertexBuffer));
            VkMemoryRequirements req;
            vkGetBufferMemoryRequirements(device_, f.vertexBuffer, &req);
            VkMemoryAllocateInfo mi{};
            mi.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
            mi.allocationSize = req.size;
            mi.memoryTypeIndex = findMemoryType(req.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
            VK_CHECK(vkAllocateMemory(device_, &mi, nullptr, &f.vertexMemory));
            VK_CHECK(vkBindBufferMemory(device_, f.vertexBuffer, f.vertexMemory, 0));
            VK_CHECK(vkMapMemory(device_, f.vertexMemory, 0, VK_WHOLE_SIZE, 0, &f.mapped));
        }
    }
    void record(FrameData& f, uint32_t image, uint32_t vertexCount, const PushConstants& pc)
    {
        VK_CHECK(vkResetCommandBuffer(f.cmd, 0));
        VkCommandBufferBeginInfo bi{};
        bi.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
        bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
        VK_CHECK(vkBeginCommandBuffer(f.cmd, &bi));
        VkClearValue clear{};                       // black: no light
        VkRenderPassBeginInfo rp{};
        rp.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO;
        rp.renderPass = renderPass_;
        rp.framebuffer = framebuffers_[image];
        rp.renderArea = { { 0, 0 }, extent_ };
        rp.clearValueCount = 1;
        rp.pClearValues = &clear;
        vkCmdBeginRenderPass(f.cmd, &rp, VK_SUBPASS_CONTENTS_INLINE);
        vkCmdBindPipeline(f.cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline_);
        VkViewport vp{ 0.f, 0.f, float(extent_.width), float(extent_.height), 0.f, 1.f };
        VkRect2D sc{ { 0, 0 }, extent_ };
        vkCmdSetViewport(f.cmd, 0, 1, &vp);
        vkCmdSetScissor(f.cmd, 0, 1, &sc);
        vkCmdPushConstants(f.cmd, pipelineLayout_, VK_SHADER_STAGE_VERTEX_BIT, 0, sizeof pc, &pc);
        VkDeviceSize off = 0;
        vkCmdBindVertexBuffers(f.cmd, 0, 1, &f.vertexBuffer, &off);
        if (vertexCount) vkCmdDraw(f.cmd, vertexCount, 1, 0, 0);
        vkCmdEndRenderPass(f.cmd);
        VK_CHECK(vkEndCommandBuffer(f.cmd));
    }

    void destroyRenderFinished() {
        for (VkSemaphore s : renderFinished_) vkDestroySemaphore(device_, s, nullptr);
        renderFinished_.clear();
    }

    void destroySwapchainViews() {
        for (VkFramebuffer fb : framebuffers_) vkDestroyFramebuffer(device_, fb, nullptr);
        framebuffers_.clear();
        for (VkImageView v : views_) vkDestroyImageView(device_, v, nullptr);
        views_.clear();
    }

    void recreateSwapchain() {
        int w = 0, h = 0;
        glfwGetFramebufferSize(window_, &w, &h);
        while (w == 0 || h == 0) {                  // minimized: wait until visible again
            glfwWaitEvents();
            glfwGetFramebufferSize(window_, &w, &h);
        }
        vkDeviceWaitIdle(device_);
        destroyRenderFinished();
        destroySwapchainViews();
        createSwapchain();                          // also destroys the old swapchain
        createFramebuffers();
    }

    GLFWwindow* window_;
    VkInstance instance_ = VK_NULL_HANDLE;
    VkSurfaceKHR surface_ = VK_NULL_HANDLE;
    VkPhysicalDevice phys_ = VK_NULL_HANDLE;
    VkDevice device_ = VK_NULL_HANDLE;
    VkQueue queue_ = VK_NULL_HANDLE;
    uint32_t queueFamily_ = 0;
    std::string deviceName_;
    VkSwapchainKHR swapchain_ = VK_NULL_HANDLE;
    VkFormat format_ = VK_FORMAT_UNDEFINED;
    VkExtent2D extent_{};
    std::vector<VkImage> images_;
    std::vector<VkImageView> views_;
    std::vector<VkFramebuffer> framebuffers_;
    std::vector<VkSemaphore> renderFinished_;
    VkRenderPass renderPass_ = VK_NULL_HANDLE;
    VkPipelineLayout pipelineLayout_ = VK_NULL_HANDLE;
    VkPipeline pipeline_ = VK_NULL_HANDLE;
    VkCommandPool pool_ = VK_NULL_HANDLE;
    std::array<FrameData, kFramesInFlight> frames_{};
    int frameIndex_ = 0;
    bool resizeRequested_ = false;
};

HoloVulkan* g_renderer = nullptr;
void onResize(GLFWwindow*, int, int) { if (g_renderer) g_renderer->requestResize(); }

Mat4 makeViewProj(float t, float aspect) {
    Mat4 view = Mat4::rotY(std::sin(t * 0.2f) * 0.08f);          // slow parallax sway
    return Mat4::perspective(1.0f, aspect, 0.1f, 50.f) * view;
}

} // namespace

int main(int argc, char** argv) {
    int maxFrames = -1;
    for (int i = 1; i < argc; ++i)
        if (!std::strcmp(argv[i], "--frames") && i + 1 < argc) maxFrames = std::atoi(argv[++i]);

    if (!glfwInit()) { std::fputs("glfwInit failed\n", stderr); return 1; }
    glfwWindowHint(GLFW_CLIENT_API, GLFW_NO_API);                // we bring our own API
    GLFWwindow* window = glfwCreateWindow(1280, 720, "HOLO-UI (Vulkan)", nullptr, nullptr);
    if (!window) { std::fputs("could not create window\n", stderr); glfwTerminate(); return 1; }
    glfwSetFramebufferSizeCallback(window, onResize);

    int rc = 0;
    try {
        HoloVulkan renderer(window, exeDir(argv[0]));
        g_renderer = &renderer;
        Scene scene;
        SimulatedHandTracker tracker;
        Geometry geo;
        std::vector<Vec4> lines;
        bool mouseHand = false, mDown = false, pinchMouse = false;
        double last = glfwGetTime();
        double titleTimer = 0.0;
        int frames = 0;

        for (int f = 0; !glfwWindowShouldClose(window) && (maxFrames < 0 || f < maxFrames); ++f)
        {
            glfwPollEvents();
            if (glfwGetKey(window, GLFW_KEY_ESCAPE) == GLFW_PRESS) break;
            bool m = glfwGetKey(window, GLFW_KEY_M) == GLFW_PRESS;
            if (m && !mDown) mouseHand = !mouseHand;
            mDown = m;
            double now = glfwGetTime();
            float t = float(now), dt = float(std::min(now - last, 0.1));
            last = now;
            HandState hand = tracker.sample(t);
            if (mouseHand) {
                int ww = 1, wh = 1;
                double mx = 0, my = 0;
                glfwGetWindowSize(window, &ww, &wh);
                glfwGetCursorPos(window, &mx, &my);
                float nx = float(mx / std::max(1, ww)) * 2.f - 1.f;
                float ny = 1.f - float(my / std::max(1, wh)) * 2.f;
                const float depth = 4.f, halfH = depth * std::tan(0.5f * 1.0f);   // fov = 1.0 rad
                hand.tip = { nx * halfH * renderer.aspect(), ny * halfH, -depth };
                pinchMouse = glfwGetMouseButton(window, GLFW_MOUSE_BUTTON_LEFT) == GLFW_PRESS;
                hand.pinch = pinchMouse;
            }
            scene.interact(hand, dt);
            scene.emit(geo, t, hand);
            lines.clear();
            lines.reserve(geo.segs.size() * 2);
            for (const Segment& s : geo.segs) {
                Vec4 a = geo.verts[s.a], b = geo.verts[s.b];
                a.w = b.w = s.glow;
                lines.push_back(a);
                lines.push_back(b);
            }

            PushConstants pc{};
            Mat4 vp = makeViewProj(t, renderer.aspect());
            std::memcpy(pc.viewProj, vp.m, sizeof pc.viewProj);
            pc.params[0] = t;
            renderer.drawFrame(lines, pc);
            ++frames;
            if (now - titleTimer > 0.5)
            {
                char title[160];
                std::snprintf(title, sizeof title, "HOLO-UI (Vulkan) | %s | %.0f fps | %s | focus: %s%s", renderer.deviceName(), frames / std::max(0.001, now - titleTimer),
                              mouseHand ? "mouse hand" : "sim hand", scene.focused ? scene.focused->name.c_str() : "-",scene.grabbed ? " [GRABBED]" : "");
                glfwSetWindowTitle(window, title);
                titleTimer = now;
                frames = 0;
            }
        }
        g_renderer = nullptr;
    } catch (const std::exception& e) {
        g_renderer = nullptr;
        std::fprintf(stderr, "error: %s\n", e.what());
        rc = 1;
    }

    glfwDestroyWindow(window);
    glfwTerminate();
    return rc;
}
