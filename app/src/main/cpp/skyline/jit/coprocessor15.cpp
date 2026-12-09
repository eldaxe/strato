// SPDX-License-Identifier: MPL-2.0
// Copyright © 2024 Strato Team and Contributors (https://github.com/strato-emu/)

#include "coprocessor15.h"

namespace skyline::jit {
    Coprocessor15::Coprocessor15(size_t processorId) : processorId(processorId) {}

    u64 Coprocessor15::NoopCallback(void *, u32, u32) {
        return 0;
    }

    u64 Coprocessor15::ReadMidrCallback(void *, u32, u32) {
        // The main ID register of the Cortex-A57, the CPU whose system registers the guest expects to observe
        return 0x410FD034;
    }

    u64 Coprocessor15::ReadCtrCallback(void *, u32, u32) {
        // The cache type register of the Cortex-A57: 4-byte I-cache/D-cache line lengths with the format field set
        return 0x80038003;
    }

    u64 Coprocessor15::ReadMpidrCallback(void *userArg, u32, u32) {
        auto *coprocessor{static_cast<Coprocessor15 *>(userArg)};
        // Multiprocessor affinity register: U (uniprocessor) bit clear with the affinity levels encoding the processor ID in Aff0
        return 0x80000000ULL | static_cast<u64>(coprocessor->processorId);
    }

    std::optional<Dynarmic::A32::Coprocessor::Callback> Coprocessor15::CompileInternalOperation(bool, unsigned, CoprocReg, CoprocReg, CoprocReg, unsigned) {
        // CDP operations on CP15 do not exist in userland code, treat any that appear as a no-op rather than faulting
        return Callback{&NoopCallback, this};
    }

    Dynarmic::A32::Coprocessor::CallbackOrAccessOneWord Coprocessor15::CompileSendOneWord(bool, unsigned, CoprocReg CRn, CoprocReg CRm, unsigned opc2) {
        if (CRn == CoprocReg::C13 && CRm == CoprocReg::C0) {
            // Thread pointer registers, these are plain storage that the JIT can access directly without a callback
            if (opc2 == 2)
                return &tpidrurw;
            else if (opc2 == 4)
                return &tpidrprw;
            // opc2 == 3 is TPIDRURO which is read-only, writes to it fault on hardware so no access is provided for it
        } else if (CRn == CoprocReg::C7 || CRn == CoprocReg::C8) {
            // Cache maintenance (c7) and TLB maintenance (c8) operations are no-ops, the JIT invalidates its own code cache
            return Callback{&NoopCallback, this};
        }

        return std::monostate{};
    }

    Dynarmic::A32::Coprocessor::CallbackOrAccessTwoWords Coprocessor15::CompileSendTwoWords(bool, unsigned, CoprocReg) {
        return std::monostate{};
    }

    Dynarmic::A32::Coprocessor::CallbackOrAccessOneWord Coprocessor15::CompileGetOneWord(bool, unsigned, CoprocReg CRn, CoprocReg CRm, unsigned opc2) {
        if (CRn == CoprocReg::C13 && CRm == CoprocReg::C0) {
            if (opc2 == 2)
                return &tpidrurw;
            else if (opc2 == 3)
                return &tpidruro;
            else if (opc2 == 4)
                return &tpidrprw;
        } else if (CRn == CoprocReg::C0 && CRm == CoprocReg::C0) {
            if (opc2 == 0)
                return Callback{&ReadMidrCallback, this};
            else if (opc2 == 1)
                return Callback{&ReadCtrCallback, this};
            else if (opc2 == 5)
                return Callback{&ReadMpidrCallback, this};
        }

        return CallbackOrAccessOneWord{std::monostate{}};
    }

    Dynarmic::A32::Coprocessor::CallbackOrAccessTwoWords Coprocessor15::CompileGetTwoWords(bool, unsigned, CoprocReg) {
        return CallbackOrAccessTwoWords{std::monostate{}};
    }

    std::optional<Dynarmic::A32::Coprocessor::Callback> Coprocessor15::CompileLoadWords(bool, bool, CoprocReg, std::optional<std::uint8_t>) {
        return std::nullopt;
    }

    std::optional<Dynarmic::A32::Coprocessor::Callback> Coprocessor15::CompileStoreWords(bool, bool, CoprocReg, std::optional<std::uint8_t>) {
        return std::nullopt;
    }
}
