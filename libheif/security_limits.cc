/*
 * HEIF codec.
 * Copyright (c) 2024 Dirk Farin <dirk.farin@gmail.com>
 *
 * This file is part of libheif.
 *
 * libheif is free software: you can redistribute it and/or modify
 * it under the terms of the GNU Lesser General Public License as
 * published by the Free Software Foundation, either version 3 of
 * the License, or (at your option) any later version.
 *
 * libheif is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU Lesser General Public License for more details.
 *
 * You should have received a copy of the GNU Lesser General Public License
 * along with libheif.  If not, see <http://www.gnu.org/licenses/>.
 */

#include "security_limits.h"
#include <algorithm>
#include <limits>
#include <map>
#include <mutex>


heif_security_limits global_security_limits{
    .version = 4,

    // --- version 1

    // Artificial limit to avoid allocating too much memory.
    // 32768^2 = 1.5 GB as YUV-4:2:0 or 4 GB as RGB32
    .max_image_size_pixels = 32768 * 32768,
    .max_number_of_tiles = 4096 * 4096,
    .max_bayer_pattern_pixels = 16 * 16,
    .max_items = 1000,

    .max_color_profile_size = 100 * 1024 * 1024, // 100 MB
    .max_memory_block_size = UINT64_C(4) * 1024 * 1024 * 1024,  // 4 GB

    .max_components = 256,
    .max_iloc_extents_per_item = 32,
    .max_size_entity_group = 64,

    .max_children_per_box = 100,

    // --- version 2

    .max_total_memory = UINT64_C(4) * 1024 * 1024 * 1024,  // 4 GB
    .max_sample_description_box_entries = 1024,
    .max_sample_group_description_box_entries = 1024,

    // --- version 3

    .max_sequence_frames = 18'000'000,  // 100 hours at 50 fps
    .max_number_of_file_brands = 1000,

    // --- version 4

    .max_bad_pixels = 1000,

    .max_iso23001_17_pixel_size_bytes = 256,

    .parent = nullptr
};


heif_security_limits disabled_security_limits{
    .version = 4,
    .parent = nullptr
};


uint32_t max_coding_unit_size_for_codec(heif_compression_format format)
{
  switch (format) {
    case heif_compression_AV1:      return 128;  // AV1 max superblock
    case heif_compression_VVC:      return 128;  // VVC max CTU
    case heif_compression_HEVC:     return 64;   // HEVC max CTU
    // The coding units of AVC (macroblock) and JPEG (4:2:0 MCU) are 16 pixels. Their margin
    // is larger because the tightened limit is also given to the decoder plugin as its
    // maximum picture size, and FFmpeg compares that with the picture width rounded up to
    // its stride alignment (up to 64 pixels). With a margin of 16, FFmpeg refused images
    // like 720x1280, since 768*1280 is more than (720+16)*(1280+16).
    case heif_compression_AVC:      return 64;
    case heif_compression_JPEG:     return 64;
    case heif_compression_JPEG2000: return 64;
    case heif_compression_HTJ2K:    return 64;
    default:                        return 0;
  }
}


heif_security_limits tighten_image_size_limit_for_ispe(const heif_security_limits* base,
                                                       uint32_t ispe_width,
                                                       uint32_t ispe_height,
                                                       uint32_t coding_unit_size)
{
  heif_security_limits result = *base;

  // The returned struct is a stack-local derived copy. Point parent at the
  // registered context so MemoryHandle::alloc() can still find the entry in
  // sMemoryUsage for total-memory accounting. If base is itself derived, walk
  // to the root so we keep the parent chain at one hop.
  result.parent = (base->version >= 4 && base->parent) ? base->parent : base;
  result.version = 4;

  if (ispe_width == 0 || ispe_height == 0) {
    return result;
  }

  uint64_t padded_w = static_cast<uint64_t>(ispe_width)  + coding_unit_size;
  uint64_t padded_h = static_cast<uint64_t>(ispe_height) + coding_unit_size;

  // Skip tightening if the padded dimensions would overflow uint64_t when multiplied.
  // The image is already absurdly large; check_for_valid_image_size will reject it.
  if (padded_w != 0 && padded_h > std::numeric_limits<uint64_t>::max() / padded_w) {
    return result;
  }

  uint64_t allowed = std::max(padded_w * padded_h, MIN_TIGHTENED_CODED_IMAGE_PIXELS);

  if (result.max_image_size_pixels == 0 || allowed < result.max_image_size_pixels) {
    result.max_image_size_pixels = allowed;
  }
  return result;
}


