// SPDX-License-Identifier: MPL-2.0
// Copyright © 2024 Strato Team and Contributors (https://github.com/strato-emu/)

#include <algorithm>
#include <cstring>
#include <memory>
#include <optional>
#include <dynarmic/interface/exclusive_monitor.h>
#include <nce.h>
#include <common/settings.h>
#include <common/signal.h>
#include <common/trace.h>
#include <kernel/svc.h>
#include <kernel/types/KProcess.h>
#include <kernel/types/KThread.h>
#include "jit32.h"

namespace skyline::jit {
    namespace {
        /**
         * @brief The exclusive monitor shared by all JIT cores, Strato only ever runs a single guest process at a time so a single monitor serves every session
         */
        Dynarmic::ExclusiveMonitor &GetExclusiveMonitor() {
            static Dynarmic::ExclusiveMonitor monitor{constant::CoreCount};
            return monitor;
        }

        constexpr Dynarmic::HaltReason HaltReasonStop{Dynarmic::HaltReason::UserDefined1}; //!< HaltExecution was called from another thread (thread kill)
        constexpr Dynarmic::HaltReason HaltReasonExit{Dynarmic::HaltReason::UserDefined2}; //!< An SVC requested the thread or process to exit
        constexpr Dynarmic::HaltReason HaltReasonFatal{Dynarmic::HaltReason::UserDefined3}; //!< A fatal error occurred inside a callback (exception, fallback, invalid state)
    }

    Jit32::Jit32(const DeviceState &state, kernel::type::KThread &thread) : state(state), thread(thread), coprocessor(std::make_shared<Coprocessor15>(thread.coreId)) {
        // The guest TLS pointer is handed out by the kernel as a slot in the process's TLS region, expose it through the CP15 thread pointer registers
        auto tlsPointer{static_cast<u32>(reinterpret_cast<uintptr_t>(thread.ctx.tpidrroEl0))};
        coprocessor->tpidrurw = tlsPointer;
        coprocessor->tpidruro = tlsPointer;

        GetExclusiveMonitor().Clear();

        Dynarmic::A32::UserConfig config{};
        config.callbacks = this;
        config.processor_id = thread.coreId;
        config.global_monitor = &GetExclusiveMonitor();
        config.coprocessors[15] = coprocessor;
        config.arch_version = Dynarmic::A32::ArchVersion::v8;
        // Cycle counting drives the tick budget that bounds each Run() call, without it execution would never yield back to the scheduler
        config.enable_cycle_counting = true;
        // Halts raised by the memory callbacks (invalid accesses) must be observed promptly rather than at the end of a block
        config.check_halt_on_memory_access = true;

        jit = std::make_unique<Dynarmic::A32::Jit>(config);
    }

    void Jit32::HaltExecution() {
        stopRequested = true;
        jit->HaltExecution(HaltReasonStop);
    }

    void Jit32::RunThread() {
        auto &regs{jit->Regs()};
        u32 entry{static_cast<u32>(reinterpret_cast<uintptr_t>(thread.entry))};
        regs[0] = static_cast<u32>(thread.entryArgument);
        regs[1] = static_cast<u32>(thread.handle); //!< The thread handle is passed in the second register, NCA applications require this (mirrors the NCE entry state)
        regs[13] = static_cast<u32>(reinterpret_cast<uintptr_t>(thread.stackTop));
        regs[14] = entry; //!< The link register points back at the entry point, mirroring the NCE entry state
        regs[15] = entry & ~1U;
        // User mode with all other CPSR bits clear, the Thumb bit is taken from the entry address as on hardware
        jit->SetCpsr(0x10 | ((entry & 1) ? 0x20 : 0));

        while (!exitRequested) {
            ticksRemaining = TimesliceTicks;
            auto halt{jit->Run()};

            if (Dynarmic::Has(halt, HaltReasonStop) || stopRequested) {
                // The thread was killed from another thread, leave without touching the process
                exitRequested = true;
            } else if (Dynarmic::Has(halt, HaltReasonExit)) {
                // An SVC requested the thread (or process) to exit, the flags were set by HandleSvc
                exitRequested = true;
            } else if (Dynarmic::Has(halt, Dynarmic::HaltReason::MemoryAbort) || Dynarmic::Has(halt, HaltReasonFatal)) {
                LOGE("JIT32 execution hit a fatal error, killing the process");
                killProcessOnExit = true;
                exitRequested = true;
            } else if (Dynarmic::Has(halt, Dynarmic::HaltReason::CacheInvalidation)) {
                jit->ClearCache();
            } else if (kernel::Scheduler::YieldPending) {
                // The tick budget ran out while a yield was pending, rotate this thread out cooperatively
                state.scheduler->Rotate(false);
                kernel::Scheduler::YieldPending = false;
                state.scheduler->WaitSchedule();
            }
        }

        if (killProcessOnExit && thread.id) {
            signal::BlockSignal({SIGINT});
            state.process->Kill(false);
        }
    }

