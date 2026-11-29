// SPDX-FileCopyrightText: Copyright 2021 yuzu Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "common/common_types.h"
#include "shader_recompiler/frontend/maxwell/opcodes.h"

namespace Shader::Maxwell {

[[nodiscard]] Opcode Decode(u64 insn);

/// Whether the word is an instruction Decode knows: it answers NOP for one that is not.
[[nodiscard]] bool IsInstruction(u64 insn) noexcept;

} // namespace Shader::Maxwell
