// SPDX-License-Identifier: MPL-2.0
// Copyright © 2024 Strato Team and Contributors (https://github.com/strato-emu/)

#pragma once

#include <atomic>
#include <optional>
#include <dynarmic/interface/A32/a32.h>
#include <dynarmic/interface/A32/config.h>
#include <common.h>
#include "coprocessor15.h"

namespace skyline::kernel::type {
    class KThread;
}

namespace skyline::jit {
    /**
     * @brief A Dynarmic-based JIT backend for executing 32-bit guest code, 64-bit guests run natively through NCE instead
     * @details Memory is accessed through the UserCallbacks rather than a page table or fastmem region, guest addresses are host
     * addresses in Strato's memory model so a validated guest pointer can be dereferenced directly. This trades raw speed for
     * always being consistent with the kernel's chunk map, mappings can appear and disappear at any point through SVCs.
     * SVCs are dispatched through the same SvcTable as NCE, SvcContext was designed to be usable from both backends.
     */
    class Jit32 : public Dynarmic::A32::UserCallbacks {
      private:
        const DeviceState &state;
        kernel::type::KThread &thread; //!< The guest thread this JIT executes, its entry/argument/stack are used as the initial state
        std::shared_ptr<Coprocessor15> coprocessor;
        std::unique_ptr<Dynarmic::A32::Jit> jit;

        u64 ticksRemaining{}; //!< The tick budget for the current Run() call, refilled by RunThread on every slice
        bool exitRequested{}; //!< The guest thread should exit, set by the ExitThread SVC and by fatal errors
        bool killProcessOnExit{}; //!< The whole process should be killed when RunThread returns, set by the ExitProcess SVC and fatal errors
        std::atomic_bool stopRequested{}; //!< Set by HaltExecution from another thread, the run loop exits when the JIT reports the halt
        std::atomic_bool inSvc{}; //!< If execution is currently inside an SVC handler, a halt then only takes effect once the handler returns to JIT code

        /**
         * @brief Validates a guest memory access against the kernel's chunk map
         * @return The host pointer for the access, or nullptr if the range is not fully contained in a mapped chunk
         */
        u8 *ValidateAccess(u32 address, size_t size);

        /**
         * @brief Handles an access to unmapped guest memory by halting execution as a fatal error
         */
        void HandleInvalidAccess(u32 address);

        /**
         * @brief Dispatches an SVC to the kernel's SVC table with the JIT's registers marshalled into an SvcContext
         * @note This never throws, all exceptions from the handler are translated into the exit flags so nothing unwinds through JIT-compiled code
         */
        void HandleSvc(u32 svcId);

      public:
        static constexpr u64 TimesliceTicks{100000}; //!< The amount of ticks a single Run() call may execute before the scheduler is consulted again

        Jit32(const DeviceState &state, kernel::type::KThread &thread);

        /**
         * @brief Executes the guest thread until it exits, is killed or hits a fatal error
         * @note When this returns the calling KThread should leave through its standard exit path, killing the process first if that was requested
         */
        void RunThread();

        /**
         * @brief Requests the JIT to stop executing at the next block boundary, used by KThread::Kill as signals cannot safely interrupt compiled code
         */
        void HaltExecution();

        // Dynarmic::A32::UserCallbacks

        std::optional<u32> MemoryReadCode(u32 vaddr) override;

        u8 MemoryRead8(u32 vaddr) override;

        u16 MemoryRead16(u32 vaddr) override;

        u32 MemoryRead32(u32 vaddr) override;

        u64 MemoryRead64(u32 vaddr) override;

        void MemoryWrite8(u32 vaddr, u8 value) override;

        void MemoryWrite16(u32 vaddr, u16 value) override;

        void MemoryWrite32(u32 vaddr, u32 value) override;

        void MemoryWrite64(u32 vaddr, u64 value) override;

        bool MemoryWriteExclusive8(u32 vaddr, u8 value, u8 valueExpected) override;

        bool MemoryWriteExclusive16(u32 vaddr, u16 value, u16 valueExpected) override;

        bool MemoryWriteExclusive32(u32 vaddr, u32 value, u32 valueExpected) override;

        bool MemoryWriteExclusive64(u32 vaddr, u64 value, u64 valueExpected) override;

        void InterpreterFallback(u32 pc, size_t numInstructions) override;

        void CallSVC(u32 swi) override;

        void ExceptionRaised(u32 pc, Dynarmic::A32::Exception exception) override;

        void AddTicks(u64 ticks) override;

        u64 GetTicksRemaining() override;
    };
}