    u8 *Jit32::ValidateAccess(u32 address, size_t size) {
        if (*state.settings->enableJit32FastMemoryAccess)
            // Fast path: guest addresses are host addresses, trust the pointer without a chunk lookup. An invalid access faults the host instead of being reported cleanly, this is an opt-in hack
            return reinterpret_cast<u8 *>(address);
        auto chunk{state.process->memory.GetChunk(reinterpret_cast<u8 *>(address))};
        if (!chunk || chunk->second.state == memory::states::Unmapped)
            return nullptr;
        if (static_cast<size_t>(reinterpret_cast<u8 *>(address) - chunk->first) + size > chunk->second.size)
            return nullptr;
        // Guest addresses are host addresses in Strato's memory model, a validated guest pointer can be used directly
        return reinterpret_cast<u8 *>(address);
    }

    void Jit32::HandleInvalidAccess(u32 address) {
        LOGE("JIT32 accessed unmapped guest memory at 0x{:X}", address);
        jit->HaltExecution(Dynarmic::HaltReason::MemoryAbort);
    }

    std::optional<u32> Jit32::MemoryReadCode(u32 vaddr) {
        auto *host{ValidateAccess(vaddr, sizeof(u32))};
        if (!host)
            return std::nullopt; // Returning no code raises a NoExecute fault in the guest, handled by ExceptionRaised
        u32 value;
        std::memcpy(&value, host, sizeof(value));
        return value;
    }

    u8 Jit32::MemoryRead8(u32 vaddr) {
        auto *host{ValidateAccess(vaddr, sizeof(u8))};
        if (!host) {
            HandleInvalidAccess(vaddr);
            return 0;
        }
        return *host;
    }

    u16 Jit32::MemoryRead16(u32 vaddr) {
        auto *host{ValidateAccess(vaddr, sizeof(u16))};
        if (!host) {
            HandleInvalidAccess(vaddr);
            return 0;
        }
        u16 value;
        std::memcpy(&value, host, sizeof(value));
        return value;
    }

    u32 Jit32::MemoryRead32(u32 vaddr) {
        auto *host{ValidateAccess(vaddr, sizeof(u32))};
        if (!host) {
            HandleInvalidAccess(vaddr);
            return 0;
        }
        u32 value;
        std::memcpy(&value, host, sizeof(value));
        return value;
    }

    u64 Jit32::MemoryRead64(u32 vaddr) {
        auto *host{ValidateAccess(vaddr, sizeof(u64))};
        if (!host) {
            HandleInvalidAccess(vaddr);
            return 0;
        }
        u64 value;
        std::memcpy(&value, host, sizeof(value));
        return value;
    }

    void Jit32::MemoryWrite8(u32 vaddr, u8 value) {
        auto *host{ValidateAccess(vaddr, sizeof(value))};
        if (!host) {
            HandleInvalidAccess(vaddr);
            return;
        }
        *host = value;
        jit->InvalidateCacheRange(vaddr, sizeof(value));
    }

    void Jit32::MemoryWrite16(u32 vaddr, u16 value) {
        auto *host{ValidateAccess(vaddr, sizeof(value))};
        if (!host) {
            HandleInvalidAccess(vaddr);
            return;
        }
        std::memcpy(host, &value, sizeof(value));
        jit->InvalidateCacheRange(vaddr, sizeof(value));
    }

    void Jit32::MemoryWrite32(u32 vaddr, u32 value) {
        auto *host{ValidateAccess(vaddr, sizeof(value))};
        if (!host) {
            HandleInvalidAccess(vaddr);
            return;
        }
        std::memcpy(host, &value, sizeof(value));
        jit->InvalidateCacheRange(vaddr, sizeof(value));
    }

    void Jit32::MemoryWrite64(u32 vaddr, u64 value) {
        auto *host{ValidateAccess(vaddr, sizeof(value))};
        if (!host) {
            HandleInvalidAccess(vaddr);
            return;
        }
        std::memcpy(host, &value, sizeof(value));
        jit->InvalidateCacheRange(vaddr, sizeof(value));
    }