DecodePixelBudget::DecodePixelBudget(uint64_t max_image_size_pixels)
{
  // Clamp a very high configured limit so that the sums below cannot overflow.
  const uint64_t max_pixels = uint64_t{1} << 40;

  m_max_distinct_item_pixels = std::min(max_image_size_pixels, max_pixels);
  m_max_item_pixels = m_max_distinct_item_pixels;
  m_min_distinct_item_pixels = MIN_DECODED_PIXELS_BASE;
}


DecodePixelBudget::DecodePixelBudget(uint64_t max_image_size_pixels, uint64_t tile_pixels, uint64_t num_tiles)
    : DecodePixelBudget(max_image_size_pixels)
{
  // Each tile gets its share of the budget of the whole image.
  m_max_item_pixels = std::min(tile_pixels, m_max_distinct_item_pixels);

  if (num_tiles > 1) {
    m_min_distinct_item_pixels = (MIN_DECODED_PIXELS_BASE + num_tiles - 1) / num_tiles;
  }
}


bool DecodePixelBudget::count_item_decode(heif_item_id id, uint64_t num_pixels)
{
  std::lock_guard<std::mutex> lock(m_mutex);

  // A larger image is going to be refused by the image size check.
  num_pixels = std::min(num_pixels, m_max_distinct_item_pixels);

  // Each distinct item adds its size to m_distinct_item_pixels only once. The sum saturates at the
  // maximum image size: many large items, each cropped to a small image, must not
  // raise the allowance as fast as they use it up. For a tile decode, an item adds at most
  // the size of a tile.
  const uint64_t item_contribution = std::min(num_pixels, m_max_item_pixels);
  uint64_t& item_pixels = m_item_pixels_counted[id];
  if (item_contribution > item_pixels) {
    m_distinct_item_pixels = std::min(m_distinct_item_pixels + (item_contribution - item_pixels), m_max_distinct_item_pixels);
    item_pixels = item_contribution;
  }

  // Every decode is consumed, also repeated decodes of the same item.
  // Compared by subtraction, so that the check itself cannot overflow.
  uint64_t allowance = std::max(m_distinct_item_pixels, m_min_distinct_item_pixels) * MAX_DECODED_PIXELS_FACTOR;
  if (m_consumed_pixels > allowance || num_pixels > allowance - m_consumed_pixels) {
    return false;
  }

  m_consumed_pixels += num_pixels;
  return true;
}


Error check_for_valid_image_size(const heif_security_limits* limits, uint32_t width, uint32_t height)
{
  uint64_t maximum_image_size_limit = limits->max_image_size_pixels;

  // --- check whether the image size is "too large"

  if (maximum_image_size_limit > 0) {
    auto max_width_height = static_cast<uint32_t>(std::numeric_limits<int>::max());
    if ((width > max_width_height || height > max_width_height) ||
        (height != 0 && width > maximum_image_size_limit / height)) {
      std::stringstream sstr;
      sstr << "Image size " << width << "x" << height << " exceeds the maximum image size "
           << maximum_image_size_limit << "\n";

      return {heif_error_Memory_allocation_error,
              heif_suberror_Security_limit_exceeded,
              sstr.str()};
    }
  }

  if (width == 0 || height == 0) {
    return {heif_error_Memory_allocation_error,
            heif_suberror_Invalid_image_size,
            "zero width or height"};
  }

  return Error::Ok;
}


struct memory_stats {
  size_t total_memory_usage = 0;
  size_t max_memory_usage = 0;
};

std::mutex& get_memory_usage_mutex()
{
  static std::mutex sMutex;
  return sMutex;
}

// Registered trackers, keyed by the address of their limits. A MemoryHandle keeps the
// memory_stats it allocated against and must not look them up again by address when it
// frees: its tracker may be gone by then and another one registered at the same address
// (issue #1978).
static std::map<const heif_security_limits*, std::shared_ptr<memory_stats>> sMemoryUsage;

TotalMemoryTracker::TotalMemoryTracker(const heif_security_limits* limits)
{
  std::lock_guard<std::mutex> lock(get_memory_usage_mutex());

  m_stats = std::make_shared<memory_stats>();
  sMemoryUsage[limits] = m_stats;
  m_limits_context = limits;
}

TotalMemoryTracker::~TotalMemoryTracker()
{
  std::lock_guard<std::mutex> lock(get_memory_usage_mutex());

  // only remove our own entry, not one registered at the same address after us
  auto it = sMemoryUsage.find(m_limits_context);
  if (it != sMemoryUsage.end() && it->second == m_stats) {
    sMemoryUsage.erase(it);
  }
}


size_t TotalMemoryTracker::get_max_total_memory_used() const
{
  std::lock_guard<std::mutex> lock(get_memory_usage_mutex());

  return m_stats->max_memory_usage;
}


