// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

// A native crash leaves only Android's tombstone, which a player cannot read: the log just stops.
// The handler here names it in the log first, then hands the signal on to the handler before it
// (Android's, which writes the tombstone and ends the process). It is registered through ART's
// sigaction, so ART's own faults (null checks in Java code) and the handlers registered after it
// (NCE's, Dynarmic's fast memory) see a signal before it does.

#include <array>
#include <atomic>
#include <cstdint>
#include <cstring>
#include <string>

#include <dlfcn.h>
#include <signal.h>
#include <sys/prctl.h>
#include <sys/uio.h>
#include <ucontext.h>
#include <unistd.h>

#include <fmt/format.h>

#include "common/crash_note.h"
#include "common/logging.h"
#include "jni/crash_log.h"

namespace {

constexpr std::array<int, 7> CrashSignals{SIGSEGV, SIGBUS, SIGILL, SIGFPE, SIGABRT, SIGTRAP, SIGSYS};
std::array<struct sigaction, NSIG> g_previous_actions{};

const char* SignalName(int sig) {
    switch (sig) {
    case SIGSEGV:
        return "SIGSEGV";
    case SIGBUS:
        return "SIGBUS";
    case SIGILL:
        return "SIGILL";
    case SIGFPE:
        return "SIGFPE";
    case SIGABRT:
        return "SIGABRT";
    case SIGTRAP:
        return "SIGTRAP";
    case SIGSYS:
        return "SIGSYS";
    default:
        return "a signal";
    }
}

// Return addresses saved on the stack carry a pointer authentication code where the code was
// built for one; XPACLRI takes it off, and is a no-op on a CPU without pointer authentication.
uintptr_t StripPointerAuth(uintptr_t address) {
#if defined(__aarch64__)
    register uintptr_t x30 asm("x30") = address;
    asm("hint #7" : "+r"(x30));
    return x30;
#else
    return address;
#endif
}

struct Registers {
    uintptr_t pc;
    uintptr_t lr;
    uintptr_t sp;
    uintptr_t fp;
};

Registers ReadRegisters(const void* raw_context) {
    const auto& context = static_cast<const ucontext_t*>(raw_context)->uc_mcontext;
#if defined(__aarch64__)
    return {context.pc, StripPointerAuth(context.regs[30]), context.sp, context.regs[29]};
#elif defined(__x86_64__)
    // Only for the host test: x86-64 has no link register.
    return {static_cast<uintptr_t>(context.gregs[REG_RIP]), 0,
            static_cast<uintptr_t>(context.gregs[REG_RSP]),
            static_cast<uintptr_t>(context.gregs[REG_RBP])};
#else
#error "No register layout for this architecture"
#endif
}

// Code as library + offset, with the exported function around it when there is one.
std::string DescribeCode(uintptr_t address) {
    Dl_info info{};
    if (address == 0 || dladdr(reinterpret_cast<void*>(address), &info) == 0 ||
        info.dli_fname == nullptr) {
        return fmt::format("{:#x}", address);
    }
    const char* const slash = std::strrchr(info.dli_fname, '/');
    std::string text = fmt::format("{}+{:#x}", slash != nullptr ? slash + 1 : info.dli_fname,
                                   address - reinterpret_cast<uintptr_t>(info.dli_fbase));
    if (info.dli_sname != nullptr && info.dli_saddr != nullptr) {
        text += fmt::format(" ({}+{:#x})", info.dli_sname,
                            address - reinterpret_cast<uintptr_t>(info.dli_saddr));
    }
    return text;
}

// The return addresses of the frame records above the faulting code. Each record is read with
// process_vm_readv, which fails rather than faults on memory that is not there.
std::string DescribeFrames(uintptr_t frame) {
    std::string frames;
    for (int count = 0; count < 24 && frame != 0 && frame % 16 == 0; ++count) {
        std::array<uintptr_t, 2> record{};
        iovec local{record.data(), sizeof(record)};
        iovec remote{reinterpret_cast<void*>(frame), sizeof(record)};
        if (process_vm_readv(getpid(), &local, 1, &remote, 1, 0) !=
            static_cast<ssize_t>(sizeof(record))) {
            break;
        }
        const uintptr_t return_address = StripPointerAuth(record[1]);
        if (return_address == 0) {
            break;
        }
        frames += frames.empty() ? "" : ", ";
        frames += DescribeCode(return_address);
        if (record[0] <= frame) {
            break;
        }
        frame = record[0];
    }
    return frames.empty() ? std::string{"none found"} : frames;
}

void CrashSignalHandler(int sig, siginfo_t* info, void* raw_context) {
    static std::atomic_flag reported = ATOMIC_FLAG_INIT;
    if (!reported.test_and_set()) {
        // A crash inside the allocator or the log would hang the lines below: the alarm ends the
        // process then.
        alarm(3);
        const Registers registers = ReadRegisters(raw_context);
        std::array<char, 17> thread_name{};
        prctl(PR_GET_NAME, thread_name.data());
        const char* const note = Common::crash_note.data();
        LOG_CRITICAL(Frontend,
                     "Host crash: {} (code {}) at {:#x} on thread {} '{}': pc {}, lr {}, sp "
                     "{:#x}{}{}",
                     SignalName(sig), info->si_code, reinterpret_cast<uintptr_t>(info->si_addr),
                     gettid(), thread_name.data(), DescribeCode(registers.pc),
                     DescribeCode(registers.lr), registers.sp,
                     note[0] != '\0' ? "; the thread was " : "", note);
        LOG_CRITICAL(Frontend, "Host crash: the return addresses above it: {}",
                     DescribeFrames(registers.fp));
        Common::Log::Stop();
        alarm(0);
    }

    const struct sigaction& previous = g_previous_actions[static_cast<size_t>(sig)];
    if ((previous.sa_flags & SA_SIGINFO) != 0 && previous.sa_sigaction != nullptr) {
        previous.sa_sigaction(sig, info, raw_context);
        return;
    }
    if (previous.sa_handler == SIG_IGN) {
        return;
    }
    if (previous.sa_handler != SIG_DFL && previous.sa_handler != nullptr) {
        previous.sa_handler(sig);
        return;
    }
    // The default action: once this returns, a faulting instruction faults again; a signal that
    // was sent (abort, kill) is sent again.
    struct sigaction default_action {};
    default_action.sa_handler = SIG_DFL;
    sigaction(sig, &default_action, nullptr);
    if (info->si_code <= 0) {
        raise(sig);
    }
}

} // Anonymous namespace

void InstallCrashLog() {
    for (const int sig : CrashSignals) {
        struct sigaction action {};
        action.sa_sigaction = &CrashSignalHandler;
        action.sa_flags = SA_SIGINFO | SA_ONSTACK;
        sigemptyset(&action.sa_mask);
        if (sigaction(sig, &action, &g_previous_actions[static_cast<size_t>(sig)]) != 0) {
            LOG_WARNING(Frontend, "Host crash log: {} could not be watched", SignalName(sig));
        }
    }
}
