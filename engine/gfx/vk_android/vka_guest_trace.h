// PEANUTS: DM_VK_GUEST_TRACE=1 (diagnostic, default 0): a guest Vulkan game's state that drivers treat differently, logged once per distinct value:
// the device's enabled features and extensions, the formats it asks about, its images, image views, samplers, render passes, pipelines' depth and
// raster state, its viewports' depth ranges, image copies and readbacks, linear images' row pitch, and each shader module's depth facts; with
// DM_VK_GUEST_SPV_DUMP=<dir> its fragment modules are written out for spirv-val and spirv-dis. Two runs' lines side by side say what a game does
// differently on two drivers: it found Super Mario Sunshine's invalid shader decorations (vka_spv_guestfix.h). Included by vka_guest.c.
#pragma once
#include <string.h>
#include <stdio.h>
#include <sys/stat.h>

static int vka_guest_trace_on(void) { return VKA_ENV("DM_VK_GUEST_TRACE", 0) != 0; }

// One distinct value per kind (a 64-bit signature), at most `cap` lines a kind
#define GT_KINDS 12
static uint64_t vka_guest_trace_seen[GT_KINDS][256]; static int vka_guest_trace_n[GT_KINDS];
static pthread_mutex_t vka_guest_trace_mu = PTHREAD_MUTEX_INITIALIZER;
static int vka_guest_trace_new(int kind, uint64_t sig, int cap) {
    int fresh = 1;
    pthread_mutex_lock(&vka_guest_trace_mu);
    for (int i = 0; i < vka_guest_trace_n[kind]; i++) if (vka_guest_trace_seen[kind][i] == sig) { fresh = 0; break; }
    if (fresh) { if (vka_guest_trace_n[kind] < cap && vka_guest_trace_n[kind] < 256) vka_guest_trace_seen[kind][vka_guest_trace_n[kind]++] = sig; else fresh = 0; }
    pthread_mutex_unlock(&vka_guest_trace_mu);
    return fresh;
}
static uint64_t vka_guest_trace_mix(uint64_t h, uint64_t v) { h ^= v + 0x9E3779B97F4A7C15ull + (h << 6) + (h >> 2); return h * 0xff51afd7ed558ccdull; }


static const char *const vka_guest_trace_feature_names[] = {
    "robustBufferAccess", "fullDrawIndexUint32", "imageCubeArray", "independentBlend", "geometryShader", "tessellationShader", "sampleRateShading",
    "dualSrcBlend", "logicOp", "multiDrawIndirect", "drawIndirectFirstInstance", "depthClamp", "depthBiasClamp", "fillModeNonSolid", "depthBounds",
    "wideLines", "largePoints", "alphaToOne", "multiViewport", "samplerAnisotropy", "textureCompressionETC2", "textureCompressionASTC_LDR",
    "textureCompressionBC", "occlusionQueryPrecise", "pipelineStatisticsQuery", "vertexPipelineStoresAndAtomics", "fragmentStoresAndAtomics",
    "shaderTessellationAndGeometryPointSize", "shaderImageGatherExtended", "shaderStorageImageExtendedFormats", "shaderStorageImageMultisample",
    "shaderStorageImageReadWithoutFormat", "shaderStorageImageWriteWithoutFormat", "shaderUniformBufferArrayDynamicIndexing",
    "shaderSampledImageArrayDynamicIndexing", "shaderStorageBufferArrayDynamicIndexing", "shaderStorageImageArrayDynamicIndexing",
    "shaderClipDistance", "shaderCullDistance", "shaderFloat64", "shaderInt64", "shaderInt16", "shaderResourceResidency", "shaderResourceMinLod",
    "sparseBinding", "sparseResidencyBuffer", "sparseResidencyImage2D", "sparseResidencyImage3D", "sparseResidency2Samples", "sparseResidency4Samples",
    "sparseResidency8Samples", "sparseResidency16Samples", "sparseResidencyAliased", "variableMultisampleRate", "inheritedQueries"};

static void vka_guest_trace_features(const char *what, const VkPhysicalDeviceFeatures *f) {
    char line[1600]; size_t at = 0; const VkBool32 *b = (const VkBool32 *)f;
    for (size_t i = 0; i < sizeof vka_guest_trace_feature_names / sizeof *vka_guest_trace_feature_names && at < sizeof line - 48; i++)
        if (b[i]) at += (size_t)snprintf(line + at, sizeof line - at, "%s%s", at ? " " : "", vka_guest_trace_feature_names[i]);
    line[at] = 0;
    VLOG("guest trace: %s: %s", what, at ? line : "(none)");
}

