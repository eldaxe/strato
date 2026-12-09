// SPDX-License-Identifier: MPL-2.0
// Copyright © 2021 Skyline Team and Contributors (https://github.com/skyline-emu/)

#include <cmath>
#include <common/settings.h>
#include <common/trace.h>
#include <gpu.h>
#include "texture_manager.h"

namespace skyline::gpu {
    TextureManager::TextureManager(GPU &gpu) : gpu(gpu) {}

    texture::Dimensions TextureManager::GetScaledDimensions(const GuestTexture &guestTexture, bool isRenderTarget, bool isSampledTexture) {
        u32 cap{*gpu.state.settings->renderResolution};
        if (!cap || guestTexture.dimensions.height <= cap)
            return {};

        bool v2{*gpu.state.settings->enableResolutionScaleV2};
        if (!v2) {
            // V1: only single-level 2D colour render targets are scaled, mipmapped/3D/depth/sampled surfaces always keep their native size
            if (!isRenderTarget || guestTexture.mipLevelCount != 1 || guestTexture.viewMipBase != 0 || guestTexture.GetImageType() != vk::ImageType::e2D ||
                !(guestTexture.aspect & vk::ImageAspectFlagBits::eColor))
                return {};
        } else {
            // V2: render targets and sampled textures are eligible, including depth surfaces, mipmapped surfaces and 3D textures
            // Surfaces with a mip view base are still excluded as their levels cannot be blitted through the shadow image reliably, as are surfaces with aspects other than colour/depth/stencil
            if ((!isRenderTarget && !isSampledTexture) || guestTexture.viewMipBase != 0 ||
                (guestTexture.GetImageType() != vk::ImageType::e2D && guestTexture.GetImageType() != vk::ImageType::e3D) ||
                (guestTexture.aspect & ~(vk::ImageAspectFlagBits::eColor | vk::ImageAspectFlagBits::eDepth | vk::ImageAspectFlagBits::eStencil)) ||
                !(guestTexture.aspect & (vk::ImageAspectFlagBits::eColor | vk::ImageAspectFlagBits::eDepth)))
                return {};
        }

        float scale{static_cast<float>(cap) / static_cast<float>(guestTexture.dimensions.height)};
        return texture::Dimensions{
            std::max(1U, static_cast<u32>(std::round(guestTexture.dimensions.width * scale))),
            cap, // The height is the capped dimension itself, using it directly avoids floating point truncation shrinking it by a pixel
            std::max(1U, static_cast<u32>(std::round(guestTexture.dimensions.depth * scale))),
        };
    }

