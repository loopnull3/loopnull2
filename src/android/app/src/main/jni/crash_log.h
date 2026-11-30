// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

/// Writes a native crash (a signal the process dies of) to the log before Android's handler ends
/// the process: the signal, the thread, the code as library + offset, the return addresses above
/// it, and what the thread noted it was doing (Common::crash_note). Call once, after the log has
/// started and before emulation starts.
void InstallCrashLog();