    bool Jit32::MemoryWriteExclusive8(u32 vaddr, u8 value, u8 valueExpected) {
        return GetExclusiveMonitor().DoExclusiveOperation<u8>(thread.coreId, vaddr, [&](u8 saved) {
            if (saved != valueExpected)
                return false;
            MemoryWrite8(vaddr, value);
            return true;
        });
    }

    bool Jit32::MemoryWriteExclusive16(u32 vaddr, u16 value, u16 valueExpected) {
        return GetExclusiveMonitor().DoExclusiveOperation<u16>(thread.coreId, vaddr, [&](u16 saved) {
            if (saved != valueExpected)
                return false;
            MemoryWrite16(vaddr, value);
            return true;
        });
    }

    bool Jit32::MemoryWriteExclusive32(u32 vaddr, u32 value, u32 valueExpected) {
        return GetExclusiveMonitor().DoExclusiveOperation<u32>(thread.coreId, vaddr, [&](u32 saved) {
            if (saved != valueExpected)
                return false;
            MemoryWrite32(vaddr, value);
            return true;
        });
    }

    bool Jit32::MemoryWriteExclusive64(u32 vaddr, u64 value, u64 valueExpected) {
        return GetExclusiveMonitor().DoExclusiveOperation<u64>(thread.coreId, vaddr, [&](u64 saved) {
            if (saved != valueExpected)
                return false;
            MemoryWrite64(vaddr, value);
            return true;
        });
    }

    void Jit32::InterpreterFallback(u32 pc, size_t numInstructions) {
        LOGE("JIT32 cannot execute the instruction at 0x{:X}, no interpreter fallback is available", pc);
        jit->HaltExecution(HaltReasonFatal);
    }

    void Jit32::ExceptionRaised(u32 pc, Dynarmic::A32::Exception exception) {
        LOGE("JIT32 raised an exception at 0x{:X}: {}", pc, static_cast<u32>(exception));
        jit->HaltExecution(HaltReasonFatal);
    }

    void Jit32::AddTicks(u64 ticks) {
        ticksRemaining -= std::min(ticksRemaining, ticks);
    }

    u64 Jit32::GetTicksRemaining() {
        return ticksRemaining;
    }

    void Jit32::CallSVC(u32 swi) {
        HandleSvc(swi);
    }

    void Jit32::HandleSvc(u32 svcId) {
        inSvc = true;
        if (svcId >= kernel::svc::SvcTable.size()) {
            LOGE("JIT32 called an out-of-range SVC: 0x{:X}", svcId);
            killProcessOnExit = true;
            exitRequested = true;
            jit->HaltExecution(HaltReasonFatal);
            inSvc = false;
            return;
        }

        auto svc{kernel::svc::SvcTable[svcId]};
        if (!svc) {
            LOGE("JIT32 called an unimplemented SVC: 0x{:X}", svcId);
            killProcessOnExit = true;
            exitRequested = true;
            jit->HaltExecution(HaltReasonFatal);
            inSvc = false;
            return;
        }

        // Marshal the first six argument registers into the backend-neutral SVC context and write the results back afterwards
        auto &regs{jit->Regs()};
        kernel::svc::SvcContext svcContext{};
        svcContext.regs = {regs[0], regs[1], regs[2], regs[3], regs[4], regs[5]};

        try {
            TRACE_EVENT("kernel", perfetto::StaticString{svc.name});
            (svc.function)(state, svcContext);
        } catch (const nce::NCE::ExitException &e) {
            // ExitThread/ExitProcess SVCs unwind with this exception in the NCE backend, translate it into the exit flags here
            if (e.killAllThreads)
                killProcessOnExit = true;
            exitRequested = true;
            jit->HaltExecution(HaltReasonExit);
        } catch (const signal::SignalException &e) {
            if (e.signal != SIGINT) {
                LOGE("{} (SVC: {})", e.what(), svc.name);
                killProcessOnExit = true;
            }
            exitRequested = true;
            jit->HaltExecution(HaltReasonExit);
        } catch (const std::exception &e) {
            LOGE("{} (SVC: {})", e.what(), svc.name);
            killProcessOnExit = true;
            exitRequested = true;
            jit->HaltExecution(HaltReasonFatal);
        }

        for (size_t i{}; i < svcContext.regs.size(); i++)
            regs[i] = static_cast<u32>(svcContext.regs[i]);

        // Mirror the NCE SVC handler: act on a yield that was pended while the SVC ran
        if (!exitRequested) {
            while (kernel::Scheduler::YieldPending) {
                state.scheduler->Rotate(false);
                kernel::Scheduler::YieldPending = false;
                state.scheduler->WaitSchedule();
            }
        }

        inSvc = false;
    }
}