static void vka_guest_trace_device(const VkDeviceCreateInfo *ci) {
    if (!ci) return;
    for (uint32_t i = 0; i < ci->enabledExtensionCount; i++) VLOG("guest trace: device extension %s", ci->ppEnabledExtensionNames[i]);
    if (ci->pEnabledFeatures) vka_guest_trace_features("device features (pEnabledFeatures)", ci->pEnabledFeatures);
    for (const VkBaseInStructure *b = ci->pNext; b; b = b->pNext) {
        if (b->sType == VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2) vka_guest_trace_features("device features (VkPhysicalDeviceFeatures2)", &((const VkPhysicalDeviceFeatures2 *)b)->features);
        else VLOG("guest trace: device create chain sType %d", (int)b->sType);
    }
}

static void vka_guest_trace_image(const VkImageCreateInfo *ci) {
    if (!ci) return;
    uint64_t s = vka_guest_trace_mix(vka_guest_trace_mix(vka_guest_trace_mix(vka_guest_trace_mix(ci->format, ci->usage), ci->samples), ci->flags), ci->imageType);
    if (vka_guest_trace_new(0, s, 120)) VLOG("guest trace: image format %d usage 0x%x samples %d flags 0x%x type %d (first %ux%ux%u, %u levels, %u layers, tiling %d)",
                                ci->format, ci->usage, ci->samples, ci->flags, ci->imageType, ci->extent.width, ci->extent.height, ci->extent.depth,
                                ci->mipLevels, ci->arrayLayers, ci->tiling);
}
static void vka_guest_trace_view(const VkImageViewCreateInfo *ci) {
    if (!ci) return;
    const VkImageSubresourceRange *r = &ci->subresourceRange;
    uint64_t s = vka_guest_trace_mix(vka_guest_trace_mix(vka_guest_trace_mix(ci->format, ci->viewType), r->aspectMask), ((uint64_t)ci->components.r << 24) | (ci->components.g << 16) | (ci->components.b << 8) | ci->components.a);
    if (vka_guest_trace_new(1, s, 120)) VLOG("guest trace: image view format %d type %d aspect 0x%x swizzle %d,%d,%d,%d", ci->format, ci->viewType, r->aspectMask,
                                ci->components.r, ci->components.g, ci->components.b, ci->components.a);
}
static void vka_guest_trace_sampler(const VkSamplerCreateInfo *ci) {
    if (!ci) return;
    uint64_t s = vka_guest_trace_mix(vka_guest_trace_mix(vka_guest_trace_mix(vka_guest_trace_mix(ci->compareEnable, ci->compareOp), ci->magFilter * 16 + ci->minFilter * 4 + ci->mipmapMode),
                               ci->addressModeU * 64 + ci->addressModeV * 8 + ci->addressModeW), ci->borderColor * 2 + ci->unnormalizedCoordinates);
    if (vka_guest_trace_new(2, s, 60)) VLOG("guest trace: sampler compare %u op %d filter %d/%d mip %d address %d,%d,%d border %d lod %.2f..%.2f bias %.2f aniso %u unnormalized %u",
                               ci->compareEnable, ci->compareOp, ci->magFilter, ci->minFilter, ci->mipmapMode, ci->addressModeU, ci->addressModeV,
                               ci->addressModeW, ci->borderColor, ci->minLod, ci->maxLod, ci->mipLodBias, ci->anisotropyEnable, ci->unnormalizedCoordinates);
}
static void vka_guest_trace_attachment(int kind, uint32_t i, VkFormat f, VkSampleCountFlagBits n, int load, int store, int sload, int sstore, int initial, int final) {
    uint64_t s = vka_guest_trace_mix(vka_guest_trace_mix(vka_guest_trace_mix(vka_guest_trace_mix(vka_guest_trace_mix(f, n), load * 8 + store), sload * 8 + sstore), initial), final);
    if (vka_guest_trace_new(kind, s, 80)) VLOG("guest trace: render pass attachment %u format %d samples %d load %d store %d stencil %d/%d layout %d -> %d", i, f, n, load, store, sload, sstore, initial, final);
}
static void vka_guest_trace_renderpass(const VkRenderPassCreateInfo *ci) {
    if (ci) for (uint32_t i = 0; i < ci->attachmentCount; i++) { const VkAttachmentDescription *a = &ci->pAttachments[i];
        vka_guest_trace_attachment(3, i, a->format, a->samples, a->loadOp, a->storeOp, a->stencilLoadOp, a->stencilStoreOp, a->initialLayout, a->finalLayout); }
}
static void vka_guest_trace_renderpass2(const VkRenderPassCreateInfo2 *ci) {
    if (ci) for (uint32_t i = 0; i < ci->attachmentCount; i++) { const VkAttachmentDescription2 *a = &ci->pAttachments[i];
        vka_guest_trace_attachment(3, i, a->format, a->samples, a->loadOp, a->storeOp, a->stencilLoadOp, a->stencilStoreOp, a->initialLayout, a->finalLayout); }
}
// Each image's format and size, for the copy commands' lines
#define GT_IMG_N 8192
static struct { uint64_t h; int fmt; uint32_t w, hgt; } vka_guest_trace_img[GT_IMG_N];
static unsigned vka_guest_trace_img_at(uint64_t h) { return (unsigned)((h >> 4) * 0x9E3779B97F4A7C15ull >> 51) & (GT_IMG_N - 1); }
static void vka_guest_trace_img_put(uint64_t h, const VkImageCreateInfo *ci) {
    pthread_mutex_lock(&vka_guest_trace_mu);
    for (unsigned i = vka_guest_trace_img_at(h), n = 0; n < GT_IMG_N; i = (i + 1) & (GT_IMG_N - 1), n++)
        if (!vka_guest_trace_img[i].h || vka_guest_trace_img[i].h == h) { vka_guest_trace_img[i].h = h; vka_guest_trace_img[i].fmt = ci->format; vka_guest_trace_img[i].w = ci->extent.width; vka_guest_trace_img[i].hgt = ci->extent.height; break; }
    pthread_mutex_unlock(&vka_guest_trace_mu);
}
static int vka_guest_trace_img_fmt(uint64_t h, uint32_t *w, uint32_t *hgt) {
    int f = -1;
    pthread_mutex_lock(&vka_guest_trace_mu);
    for (unsigned i = vka_guest_trace_img_at(h), n = 0; n < GT_IMG_N && vka_guest_trace_img[i].h; i = (i + 1) & (GT_IMG_N - 1), n++)
        if (vka_guest_trace_img[i].h == h) { f = vka_guest_trace_img[i].fmt; *w = vka_guest_trace_img[i].w; *hgt = vka_guest_trace_img[i].hgt; break; }
    pthread_mutex_unlock(&vka_guest_trace_mu);
    return f;
}
static void vka_guest_trace_create(const char *f, const void *ci, void *out) {
    if (!strcmp(f, "vkCreateImage")) { vka_guest_trace_image(ci); if (ci && out) vka_guest_trace_img_put(*(uint64_t *)out, ci); }
    else if (!strcmp(f, "vkCreateImageView")) vka_guest_trace_view(ci);
    else if (!strcmp(f, "vkCreateSampler")) vka_guest_trace_sampler(ci);
    else if (!strcmp(f, "vkCreateRenderPass")) vka_guest_trace_renderpass(ci);
    else if (!strcmp(f, "vkCreateRenderPass2")) vka_guest_trace_renderpass2(ci);
}

