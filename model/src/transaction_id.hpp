#pragma once

#include <cstdint>

namespace dgc::model_detail {

// Checked allocator factored out so exhaustion is testable without 2^32 requests.
std::uint32_t allocate_transaction_id(std::uint64_t& next);

} // namespace dgc::model_detail
