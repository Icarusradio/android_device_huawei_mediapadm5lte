// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <cstdint>
#include <vector>

namespace cmr {

enum class NvStatus { Old, Current, Unsupported, Invalid };

NvStatus identifyNv(const std::vector<uint8_t>& image);
bool migrateNv(const std::vector<uint8_t>& source, const std::vector<uint8_t>& profile,
               uint32_t productId, std::vector<uint8_t>* target);

}  // namespace cmr
