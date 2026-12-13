#define GLFW_INCLUDE_VULKAN
#define GLM_FORCE_RADIANS
#define GLM_FORCE_DEPTH_ZERO_TO_ONE
#include <GLFW/glfw3.h>
#include <imgui.h>
#include <imgui_impl_glfw.h>
#include <imgui_impl_vulkan.h>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/type_ptr.hpp>
#include "geometry.hpp"
#include "shadow.hpp"
#define STB_IMAGE_IMPLEMENTATION
#include <stb_image.h>
#include <memory>
#include <algorithm>
#include <cstring>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

static void check(VkResult r) {
    if (r != VK_SUCCESS) throw std::runtime_error("Vulkan error: " + std::to_string(r));
}

struct Buffer { VkBuffer handle{}; VkDeviceMemory memory{}; void* mapped{}; };
struct Depth { VkImage image{}; VkDeviceMemory memory{}; VkImageView view{}; };
struct alignas(16) Uniform {
    glm::mat4 mvp, model, normalMatrix, lightVP;
    glm::vec4 specular, eye, ambient, lightDirection, lightColor;
};
static_assert(sizeof(Uniform)==336);
struct Object {
    glm::vec3 position{0}, rotation{0}, scale{1};
    glm::vec3 specular{1}; float shininess=32;
    bool visible=true, animate=false;
    float radius=1.4f, height=.6f, speed=1.f, phase=0.f;
    double time=0;
};
class App {
    GLFWwindow* window{};
    VkInstance instance{};
    VkPhysicalDevice gpu{};
    VkDevice device{};
    uint32_t family{};
    VkQueue queue{};
    VkDescriptorPool pool{};
    VkDescriptorSetLayout setLayout{};
    VkPipelineLayout pipelineLayout{};
    VkPipeline pipeline{}, shadowPipeline{};
    Depth shadow;
    VkSampler shadowSampler{};
    static constexpr uint32_t shadowSize=2048;
    bool shadowReady=false;
    float shadowExtent=8.f, depthBias=1.25f, slopeBias=1.75f;
    VkFormat depthFormat{};
    ImGui_ImplVulkanH_Window wd{};
    std::vector<Depth> depths;
    Buffer vertex, index, uniform, floorVertex;
    VkDeviceSize uniformStride{};
    VkDescriptorSet descriptor{};
    Depth texture;
    VkSampler sampler{};
    VkCommandPool uploadPool{};
    std::array<Object,3> objects;
    bool glfwReady=false, contextReady=false, glfwBackend=false, vkBackend=false;
    bool perspective=true, playing=true, rebuild=false;
    float fov=45.f, orthoSize=4.f, yaw=-35.5f, pitch=-19.2f;
    glm::vec3 cameraPosition{5,3,7}, ambientColor{.08f}, lightDirection{-1,-1,-1}, lightColor{1};
    float ambientIntensity=1.f, lightIntensity=1.f;
    int selected=0, objectCount=1;
    uint32_t memoryType(uint32_t bits, VkMemoryPropertyFlags flags) {
        VkPhysicalDeviceMemoryProperties p; vkGetPhysicalDeviceMemoryProperties(gpu,&p);
        for(uint32_t i=0;i<p.memoryTypeCount;++i)
            if((bits&(1u<<i)) && (p.memoryTypes[i].propertyFlags&flags)==flags) return i;
        throw std::runtime_error("Suitable GPU memory type not found");
    }
    Buffer buffer(VkDeviceSize size, VkBufferUsageFlags usage, const void* data=nullptr, VkMemoryPropertyFlags flags=VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT|VK_MEMORY_PROPERTY_HOST_COHERENT_BIT) {
        Buffer b;
        VkBufferCreateInfo ci{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
        ci.size=size; ci.usage=usage; ci.sharingMode=VK_SHARING_MODE_EXCLUSIVE;
        check(vkCreateBuffer(device,&ci,nullptr,&b.handle));
        VkMemoryRequirements req; vkGetBufferMemoryRequirements(device,b.handle,&req);
        VkMemoryAllocateInfo ai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
        ai.allocationSize=req.size;
        ai.memoryTypeIndex=memoryType(req.memoryTypeBits,flags);
        check(vkAllocateMemory(device,&ai,nullptr,&b.memory));
        check(vkBindBufferMemory(device,b.handle,b.memory,0));
        if(flags&VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT) check(vkMapMemory(device,b.memory,0,size,0,&b.mapped));
        if(data) std::memcpy(b.mapped,data,static_cast<size_t>(size));
        return b;
    }
    void freeBuffer(Buffer& b) {
        if(b.mapped) vkUnmapMemory(device,b.memory);
        if(b.handle) vkDestroyBuffer(device,b.handle,nullptr);
        if(b.memory) vkFreeMemory(device,b.memory,nullptr);
        b={};
    }
    VkCommandBuffer beginUpload() {
        VkCommandBufferAllocateInfo ai{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
        ai.commandPool=uploadPool; ai.level=VK_COMMAND_BUFFER_LEVEL_PRIMARY; ai.commandBufferCount=1;
        VkCommandBuffer cmd; check(vkAllocateCommandBuffers(device,&ai,&cmd));
        VkCommandBufferBeginInfo bi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO}; bi.flags=VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
        check(vkBeginCommandBuffer(cmd,&bi)); return cmd;
    }
    void finishUpload(VkCommandBuffer cmd) {
        check(vkEndCommandBuffer(cmd));
        VkSubmitInfo si{VK_STRUCTURE_TYPE_SUBMIT_INFO}; si.commandBufferCount=1; si.pCommandBuffers=&cmd;
        check(vkQueueSubmit(queue,1,&si,VK_NULL_HANDLE)); check(vkQueueWaitIdle(queue));
        vkFreeCommandBuffers(device,uploadPool,1,&cmd);
    }
    Buffer uploadBuffer(VkDeviceSize size, VkBufferUsageFlags usage, const void* data) {
        auto staging=buffer(size,VK_BUFFER_USAGE_TRANSFER_SRC_BIT,data);
        auto result=buffer(size,usage|VK_BUFFER_USAGE_TRANSFER_DST_BIT,nullptr,VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
        auto cmd=beginUpload(); VkBufferCopy copy{0,0,size};
        vkCmdCopyBuffer(cmd,staging.handle,result.handle,1,&copy);
        VkBufferMemoryBarrier barrier{VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER};
        barrier.srcAccessMask=VK_ACCESS_TRANSFER_WRITE_BIT;
        barrier.dstAccessMask=usage==VK_BUFFER_USAGE_VERTEX_BUFFER_BIT?VK_ACCESS_VERTEX_ATTRIBUTE_READ_BIT:VK_ACCESS_INDEX_READ_BIT;
        barrier.srcQueueFamilyIndex=barrier.dstQueueFamilyIndex=VK_QUEUE_FAMILY_IGNORED;
        barrier.buffer=result.handle; barrier.size=size;
        vkCmdPipelineBarrier(cmd,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_PIPELINE_STAGE_VERTEX_INPUT_BIT,0,0,nullptr,1,&barrier,0,nullptr);
        finishUpload(cmd); freeBuffer(staging); return result;
    }
    void loadTexture() {
        int width=0,height=0,channels=0;
        std::string path=std::string(ASSET_DIR)+"/albedo.png";
        std::unique_ptr<stbi_uc,decltype(&stbi_image_free)> pixels(stbi_load(path.c_str(),&width,&height,&channels,STBI_rgb_alpha),stbi_image_free);
        if(!pixels) throw std::runtime_error("Cannot load texture: "+path+" ("+stbi_failure_reason()+")");
        auto staging=buffer(VkDeviceSize(width)*height*4,VK_BUFFER_USAGE_TRANSFER_SRC_BIT,pixels.get());
        VkImageCreateInfo ii{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO}; ii.imageType=VK_IMAGE_TYPE_2D; ii.format=VK_FORMAT_R8G8B8A8_SRGB;
        ii.extent={static_cast<uint32_t>(width),static_cast<uint32_t>(height),1}; ii.mipLevels=ii.arrayLayers=1;
        ii.samples=VK_SAMPLE_COUNT_1_BIT; ii.tiling=VK_IMAGE_TILING_OPTIMAL;
        ii.usage=VK_IMAGE_USAGE_TRANSFER_DST_BIT|VK_IMAGE_USAGE_SAMPLED_BIT;
        check(vkCreateImage(device,&ii,nullptr,&texture.image));
        VkMemoryRequirements req; vkGetImageMemoryRequirements(device,texture.image,&req);
        VkMemoryAllocateInfo ai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO}; ai.allocationSize=req.size;
        ai.memoryTypeIndex=memoryType(req.memoryTypeBits,VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
        check(vkAllocateMemory(device,&ai,nullptr,&texture.memory)); check(vkBindImageMemory(device,texture.image,texture.memory,0));
        auto cmd=beginUpload();
        VkImageMemoryBarrier barrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
        barrier.oldLayout=VK_IMAGE_LAYOUT_UNDEFINED; barrier.newLayout=VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
        barrier.srcQueueFamilyIndex=barrier.dstQueueFamilyIndex=VK_QUEUE_FAMILY_IGNORED;
        barrier.image=texture.image; barrier.subresourceRange={VK_IMAGE_ASPECT_COLOR_BIT,0,1,0,1};
        barrier.dstAccessMask=VK_ACCESS_TRANSFER_WRITE_BIT;
        vkCmdPipelineBarrier(cmd,VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,VK_PIPELINE_STAGE_TRANSFER_BIT,0,0,nullptr,0,nullptr,1,&barrier);
        VkBufferImageCopy copy{}; copy.imageSubresource={VK_IMAGE_ASPECT_COLOR_BIT,0,0,1}; copy.imageExtent=ii.extent;
        vkCmdCopyBufferToImage(cmd,staging.handle,texture.image,VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,1,&copy);
        barrier.oldLayout=VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL; barrier.newLayout=VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        barrier.srcAccessMask=VK_ACCESS_TRANSFER_WRITE_BIT; barrier.dstAccessMask=VK_ACCESS_SHADER_READ_BIT;
        vkCmdPipelineBarrier(cmd,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,0,0,nullptr,0,nullptr,1,&barrier);
        finishUpload(cmd); freeBuffer(staging);
        VkImageViewCreateInfo vi{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO}; vi.image=texture.image;
        vi.viewType=VK_IMAGE_VIEW_TYPE_2D; vi.format=ii.format; vi.subresourceRange=barrier.subresourceRange;
        check(vkCreateImageView(device,&vi,nullptr,&texture.view));
        VkSamplerCreateInfo si{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO}; si.magFilter=si.minFilter=VK_FILTER_LINEAR;
        si.mipmapMode=VK_SAMPLER_MIPMAP_MODE_NEAREST;
        si.addressModeU=si.addressModeV=si.addressModeW=VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        check(vkCreateSampler(device,&si,nullptr,&sampler));
    }
    void resetObject(int i) {
        objects[i]=Object{};
        objects[i].position={i==1 ? -2.5f : i==2 ? 2.5f : 0.f,0,0};
        objects[i].phase=i*2.0944f;
    }
    void initVulkan() {
        uint32_t n=0; const char** extensions=glfwGetRequiredInstanceExtensions(&n);
        VkApplicationInfo app{VK_STRUCTURE_TYPE_APPLICATION_INFO};
        app.pApplicationName="Lab 4 - Regular octahedron"; app.apiVersion=VK_API_VERSION_1_3;
        VkInstanceCreateInfo ci{VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
        ci.pApplicationInfo=&app; ci.enabledExtensionCount=n; ci.ppEnabledExtensionNames=extensions;
        check(vkCreateInstance(&ci,nullptr,&instance));
        check(glfwCreateWindowSurface(instance,window,nullptr,&wd.Surface));
        check(vkEnumeratePhysicalDevices(instance,&n,nullptr));
        std::vector<VkPhysicalDevice> devices(n); check(vkEnumeratePhysicalDevices(instance,&n,devices.data()));
        for(auto candidate:devices) {
            VkPhysicalDeviceProperties properties; vkGetPhysicalDeviceProperties(candidate,&properties);
            VkPhysicalDeviceVulkan13Features supported{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES};
            VkPhysicalDeviceFeatures2 features{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2}; features.pNext=&supported;
            vkGetPhysicalDeviceFeatures2(candidate,&features);
            if(properties.apiVersion<VK_API_VERSION_1_3 || !supported.dynamicRendering) continue;
            uint32_t count=0; vkGetPhysicalDeviceQueueFamilyProperties(candidate,&count,nullptr);
            std::vector<VkQueueFamilyProperties> props(count); vkGetPhysicalDeviceQueueFamilyProperties(candidate,&count,props.data());
            for(uint32_t i=0;i<count;++i) {
                VkBool32 present=false; check(vkGetPhysicalDeviceSurfaceSupportKHR(candidate,i,wd.Surface,&present));
                if(present && (props[i].queueFlags&VK_QUEUE_GRAPHICS_BIT)) { gpu=candidate; family=i; break; }
            }
            if(gpu) break;
        }
        if(!gpu) throw std::runtime_error("No Vulkan 1.3 GPU with dynamicRendering, graphics and presentation support");
        float priority=1;
        VkDeviceQueueCreateInfo qi{VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO};
        qi.queueFamilyIndex=family; qi.queueCount=1; qi.pQueuePriorities=&priority;
        const char* ext=VK_KHR_SWAPCHAIN_EXTENSION_NAME;
        VkDeviceCreateInfo di{VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO};
        di.queueCreateInfoCount=1; di.pQueueCreateInfos=&qi; di.enabledExtensionCount=1; di.ppEnabledExtensionNames=&ext;
        VkPhysicalDeviceVulkan13Features enabled{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES};
        enabled.dynamicRendering=VK_TRUE; di.pNext=&enabled;
        check(vkCreateDevice(gpu,&di,nullptr,&device)); vkGetDeviceQueue(device,family,0,&queue);
        VkDescriptorPoolSize sizes[]={{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,32},{VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC,1}};
        VkDescriptorPoolCreateInfo pi{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
        pi.flags=VK_DESCRIPTOR_POOL_CREATE_FREE_DESCRIPTOR_SET_BIT; pi.maxSets=48; pi.poolSizeCount=2; pi.pPoolSizes=sizes;
        check(vkCreateDescriptorPool(device,&pi,nullptr,&pool));
        const VkFormat formats[]={VK_FORMAT_B8G8R8A8_UNORM,VK_FORMAT_R8G8B8A8_UNORM};
        wd.SurfaceFormat=ImGui_ImplVulkanH_SelectSurfaceFormat(gpu,wd.Surface,formats,2,VK_COLOR_SPACE_SRGB_NONLINEAR_KHR);
        const VkPresentModeKHR mode=VK_PRESENT_MODE_FIFO_KHR;
        wd.PresentMode=ImGui_ImplVulkanH_SelectPresentMode(gpu,wd.Surface,&mode,1);
        for(auto f:{VK_FORMAT_D32_SFLOAT,VK_FORMAT_D16_UNORM}) {
            VkFormatProperties p; vkGetPhysicalDeviceFormatProperties(gpu,f,&p);
            if((p.optimalTilingFeatures&(VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT|VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT))==(VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT|VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT)) {depthFormat=f; break;}
        }
        if(depthFormat==VK_FORMAT_UNDEFINED) throw std::runtime_error("No depth attachment format");
        VkDescriptorSetLayoutBinding bindings[]={
            {0,VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC,1,VK_SHADER_STAGE_VERTEX_BIT|VK_SHADER_STAGE_FRAGMENT_BIT,nullptr},
            {1,VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,1,VK_SHADER_STAGE_FRAGMENT_BIT,nullptr},
            {2,VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,1,VK_SHADER_STAGE_FRAGMENT_BIT,nullptr}};
        VkDescriptorSetLayoutCreateInfo li{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO}; li.bindingCount=3; li.pBindings=bindings;
        check(vkCreateDescriptorSetLayout(device,&li,nullptr,&setLayout));
        VkPipelineLayoutCreateInfo pl{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO}; pl.setLayoutCount=1; pl.pSetLayouts=&setLayout;
        check(vkCreatePipelineLayout(device,&pl,nullptr,&pipelineLayout));
        VkCommandPoolCreateInfo pci{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
        pci.queueFamilyIndex=family; pci.flags=VK_COMMAND_POOL_CREATE_TRANSIENT_BIT;
        check(vkCreateCommandPool(device,&pci,nullptr,&uploadPool));
        auto mesh=makeOctahedron();
        vertex=uploadBuffer(sizeof(mesh),VK_BUFFER_USAGE_VERTEX_BUFFER_BIT,mesh.data());
        index=uploadBuffer(sizeof(meshIndices),VK_BUFFER_USAGE_INDEX_BUFFER_BIT,meshIndices.data());
        loadTexture();
        const auto floor=makeFloor();
        floorVertex=uploadBuffer(sizeof(floor),VK_BUFFER_USAGE_VERTEX_BUFFER_BIT,floor.data());
        createShadowMap();
        VkPhysicalDeviceProperties properties; vkGetPhysicalDeviceProperties(gpu,&properties);
        const auto alignment=properties.limits.minUniformBufferOffsetAlignment;
        uniformStride=(sizeof(Uniform)+alignment-1)/alignment*alignment;
        uniform=buffer(uniformStride*(objects.size()+1),VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT);
        for(int i=0;i<3;++i) resetObject(i);
        VkDescriptorSetAllocateInfo ai{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
        ai.descriptorPool=pool; ai.descriptorSetCount=1; ai.pSetLayouts=&setLayout;
        check(vkAllocateDescriptorSets(device,&ai,&descriptor));
        VkDescriptorBufferInfo bi{uniform.handle,0,sizeof(Uniform)};
        VkDescriptorImageInfo imageInfo{sampler,texture.view,VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
        VkDescriptorImageInfo shadowInfo{shadowSampler,shadow.view,VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL};
        VkWriteDescriptorSet writes[3]{};
        for(auto& write:writes) {write.sType=VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET; write.dstSet=descriptor; write.descriptorCount=1;}
        writes[0].dstBinding=0; writes[0].descriptorType=VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC; writes[0].pBufferInfo=&bi;
        writes[1].dstBinding=1; writes[1].descriptorType=VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER; writes[1].pImageInfo=&imageInfo;
        writes[2].dstBinding=2; writes[2].descriptorType=VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER; writes[2].pImageInfo=&shadowInfo;
        vkUpdateDescriptorSets(device,3,writes,0,nullptr);
    }

    void createShadowMap() {
        VkImageCreateInfo ii{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO}; ii.imageType=VK_IMAGE_TYPE_2D; ii.format=depthFormat;
        ii.extent={shadowSize,shadowSize,1}; ii.mipLevels=ii.arrayLayers=1;
        ii.samples=VK_SAMPLE_COUNT_1_BIT; ii.tiling=VK_IMAGE_TILING_OPTIMAL;
        ii.usage=VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT|VK_IMAGE_USAGE_SAMPLED_BIT;
        check(vkCreateImage(device,&ii,nullptr,&shadow.image));
        VkMemoryRequirements req; vkGetImageMemoryRequirements(device,shadow.image,&req);
        VkMemoryAllocateInfo ai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO}; ai.allocationSize=req.size;
        ai.memoryTypeIndex=memoryType(req.memoryTypeBits,VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
        check(vkAllocateMemory(device,&ai,nullptr,&shadow.memory)); check(vkBindImageMemory(device,shadow.image,shadow.memory,0));
        VkImageViewCreateInfo vi{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO}; vi.image=shadow.image;
        vi.viewType=VK_IMAGE_VIEW_TYPE_2D; vi.format=depthFormat; vi.subresourceRange={VK_IMAGE_ASPECT_DEPTH_BIT,0,1,0,1};
        check(vkCreateImageView(device,&vi,nullptr,&shadow.view));
        VkSamplerCreateInfo si{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
        si.magFilter=si.minFilter=VK_FILTER_NEAREST; si.mipmapMode=VK_SAMPLER_MIPMAP_MODE_NEAREST;
        si.addressModeU=si.addressModeV=si.addressModeW=VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER;
        si.borderColor=VK_BORDER_COLOR_FLOAT_OPAQUE_WHITE;
        si.compareEnable=VK_TRUE; si.compareOp=VK_COMPARE_OP_LESS;
        check(vkCreateSampler(device,&si,nullptr,&shadowSampler));
    }
    void drawScene(VkCommandBuffer cmd) {
        VkDeviceSize offset=0; vkCmdBindVertexBuffers(cmd,0,1,&vertex.handle,&offset);
        vkCmdBindIndexBuffer(cmd,index.handle,0,VK_INDEX_TYPE_UINT16);
        for(int i=0;i<objectCount;++i) if(objects[i].visible) {
            uint32_t dynamicOffset=static_cast<uint32_t>(i*uniformStride);
            vkCmdBindDescriptorSets(cmd,VK_PIPELINE_BIND_POINT_GRAPHICS,pipelineLayout,0,1,&descriptor,1,&dynamicOffset);
            vkCmdDrawIndexed(cmd,static_cast<uint32_t>(meshIndices.size()),1,0,0,0);
        }
        uint32_t floorOffset=static_cast<uint32_t>(objects.size()*uniformStride);
        vkCmdBindDescriptorSets(cmd,VK_PIPELINE_BIND_POINT_GRAPHICS,pipelineLayout,0,1,&descriptor,1,&floorOffset);
        vkCmdBindVertexBuffers(cmd,0,1,&floorVertex.handle,&offset);
        vkCmdDraw(cmd,6,1,0,0);
    }
    void renderShadow(VkCommandBuffer cmd) {
        VkImageMemoryBarrier barrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
        barrier.image=shadow.image; barrier.subresourceRange={VK_IMAGE_ASPECT_DEPTH_BIT,0,1,0,1};
        barrier.srcQueueFamilyIndex=barrier.dstQueueFamilyIndex=VK_QUEUE_FAMILY_IGNORED;
        barrier.oldLayout=shadowReady?VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL:VK_IMAGE_LAYOUT_UNDEFINED;
        barrier.newLayout=VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
        barrier.srcAccessMask=shadowReady?VK_ACCESS_SHADER_READ_BIT:0;
        barrier.dstAccessMask=VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT|VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
        vkCmdPipelineBarrier(cmd,shadowReady?VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT:VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
            VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT|VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT,0,0,nullptr,0,nullptr,1,&barrier);
        VkRenderingAttachmentInfo depth{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO}; depth.imageView=shadow.view;
        depth.imageLayout=VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
        depth.loadOp=VK_ATTACHMENT_LOAD_OP_CLEAR; depth.storeOp=VK_ATTACHMENT_STORE_OP_STORE; depth.clearValue.depthStencil={1,0};
        VkRenderingInfo rendering{VK_STRUCTURE_TYPE_RENDERING_INFO}; rendering.renderArea.extent={shadowSize,shadowSize};
        rendering.layerCount=1; rendering.pDepthAttachment=&depth;
        vkCmdBeginRendering(cmd,&rendering);
        VkViewport vp{0,0,float(shadowSize),float(shadowSize),0,1}; VkRect2D sc{{0,0},{shadowSize,shadowSize}};
        vkCmdSetViewport(cmd,0,1,&vp); vkCmdSetScissor(cmd,0,1,&sc);
        vkCmdSetDepthBias(cmd,depthBias,0,slopeBias);
        vkCmdBindPipeline(cmd,VK_PIPELINE_BIND_POINT_GRAPHICS,shadowPipeline); drawScene(cmd);
        vkCmdEndRendering(cmd);
        barrier.oldLayout=VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL; barrier.newLayout=VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL;
        barrier.srcAccessMask=VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT; barrier.dstAccessMask=VK_ACCESS_SHADER_READ_BIT;
        vkCmdPipelineBarrier(cmd,VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT|VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT,
            VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,0,0,nullptr,0,nullptr,1,&barrier);
        shadowReady=true;
    }

    void clearDepths() {
        for(auto& d:depths) {vkDestroyImageView(device,d.view,nullptr); vkDestroyImage(device,d.image,nullptr); vkFreeMemory(device,d.memory,nullptr);}
        depths.clear();
    }
    // Extend the ImGui sample swapchain with real depth attachments for the 3D scene.
    void createRenderTargets(int w,int h) {
        check(vkDeviceWaitIdle(device));
        if(pipeline) {vkDestroyPipeline(device,pipeline,nullptr); pipeline={};}
        // Destroy framebuffers before the depth views to which they refer.
        for(uint32_t i=0;i<wd.ImageCount;++i) {
            vkDestroyFramebuffer(device,wd.Frames[i].Framebuffer,nullptr); wd.Frames[i].Framebuffer={};
        }
        clearDepths();
        ImGui_ImplVulkanH_CreateOrResizeWindow(instance,gpu,device,&wd,family,nullptr,w,h,2);
        for(uint32_t i=0;i<wd.ImageCount;++i) vkDestroyFramebuffer(device,wd.Frames[i].Framebuffer,nullptr);
        vkDestroyRenderPass(device,wd.RenderPass,nullptr);
        VkAttachmentDescription attachments[2]{};
        attachments[0].format=wd.SurfaceFormat.format; attachments[0].samples=VK_SAMPLE_COUNT_1_BIT;
        attachments[0].loadOp=VK_ATTACHMENT_LOAD_OP_CLEAR; attachments[0].storeOp=VK_ATTACHMENT_STORE_OP_STORE;
        attachments[0].stencilLoadOp=VK_ATTACHMENT_LOAD_OP_DONT_CARE; attachments[0].stencilStoreOp=VK_ATTACHMENT_STORE_OP_DONT_CARE;
        attachments[0].initialLayout=VK_IMAGE_LAYOUT_UNDEFINED; attachments[0].finalLayout=VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
        attachments[1]=attachments[0]; attachments[1].format=depthFormat;
        attachments[1].storeOp=VK_ATTACHMENT_STORE_OP_DONT_CARE; attachments[1].finalLayout=VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
        VkAttachmentReference color{0,VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL}, depth{1,VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL};
        VkSubpassDescription sub{}; sub.pipelineBindPoint=VK_PIPELINE_BIND_POINT_GRAPHICS; sub.colorAttachmentCount=1; sub.pColorAttachments=&color; sub.pDepthStencilAttachment=&depth;
        VkSubpassDependency dep{}; dep.srcSubpass=VK_SUBPASS_EXTERNAL; dep.dstSubpass=0;
        dep.srcStageMask=dep.dstStageMask=VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT|VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT;
        dep.dstAccessMask=VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT|VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
        VkRenderPassCreateInfo ri{VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO}; ri.attachmentCount=2; ri.pAttachments=attachments; ri.subpassCount=1; ri.pSubpasses=&sub; ri.dependencyCount=1; ri.pDependencies=&dep;
        check(vkCreateRenderPass(device,&ri,nullptr,&wd.RenderPass));
        depths.resize(wd.ImageCount);
        for(uint32_t i=0;i<wd.ImageCount;++i) {
            auto& d=depths[i];
            VkImageCreateInfo ii{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO}; ii.imageType=VK_IMAGE_TYPE_2D; ii.format=depthFormat;
            ii.extent={static_cast<uint32_t>(wd.Width),static_cast<uint32_t>(wd.Height),1}; ii.mipLevels=ii.arrayLayers=1;
            ii.samples=VK_SAMPLE_COUNT_1_BIT; ii.tiling=VK_IMAGE_TILING_OPTIMAL; ii.usage=VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT;
            check(vkCreateImage(device,&ii,nullptr,&d.image));
            VkMemoryRequirements req; vkGetImageMemoryRequirements(device,d.image,&req);
            VkMemoryAllocateInfo ai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO}; ai.allocationSize=req.size; ai.memoryTypeIndex=memoryType(req.memoryTypeBits,VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
            check(vkAllocateMemory(device,&ai,nullptr,&d.memory)); check(vkBindImageMemory(device,d.image,d.memory,0));
            VkImageViewCreateInfo vi{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO}; vi.image=d.image; vi.viewType=VK_IMAGE_VIEW_TYPE_2D; vi.format=depthFormat;
            vi.subresourceRange={VK_IMAGE_ASPECT_DEPTH_BIT,0,1,0,1}; check(vkCreateImageView(device,&vi,nullptr,&d.view));
            VkImageView views[]={wd.Frames[i].BackbufferView,d.view};
            VkFramebufferCreateInfo fi{VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO}; fi.renderPass=wd.RenderPass; fi.attachmentCount=2; fi.pAttachments=views;
            fi.width=wd.Width; fi.height=wd.Height; fi.layers=1; check(vkCreateFramebuffer(device,&fi,nullptr,&wd.Frames[i].Framebuffer));
        }
        createPipeline();
        if(!shadowPipeline) createPipeline(true);
    }
    VkShaderModule shader(const char* name) {
        std::ifstream f(std::string(SHADER_DIR)+"/"+name,std::ios::binary|std::ios::ate);
        if(!f) throw std::runtime_error(std::string("Cannot open shader: ")+name);
        auto size=f.tellg(); if(size<=0 || size%4) throw std::runtime_error("Invalid SPIR-V file");
        std::vector<uint32_t> code(static_cast<size_t>(size)/4); f.seekg(0); f.read(reinterpret_cast<char*>(code.data()),size);
        VkShaderModuleCreateInfo ci{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO}; ci.codeSize=static_cast<size_t>(size); ci.pCode=code.data();
        VkShaderModule result; check(vkCreateShaderModule(device,&ci,nullptr,&result)); return result;
    }
    void createPipeline(bool shadowPass=false) {
        VkShaderModule vert=shader(shadowPass?"shadow.vert.spv":"octahedron.vert.spv"), frag=shadowPass?VK_NULL_HANDLE:shader("octahedron.frag.spv");
        VkPipelineShaderStageCreateInfo stages[2]{};
        for(int i=0;i<2;++i) {stages[i].sType=VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO; stages[i].pName="main";}
        stages[0].stage=VK_SHADER_STAGE_VERTEX_BIT; stages[0].module=vert;
        stages[1].stage=VK_SHADER_STAGE_FRAGMENT_BIT; stages[1].module=frag;
        VkVertexInputBindingDescription binding{0,sizeof(Vertex),VK_VERTEX_INPUT_RATE_VERTEX};
        VkVertexInputAttributeDescription attr[]={{0,0,VK_FORMAT_R32G32B32_SFLOAT,offsetof(Vertex,position)},{1,0,VK_FORMAT_R32G32B32_SFLOAT,offsetof(Vertex,normal)},{2,0,VK_FORMAT_R32G32_SFLOAT,offsetof(Vertex,uv)}};
        VkPipelineVertexInputStateCreateInfo vi{VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
        vi.vertexBindingDescriptionCount=1; vi.vertexAttributeDescriptionCount=shadowPass?1:3; vi.pVertexBindingDescriptions=&binding; vi.pVertexAttributeDescriptions=attr;
        VkPipelineInputAssemblyStateCreateInfo ia{VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO}; ia.topology=VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
        VkPipelineViewportStateCreateInfo vp{VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO}; vp.viewportCount=vp.scissorCount=1;
        VkPipelineRasterizationStateCreateInfo rs{VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
        rs.depthBiasEnable=shadowPass; rs.polygonMode=VK_POLYGON_MODE_FILL; rs.cullMode=VK_CULL_MODE_BACK_BIT; rs.frontFace=VK_FRONT_FACE_COUNTER_CLOCKWISE; rs.lineWidth=1;
        VkPipelineMultisampleStateCreateInfo ms{VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO}; ms.rasterizationSamples=VK_SAMPLE_COUNT_1_BIT;
        VkPipelineDepthStencilStateCreateInfo ds{VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO}; ds.depthTestEnable=ds.depthWriteEnable=VK_TRUE; ds.depthCompareOp=VK_COMPARE_OP_LESS;
        VkPipelineColorBlendAttachmentState ba{}; ba.colorWriteMask=0xf;
        VkPipelineColorBlendStateCreateInfo bs{VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO}; bs.attachmentCount=shadowPass?0:1; bs.pAttachments=&ba;
        VkDynamicState dynamic[]={VK_DYNAMIC_STATE_VIEWPORT,VK_DYNAMIC_STATE_SCISSOR,VK_DYNAMIC_STATE_DEPTH_BIAS};
        VkPipelineDynamicStateCreateInfo dy{VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO}; dy.dynamicStateCount=shadowPass?3:2; dy.pDynamicStates=dynamic;
        VkGraphicsPipelineCreateInfo pi{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};
        pi.stageCount=shadowPass?1:2; pi.pStages=stages; pi.pVertexInputState=&vi; pi.pInputAssemblyState=&ia; pi.pViewportState=&vp;
        pi.pRasterizationState=&rs; pi.pMultisampleState=&ms; pi.pDepthStencilState=&ds; pi.pColorBlendState=&bs; pi.pDynamicState=&dy;
        VkPipelineRenderingCreateInfo rendering{VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO}; rendering.depthAttachmentFormat=depthFormat;
        pi.layout=pipelineLayout; pi.renderPass=shadowPass?VK_NULL_HANDLE:wd.RenderPass;
        if(shadowPass) pi.pNext=&rendering;
        auto result=vkCreateGraphicsPipelines(device,VK_NULL_HANDLE,1,&pi,nullptr,shadowPass?&shadowPipeline:&pipeline);
        vkDestroyShaderModule(device,vert,nullptr); vkDestroyShaderModule(device,frag,nullptr); check(result);
    }
    void initGuiRenderer(ImGui_ImplVulkan_InitInfo& info,VkRenderPass pass) {
#if IMGUI_VERSION_NUM >= 19100
        info.RenderPass=pass;
#if IMGUI_VERSION_NUM >= 19190
        info.ApiVersion=VK_API_VERSION_1_3;
#endif
        if(!ImGui_ImplVulkan_Init(&info)) throw std::runtime_error("ImGui Vulkan initialization failed");
#else
        if(!ImGui_ImplVulkan_Init(&info,pass)) throw std::runtime_error("ImGui Vulkan initialization failed");
#endif
    }
    void initGui() {
        IMGUI_CHECKVERSION(); ImGui::CreateContext(); contextReady=true; ImGui::StyleColorsDark();
        ImGui::GetIO().IniFilename=nullptr;
        ImGui_ImplGlfw_InitForVulkan(window,true); glfwBackend=true;
        ImGui_ImplVulkan_InitInfo info{}; info.Instance=instance; info.PhysicalDevice=gpu; info.Device=device;
        info.QueueFamily=family; info.Queue=queue; info.DescriptorPool=pool; info.MinImageCount=2; info.ImageCount=wd.ImageCount;
        info.MSAASamples=VK_SAMPLE_COUNT_1_BIT; info.CheckVkResultFn=check;
        initGuiRenderer(info,wd.RenderPass); vkBackend=true;
    }
    void ui(float dt) {
        ImGui_ImplVulkan_NewFrame(); ImGui_ImplGlfw_NewFrame(); ImGui::NewFrame();
        ImGui::SetNextWindowPos({16,16},ImGuiCond_Once); ImGui::SetNextWindowSize({330,680},ImGuiCond_Once);
        ImGui::Begin("Lab 4 | Variant 2");
        ImGui::Text("Regular octahedron"); ImGui::TextDisabled("6 vertices / 12 edges / 8 faces");
        if(ImGui::CollapsingHeader("Projection and camera",ImGuiTreeNodeFlags_DefaultOpen)) {
            ImGui::Checkbox("Perspective",&perspective);
            if(perspective) ImGui::SliderFloat("FOV",&fov,20,90,"%.0f deg");
            else ImGui::SliderFloat("Ortho half-height",&orthoSize,1,10);
            ImGui::DragFloat3("Camera position",glm::value_ptr(cameraPosition),.05f);
            ImGui::SliderFloat("Yaw",&yaw,-180,180); ImGui::SliderFloat("Pitch",&pitch,-89,89);
            pitch=glm::clamp(pitch,-89.f,89.f); fov=glm::clamp(fov,10.f,120.f); orthoSize=std::max(.1f,orthoSize);
        }
        if(ImGui::CollapsingHeader("Lighting",ImGuiTreeNodeFlags_DefaultOpen)) {
            ImGui::DragFloat3("Light direction",glm::value_ptr(lightDirection),.02f);
            ImGui::TextDisabled("Direction in which light rays travel");
            ImGui::ColorEdit3("Light color",glm::value_ptr(lightColor));
            ImGui::SliderFloat("Light intensity",&lightIntensity,0,5);
            ImGui::ColorEdit3("Ambient color",glm::value_ptr(ambientColor));
            ImGui::SliderFloat("Ambient intensity",&ambientIntensity,0,3);
            lightIntensity=glm::clamp(lightIntensity,0.f,5.f);
            ambientIntensity=glm::clamp(ambientIntensity,0.f,3.f);
        }
        if(ImGui::CollapsingHeader("Shadow mapping",ImGuiTreeNodeFlags_DefaultOpen)) {
            ImGui::SliderFloat("Shadow half-extent",&shadowExtent,2.f,20.f);
            ImGui::SliderFloat("Depth bias",&depthBias,0.f,8.f);
            ImGui::SliderFloat("Slope bias",&slopeBias,0.f,5.f);
            shadowExtent=glm::clamp(shadowExtent,2.f,20.f);
            depthBias=glm::clamp(depthBias,0.f,8.f); slopeBias=glm::clamp(slopeBias,0.f,5.f);
            ImGui::Text("Coverage: %.1f x %.1f",2*shadowExtent,2*shadowExtent);
            ImGui::TextDisabled("2048 x 2048 | Directional light");
        }
        ImGui::SliderInt("Objects",&objectCount,1,3); selected=std::min(selected,objectCount-1);
        const char* names[]={"Octahedron 1","Octahedron 2","Octahedron 3"};
        ImGui::Combo("Selected",&selected,names,objectCount); auto& o=objects[selected];
        ImGui::Checkbox("Visible",&o.visible);
        if(ImGui::CollapsingHeader("Transform",ImGuiTreeNodeFlags_DefaultOpen)) {
            ImGui::DragFloat3("Position",glm::value_ptr(o.position),.02f,-10,10);
            ImGui::SliderFloat3("Rotation",glm::value_ptr(o.rotation),-180,180,"%.0f");
            ImGui::SliderFloat3("Scale",glm::value_ptr(o.scale),.1f,3.f);
            // Clamp typed inputs as well: singular/negative scales invalidate winding.
            o.scale=glm::clamp(o.scale,glm::vec3(.1f),glm::vec3(3.f));
            ImGui::TextDisabled("Albedo: albedo.png (shared texture)");
            ImGui::ColorEdit3("Specular color",glm::value_ptr(o.specular));
            ImGui::SliderFloat("Shininess",&o.shininess,1,256); o.shininess=glm::clamp(o.shininess,1.f,256.f);
        }
        if(ImGui::CollapsingHeader("Animation",ImGuiTreeNodeFlags_DefaultOpen)) {
            ImGui::Checkbox("Animate selected object",&o.animate);
            if(ImGui::Button(playing?"Pause all":"Play all")) playing=!playing;
            ImGui::SameLine(); if(ImGui::Button("Restart selected")) o.time=0;
            ImGui::SliderFloat("Speed",&o.speed,.1f,3); ImGui::SliderFloat("Radius",&o.radius,0,3);
            ImGui::SliderFloat("Height",&o.height,0,2); ImGui::SliderFloat("Phase",&o.phase,0,6.283185f);
            ImGui::TextDisabled("Figure-eight path + rotation on 3 axes");
        }
        if(ImGui::Button("Reset selected object")) resetObject(selected);
        ImGui::TextDisabled("%.1f FPS | Esc: exit",ImGui::GetIO().Framerate);
        ImGui::End(); ImGui::Render();
        float a=glm::radians(yaw), b=glm::radians(pitch);
        glm::vec3 eye=cameraPosition;
        auto view=glm::lookAt(eye,eye+glm::vec3(std::cos(b)*std::sin(a),std::sin(b),-std::cos(b)*std::cos(a)),glm::vec3(0,1,0));
        // Reserve the left portion for the control panel.
        float sceneWidth=static_cast<float>(std::max(1,wd.Width-panelWidth()));
        float aspect=sceneWidth/static_cast<float>(wd.Height);
        auto projection=perspective?glm::perspective(glm::radians(fov),aspect,.1f,100.f):glm::ortho(-orthoSize*aspect,orthoSize*aspect,-orthoSize,orthoSize,.1f,100.f);
        projection[1][1]*=-1; // Vulkan framebuffer Y and GLM's zero-to-one depth.
        auto direction=safeDirection(lightDirection);
        auto lightVP=lightViewProjection(direction,shadowExtent);
        for(auto& obj:objects) {
            if(playing && obj.animate) obj.time+=dt*obj.speed;
            float t=static_cast<float>(obj.time)+obj.phase;
            glm::vec3 offset(0), spin(0);
            if(obj.animate) {offset={obj.radius*std::sin(t),obj.height*std::sin(3*t),obj.radius*.5f*std::sin(2*t)}; spin={t*.7f,t,t*.4f};}
            auto model=glm::translate(glm::mat4(1),obj.position+offset);
            auto angles=glm::radians(obj.rotation)+spin;
            model=glm::rotate(model,angles.z,{0,0,1}); model=glm::rotate(model,angles.y,{0,1,0}); model=glm::rotate(model,angles.x,{1,0,0});
            model=glm::scale(model,obj.scale);
            Uniform u{projection*view*model,model,glm::transpose(glm::inverse(model)),lightVP,
                glm::vec4(obj.specular,obj.shininess),glm::vec4(eye,1),
                glm::vec4(ambientColor,ambientIntensity),glm::vec4(safeDirection(lightDirection),0),glm::vec4(lightColor,lightIntensity)};
            std::memcpy(static_cast<char*>(uniform.mapped)+(&obj-objects.data())*uniformStride,&u,sizeof(u));
        }
        Uniform floor{projection*view,glm::mat4(1),glm::mat4(1),lightVP,
            glm::vec4(.1f,.1f,.1f,16),glm::vec4(eye,1),glm::vec4(ambientColor,ambientIntensity),
            glm::vec4(direction,0),glm::vec4(lightColor,lightIntensity)};
        std::memcpy(static_cast<char*>(uniform.mapped)+objects.size()*uniformStride,&floor,sizeof(floor));
    }
    int panelWidth() const { int w,h; glfwGetWindowSize(window,&w,&h); return std::min(wd.Width/2,static_cast<int>(360.f*wd.Width/std::max(w,1))); }
    void draw() {
        // One frame in flight keeps the shared dynamic UBO and swapchain semaphores simple.
        auto& sem=wd.FrameSemaphores[wd.SemaphoreIndex];
        VkResult r=vkAcquireNextImageKHR(device,wd.Swapchain,UINT64_MAX,sem.ImageAcquiredSemaphore,VK_NULL_HANDLE,&wd.FrameIndex);
        if(r==VK_ERROR_OUT_OF_DATE_KHR) {rebuild=true; return;}
        if(r==VK_SUBOPTIMAL_KHR) rebuild=true; else check(r);
        auto& frame=wd.Frames[wd.FrameIndex];
        check(vkWaitForFences(device,1,&frame.Fence,VK_TRUE,UINT64_MAX)); check(vkResetFences(device,1,&frame.Fence));
        check(vkResetCommandPool(device,frame.CommandPool,0));
        VkCommandBufferBeginInfo bi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO}; bi.flags=VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
        check(vkBeginCommandBuffer(frame.CommandBuffer,&bi));
        VkClearValue clears[2]{}; clears[0].color={{.035f,.045f,.07f,1}}; clears[1].depthStencil={1,0};
        VkRenderPassBeginInfo ri{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO}; ri.renderPass=wd.RenderPass; ri.framebuffer=frame.Framebuffer;
        ri.renderArea.extent={static_cast<uint32_t>(wd.Width),static_cast<uint32_t>(wd.Height)}; ri.clearValueCount=2; ri.pClearValues=clears;
        auto cmd=frame.CommandBuffer; renderShadow(cmd); vkCmdBeginRenderPass(cmd,&ri,VK_SUBPASS_CONTENTS_INLINE);
        int left=panelWidth();
        VkViewport vp{static_cast<float>(left),0,static_cast<float>(wd.Width-left),static_cast<float>(wd.Height),0,1};
        VkRect2D sc{{left,0},{static_cast<uint32_t>(wd.Width-left),static_cast<uint32_t>(wd.Height)}};
        vkCmdSetViewport(cmd,0,1,&vp); vkCmdSetScissor(cmd,0,1,&sc); vkCmdBindPipeline(cmd,VK_PIPELINE_BIND_POINT_GRAPHICS,pipeline);
        drawScene(cmd);
        ImGui_ImplVulkan_RenderDrawData(ImGui::GetDrawData(),cmd); vkCmdEndRenderPass(cmd); check(vkEndCommandBuffer(cmd));
        VkPipelineStageFlags stage=VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
        VkSubmitInfo si{VK_STRUCTURE_TYPE_SUBMIT_INFO}; si.waitSemaphoreCount=1; si.pWaitSemaphores=&sem.ImageAcquiredSemaphore; si.pWaitDstStageMask=&stage;
        si.commandBufferCount=1; si.pCommandBuffers=&cmd; si.signalSemaphoreCount=1; si.pSignalSemaphores=&sem.RenderCompleteSemaphore;
        check(vkQueueSubmit(queue,1,&si,frame.Fence));
        VkPresentInfoKHR pi{VK_STRUCTURE_TYPE_PRESENT_INFO_KHR}; pi.waitSemaphoreCount=1; pi.pWaitSemaphores=&sem.RenderCompleteSemaphore;
        pi.swapchainCount=1; pi.pSwapchains=&wd.Swapchain; pi.pImageIndices=&wd.FrameIndex;
        r=vkQueuePresentKHR(queue,&pi); if(r==VK_ERROR_OUT_OF_DATE_KHR || r==VK_SUBOPTIMAL_KHR) rebuild=true; else check(r);
        check(vkQueueWaitIdle(queue));
        wd.SemaphoreIndex=(wd.SemaphoreIndex+1)%wd.ImageCount;
    }
public:
    void run(int frames,bool demo,bool smoke,bool x11) {
#ifdef GLFW_PLATFORM
        if(x11) glfwInitHint(GLFW_PLATFORM,GLFW_PLATFORM_X11);
#else
        (void)x11;
#endif
        glfwSetErrorCallback([](int code,const char* message){std::cerr<<"GLFW "<<code<<": "<<message<<'\n';});
        if(!glfwInit()) throw std::runtime_error("GLFW initialization failed");
        glfwReady=true;
        if(!glfwVulkanSupported()) throw std::runtime_error("Vulkan loader/driver is unavailable");
        glfwWindowHint(GLFW_CLIENT_API,GLFW_NO_API); window=glfwCreateWindow(1280,800,"CG Lab 4 - Variant 2 - Octahedron",nullptr,nullptr);
        if(!window) throw std::runtime_error("Window creation failed");
        initVulkan(); int w,h; glfwGetFramebufferSize(window,&w,&h); createRenderTargets(w,h); initGui();
        if(demo) {objectCount=3; for(auto& o:objects) {o.animate=true; o.radius=.5f;}}
        double last=glfwGetTime(); int rendered=0;
        while(!glfwWindowShouldClose(window) && (frames<=0 || rendered<frames)) {
            if(smoke) {
                if(rendered==10) {lightDirection={0,0,0}; objects[0].scale={.4f,1.8f,.7f};}
                if(rendered==15) {shadowExtent=3; depthBias=0; slopeBias=0; perspective=false; lightIntensity=0;}
                if(rendered==20) {shadowExtent=10; depthBias=1.25f; slopeBias=1.75f; lightDirection={1,-1,-1}; lightIntensity=2; ambientIntensity=0;}
                if(rendered==25) {cameraPosition={4,2,6}; fov=60; objects[0].shininess=128;}
                if(rendered==30) glfwSetWindowSize(window,1000,700);
                if(rendered==45) playing=false;
                if(rendered==60) { playing=true; perspective=true; glfwSetWindowSize(window,1280,800); }
            }
            glfwPollEvents(); if(glfwGetKey(window,GLFW_KEY_ESCAPE)==GLFW_PRESS) break;
            glfwGetFramebufferSize(window,&w,&h);
            if(w==0 || h==0) {glfwWaitEventsTimeout(.1); last=glfwGetTime(); continue;}
            if(rebuild || w!=wd.Width || h!=wd.Height) {
                check(vkDeviceWaitIdle(device)); ImGui_ImplVulkan_Shutdown(); vkBackend=false;
                createRenderTargets(w,h);
                VkRenderPass pass=wd.RenderPass;
                ImGui_ImplVulkan_InitInfo info{}; info.Instance=instance; info.PhysicalDevice=gpu; info.Device=device; info.QueueFamily=family; info.Queue=queue;
                info.DescriptorPool=pool; info.MinImageCount=2; info.ImageCount=wd.ImageCount; info.MSAASamples=VK_SAMPLE_COUNT_1_BIT; info.CheckVkResultFn=check;
                initGuiRenderer(info,pass); vkBackend=true; rebuild=false; wd.SemaphoreIndex=0;
            }
            double now=glfwGetTime(); ui(static_cast<float>(std::min(now-last,.1))); last=now; draw(); ++rendered;
        }
    }
    ~App() {
        if(device) vkDeviceWaitIdle(device);
        if(vkBackend) ImGui_ImplVulkan_Shutdown();
        if(glfwBackend) ImGui_ImplGlfw_Shutdown();
        if(contextReady) ImGui::DestroyContext();
        if(device) {
            if(pipeline) vkDestroyPipeline(device,pipeline,nullptr);
            if(shadowPipeline) vkDestroyPipeline(device,shadowPipeline,nullptr);
            if(shadowSampler) vkDestroySampler(device,shadowSampler,nullptr);
            if(shadow.view) vkDestroyImageView(device,shadow.view,nullptr);
            if(shadow.image) vkDestroyImage(device,shadow.image,nullptr);
            if(shadow.memory) vkFreeMemory(device,shadow.memory,nullptr);
            freeBuffer(floorVertex);
            if(pipelineLayout) vkDestroyPipelineLayout(device,pipelineLayout,nullptr);
            freeBuffer(uniform);
            if(sampler) vkDestroySampler(device,sampler,nullptr);
            if(texture.view) vkDestroyImageView(device,texture.view,nullptr);
            if(texture.image) vkDestroyImage(device,texture.image,nullptr);
            if(texture.memory) vkFreeMemory(device,texture.memory,nullptr);
            if(uploadPool) vkDestroyCommandPool(device,uploadPool,nullptr);
            freeBuffer(vertex); freeBuffer(index);
            if(pool) vkDestroyDescriptorPool(device,pool,nullptr);
            if(setLayout) vkDestroyDescriptorSetLayout(device,setLayout,nullptr);
            ImGui_ImplVulkanH_DestroyWindow(instance,device,&wd,nullptr); clearDepths();
            vkDestroyDevice(device,nullptr);
        } else if(wd.Surface) vkDestroySurfaceKHR(instance,wd.Surface,nullptr);
        if(instance) vkDestroyInstance(instance,nullptr);
        if(window) glfwDestroyWindow(window);
        if(glfwReady) glfwTerminate();
    }
};
int main(int argc,char** argv) {
    try {
        int frames=0; bool demo=false, smoke=false, x11=false;
        for(int i=1;i<argc;++i) {
            std::string arg=argv[i];
            if(arg=="--frames" && i+1<argc) frames=std::stoi(argv[++i]);
            else if(arg=="--demo") demo=true;
            else if(arg=="--x11") x11=true;
            else if(arg=="--smoke-test") {smoke=true; demo=true; frames=120;}
            else {std::cout<<"Usage: octahedron [--frames N] [--demo] [--smoke-test] [--x11]\n"; return arg=="--help"?0:1;}
        }
        App app; app.run(frames,demo,smoke,x11); return 0;
    } catch(const std::exception& e) {std::cerr<<e.what()<<'\n'; return 1;}
}
