// SPDX-License-Identifier: MPL-2.0
// Copyright © 2024 Strato Team and Contributors (https://github.com/strato-emu/)

#pragma once

#include <array>
#include <optional>
#include <variant>
#include <common/base.h>
#include <dynarmic/interface/A32/coprocessor.h>

namespace skyline::jit {
    using CoprocReg = Dynarmic::A32::CoprocReg;

    /**
     * @brief A minimal CP15 system coprocessor for 32-bit guests, backed by plain memory where possible
     * @details Horizon userland only relies on a handful of CP15 registers:
     * - The thread pointer registers (TPIDRURW/TPIDRURO/TPIDRPRW, c13) which hold the guest's TLS pointers
     * - The identification registers (MIDR/CTR/MPIDR, c0) which are read for CPU feature detection
     * - Cache and TLB maintenance operations (c7/c8) which are no-ops for a JIT, there is no real cache hierarchy to maintain
     * Everything else raises a coprocessor exception in the guest, mirroring an unimplemented system register
     */
    class Coprocessor15 : public Dynarmic::A32::Coprocessor {
      public:
        u32 tpidrurw{}; //!< The read/write user thread pointer (TPIDRURW), this is the main TLS pointer for the guest thread
        u32 tpidruro{}; //!< The read-only user thread pointer (TPIDRURO), mirrors the TLS pointer handed out by the kernel
        u32 tpidrprw{}; //!< The privileged-only thread pointer (TPIDRPRW), unused by userland but kept writable for completeness

        explicit Coprocessor15(size_t processorId);

        std::optional<Callback> CompileInternalOperation(bool two, unsigned opc1, CoprocReg CRd, CoprocReg CRn, CoprocReg CRm, unsigned opc2) override;

        CallbackOrAccessOneWord CompileSendOneWord(bool two, unsigned opc1, CoprocReg CRn, CoprocReg CRm, unsigned opc2) override;

        CallbackOrAccessTwoWords CompileSendTwoWords(bool two, unsigned opc, CoprocReg CRm) override;

        CallbackOrAccessOneWord CompileGetOneWord(bool two, unsigned opc1, CoprocReg CRn, CoprocReg CRm, unsigned opc2) override;

        CallbackOrAccessTwoWords CompileGetTwoWords(bool two, unsigned opc, CoprocReg CRm) override;

        std::optional<Callback> CompileLoadWords(bool two, bool longTransfer, CoprocReg CRd, std::optional<std::uint8_t> option) override;

        std::optional<Callback> CompileStoreWords(bool two, bool longTransfer, CoprocReg CRd, std::optional<std::uint8_t> option) override;

      private:
        size_t processorId; //!< The ID of the processor this coprocessor belongs to, reported in the MPIDR

        static u64 NoopCallback(void *userArg, u32 arg0, u32 arg1);

        static u64 ReadMidrCallback(void *userArg, u32 arg0, u32 arg1);

        static u64 ReadCtrCallback(void *userArg, u32 arg0, u32 arg1);

        static u64 ReadMpidrCallback(void *userArg, u32 arg0, u32 arg1);
    };
}
