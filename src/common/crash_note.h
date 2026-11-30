// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <array>

namespace Common {

/// What the calling thread is doing, for the line a host crash writes: set around calls whose
/// stack does not say what they were given, such as a driver compiling a pipeline. Empty when
/// nothing is noted. Written with snprintf, so it is always terminated.
inline thread_local std::array<char, 192> crash_note{};

/// Clears the calling thread's note when it goes out of scope, an exception included.
class CrashNoteScope {
public:
    CrashNoteScope() = default;
    ~CrashNoteScope() {
        crash_note[0] = '\0';
    }
    CrashNoteScope(const CrashNoteScope&) = delete;
    CrashNoteScope& operator=(const CrashNoteScope&) = delete;
};

} // namespace Common
