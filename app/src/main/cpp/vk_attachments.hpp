// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include <vulkan/vulkan_core.h>
#include <algorithm>
#include <array>
#include <cstdint>
#include <optional>
#include <unordered_map>
#include <utility>
#include <vector>

namespace ms::vkattachments {

struct Image {
 VkFormat format;
 VkExtent2D size;
 VkImageUsageFlags usage;
 VkSampleCountFlagBits samples;
 uint32_t mips,layers;
 uint64_t generation;
};
struct View {
 VkImage image;
 VkFormat format;
 VkImageSubresourceRange range;
 uint64_t generation,imageGeneration;
};
struct Reference {
 uint32_t attachment=VK_ATTACHMENT_UNUSED;
 VkImageLayout layout=VK_IMAGE_LAYOUT_UNDEFINED;
};
struct Subpass {
 std::array<Reference,8> color{};
 Reference depth{};
};
struct RenderPass {
 std::vector<Subpass> subpasses;
 std::vector<VkAttachmentDescription> attachments;
 uint64_t generation=0;
};
struct Framebuffer {
 std::vector<std::pair<VkImageView,uint64_t>> views;
 VkExtent2D size{};
 uint32_t layers=0;
 uint64_t generation=0;
};
struct Recording {
 VkRenderPass pass{};
 VkFramebuffer framebuffer{};
 VkRect2D area{};
 uint64_t passGeneration=0,framebufferGeneration=0;
 uint32_t subpass=0;
 bool inlineCommands=false;
};
struct Target {
 VkImage image;
 VkImageView view;
 VkFormat format;
 VkExtent2D size;
 VkExtent2D imageSize;
 VkImageLayout layout;
 VkImageSubresourceRange range;
 VkImageUsageFlags usage;
 VkSampleCountFlagBits samples;
 uint64_t viewGeneration;
};

struct Catalog {
 std::unordered_map<VkImage,Image> images;
 std::unordered_map<VkImageView,View> views;
 std::unordered_map<VkRenderPass,RenderPass> passes;
 std::unordered_map<VkFramebuffer,Framebuffer> framebuffers;
 uint64_t generation=0;

