// SPDX-License-Identifier: MPL-2.0
// Copyright © 2021 Skyline Team and Contributors (https://github.com/skyline-emu/)

#pragma once

#include "texture/texture.h"

namespace skyline::gpu {
    /**
     * @brief The Texture Manager is responsible for maintaining a global view of textures being mapped from the guest to the host, any lookups and creation of host texture from equivalent guest textures alongside reconciliation of any overlaps with existing textures
     */
    class TextureManager {
      private:
        /**
         * @brief A single contiguous mapping of a texture in the CPU address space
         */
        struct TextureMapping : span<u8> {
            std::shared_ptr<Texture> texture;
            GuestTexture::Mappings::iterator iterator; //!< An iterator to the mapping in the texture's GuestTexture corresponding to this mapping

            template<typename... Args>
            TextureMapping(std::shared_ptr<Texture> texture, GuestTexture::Mappings::iterator iterator, Args &&... args)
                : span<u8>(std::forward<Args>(args)...),
                  texture(std::move(texture)),
                  iterator(iterator) {}
        };

        GPU &gpu;
        std::vector<TextureMapping> textures; //!< A sorted vector of all texture mappings

        /**
         * @brief Evicts textures that nothing outside the manager references until the cache is within the configured size limit
         * @note Eviction is skipped entirely when no limit is configured, in aggressive mode the cache is trimmed to 75% of the limit
         */
        void EvictTexturesToLimit();

        /**
         * @brief Determines the scaled host dimensions for a surface under the render resolution setting
         * @return The scaled dimensions, or empty dimensions if the texture should not be scaled
         * @note With resolution scale V1 only single-level 2D colour render targets are eligible, V2 additionally covers depth render targets, sampled textures, mipmapped surfaces and 3D textures
         */
        texture::Dimensions GetScaledDimensions(const GuestTexture &guestTexture, bool isRenderTarget, bool isSampledTexture);

      public:
        TextureManager(GPU &gpu);

        /**
         * @return A pre-existing or newly created Texture object which matches the specified criteria
         * @param isRenderTarget If the texture is being fetched as a render target, render targets are eligible for resolution scaling and only on the creation path, matched textures are always returned as-is
         * @param isSampledTexture If the texture is being fetched for sampling, sampled textures are only eligible for resolution scaling with V2 enabled
         * @note The texture manager **must** be locked prior to calling this
         */
        std::shared_ptr<TextureView> FindOrCreate(const GuestTexture &guestTexture, ContextTag tag = {}, bool isRenderTarget = false, bool isSampledTexture = false);
    };
}
