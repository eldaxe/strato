// SPDX-License-Identifier: MPL-2.0
// Copyright © 2020 Skyline Team and Contributors (https://github.com/skyline-emu/)

#pragma once

#include <mutex>
#include "language.h"
#include "logger/logger.h"

namespace skyline {
    /**
     * @brief The Settings class provides a simple interface to access user-defined settings, update values and subscribe callbacks to observe changes.
     */
    class Settings {
        template<typename T>
        class Setting {
            using Callback = std::function<void(const T &)>;
            std::vector<Callback> callbacks; //!< Callbacks to be called when this setting changes
            T value;
            std::mutex valueMutex;
            std::mutex callbackMutex;

            /**
             * @brief Calls all callbacks registered for this setting
             * @note Locking of the setting value must be handled by the caller
             */
            void OnSettingChanged() {
                std::scoped_lock lock{callbackMutex};
                for (const auto &callback : callbacks)
                    callback(value);
            }

          public:
            Setting() = default;

            /**
             * @brief Constructs a setting with an explicit default value, matching the Kotlin-side default so a setting that is read before Update() runs never silently observes a zero-initialized value
             */
            Setting(T initialValue) : value(std::move(initialValue)) {}
            /**
             * @return The underlying setting value
             */
            const T &operator*() {
                std::scoped_lock lock{valueMutex};
                return value;
            }

            /**
             * @brief Sets the underlying setting value, signalling any callbacks if necessary
             */
            void operator=(T newValue) {
                std::scoped_lock lock{valueMutex};
                if (value != newValue) {
                    value = std::move(newValue);
                    OnSettingChanged();
                }
            }

            /**
             * @brief Register a callback to be run when this setting changes
             */
            void AddCallback(Callback callback) {
                std::scoped_lock lock{callbackMutex};
                callbacks.push_back(std::move(callback));
            }
        };

      public:
        // System
        Setting<bool> isDocked{true}; //!< If the emulated Switch should be handheld or docked
        Setting<std::string> usernameValue{"Skyline"}; //!< The user name to be supplied to the guest
        Setting<std::string> profilePictureValue{""}; //!< The profile picture path to be supplied to the guest
        Setting<language::SystemLanguage> systemLanguage{language::SystemLanguage::AmericanEnglish}; //!< The system language
        Setting<region::RegionCode> systemRegion{region::RegionCode::Auto}; //!< The system region
        Setting<bool> isInternetEnabled{false}; //!< If emulator uses internet

        // Display
        Setting<bool> forceTripleBuffering{true}; //!< If the presentation engine should always triple buffer even if the swapchain supports double buffering
        Setting<bool> disableFrameThrottling{false}; //!< Allow the guest to submit frames without any blocking calls
        Setting<u32> presentMode{0}; //!< The Vulkan present mode to request (0: Auto, follows frame throttling, 1: FIFO, 2: FIFO Relaxed, 3: Mailbox, 4: Immediate)
        Setting<u32> renderResolution{0}; //!< The maximum render target height in pixels for the experimental resolution scale, 0 for native (no scaling)
        Setting<bool> enableResolutionScaleV2{false}; //!< If the resolution scale also covers depth surfaces, sampled textures, mipmapped surfaces and 3D textures (V2), rather than only single-level 2D colour render targets (V1)
        Setting<bool> disableShaderCache{false};  //!< Prevents cached shaders from being loaded and disables caching of new shaders

        // GPU
        Setting<std::string> gpuDriver{""}; //!< The label of the GPU driver to use
        Setting<std::string> gpuDriverLibraryName{""}; //!< The name of the GPU driver library to use
        Setting<u32> executorSlotCountScale{6}; //!< Number of GPU executor slots that can be used concurrently
        Setting<u32> executorFlushThreshold{256}; //!< Number of commands that need to accumulate before they're flushed to the GPU
        Setting<u32> shaderCompilationThreads{0}; //!< The amount of threads to compile graphics pipelines with, 0 to derive the count automatically from the host core count
        Setting<bool> useDirectMemoryImport{false}; //!< If buffer emulation should be done by importing guest buffer mappings
        Setting<bool> forceMaxGpuClocks{false}; //!< If the GPU should be forced to run at maximum clocks
        Setting<bool> freeGuestTextureMemory{true}; //!< If guest textrue memory should be freed when the owning texture is GPU dirty
        Setting<u32> gpuCacheLimit{0}; //!< The maximum size of the GPU texture cache in megabytes, 0 for no limit
        Setting<bool> enableAggressiveGpuEviction{false}; //!< If the texture cache should also be trimmed on cache hits and below its limit, trading texture re-creation for lower memory use

        // Hacks
        Setting<bool> enableFastGpuReadbackHack{false}; //!< If the CPU texture readback skipping hack should be used
        Setting<bool> enableFastReadbackWrites{false}; //!< If buffers should be treated as CPU dirty when written with the readback hack
        Setting<bool> disableSubgroupShuffle{false}; //!< If shader subgroup suffle operations should be ignored
        Setting<bool> enableJit32FastMemoryAccess{false}; //!< If the 32-bit JIT should skip validating guest memory accesses against the kernel chunk map, faster but an invalid access faults the host instead of being reported cleanly

        // Audio
        Setting<bool> isAudioOutputDisabled{false}; //!< Disables audio output

        // Debug
        Setting<AsyncLogger::LogLevel> logLevel{AsyncLogger::LogLevel::Info}; //!< The log level
        Setting<bool> validationLayer{false}; //!< If the vulkan validation layer is enabled

        // Developer
        Setting<bool> enableTextureOverlapEviction{false}; //!< If textures that overlap a newly created texture and are no longer referenced outside the texture manager are evicted, this defaults to off as evicting a texture whose GPU cycle is still pending deadlocks the submitting thread (confirmed as the Beach Buggy Racing 2 menu freeze), the stock behaviour of retaining them for the whole session is kept until the eviction is made fence-aware
        Setting<bool> disableUbwc{false}; //!< If all textures are created with a mutable format even on drivers where that is costly, which disables UBWC compression on Adreno GPUs, as a workaround for games with graphical artifacts from UBWC at the cost of bandwidth

        Settings() = default;

        virtual ~Settings() = default;

        /**
         * @brief Updates settings with the given values
         * @note This method is platform-specific and must be overridden
         */
        virtual void Update() = 0;
    };
}