    std::shared_ptr<TextureView> TextureManager::FindOrCreate(const GuestTexture &guestTexture, ContextTag tag, bool isRenderTarget, bool isSampledTexture) {
        TRACE_EVENT("gpu", "TextureManager::FindOrCreate");

        auto guestMapping{guestTexture.mappings.front()};

        /*
         * Iterate over all textures that overlap with the first mapping of the guest texture and compare the mappings:
         * 1) All mappings match up perfectly, we check that the rest of the supplied mappings correspond to mappings in the texture
         * 1.1) If they match as well, we check for format/dimensions/tiling config matching the texture and return or move onto (3)
         * 2) Only a contiguous range of mappings match, we check for if the overlap is meaningful with layout math, it can go two ways:
         * 2.1) If there is a meaningful overlap, we check for format/dimensions/tiling config compatibility and return or move onto (3)
         * 2.2) If there isn't, we move onto (3)
         * 3) If there's another overlap we go back to (1) with it else we go to (4)
         * 4) We check all the overlapping texture for if they're in the texture pool:
         * 4.1) If they are, we do nothing to them
         * 4.2) If they aren't, we delete them from the map
         * 5) Create a new texture and insert it in the map then return it
         */

        std::shared_ptr<Texture> match{};
        boost::container::small_vector<std::shared_ptr<Texture>, 4> matches{};
        boost::container::small_vector<std::shared_ptr<Texture>, 4> overlaps{}; //!< All distinct textures that overlap the guest texture, used for eviction when a new texture is created
        auto mappingEnd{std::upper_bound(textures.begin(), textures.end(), guestMapping, [guestMapping](const auto &value, const auto &element) {
            return guestMapping.end() < element.end();
        })}, hostMapping{std::lower_bound(mappingEnd, textures.end(), guestMapping, [guestMapping](const auto &value, const auto &element) {
            return guestMapping.begin() < element.end();
        })};

        std::shared_ptr<Texture> fullMatch{};
        std::shared_ptr<Texture> layerMipMatch{};
        u32 matchLevel{};
        u32 matchLayer{};

        while (hostMapping != textures.begin() && (--hostMapping)->end() > guestMapping.begin()) {
            if (std::find(overlaps.begin(), overlaps.end(), hostMapping->texture) == overlaps.end())
                overlaps.push_back(hostMapping->texture);

            auto &hostMappings{hostMapping->texture->guest->mappings};
            if (!hostMapping->contains(guestMapping) || hostMapping->texture->replaced)
                continue;

            // We need to check that all corresponding mappings in the candidate texture and the guest texture match up
            // Only the start of the first matched mapping and the end of the last mapping can not match up as this is the case for views
            auto firstHostMapping{hostMapping->iterator};
            auto lastGuestMapping{guestTexture.mappings.back()};
            auto lastHostMapping{std::find_if(firstHostMapping, hostMappings.end(), [&lastGuestMapping](const span<u8> &it) {
                return lastGuestMapping.begin() > it.begin() && lastGuestMapping.end() > it.end();
            })}; //!< A past-the-end iterator for the last host mapping, the final valid mapping is prior to this iterator
            bool mappingMatch{std::equal(firstHostMapping, lastHostMapping, guestTexture.mappings.begin(), guestTexture.mappings.end(), [](const span<u8> &lhs, const span<u8> &rhs) {
                return lhs.end() == rhs.end(); // We check end() here to implicitly ignore any offset from the first mapping
            })};

            if (firstHostMapping == hostMappings.begin() && firstHostMapping->begin() == guestMapping.begin() && mappingMatch && lastHostMapping == hostMappings.end() && lastGuestMapping.end() == std::prev(lastHostMapping)->end()) {
                // We've gotten a perfect 1:1 match for *all* mappings from the start to end, we just need to check for compatibility aside from this
                auto &matchGuestTexture{*hostMapping->texture->guest};
                if (matchGuestTexture.format->IsCompatible(*guestTexture.format) &&
                    ((((matchGuestTexture.dimensions.width == guestTexture.dimensions.width &&
                        matchGuestTexture.dimensions.height == guestTexture.dimensions.height) || matchGuestTexture.CalculateLayerSize() == guestTexture.CalculateLayerSize()) &&
                        matchGuestTexture.GetViewDepth() <= guestTexture.GetViewDepth())
                        || matchGuestTexture.viewMipBase > 0)
                    && matchGuestTexture.tileConfig == guestTexture.tileConfig) {
                    fullMatch = hostMapping->texture;
                } else {
                    matches.push_back(hostMapping->texture);
                }
            } else {
                auto &matchGuestTexture{*hostMapping->texture->guest};
                if (matchGuestTexture.format->IsCompatible(*guestTexture.format) && matchGuestTexture.tileConfig == guestTexture.tileConfig &&
                        (!layerMipMatch || (matchGuestTexture.GetViewLayerCount() >= layerMipMatch->guest->GetViewLayerCount() && matchGuestTexture.mipLevelCount >= layerMipMatch->guest->mipLevelCount))) {
                    size_t memOffset{static_cast<size_t>(guestMapping.data() - hostMapping->texture->guest->mappings.front().data())};
                    size_t layerMemOffset{};
                    bool matched{};
                    for (u32 layer{}; layer < hostMapping->texture->layerCount; layer++) {
                        u32 level{};
                        size_t levelMemOffset{};

                        for (auto &mipLevel : hostMapping->texture->mipLayouts) {
                            if (layerMemOffset + levelMemOffset == memOffset) {
                                if (mipLevel.blockLinearSize == guestTexture.CalculateLayerSize()) {
                                    matched = true;
                                    matchLayer = layer;
                                    matchLevel = level;
                                    break;
                                }
                                level++;
                                levelMemOffset += mipLevel.blockLinearSize;
                            }
                        }

                        if (matched)
                            break;
                        layerMemOffset += matchGuestTexture.GetLayerStride();
                    }

                    if (matched) {
                        if (layerMipMatch)
                            layerMipMatch->replaced = true;

                        if (fullMatch)
                            fullMatch->replaced = true;

                        layerMipMatch = hostMapping->texture;
                    }
                }
            }
         }

        if (layerMipMatch) {
            if (*gpu.state.settings->enableAggressiveGpuEviction)
                EvictTexturesToLimit();
            ContextLock textureLock{tag, *layerMipMatch};
            return layerMipMatch->GetView(guestTexture.viewType, vk::ImageSubresourceRange{
                .aspectMask = guestTexture.aspect,
                .baseMipLevel = guestTexture.viewMipBase + matchLevel,
                .levelCount = guestTexture.viewMipCount,
                .baseArrayLayer = guestTexture.baseArrayLayer + matchLayer,
                .layerCount = guestTexture.GetViewLayerCount(),
            }, guestTexture.format, guestTexture.swizzle);
        } else if (fullMatch) {
            if (*gpu.state.settings->enableAggressiveGpuEviction)
                EvictTexturesToLimit();
            ContextLock textureLock{tag, *fullMatch};
            return fullMatch->GetView(guestTexture.viewType, vk::ImageSubresourceRange{
                .aspectMask = guestTexture.aspect,
                .baseMipLevel = guestTexture.viewMipBase,
                .levelCount = guestTexture.viewMipCount,
                .baseArrayLayer = guestTexture.baseArrayLayer,
                .layerCount = guestTexture.GetViewLayerCount(),
            }, guestTexture.format, guestTexture.swizzle);
        }

        for (auto &texture : matches)
            texture->SynchronizeGuest(false, true);

        // Evict overlapping textures that nothing outside this manager references anymore (the deletion step 4.2 above was never implemented, so textures accumulated for the whole session)
        // Texture destruction is safe here: ~Texture synchronizes any GPU-dirty data back to the guest before freeing the backing
        // This can be turned off in the developer options, which restores the stock behaviour of retaining every texture for the whole session
        for (auto &overlap : overlaps) {
            if (!*gpu.state.settings->enableTextureOverlapEviction)
                break;
            size_t managerRefs{static_cast<size_t>(std::count_if(textures.begin(), textures.end(), [&overlap](const TextureMapping &mapping) { return mapping.texture == overlap; }))};
            size_t matchRefs{static_cast<size_t>(std::count(matches.begin(), matches.end(), overlap))};
            // References are held by: the manager's mappings, `matches`, and the single entry in `overlaps` itself
            if (overlap.use_count() == static_cast<long>(managerRefs + matchRefs + 1))
                textures.erase(std::remove_if(textures.begin(), textures.end(), [&overlap](const TextureMapping &mapping) { return mapping.texture == overlap; }), textures.end());
        }

        // Create a texture as we cannot find one that matches, applying resolution scaling if this is an eligible render target
        auto texture{std::make_shared<Texture>(gpu, guestTexture, GetScaledDimensions(guestTexture, isRenderTarget, isSampledTexture))};
        texture->SetupGuestMappings();
        texture->TransitionLayout(vk::ImageLayout::eGeneral);
        auto it{texture->guest->mappings.begin()};
        // Recompute the insertion point as the eviction above may have erased entries and invalidated `mappingEnd`
        mappingEnd = std::upper_bound(textures.begin(), textures.end(), guestMapping, [guestMapping](const auto &value, const auto &element) {
            return guestMapping.end() < element.end();
        });
        textures.emplace(mappingEnd, TextureMapping{texture, it, guestMapping});
        while ((++it) != texture->guest->mappings.end()) {
            guestMapping = *it;
            auto mapping{std::upper_bound(textures.begin(), textures.end(), guestMapping)};
            // TODO: Delete overlapping textures that aren't in texture pool
            textures.emplace(mapping, TextureMapping{texture, it, guestMapping});
        }

        EvictTexturesToLimit();

        return texture->GetView(guestTexture.viewType, vk::ImageSubresourceRange{
            .aspectMask = guestTexture.aspect,
            .baseMipLevel = guestTexture.viewMipBase,
            .levelCount = guestTexture.viewMipCount,
            .baseArrayLayer = guestTexture.baseArrayLayer,
            .layerCount = guestTexture.GetViewLayerCount(),
        }, guestTexture.format, guestTexture.swizzle);
    }