static void vka_guest_trace_pipelines(uint32_t n, const VkGraphicsPipelineCreateInfo *ci) {
    for (uint32_t k = 0; ci && k < n; k++) {
        const VkGraphicsPipelineCreateInfo *p = &ci[k];
        const VkPipelineRasterizationStateCreateInfo *r = p->pRasterizationState;
        const VkPipelineDepthStencilStateCreateInfo *d = p->pDepthStencilState;
        const VkPipelineViewportStateCreateInfo *v = p->pViewportState;
        const VkPipelineInputAssemblyStateCreateInfo *ia = p->pInputAssemblyState;
        char dyn[200] = ""; size_t at = 0; uint64_t dmask = 0;
        if (p->pDynamicState) for (uint32_t i = 0; i < p->pDynamicState->dynamicStateCount && at < sizeof dyn - 12; i++) {
            int ds = p->pDynamicState->pDynamicStates[i]; dmask = vka_guest_trace_mix(dmask, (uint64_t)ds);
            at += (size_t)snprintf(dyn + at, sizeof dyn - at, "%s%d", at ? "," : "", ds >= 1000000000 ? ds - 1000000000 + 10000 : ds);
        }
        int clampE = r ? r->depthClampEnable : -1, discard = r ? r->rasterizerDiscardEnable : -1, poly = r ? r->polygonMode : -1, cull = r ? (int)r->cullMode : -1,
            front = r ? r->frontFace : -1, biasE = r ? r->depthBiasEnable : -1;
        int dt = d ? d->depthTestEnable : -1, dw = d ? d->depthWriteEnable : -1, dop = d ? d->depthCompareOp : -1, db = d ? d->depthBoundsTestEnable : -1,
            st = d ? d->stencilTestEnable : -1;
        int clipctl = 0, depthclip = -1;
        for (const VkBaseInStructure *b = r ? r->pNext : NULL; b; b = b->pNext)
            if (b->sType == VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_DEPTH_CLIP_STATE_CREATE_INFO_EXT) depthclip = ((const VkPipelineRasterizationDepthClipStateCreateInfoEXT *)b)->depthClipEnable;
        for (const VkBaseInStructure *b = v ? v->pNext : NULL; b; b = b->pNext)
            if (b->sType == VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_DEPTH_CLIP_CONTROL_CREATE_INFO_EXT) clipctl = 1 + (int)((const VkPipelineViewportDepthClipControlCreateInfoEXT *)b)->negativeOneToOne;
        float vmin = v && v->pViewports && v->viewportCount ? v->pViewports[0].minDepth : -9, vmax = v && v->pViewports && v->viewportCount ? v->pViewports[0].maxDepth : -9;
        uint64_t s = dmask;
        int vals[] = {clampE, discard, poly, cull, front, biasE, dt, dw, dop, db, st, clipctl, depthclip, ia ? (int)ia->topology : -1, (int)(vmin * 1000), (int)(vmax * 1000)};
        for (size_t i = 0; i < sizeof vals / sizeof *vals; i++) s = vka_guest_trace_mix(s, (uint64_t)(int64_t)vals[i]);
        if (vka_guest_trace_new(4, s, 120))
            VLOG("guest trace: pipeline depth test %d write %d op %d bounds %d stencil %d | clamp %d discard %d poly %d cull %d front %d bias %d | clip control %d depth clip %d | topology %d viewport depth %.3f..%.3f | dynamic %s",
                 dt, dw, dop, db, st, clampE, discard, poly, cull, front, biasE, clipctl, depthclip, ia ? (int)ia->topology : -1, vmin, vmax, at ? dyn : "-");
    }
}

