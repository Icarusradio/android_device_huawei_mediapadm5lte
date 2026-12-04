// SPDX-License-Identifier: Apache-2.0
#include "migrate.h"

#include <android-base/hex.h>
#include <openssl/sha.h>

#include <algorithm>
#include <array>
#include <cstring>
#include <iterator>
#include <string_view>
#include <utility>

namespace cmr {
namespace {

struct Layout {
    size_t size;
    size_t records;
    const char* version;
    const char* controlSha256;
};

// SHA-256 of the stock header and index, excluding the trailing control CRC.
// This fixes every offset, length and modem count before any record is accessed.
constexpr Layout kOld{2503478, 7967, "Chicago V100R001C30B323SPC006",
                      "c45a6a5e45ec3e058e553c8baaa7156516144f435692a4c515c0c31d75d220df"};
constexpr Layout kCurrent{2503894, 7972, "Chicago V100R001C30B323SPC008",
                          "ae2a5e6f9bf0aa62d653ed146fbd5e3c15e7ff513b14a98feeb34571b2b8bf8b"};
constexpr char kProfileSha256[] =
        "4924ac70f6f7ba4cd40388c7aa29bd932589f89d5b1ea74bae3029815ff1516c";
constexpr size_t kIndex = 132;
constexpr size_t kEntrySize = 16;
constexpr size_t kCrcSize = 4;

size_t controlSize(const Layout& layout) {
    return kIndex + layout.records * kEntrySize + kCrcSize;
}

uint32_t read16(const uint8_t* p) {
    return uint32_t(p[0]) | (uint32_t(p[1]) << 8);
}

uint32_t read32(const uint8_t* p) {
    return read16(p) | (read16(p + 2) << 16);
}

std::string sha256(const uint8_t* data, size_t size) {
    uint8_t digest[SHA256_DIGEST_LENGTH];
    SHA256(data, size, digest);
    return android::base::HexString(digest, sizeof(digest));
}

// Balong nv_cal_crc32_custom: MSB-first CRC32 with a special value for zero.
constexpr auto kCrcTable = [] {
    std::array<uint32_t, 256> table{};
    for (uint32_t i = 0; i < table.size(); ++i) {
        uint32_t value = i << 24;
        for (int bit = 0; bit < 8; ++bit) {
            value = (value & 0x80000000) ? (value << 1) ^ 0x04c11db7 : value << 1;
        }
        table[i] = value;
    }
    return table;
}();

uint32_t crc(const uint8_t* data, size_t size) {
    uint32_t value = 0;
    for (size_t i = 0; i < size; ++i) {
        value = (value << 8) ^ kCrcTable[(value >> 24) ^ data[i]];
    }
    return value == 0 ? 0x5b637eb3 : value;
}

void setCrc(uint8_t* data, size_t size) {
    const uint32_t value = crc(data, size);
    for (size_t i = 0; i < kCrcSize; ++i) {
        data[size + i] = static_cast<uint8_t>(value >> (8 * i));
    }
}

struct Entry {
    uint32_t id;
    size_t width;
    size_t offset;
    uint8_t slots;
};

Entry entry(const std::vector<uint8_t>& image, const Layout& layout, size_t index) {
    const uint8_t* p = image.data() + kIndex + index * kEntrySize;
    return {read16(p), read16(p + 2), controlSize(layout) + read32(p + 4), p[12]};
}

bool validImage(const std::vector<uint8_t>& image, const Layout& layout) {
    const size_t control = controlSize(layout) - kCrcSize;
    if (image.size() != layout.size || sha256(image.data(), control) != layout.controlSha256 ||
        crc(image.data(), control) != read32(image.data() + control)) {
        return false;
    }
    for (size_t i = 0; i < layout.records; ++i) {
        const Entry e = entry(image, layout, i);
        const uint8_t* p = image.data() + e.offset;
        for (size_t slot = 0; slot < e.slots; ++slot, p += e.width + kCrcSize) {
            if (crc(p, e.width) != read32(p + e.width)) return false;
        }
    }
    return true;
}

// The two stock CMR_AL09_GUTCL XMLs contain 38 boards. SPC006 already used
// the new GEA default on card 1 for the second group. Leave its live value alone.
constexpr uint32_t kChangeCard1[] = {
        0x3a268000, 0x3a268001, 0x3a26800a, 0x3a268011, 0x3a268012, 0x3a268014,
        0x3a268015, 0x3a268017, 0x3a26801a, 0x3a26804e, 0x3a268085, 0x3a26808a,
        0x3a26808f, 0x3a2680e0,
};
constexpr uint32_t kKeepCard1[] = {
        0x3a26801b, 0x3a26801c, 0x3a26801d, 0x3a26801e, 0x3a26801f, 0x3a268020,
        0x3a268021, 0x3a268022, 0x3a268023, 0x3a268024, 0x3a268025, 0x3a268026,
        0x3a268027, 0x3a268028, 0x3a268029, 0x3a26802a, 0x3a26802b, 0x3a26802d,
        0x3a26802f, 0x3a268030, 0x3a268031, 0x3a268033, 0x3a268049, 0x3a26804a,
};

// These are the only existing defaults that changed for this family. Match
// the complete old value so a device-specific override survives the migration.
void updateDefault(const Entry& e, size_t slot, uint32_t productId, bool changeCard1, uint8_t* p) {
    if (e.id == 8291 && (slot == 1 || (slot == 0 && changeCard1)) &&
        e.width == 2 && p[0] == 0x01 && p[1] == 0x07) {
        p[1] = 0x06;
    } else if (e.id == 2059 && productId == 0x3a268011 && slot == 0 && e.width == 56 &&
               sha256(p, e.width) == "09f763e44b2eefd791888d384b2aef4306178eece9e3a17fabc740f4174b0ff9") {
        p[26] = 0x1e;
        p[32] = 0x05;
    }
}

}  // namespace

NvStatus identifyNv(const std::vector<uint8_t>& image) {
    if (image.size() < 96 || read32(image.data()) != 0x224e4944) return NvStatus::Invalid;
    const char* name = reinterpret_cast<const char*>(image.data() + 64);
    const std::string_view version(name, strnlen(name, 32));
    if (version == kOld.version) return validImage(image, kOld) ? NvStatus::Old : NvStatus::Invalid;
    if (version == kCurrent.version) {
        return validImage(image, kCurrent) ? NvStatus::Current : NvStatus::Invalid;
    }
    return NvStatus::Unsupported;
}

bool migrateNv(const std::vector<uint8_t>& source, const std::vector<uint8_t>& profile,
               uint32_t productId, std::vector<uint8_t>* target) {
    if (target == nullptr) return false;
    const bool changeCard1 =
            std::binary_search(std::begin(kChangeCard1), std::end(kChangeCard1), productId);
    if (!changeCard1 &&
        !std::binary_search(std::begin(kKeepCard1), std::end(kKeepCard1), productId)) {
        return false;
    }
    if (!validImage(source, kOld) || profile.size() != kCurrent.size ||
        sha256(profile.data(), profile.size()) != kProfileSha256) {
        return false;
    }

    // Both authenticated indices are sorted by ID. Take every shared record
    // from this tablet, including all calibration, identity and third-slot
    // values. Only the five newly introduced IDs come from the stock template.
    auto output = profile;
    size_t oldIndex = 0;
    for (size_t i = 0; i < kCurrent.records; ++i) {
        const Entry next = entry(output, kCurrent, i);
        const Entry old = oldIndex < kOld.records ? entry(source, kOld, oldIndex) : Entry{};
        const bool shared = oldIndex < kOld.records && old.id == next.id;
        if (shared && (next.width != old.width || next.slots != old.slots)) return false;
        const size_t stride = next.width + kCrcSize;
        for (size_t slot = 0; slot < next.slots; ++slot) {
            uint8_t* p = output.data() + next.offset + slot * stride;
            if (shared) {
                memcpy(p, source.data() + old.offset + slot * stride, next.width);
                updateDefault(next, slot, productId, changeCard1, p);
            }
            setCrc(p, next.width);
        }
        if (shared) ++oldIndex;
    }
    setCrc(output.data(), controlSize(kCurrent) - kCrcSize);
    if (oldIndex != kOld.records || !validImage(output, kCurrent)) return false;
    *target = std::move(output);
    return true;
}
}  // namespace cmr
