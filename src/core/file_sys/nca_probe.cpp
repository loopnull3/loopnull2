// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <memory>
#include <optional>
#include <span>
#include <string_view>
#include <vector>

#include <fmt/format.h>
#include <openssl/evp.h>

#include "common/common_types.h"
#include "common/swap.h"
#include "core/crypto/aes_util.h"
#include "core/crypto/key_manager.h"
#include "core/file_sys/fssystem/fssystem_nca_header.h"
#include "core/file_sys/nca_probe.h"
#include "core/file_sys/vfs/vfs.h"

namespace FileSys {

namespace {

using Digest = std::array<u8, 0x20>;

constexpr size_t HeaderSize = 0xC00;
constexpr size_t FsHeaderOffset = 0x400;
// The most of a hash layer that is read to check it.
constexpr s64 HashLayerLimit = 8 * 1024 * 1024;

Digest DigestOf(const EVP_MD* kind, std::span<const u8> data) {
    Digest out{};
    unsigned int length = 0;
    EVP_Digest(data.data(), data.size(), out.data(), &length, kind, nullptr);
    return out;
}

struct KeySet {
    const Core::Crypto::KeyManager* keys;
    std::string name;
};

// A key that may open a file system's content, and where it comes from.
struct ContentKey {
    Core::Crypto::Key128 key;
    std::string name;
};

// The part of a file system that proves a key: a hash the header gives, over bytes of the
// section, and where the content proper starts with a known value.
struct Proof {
    s64 hash_offset{};
    s64 hash_size{};
    s64 hash_block{};
    bool pad_to_block{};
    Digest expected{};
    s64 content_offset{};
    std::array<u8, 8> content_start{};
    size_t content_start_size{};
    std::string kind;
};

std::optional<Proof> ProofOf(const NcaFsHeader& fs) {
    Proof proof{};
    switch (fs.hash_type) {
    case NcaFsHeader::HashType::HierarchicalSha256Hash:
    case NcaFsHeader::HashType::HierarchicalSha3256Hash: {
        const auto& data = fs.hash_data.hierarchical_sha256_data;
        if (data.hash_layer_count < 2 ||
            static_cast<size_t>(data.hash_layer_count) > data.hash_layer_region.size()) {
            return std::nullopt;
        }
        proof.hash_offset = data.hash_layer_region[0].offset;
        proof.hash_size = data.hash_layer_region[0].size;
        proof.hash_block = data.hash_block_size;
        proof.expected = data.fs_data_master_hash.value;
        proof.content_offset = data.hash_layer_region[data.hash_layer_count - 1].offset;
        if (fs.fs_type == NcaFsHeader::FsType::PartitionFs) {
            proof.content_start = {'P', 'F', 'S', '0'};
            proof.content_start_size = 4;
        }
        proof.kind = "hash table";
        return proof;
    }
    case NcaFsHeader::HashType::HierarchicalIntegrityHash:
    case NcaFsHeader::HashType::HierarchicalIntegritySha3Hash: {
        const auto& meta = fs.hash_data.integrity_meta_info;
        const auto& levels = meta.level_hash_info;
        if (levels.max_layers < 3 || levels.max_layers - 2 >= levels.info.size() ||
            levels.info[0].block_order < 4 || levels.info[0].block_order > 24) {
            return std::nullopt;
        }
        proof.hash_block = s64{1} << levels.info[0].block_order;
        proof.hash_offset = levels.info[0].offset;
        proof.hash_size = (std::min<s64>)(levels.info[0].size, proof.hash_block);
        proof.pad_to_block = true;
        proof.expected = meta.master_hash.value;
        proof.content_offset = levels.info[levels.max_layers - 2].offset;
        if (fs.fs_type == NcaFsHeader::FsType::RomFs) {
            // A RomFS begins with the size of its own header.
            proof.content_start = {0x50, 0, 0, 0, 0, 0, 0, 0};
            proof.content_start_size = 8;
        }
        proof.kind = "first hash level";
        return proof;
    }
    default:
        return std::nullopt;
    }
}

void Decrypt(const Core::Crypto::Key128& key, u64 upper_iv, s64 file_offset, std::span<u8> data) {
    std::array<u8, 0x10> iv{};
    const u64 upper = Common::swap64(upper_iv);
    const u64 counter = Common::swap64(static_cast<u64>(file_offset) / 0x10);
    std::memcpy(iv.data(), &upper, sizeof(upper));
    std::memcpy(iv.data() + 8, &counter, sizeof(counter));
    Core::Crypto::AESCipher<Core::Crypto::Key128> cipher(key, Core::Crypto::Mode::CTR);
    cipher.SetIV(iv);
    cipher.Transcode(data.data(), data.size(), data.data(), Core::Crypto::Op::Decrypt);
}

bool HashMatches(const Proof& proof, std::span<const u8> layer) {
    std::vector<u8> padded;
    std::span<const u8> hashed = layer;
    if (proof.pad_to_block && static_cast<s64>(layer.size()) < proof.hash_block) {
        padded.assign(layer.begin(), layer.end());
        padded.resize(static_cast<size_t>(proof.hash_block));
        hashed = padded;
    }
    return DigestOf(EVP_sha256(), hashed) == proof.expected ||
           DigestOf(EVP_sha3_256(), hashed) == proof.expected ||
           DigestOf(EVP_sha256(), layer) == proof.expected ||
           DigestOf(EVP_sha3_256(), layer) == proof.expected;
}

// What kind of bytes a run holds: '0' all zero, 'f' all ones, '.' fields (few values), '#' noise
// (nearly as many values as random bytes have: encrypted or hashed), ':' between the two.
char ClassOf(std::span<const u8> bytes) {
    std::array<bool, 0x100> seen{};
    size_t distinct = 0;
    for (const u8 byte : bytes) {
        if (!seen[byte]) {
            seen[byte] = true;
            ++distinct;
        }
    }
    if (distinct == 1) {
        return bytes[0] == 0 ? '0' : bytes[0] == 0xff ? 'f' : '.';
    }
    const double random = 256.0 * (1.0 - std::exp(-static_cast<double>(bytes.size()) / 256.0));
    const double share = static_cast<double>(distinct) / random;
    return share >= 0.85 ? '#' : share <= 0.45 ? '.' : ':';
}

// The rows of sixteen bytes that hold fields, written out; runs of zero rows and of noise rows
// (hashes, keys and signatures look so) are only named.
void WriteRows(std::span<const u8> bytes, std::string_view label, std::vector<std::string>& lines) {
    std::string rows;
    size_t written = 0;
    size_t run_start = 0;
    char run_kind = 0;
    const auto end_run = [&](size_t end) {
        if (run_kind != 0) {
            rows += fmt::format("{:03x}-{:03x} {}; ", run_start, end,
                                run_kind == '0' ? "zero" : "noise");
            run_kind = 0;
        }
    };
    const size_t rows_end = bytes.size() / 0x10 * 0x10;
    for (size_t offset = 0; offset < rows_end && written < 128; offset += 0x10) {
        const auto row = bytes.subspan(offset, 0x10);
        const auto zeros = std::ranges::count(row, u8{0});
        std::array<u8, 0x10> sorted{};
        std::ranges::copy(row, sorted.begin());
        std::ranges::sort(sorted);
        const auto distinct = std::ranges::unique(sorted).begin() - sorted.begin();
        const char kind = zeros == 0x10 ? '0' : zeros <= 1 && distinct >= 13 ? '#' : 'r';
        if (kind != 'r') {
            if (run_kind != kind) {
                end_run(offset);
                run_start = offset;
                run_kind = kind;
            }
            continue;
        }
        end_run(offset);
        rows += fmt::format("{:03x}:", offset);
        for (size_t i = 0; i < 0x10; ++i) {
            rows += fmt::format("{}{:02x}", i % 4 == 0 ? " " : "", row[i]);
        }
        rows += "; ";
        if (++written % 8 == 0) {
            lines.push_back(fmt::format("layout: {} {}", label, rows));
            rows.clear();
        }
    }
    end_run(rows_end);
    if (!rows.empty()) {
        lines.push_back(fmt::format("layout: {} {}", label, rows));
    }
}

// Whether an installed header key opens the header: under the right key an NCA's header is
// mostly zero bytes, under any other it stays noise (about one zero in 256 bytes). The ways a
// header could be under the key: an NCA's own (sectors of 0x200 numbered from the file's start),
// sectors numbered from the header's, and both again from the byte after the sixteen in the clear.
void TryHeaderKeys(std::span<const u8> header, std::span<const KeySet> key_sets,
                   std::vector<std::string>& lines) {
    if (header.size() < HeaderSize) {
        return;
    }
    struct Way {
        size_t begin;
        size_t first_sector;
        std::string_view name;
    };
    constexpr std::array<Way, 4> Ways{{
        {0x200, 1, "an NCA's sectors"},
        {0x200, 0, "sectors numbered from the header"},
        {0x210, 1, "an NCA's sectors, from 0x210"},
        {0x210, 0, "sectors numbered from 0x210"},
    }};
    std::vector<Core::Crypto::Key256> tried;
    std::string summary;
    for (const KeySet& set : key_sets) {
        if (!set.keys->HasKey(Core::Crypto::S256KeyType::Header)) {
            summary += fmt::format(" {} has no header key;", set.name);
            continue;
        }
        const auto key = set.keys->GetKey(Core::Crypto::S256KeyType::Header);
        if (std::ranges::find(tried, key) != tried.end()) {
            summary += fmt::format(" {} has the same header key;", set.name);
            continue;
        }
        tried.push_back(key);
        for (const Way& way : Ways) {
            const size_t size = (header.size() - way.begin) / 0x200 * 0x200;
            std::vector<u8> opened(size);
            Core::Crypto::AESCipher<Core::Crypto::Key256> cipher(key, Core::Crypto::Mode::XTS);
            cipher.XTSTranscode(header.data() + way.begin, size, opened.data(), way.first_sector,
                                0x200, Core::Crypto::Op::Decrypt);
            // The first sixteen bytes of the header are not under the key in any case.
            const std::span<const u8> body{opened.data() + 0x10, opened.size() - 0x10};
            const auto zeros = std::ranges::count(body, u8{0});
            summary += fmt::format(" {} as {}: {} zero bytes of {:#x};", set.name, way.name, zeros,
                                   body.size());
            if (zeros >= static_cast<std::ptrdiff_t>(body.size() / 16)) {
                lines.push_back(fmt::format("layout: the header opens with the header key of {} "
                                            "as {} ({} zero bytes of {:#x}); its rows follow, "
                                            "from {:#x}",
                                            set.name, way.name, zeros, body.size(), way.begin));
                WriteRows(opened, "opened rows", lines);
            }
        }
    }
    lines.push_back(fmt::format("layout: the header under the installed header keys:{}",
                                summary.empty() ? " none installed" : summary));
}

// How a file of a format that nothing describes is laid out, from the file alone: which parts
// are fields and which noise, the rows of fields (rows of noise, where hashes, keys and
// signatures are, are not written out), where its own size and title ids stand, which hashes of
// its own blocks it holds and where, and which known magics are in the clear.
void DescribeLayout(const VirtualFile& file, std::span<const KeySet> key_sets,
                    std::vector<std::string>& lines) {
    constexpr size_t HeadSize = 0x4000;
    constexpr u64 WholeLimit = 8 * 1024 * 1024;
    constexpr u64 ScanLimit = 1024 * 1024;
    const u64 file_size = file->GetSize();
    std::vector<u8> data(
        static_cast<size_t>(file_size <= WholeLimit ? file_size : (std::min)(file_size, ScanLimit)));
    if (data.size() < 0x400 || file->Read(data.data(), data.size(), 0) != data.size()) {
        return;
    }
    const bool whole = data.size() == file_size;
    const std::span<const u8> head{data.data(), (std::min)(data.size(), HeadSize)};
    const std::span<const u8> header{data.data(), (std::min)(data.size(), HeaderSize)};

    std::string map;
    for (size_t offset = 0; offset + 0x40 <= (std::min<size_t>)(head.size(), 0x1000);
         offset += 0x40) {
        map += offset != 0 && offset % 0x200 == 0 ? " " : "";
        map += ClassOf(head.subspan(offset, 0x40));
    }
    lines.push_back(fmt::format("layout: the first 0x1000 bytes, 0x40 each, a space every 0x200 "
                                "(0 zero, . fields, : mixed, # noise): {}",
                                map));
    map.clear();
    for (size_t offset = 0x1000; offset + 0x200 <= head.size(); offset += 0x200) {
        map += ClassOf(head.subspan(offset, 0x200));
    }
    std::string samples;
    if (file_size > HeadSize + 0x200) {
        for (u64 part = 1; part <= 8; ++part) {
            const u64 offset = (HeadSize + (file_size - HeadSize - 0x200) * part / 8) & ~u64{0x1ff};
            std::array<u8, 0x200> block{};
            if (file->Read(block.data(), block.size(), offset) == block.size()) {
                samples += fmt::format(" {:#x}:{}", offset, ClassOf(block));
            }
        }
    }
    lines.push_back(fmt::format("layout: 0x1000 to 0x4000, 0x200 each: {}; further on:{}",
                                map.empty() ? "none" : map, samples.empty() ? " none" : samples));

    // The rows of the header that hold fields.
    WriteRows(header, "rows", lines);

    // The header under each installed header key: a Switch 2's file has only its first sixteen
    // bytes in the clear (the magic, a number, zeros), and noise from there on.
    TryHeaderKeys(header, key_sets, lines);

    // Where the file's own size stands, and what reads as a title id.
    const auto offsets_of = [&](std::span<const u8> needle) {
        std::string found;
        size_t count = 0;
        for (auto it = header.begin(); count < 4;) {
            it = std::search(it, header.end(), needle.begin(), needle.end());
            if (it == header.end()) {
                break;
            }
            found += fmt::format("{}{:#x}", found.empty() ? "" : ", ", it - header.begin());
            ++count;
            ++it;
        }
        return found.empty() ? std::string{"nowhere"} : found;
    };
    const auto bytes_of = [](u64 value, size_t size) {
        std::array<u8, 8> bytes{};
        std::memcpy(bytes.data(), &value, sizeof(value));
        return std::vector<u8>(bytes.begin(), bytes.begin() + size);
    };
    std::string titles;
    for (size_t offset = 0; offset + 8 <= header.size(); offset += 4) {
        u64 value{};
        std::memcpy(&value, header.data() + offset, sizeof(value));
        const u64 upper = value >> 32;
        if ((upper == 0x04000000 || upper == 0x01000000) && (value & 0xffffffff) != 0) {
            titles += fmt::format(" {:#x}:{:016X}", offset, value);
        }
    }
    lines.push_back(fmt::format(
        "layout: the file's size {:#x} stands as 8 bytes at {}, as 4 bytes at {}, in 0x200s "
        "({:#x}) at {}; title ids:{}",
        file_size, offsets_of(bytes_of(file_size, 8)),
        file_size <= 0xffffffff ? offsets_of(bytes_of(file_size, 4)) : "(too large)",
        file_size / 0x200,
        file_size / 0x200 > 0xff ? offsets_of(bytes_of(file_size / 0x200, 4)) : "(too small)",
        titles.empty() ? " none" : titles));

    // Hashes of the file's own blocks that the header holds: what a hash stands for is what it
    // matches. Every run of 0x200 blocks in the first 0x2000 bytes, and what follows a block to
    // the file's end.
    std::string hashes;
    size_t hash_count = 0;
    const auto look_for = [&](u64 begin, u64 end) {
        const std::span<const u8> range{data.data() + begin, static_cast<size_t>(end - begin)};
        for (const bool sha3 : {false, true}) {
            const Digest digest = DigestOf(sha3 ? EVP_sha3_256() : EVP_sha256(), range);
            const auto at = std::search(header.begin(), header.end(), digest.begin(),
                                        digest.begin() + 0x10);
            if (at == header.end() || hash_count >= 24) {
                continue;
            }
            const size_t offset = static_cast<size_t>(at - header.begin());
            size_t length = 0x10;
            while (length < digest.size() && offset + length < header.size() &&
                   header[offset + length] == digest[length]) {
                ++length;
            }
            hashes += fmt::format(" {} of {:#x}-{:#x} at {:#x} ({} bytes);",
                                  sha3 ? "SHA3-256" : "SHA-256", begin, end, offset, length);
            ++hash_count;
        }
    };
    const u64 near_end = (std::min<u64>)(data.size(), 0x2000) & ~u64{0x1ff};
    for (u64 begin = 0; begin < near_end; begin += 0x200) {
        for (u64 end = begin + 0x200; end <= near_end; end += 0x200) {
            look_for(begin, end);
        }
        if (whole && data.size() > near_end) {
            look_for(begin, data.size());
        }
    }
    if (whole && data.size() > 0x4000) {
        look_for(0x4000, data.size());
    }
    lines.push_back(fmt::format("layout: hashes of its own blocks in the header:{}",
                                hashes.empty() ? " none found" : hashes));

    // Known magics in the clear.
    constexpr std::array<std::string_view, 17> Magics{
        "NCA0", "NCA2", "NCA3", "NHR0", "DNCA", "PFS0", "HFS0", "IVFC", "BKTR",
        "NSO0", "META", "ACID", "ACI0", "KIP1", "INI1", "NRO0", "NRR0",
    };
    std::string magics;
    for (const std::string_view magic : Magics) {
        std::string found;
        size_t count = 0;
        for (auto it = data.begin();;) {
            it = std::search(it, data.end(), magic.begin(), magic.end());
            if (it == data.end()) {
                break;
            }
            if (count < 3) {
                found += fmt::format("{}{:#x}", found.empty() ? "" : ",", it - data.begin());
            }
            ++count;
            ++it;
        }
        if (count != 0) {
            magics += fmt::format(" {} at {}{};", magic, found,
                                  count > 3 ? fmt::format(" ({} in all)", count) : std::string{});
        }
    }
    lines.push_back(fmt::format("layout: known magics in the {}:{}",
                                whole ? "file" : "first MiB", magics.empty() ? " none" : magics));
}

} // Anonymous namespace

NcaProbe ProbeNca(const VirtualFile& file) {
    NcaProbe probe;
    auto& lines = probe.lines;
    if (file == nullptr) {
        probe.verdict = "no file";
        return probe;
    }
    const u64 file_size = file->GetSize();
    std::array<u8, HeaderSize> raw{};
    if (file_size < raw.size() || file->Read(raw.data(), raw.size(), 0) != raw.size()) {
        probe.verdict = "shorter than an NCA's header";
        lines.push_back(fmt::format("{} bytes: {}", file_size, probe.verdict));
        return probe;
    }

    // Which parts are structured and which are noise: of each 0x100 bytes, how many are zero
    // and how many values occur (encrypted bytes have about 1 and 162).
    std::string regions;
    for (size_t offset = 0; offset < raw.size(); offset += 0x100) {
        std::array<bool, 0x100> seen{};
        u32 zeros = 0;
        u32 distinct = 0;
        for (size_t i = 0; i < 0x100; ++i) {
            const u8 byte = raw[offset + i];
            zeros += byte == 0 ? 1 : 0;
            if (!seen[byte]) {
                seen[byte] = true;
                ++distinct;
            }
        }
        regions += fmt::format("{}{:03x}:{}/{}", offset == 0 ? "" : " ", offset, zeros, distinct);
    }
    lines.push_back(fmt::format("{} bytes; zero bytes/values per 0x100 of the header: {}",
                                file_size, regions));

    // The fields where an NCA has them, as stored.
    NcaHeader header{};
    std::memcpy(&header, raw.data(), sizeof(header));
    const bool has_rights_id =
        std::ranges::any_of(header.rights_id, [](u8 byte) { return byte != 0; });
    const u8 generation = (std::max)(header.key_generation, header.key_generation_2);
    const bool size_matches = header.content_size == file_size;
    const u8 platform = static_cast<u8>(header.program_id >> 56);
    lines.push_back(fmt::format(
        "read as an NCA's fields: distribution {}, content type {}, key generation {:#x}/{:#x}, "
        "key index {}, content size {:#x} ({}), program id {:016X}, content index {}, sdk "
        "{:#x}, signature key {}, rights id {}",
        static_cast<u32>(header.distribution_type), static_cast<u32>(header.content_type),
        header.key_generation, header.key_generation_2, header.key_index, header.content_size,
        size_matches ? "the file's size" : "not the file's size", header.program_id,
        header.content_index, header.sdk_addon_version, header.header1_signature_key_generation,
        has_rights_id ? "set" : "none"));

    // Every key set, and every key that could be over the content: the one the header names
    // first, then each key area key of each set, then the key area's bytes as they are.
    const auto alternates = Core::Crypto::KeyManager::Alternates();
    std::vector<KeySet> key_sets;
    key_sets.push_back({&Core::Crypto::KeyManager::Instance(), "key file 1"});
    for (size_t i = 0; i < alternates.size(); ++i) {
        key_sets.push_back({alternates[i].get(), fmt::format("key file {}", i + 2)});
    }
    Core::Crypto::Key128 area_key{};
    std::memcpy(area_key.data(),
                header.encrypted_key_area.data() + NcaHeader::DecryptionKey_AesCtr * 0x10,
                area_key.size());
    const bool has_area_key = std::ranges::any_of(area_key, [](u8 byte) { return byte != 0; });
    std::vector<ContentKey> content_keys;
    const u64 named_generation = generation > 0 ? generation - 1 : 0;
    const auto add_keys = [&](bool named) {
        for (const KeySet& set : key_sets) {
            for (u64 index = 0; index < 3; ++index) {
                for (u64 key_generation = 0; key_generation < 0x40; ++key_generation) {
                    const bool is_named =
                        index == header.key_index && key_generation == named_generation;
                    if (is_named != named ||
                        !set.keys->HasKey(Core::Crypto::S128KeyType::KeyArea, key_generation,
                                          index)) {
                        continue;
                    }
                    const auto kek =
                        set.keys->GetKey(Core::Crypto::S128KeyType::KeyArea, key_generation, index);
                    ContentKey content_key{
                        .key = {},
                        .name = fmt::format("{}, key area key {} of generation {:02x}{}", set.name,
                                            index, key_generation,
                                            named ? " (the one the header names)" : ""),
                    };
                    Core::Crypto::AESCipher<Core::Crypto::Key128> cipher(
                        kek, Core::Crypto::Mode::ECB);
                    cipher.Transcode(area_key.data(), area_key.size(), content_key.key.data(),
                                     Core::Crypto::Op::Decrypt);
                    content_keys.push_back(std::move(content_key));
                }
            }
        }
    };
    if (has_area_key && !has_rights_id) {
        add_keys(true);
        add_keys(false);
        content_keys.push_back({area_key, "the key area's bytes as they are"});
    }

    u32 sections = 0;
    u32 headers_verified = 0;
    u32 contents_opened = 0;
    std::string opened_with;
    for (s32 index = 0; index < NcaHeader::FsCountMax; ++index) {
        const auto& info = header.fs_info[index];
        if (info.start_sector == 0 && info.end_sector == 0) {
            continue;
        }
        ++sections;
        const u64 start = NcaHeader::SectorToByte(info.start_sector);
        const u64 end = NcaHeader::SectorToByte(info.end_sector);
        const bool in_file = start >= HeaderSize && start < end && end <= file_size;

        // The header of the file system: its hash is in the NCA's header.
        const std::span<const u8> stored{raw.data() + FsHeaderOffset + index * NcaFsHeader::Size,
                                         NcaFsHeader::Size};
        const Digest& expected = header.fs_header_hash[index].value;
        std::array<u8, NcaFsHeader::Size> fs_bytes{};
        std::string how;
        const auto matches = [&](std::span<const u8> bytes) -> const char* {
            if (DigestOf(EVP_sha256(), bytes) == expected) {
                return "SHA-256";
            }
            if (DigestOf(EVP_sha3_256(), bytes) == expected) {
                return "SHA3-256";
            }
            return nullptr;
        };
        if (const char* hash = matches(stored); hash != nullptr) {
            std::memcpy(fs_bytes.data(), stored.data(), fs_bytes.size());
            how = fmt::format("as stored ({})", hash);
        } else {
            for (const KeySet& set : key_sets) {
                if (!set.keys->HasKey(Core::Crypto::S256KeyType::Header)) {
                    continue;
                }
                std::array<u8, NcaFsHeader::Size> decrypted{};
                Core::Crypto::AESCipher<Core::Crypto::Key256> cipher(
                    set.keys->GetKey(Core::Crypto::S256KeyType::Header), Core::Crypto::Mode::XTS);
                cipher.XTSTranscode(stored.data(), stored.size(), decrypted.data(),
                                    static_cast<size_t>(2 + index), NcaHeader::XtsBlockSize,
                                    Core::Crypto::Op::Decrypt);
                if (const char* hash_decrypted = matches(decrypted); hash_decrypted != nullptr) {
                    fs_bytes = decrypted;
                    how = fmt::format("decrypted with the header key of {} ({})", set.name,
                                      hash_decrypted);
                    break;
                }
            }
        }
        if (how.empty()) {
            lines.push_back(fmt::format(
                "file system {}: bytes {:#x} to {:#x}{}; its header matches the header's hash "
                "neither as stored nor under an installed header key",
                index, start, end, in_file ? "" : " (not inside the file)"));
            continue;
        }
        ++headers_verified;
        NcaFsHeader fs{};
        std::memcpy(&fs, fs_bytes.data(), sizeof(fs));
        lines.push_back(fmt::format(
            "file system {}: bytes {:#x} to {:#x}{}; its header verifies {}: version {}, type {}, "
            "hash type {}, encryption {}, counter {:016x}, sparse generation {}, compression {}",
            index, start, end, in_file ? "" : " (not inside the file)", how, fs.version,
            static_cast<u32>(fs.fs_type), static_cast<u32>(fs.hash_type),
            static_cast<u32>(fs.encryption_type), fs.aes_ctr_upper_iv.value,
            fs.sparse_info.generation,
            fs.compression_info.bucket.size.Get() != 0 ? "yes" : "no"));
        if (!in_file) {
            continue;
        }

        // The content: opened by the key that makes its hash layer match the header's hash.
        const auto proof = ProofOf(fs);
        if (!proof || proof->hash_size <= 0 || proof->hash_offset < 0 ||
            proof->content_offset < 0 || (proof->hash_offset % 0x10) != 0 ||
            (proof->content_offset % 0x10) != 0 ||
            start + static_cast<u64>(proof->hash_offset + proof->hash_size) > end ||
            start + static_cast<u64>(proof->content_offset) + 0x10 > end) {
            lines.push_back(fmt::format("file system {}: no hash layer to check a key with",
                                        index));
            continue;
        }
        const bool whole_layer = proof->hash_size <= HashLayerLimit;
        std::vector<u8> layer(static_cast<size_t>(whole_layer ? proof->hash_size : 0));
        const u64 layer_at = start + static_cast<u64>(proof->hash_offset);
        if (whole_layer && file->Read(layer.data(), layer.size(), layer_at) != layer.size()) {
            lines.push_back(fmt::format("file system {}: its {} cannot be read", index,
                                        proof->kind));
            continue;
        }
        std::array<u8, 0x10> content{};
        const u64 content_at = start + static_cast<u64>(proof->content_offset);
        if (file->Read(content.data(), content.size(), content_at) != content.size()) {
            continue;
        }
        const auto starts_right = [&](std::span<const u8> bytes) {
            return proof->content_start_size != 0 &&
                   std::memcmp(bytes.data(), proof->content_start.data(),
                               proof->content_start_size) == 0;
        };
        std::string outcome;
        if ((whole_layer && HashMatches(*proof, layer)) || starts_right(content)) {
            outcome = fmt::format("is stored in the clear ({}{})",
                                  whole_layer && HashMatches(*proof, layer) ? "its " : "",
                                  whole_layer && HashMatches(*proof, layer)
                                      ? proof->kind + " matches"
                                      : std::string{"its content starts as it should"});
        }
        if (outcome.empty()) {
            for (const ContentKey& candidate : content_keys) {
                // A few bytes first: all the keys are tried, the layer can be megabytes.
                bool passes = false;
                if (proof->content_start_size != 0) {
                    auto bytes = content;
                    Decrypt(candidate.key, fs.aes_ctr_upper_iv.value,
                            static_cast<s64>(content_at), bytes);
                    passes = starts_right(bytes);
                    if (!passes) {
                        continue;
                    }
                }
                bool hash_ok = false;
                if (whole_layer) {
                    auto bytes = layer;
                    Decrypt(candidate.key, fs.aes_ctr_upper_iv.value, static_cast<s64>(layer_at),
                            bytes);
                    hash_ok = HashMatches(*proof, bytes) || HashMatches(*proof, layer);
                }
                if (hash_ok || passes) {
                    outcome = fmt::format("opens with {} ({})", candidate.name,
                                          hash_ok ? "its " + proof->kind + " matches"
                                                  : "its content starts as it should");
                    opened_with = candidate.name;
                    break;
                }
            }
        }
        if (outcome.empty()) {
            outcome = fmt::format("opens with none of the {} keys tried{}", content_keys.size(),
                                  has_rights_id ? " (it names a ticket's key)"
                                  : !has_area_key ? " (its key area is empty)"
                                                  : "");
        } else {
            ++contents_opened;
        }
        lines.push_back(fmt::format("file system {}: the content {} ({} of {:#x} bytes at {:#x}, "
                                    "content at {:#x})",
                                    index, outcome, proof->kind, proof->hash_size,
                                    proof->hash_offset, proof->content_offset));
    }

    if (sections == 0 || (!size_matches && headers_verified == 0)) {
        probe.verdict = "not laid out as an NCA where one has its header";
        DescribeLayout(file, key_sets, lines);
    } else if (headers_verified == 0) {
        probe.verdict = fmt::format(
            "header fields read as an NCA's ({}), no file system header verifies",
            platform == 0x04 ? "a Switch 2 title" : platform == 0x01 ? "a Switch title" : "title");
    } else if (contents_opened == 0) {
        probe.verdict = fmt::format("laid out as an NCA, {} of {} file system headers verify, the "
                                    "installed keys open no content",
                                    headers_verified, sections);
    } else {
        probe.verdict = fmt::format(
            "laid out as an NCA, {} of {} file system headers verify, content opens{}",
            headers_verified, sections,
            opened_with.empty() ? " (stored in the clear)" : " with " + opened_with);
    }
    lines.push_back(probe.verdict);
    return probe;
}

} // namespace FileSys