// Queries and commands the host otherwise hands straight to the driver: wrapped only while tracing
static PFN_vkGetPhysicalDeviceFormatProperties vka_guest_trace_real_fmt; static PFN_vkGetPhysicalDeviceImageFormatProperties vka_guest_trace_real_ifmt;
static PFN_vkCmdSetViewport vka_guest_trace_real_viewport; static PFN_vkCmdSetDepthBias vka_guest_trace_real_bias;
static void vka_guest_trace_vkGetPhysicalDeviceFormatProperties(VkPhysicalDevice p, VkFormat f, VkFormatProperties *out) {
    vka_guest_trace_real_fmt(p, f, out);
    if (vka_guest_trace_new(5, (uint64_t)f, 200)) VLOG("guest trace: format %d: linear 0x%x optimal 0x%x buffer 0x%x", f, out->linearTilingFeatures, out->optimalTilingFeatures, out->bufferFeatures);
}
static VkResult vka_guest_trace_vkGetPhysicalDeviceImageFormatProperties(VkPhysicalDevice p, VkFormat f, VkImageType t, VkImageTiling til, VkImageUsageFlags u, VkImageCreateFlags fl, VkImageFormatProperties *out) {
    VkResult r = vka_guest_trace_real_ifmt(p, f, t, til, u, fl, out);
    if (vka_guest_trace_new(6, vka_guest_trace_mix(vka_guest_trace_mix(vka_guest_trace_mix(f, u), til), fl), 120)) VLOG("guest trace: image format query %d usage 0x%x tiling %d flags 0x%x: %d (samples 0x%x)", f, u, til, fl, r, r == VK_SUCCESS ? out->sampleCounts : 0);
    return r;
}
static void vka_guest_trace_vkCmdSetViewport(VkCommandBuffer cb, uint32_t first, uint32_t n, const VkViewport *v) {
    for (uint32_t i = 0; i < n; i++) {
        uint64_t s = vka_guest_trace_mix(vka_guest_trace_mix((uint64_t)(int64_t)(v[i].minDepth * 100000), (uint64_t)(int64_t)(v[i].maxDepth * 100000)), v[i].height < 0);
        if (vka_guest_trace_new(7, s, 60)) VLOG("guest trace: viewport depth %.5f..%.5f (%.0fx%.0f at %.0f,%.0f)", v[i].minDepth, v[i].maxDepth, v[i].width, v[i].height, v[i].x, v[i].y);
    }
    vka_guest_trace_real_viewport(cb, first, n, v);
}
static void vka_guest_trace_vkCmdSetDepthBias(VkCommandBuffer cb, float c, float clamp, float slope) {
    static _Atomic int n; if (atomic_fetch_add(&n, 1) < 20) VLOG("guest trace: depth bias constant %.3f clamp %.5f slope %.3f", c, clamp, slope);
    vka_guest_trace_real_bias(cb, c, clamp, slope);
}
static PFN_vkCmdCopyImage vka_guest_trace_real_copy; static PFN_vkCmdCopyImageToBuffer vka_guest_trace_real_readback;
static void vka_guest_trace_vkCmdCopyImage(VkCommandBuffer cb, VkImage src, VkImageLayout sl, VkImage dst, VkImageLayout dl, uint32_t n, const VkImageCopy *r) {
    uint32_t sw = 0, sh = 0, dw = 0, dh = 0; int sf = vka_guest_trace_img_fmt((uint64_t)src, &sw, &sh), df = vka_guest_trace_img_fmt((uint64_t)dst, &dw, &dh);
    for (uint32_t i = 0; i < n; i++) {
        uint64_t s = vka_guest_trace_mix(vka_guest_trace_mix(vka_guest_trace_mix(vka_guest_trace_mix(sf, df), r[i].srcSubresource.aspectMask * 16 + r[i].dstSubresource.aspectMask), r[i].extent.width * 4096 + r[i].extent.height), r[i].srcOffset.y == 0);
        if (vka_guest_trace_new(8, s, 60)) VLOG("guest trace: copy image format %d (%ux%u) aspect 0x%x at %d,%d -> format %d (%ux%u) aspect 0x%x at %d,%d, %ux%u, layouts %d -> %d",
            sf, sw, sh, r[i].srcSubresource.aspectMask, r[i].srcOffset.x, r[i].srcOffset.y, df, dw, dh, r[i].dstSubresource.aspectMask, r[i].dstOffset.x, r[i].dstOffset.y,
            r[i].extent.width, r[i].extent.height, sl, dl);
    }
    vka_guest_trace_real_copy(cb, src, sl, dst, dl, n, r);
}
static void vka_guest_trace_vkCmdCopyImageToBuffer(VkCommandBuffer cb, VkImage src, VkImageLayout sl, VkBuffer dst, uint32_t n, const VkBufferImageCopy *r) {
    uint32_t sw = 0, sh = 0; int sf = vka_guest_trace_img_fmt((uint64_t)src, &sw, &sh);
    static _Atomic int count;
    for (uint32_t i = 0; i < n; i++) {
        uint64_t s = vka_guest_trace_mix(vka_guest_trace_mix(vka_guest_trace_mix(sf, r[i].imageSubresource.aspectMask), r[i].imageExtent.width * 4096 + r[i].imageExtent.height), r[i].bufferRowLength);
        if (vka_guest_trace_new(9, s, 60)) VLOG("guest trace: copy image to buffer format %d (%ux%u) aspect 0x%x at %d,%d, %ux%u, row %u, offset %llu, layout %d (%d so far)",
            sf, sw, sh, r[i].imageSubresource.aspectMask, r[i].imageOffset.x, r[i].imageOffset.y, r[i].imageExtent.width, r[i].imageExtent.height,
            r[i].bufferRowLength, (unsigned long long)r[i].bufferOffset, sl, atomic_load(&count));
    }
    atomic_fetch_add(&count, 1);
    vka_guest_trace_real_readback(cb, src, sl, dst, n, r);
}
static PFN_vkGetImageSubresourceLayout vka_guest_trace_real_sublayout;
// A linear image's rows as the driver lays them out: a game that writes or reads its staging images with a pitch of its own gets a sheared or scaled picture
static void vka_guest_trace_vkGetImageSubresourceLayout(VkDevice d, VkImage img, const VkImageSubresource *sub, VkSubresourceLayout *out) {
    vka_guest_trace_real_sublayout(d, img, sub, out);
    uint32_t w = 0, h = 0; int f = vka_guest_trace_img_fmt((uint64_t)img, &w, &h);
    if (vka_guest_trace_new(10, vka_guest_trace_mix(vka_guest_trace_mix(f, w * 65536 + h), out->rowPitch), 120)) VLOG("guest trace: linear layout format %d %ux%u aspect 0x%x: row pitch %llu, offset %llu, size %llu",
        f, w, h, sub ? sub->aspectMask : 0, (unsigned long long)out->rowPitch, (unsigned long long)out->offset, (unsigned long long)out->size);
}
static void *vka_guest_trace_wrapped(const char *name) {
    if (!vka_guest_trace_on()) return NULL;
#define GT_W(f, real) if (!strcmp(name, #f)) { if (!real) real = (PFN_##f)dlsym(loader, #f); return real ? (void *)vka_guest_trace_##f : NULL; }
    GT_W(vkGetPhysicalDeviceFormatProperties, vka_guest_trace_real_fmt)
    GT_W(vkGetPhysicalDeviceImageFormatProperties, vka_guest_trace_real_ifmt)
    GT_W(vkCmdSetViewport, vka_guest_trace_real_viewport)
    GT_W(vkCmdSetDepthBias, vka_guest_trace_real_bias)
    GT_W(vkCmdCopyImage, vka_guest_trace_real_copy)
    GT_W(vkCmdCopyImageToBuffer, vka_guest_trace_real_readback)
    GT_W(vkGetImageSubresourceLayout, vka_guest_trace_real_sublayout)
#undef GT_W
    return NULL;
}