Error MemoryHandle::alloc(size_t count, size_t element_size,
                          const heif_security_limits* limits_context,
                          const char* reason_description)
{
  if (element_size != 0 && count > SIZE_MAX / element_size) {
    std::stringstream sstr;
    if (reason_description) {
      sstr << "Allocation size overflow computing " << count << " * " << element_size
           << " for " << reason_description;
    }
    else {
      sstr << "Allocation size overflow computing " << count << " * " << element_size;
    }
    return {heif_error_Memory_allocation_error,
            heif_suberror_Security_limit_exceeded,
            sstr.str()};
  }
  return alloc(count * element_size, limits_context, reason_description);
}


Error MemoryHandle::alloc(size_t memory_amount, const heif_security_limits* limits_context,
                          const char* reason_description)
{
  // --- check whether limits are exceeded

  if (!limits_context) {
    return Error::Ok;
  }

  // check against maximum memory block size

  if (limits_context->max_memory_block_size != 0 &&
      memory_amount > limits_context->max_memory_block_size) {
    std::stringstream sstr;

    if (reason_description) {
      sstr << "Allocating " << memory_amount << " bytes for " << reason_description <<" exceeds the security limit of "
           << limits_context->max_memory_block_size << " bytes";
    }
    else {
      sstr << "Allocating " << memory_amount << " bytes exceeds the security limit of "
           << limits_context->max_memory_block_size << " bytes";
    }

    return {heif_error_Memory_allocation_error,
            heif_suberror_Security_limit_exceeded,
            sstr.str()};
  }

  // Resolve to the registered (root) context for total-memory accounting.
  // The passed-in limits may be a stack-local derived copy (e.g. tightened for
  // ispe) whose `parent` points back to the registered context.
  const heif_security_limits* root_limits = limits_context;
  while (root_limits->version >= 4 && root_limits->parent) {
    root_limits = root_limits->parent;
  }

  // we allow several allocations on the same handle, but they have to be for the same registered context
  if (m_limits_context) {
    assert(m_limits_context == root_limits);
  }

  if (root_limits == &global_security_limits ||
      root_limits == &disabled_security_limits) {
    return Error::Ok;
  }

  std::lock_guard<std::mutex> lock(get_memory_usage_mutex());
  auto it = sMemoryUsage.find(root_limits);
  if (it == sMemoryUsage.end()) {
    // Unregistered limits context with no resolvable parent — total-memory
    // tracking is not available, but the per-block check above still applies.
    return Error::Ok;
  }

  // check against maximum total memory usage

  memory_stats& stats = *it->second;

  // If this handle still holds memory counted by another tracker (one that was
  // destroyed, with a new one registered at the same address since), that memory
  // moves over to the new tracker, so that free() takes it from the tracker it
  // was added to. It has to fit into the limit too.
  const size_t moved_amount = (m_stats && m_stats != it->second) ? m_memory_amount : 0;
  const size_t new_total_usage = stats.total_memory_usage + moved_amount + memory_amount;

  if (limits_context->max_total_memory != 0 &&
      new_total_usage > limits_context->max_total_memory) {
    std::stringstream sstr;

    if (reason_description) {
      sstr << "Memory usage of " << new_total_usage
           << " bytes for " << reason_description << " exceeds the security limit of "
           << limits_context->max_total_memory << " bytes of total memory usage";
    }
    else {
      sstr << "Memory usage of " << new_total_usage
           << " bytes exceeds the security limit of "
           << limits_context->max_total_memory << " bytes of total memory usage";
    }

    return {heif_error_Memory_allocation_error,
            heif_suberror_Security_limit_exceeded,
            sstr.str()};
  }


  // --- register memory usage

  if (moved_amount) {
    m_stats->total_memory_usage -= moved_amount;
  }

  m_limits_context = root_limits;
  m_stats = it->second;
  m_memory_amount += memory_amount;

  stats.total_memory_usage = new_total_usage;

  // remember maximum memory usage (for informational purpose)
  if (stats.total_memory_usage > stats.max_memory_usage) {
    stats.max_memory_usage = stats.total_memory_usage;
  }

  return Error::Ok;
}


void MemoryHandle::free()
{
  if (m_stats) {
    std::lock_guard<std::mutex> lock(get_memory_usage_mutex());

    m_stats->total_memory_usage -= m_memory_amount;
    m_stats.reset();

    m_limits_context = nullptr;
    m_memory_amount = 0;
  }
}


void MemoryHandle::free(size_t memory_amount)
{
  if (m_stats) {
    std::lock_guard<std::mutex> lock(get_memory_usage_mutex());

    m_stats->total_memory_usage -= memory_amount;

    m_memory_amount -= memory_amount;
  }
}

