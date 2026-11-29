// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

// SPDX-FileCopyrightText: Copyright 2023 yuzu Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <functional>
#include <string>
#include <utility>

#include <fmt/format.h>

#include "core/file_sys/vfs/vfs.h"
#include "core/hle/service/filesystem/filesystem.h"

namespace Service::FileSystem {

enum class FileSystemProxyType : u8 {
    Code = 0,
    Rom = 1,
    Logo = 2,
    Control = 3,
    Manual = 4,
    Meta = 5,
    Data = 6,
    Package = 7,
    RegisteredUpdate = 8,
};

struct SizeGetter {
    std::function<u64()> get_free_size;
    std::function<u64()> get_total_size;
    /// What the file system is and what its own size is, for the log. May be empty.
    std::function<std::string()> describe;

    static SizeGetter FromStorageId(const FileSystemController& fsc, FileSys::StorageId id) {
        return {
            [&fsc, id] { return fsc.GetFreeSpaceSize(id); },
            [&fsc, id] { return fsc.GetTotalSpaceSize(id); },
            {},
        };
    }

    /// A save data's space is its own, as on the console: what it was created with or extended
    /// to (size_of), less what its files hold. A game told the whole storage's free space for a
    /// save data of a few hundred MiB can take the pair for no room at all. Where no size is
    /// recorded, or the files hold more than it (nothing here keeps a save data within its
    /// size), the storage's space is answered as before.
    static SizeGetter ForSaveData(const FileSystemController& fsc, FileSys::StorageId id,
                                  FileSys::VirtualDir dir, std::function<u64()> size_of,
                                  std::string what) {
        struct Own {
            u64 size;
            u64 held;
            bool Holds() const {
                return size != 0 && held <= size;
            }
        };
        const auto measure = [dir = std::move(dir), size_of = std::move(size_of)]() -> Own {
            return {size_of ? size_of() : 0,
                    dir != nullptr ? static_cast<u64>(dir->GetSize()) : 0};
        };
        return {
            [&fsc, id, measure] {
                const Own own = measure();
                return own.Holds() ? own.size - own.held : fsc.GetFreeSpaceSize(id);
            },
            [&fsc, id, measure] {
                const Own own = measure();
                return own.Holds() ? own.size : fsc.GetTotalSpaceSize(id);
            },
            [what = std::move(what), measure] {
                const Own own = measure();
                return fmt::format(
                    "{}: size {:#x}, its files hold {:#x}{}", what, own.size, own.held,
                    own.Holds()        ? ""
                    : own.size == 0    ? " (no size recorded: the storage's space is answered)"
                                       : " (more than its size: the storage's space is answered)");
            },
        };
    }
};

} // namespace Service::FileSystem