// A shader module's depth facts: its stage, whether it writes FragDepth, its depth execution modes and early fragment tests. Logged once per
// distinct set, with how many modules had it so far at each thousandth module. DM_VK_GUEST_SPV_DUMP=<dir> (diagnostic) writes each fragment module that
// writes FragDepth, and the first 40 other fragment modules, as <serial>-<flags>.spv in that folder (at most 300), to read them with spirv-dis
static void vka_guest_trace_module(const uint32_t *w, size_t n) {
    if (!w || n < 5 || w[0] != 0x07230203) return;
    int frag = 0, vert = 0, fragdepth = 0, early = 0, repl = 0, greater = 0, less = 0, unch = 0, discard = 0;
    for (size_t i = 5; i < n;) {
        uint32_t op = w[i] & 0xffff, len = w[i] >> 16;
        if (!len || i + len > n) break;
        if (op == 15 && len > 2) { if (w[i + 1] == 4) frag = 1; else if (w[i + 1] == 0) vert = 1; }                    // OpEntryPoint
        else if (op == 16 && len > 2) { uint32_t m = w[i + 2]; early |= m == 9; repl |= m == 12; greater |= m == 14; less |= m == 15; unch |= m == 16; }   // OpExecutionMode
        else if (op == 71 && len > 3 && w[i + 2] == 11 && w[i + 3] == 22) fragdepth = 1;                                   // OpDecorate BuiltIn FragDepth
        else if (op == 252 || op == 4416) discard = 1;                                                                       // OpKill, OpTerminateInvocation
        i += len;
    }
    int flags = frag | vert << 1 | fragdepth << 2 | early << 3 | repl << 4 | greater << 5 | less << 6 | unch << 7 | discard << 8;
    static _Atomic int counts[512], made, dumped, other;
    atomic_fetch_add(&counts[flags], 1);
    if (vka_guest_trace_new(11, (uint64_t)flags, 64)) VLOG("guest trace: shader module %s%s: writes FragDepth %d, early fragment tests %d, depth replacing %d greater %d less %d unchanged %d, discards %d",
        frag ? "fragment" : vert ? "vertex" : "other", "", fragdepth, early, repl, greater, less, unch, discard);
    int m = atomic_fetch_add(&made, 1) + 1;
    if (m % 1000 == 0) for (int f = 0; f < 512; f++) { int c = atomic_load(&counts[f]); if (c) VLOG("guest trace: shader modules after %d: kind 0x%x x %d", m, f, c); }
    const char *dir = getenv("DM_VK_GUEST_SPV_DUMP");
    if (dir && *dir && frag && (fragdepth || atomic_fetch_add(&other, 1) < 40)) {
        int k = atomic_fetch_add(&dumped, 1);
        if (k < 300) {
            if (!k) mkdir(dir, 0777);
            char path[512]; snprintf(path, sizeof path, "%s/%04d-%03x.spv", dir, k, flags);
            FILE *f = fopen(path, "wb");
            if (f) { fwrite(w, 4, n, f); fclose(f); if (!k) VLOG("guest trace: shader modules written to %s", dir); }
            else if (!k) VRED("guest trace: cannot write %s", path);
        }
    }
}
