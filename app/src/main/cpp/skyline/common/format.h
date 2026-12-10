// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright © 2023 Strato Team and Contributors (https://github.com/strato-emu/)

#pragma once

#include <bitset>
#include <optional>
#include <fmt/format.h>
#include "base.h"
#include "result.h"  // the complete Result: its formatter below reads .raw, a forward declaration is not enough

// Forward declarations of the enums that get explicit formatters below: naming them here, in the header every
// formatting path includes first, means their specializations are declared before any use in every translation
// unit. With fmt 12 the constrained generic enum formatter below is not picked up for these types in every unit
// (the build fails with type_is_unformattable_for where they are formatted), so they are spelled out.
namespace skyline::language {
    enum class SystemLanguage : u32;
    enum class ApplicationLanguage : u32;
}

namespace skyline::loader {
    enum class LoaderResult : int8_t;
}

namespace fmt {
    /**
     * @brief A std::bitset formatter for {fmt}
     */
    template<size_t N>
    struct formatter<std::bitset<N>> : formatter<std::string> {
        template<typename FormatContext>
        constexpr auto format(const std::bitset<N> &s, FormatContext &ctx) const {
            return formatter<std::string>::format(s.to_string(), ctx);
        }
    };

    template<class T> requires std::is_enum_v<T>
    struct formatter<T> : formatter<std::underlying_type_t<T>> {
        template<typename FormatContext>
        constexpr auto format(T s, FormatContext &ctx) const {
            return formatter<std::underlying_type_t<T >>::format(static_cast<std::underlying_type_t<T>>(s), ctx);
        }
    };

    /**
     * @brief Explicit formatters for the enums forward-declared above, formatted as their underlying value
     * exactly like the generic enum formatter does
     */
    template<>
    struct formatter<skyline::language::SystemLanguage> : formatter<skyline::u32> {
        template<typename FormatContext>
        constexpr auto format(const skyline::language::SystemLanguage &s, FormatContext &ctx) const {
            return formatter<skyline::u32>::format(static_cast<skyline::u32>(s), ctx);
        }
    };

    template<>
    struct formatter<skyline::language::ApplicationLanguage> : formatter<skyline::u32> {
        template<typename FormatContext>
        constexpr auto format(const skyline::language::ApplicationLanguage &s, FormatContext &ctx) const {
            return formatter<skyline::u32>::format(static_cast<skyline::u32>(s), ctx);
        }
    };

    template<>
    struct formatter<skyline::loader::LoaderResult> : formatter<int8_t> {
        template<typename FormatContext>
        constexpr auto format(const skyline::loader::LoaderResult &s, FormatContext &ctx) const {
            return formatter<int8_t>::format(static_cast<int8_t>(s), ctx);
        }
    };

    /**
     * @brief Formatter for the Result union, formatted as its raw value: fmt 12 no longer formats a union
     * through a conversion operator, and it is passed bare to format calls across the tree (with {:X} in
     * KProcess.cpp). memory::Permission keeps its own RWX formatter in kernel/memory.h -- do not add another
     * specialization here, every unit including kernel/memory.h would redefine it.
     */
    template<>
    struct formatter<skyline::Result> : formatter<skyline::u32> {
        template<typename FormatContext>
        constexpr auto format(const skyline::Result &s, FormatContext &ctx) const {
            return formatter<skyline::u32>::format(s.raw, ctx);
        }
    };

}
