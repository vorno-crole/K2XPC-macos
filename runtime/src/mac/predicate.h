// macOS: conditional rendering without VK_EXT_conditional_rendering (MoltenVK has none). See predicate.cpp.
#pragma once
#include <vulkan/vulkan.h>
#include <cstdint>
namespace kz_mac {
constexpr uint32_t kPredicateRecords = 256;  // indirect draw records per block; records are 5 words (20 bytes)
// Records, outside a render pass: copy the query's pixel count to predicates[word], then set the instance count of `records` records starting at
// byte `first` of `ring` to 0 or 1 by it, with the barriers before and after (indirect draws read them next).
void predicate_resolve(VkCommandBuffer cb, VkQueryPool pool, uint32_t slot, VkBuffer predicates, uint32_t word, VkBuffer ring, VkDeviceSize ring_size, uint32_t first, uint32_t records);
}