    void TextureManager::EvictTexturesToLimit() {
        u32 limitMb{*gpu.state.settings->gpuCacheLimit};
        if (!limitMb)
            return;

        size_t limit{static_cast<size_t>(limitMb) << 20};
        // Trim to 75% of the limit in aggressive mode so eviction doesn't run again for every following texture
        size_t target{*gpu.state.settings->enableAggressiveGpuEviction ? (limit * 3) / 4 : limit};

        // Account each texture once as a single texture can back several mappings in the vector, raw pointers are used so the accounting itself doesn't keep any texture alive
        size_t total{};
        std::vector<Texture *> counted;
        for (auto &mapping : textures) {
            if (std::find(counted.begin(), counted.end(), mapping.texture.get()) == counted.end()) {
                counted.push_back(mapping.texture.get());
                if (mapping.texture->guest)
                    total += mapping.texture->guest->GetSize();
            }
        }
        if (total <= target)
            return;

        for (Texture *candidate : counted) {
            if (total <= target)
                break;

            auto it{std::find_if(textures.begin(), textures.end(), [candidate](const TextureMapping &mapping) { return mapping.texture.get() == candidate; })};
            if (it == textures.end())
                continue;

            size_t managerRefs{static_cast<size_t>(std::count_if(textures.begin(), textures.end(), [candidate](const TextureMapping &mapping) { return mapping.texture.get() == candidate; }))};
            // Only evict textures that nothing outside the manager references, destroying one is safe as ~Texture syncs any GPU-dirty data back to the guest first
            if (it->texture.use_count() != static_cast<long>(managerRefs))
                continue;

            if (it->texture->guest)
                total -= it->texture->guest->GetSize();
            textures.erase(std::remove_if(textures.begin(), textures.end(), [candidate](const TextureMapping &mapping) { return mapping.texture.get() == candidate; }), textures.end());
        }
    }
}