 void image(VkImage handle,const VkImageCreateInfo& info){
  images.erase(handle);
  if(info.imageType!=VK_IMAGE_TYPE_2D||info.flags||info.pNext||
     !(info.usage&(VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT|VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT)))return;
  images.insert_or_assign(handle,Image{info.format,{info.extent.width,info.extent.height},info.usage,info.samples,
                                       info.mipLevels,info.arrayLayers,++generation});
 }
 void view(VkImageView handle,const VkImageViewCreateInfo& info){
  views.erase(handle);
  const auto image=images.find(info.image);
  if(image==images.end()||info.viewType!=VK_IMAGE_VIEW_TYPE_2D||info.flags||info.pNext||info.format!=image->second.format)return;
  auto range=info.subresourceRange;
  if(range.baseMipLevel>=image->second.mips||range.baseArrayLayer>=image->second.layers)return;
  if(range.levelCount==VK_REMAINING_MIP_LEVELS){range.levelCount=image->second.mips-range.baseMipLevel;}
  if(range.layerCount==VK_REMAINING_ARRAY_LAYERS){range.layerCount=image->second.layers-range.baseArrayLayer;}
  if(range.levelCount!=1||range.layerCount!=1)return;
  views.insert_or_assign(handle,View{info.image,info.format,range,++generation,image->second.generation});
 }
 void framebuffer(VkFramebuffer handle,const VkFramebufferCreateInfo& info){
  framebuffers.erase(handle);
  if(info.flags||info.pNext||info.layers!=1||info.attachmentCount>32||(info.attachmentCount&&!info.pAttachments))return;
  Framebuffer captured;
  captured.size={info.width,info.height};captured.layers=info.layers;captured.generation=++generation;
  for(uint32_t i=0;i<info.attachmentCount;++i){
   const auto view=views.find(info.pAttachments[i]);
   captured.views.emplace_back(info.pAttachments[i],view==views.end()?0:view->second.generation);
  }
  framebuffers.insert_or_assign(handle,std::move(captured));
 }
 static bool simple(const VkAttachmentDescription&){return true;}
 static bool simple(const VkAttachmentDescription2& info){return !info.pNext;}
 static bool simple(const VkSubpassDescription&){return true;}
 static bool simple(const VkSubpassDescription2& info){return !info.pNext&&!info.viewMask;}
 static bool simple(const VkAttachmentReference&){return true;}
 static bool simple(const VkAttachmentReference2& info){return !info.pNext;}
 template<class Info>void pass(VkRenderPass handle,const Info& info){
  passes.erase(handle);
  if(info.flags||info.pNext||!info.pSubpasses||!info.subpassCount||info.subpassCount>32||
     info.attachmentCount>32||(info.attachmentCount&&!info.pAttachments))return;
  RenderPass captured;
  for(uint32_t i=0;i<info.attachmentCount;++i){
   const auto& at=info.pAttachments[i];
   if(!simple(at))return;
   captured.attachments.push_back({at.flags,at.format,at.samples,at.loadOp,at.storeOp,at.stencilLoadOp,at.stencilStoreOp,
                                   at.initialLayout,at.finalLayout});
  }
  for(uint32_t i=0;i<info.subpassCount;++i){
   const auto& pass=info.pSubpasses[i];
   if(pass.pipelineBindPoint!=VK_PIPELINE_BIND_POINT_GRAPHICS||pass.flags||!simple(pass)||
      pass.colorAttachmentCount>8||(pass.colorAttachmentCount&&!pass.pColorAttachments))return;
   Subpass subpass;
   for(uint32_t j=0;j<pass.colorAttachmentCount;++j){
    const auto& at=pass.pColorAttachments[j];
    if(!simple(at))return;
    subpass.color[j]={at.attachment,at.layout};
   }
   if(pass.pDepthStencilAttachment){
    const auto& at=*pass.pDepthStencilAttachment;
    if(!simple(at))return;
    subpass.depth={at.attachment,at.layout};
   }
   captured.subpasses.push_back(subpass);
  }
  captured.generation=++generation;
  passes.insert_or_assign(handle,std::move(captured));
 }
 Recording begin(const VkRenderPassBeginInfo& info,VkSubpassContents contents)const{
  const auto pass=passes.find(info.renderPass);
  const auto frame=framebuffers.find(info.framebuffer);
  if(info.pNext||pass==passes.end()||frame==framebuffers.end())return {};
  return {info.renderPass,info.framebuffer,info.renderArea,pass->second.generation,frame->second.generation,0,
          contents==VK_SUBPASS_CONTENTS_INLINE};
 }
 std::optional<Target> target(const Recording& recording,std::optional<unsigned> color)const{
  if(!recording.inlineCommands)return {};
  const auto pass=passes.find(recording.pass);
  const auto frame=framebuffers.find(recording.framebuffer);
  if(pass==passes.end()||frame==framebuffers.end()||pass->second.generation!=recording.passGeneration||
     frame->second.generation!=recording.framebufferGeneration||recording.subpass>=pass->second.subpasses.size()||
     (color&&*color>=8))return {};
  const auto& sub=pass->second.subpasses[recording.subpass];
  const auto& ref=color?sub.color[*color]:sub.depth;
  if(ref.attachment>=frame->second.views.size()||ref.attachment>=pass->second.attachments.size())return {};
  const auto [handle,generation]=frame->second.views[ref.attachment];
  const auto view=views.find(handle);
  if(view==views.end()||view->second.generation!=generation)return {};
  const auto image=images.find(view->second.image);
  if(image==images.end()||image->second.generation!=view->second.imageGeneration)return {};
  const auto& source=image->second;
  const auto& definition=pass->second.attachments[ref.attachment];
  if(source.format!=definition.format||source.samples!=definition.samples)return {};
  const auto mip=std::min(view->second.range.baseMipLevel,31u);
  const VkExtent2D size{std::max(source.size.width>>mip,1u),std::max(source.size.height>>mip,1u)};
  return Target{view->second.image,handle,view->second.format,size,source.size,ref.layout,view->second.range,
                source.usage,source.samples,view->second.generation};
 }
};

}  // namespace ms::vkattachments
