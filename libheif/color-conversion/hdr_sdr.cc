/*
 * HEIF codec.
 * Copyright (c) 2023 Dirk Farin <dirk.farin@gmail.com>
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

#include <cassert>
#include "hdr_sdr.h"


std::vector<ColorStateWithCost>
Op_to_hdr_planes::state_after_conversion(const ColorState& input_state,
                                         const ColorState& target_state,
                                         const heif_color_conversion_options& options,
                                         const heif_color_conversion_options_ext& options_ext) const
{
  if (input_state.chroma != heif_chroma_monochrome &&
      input_state.chroma != heif_chroma_420 &&
      input_state.chroma != heif_chroma_422 &&
      input_state.chroma != heif_chroma_444) {
    return {};
  }

  // A Bayer image (colorspace filter_array with chroma planar, which has the same value as
  // heif_chroma_monochrome) passes the chroma test above, but the loop below only handles
  // the Y/Cb/Cr/R/G/B/alpha planes and would return an image without any plane. Decline it,
  // so that the Bayer operator demosaics first and the depth change applies to its RGB result.
  if (input_state.colorspace == heif_colorspace_filter_array) {
    return {};
  }

  // Every plane, alpha included, is widened from 8 bits, so all of them must be 8 bits
  // (get_uniform_bits_per_pixel() is 0 when the planes differ).
  if (input_state.get_uniform_bits_per_pixel() != 8) { // TODO: support for <8 bpp
    return {};
  }

  // This operation increases the bit depth of an 8-bit input by replicating
  // the input bit pattern: out = (in << (m-8)) | (in >> (16-m)). That identity
  // only holds for target bit depths m in (8, 16]; a larger m would both make
  // the right shift exponent negative (undefined behavior) and exceed the range
  // of the uint16_t output plane. Only offer the conversion within that range.
  int target_bpp = target_state.get_uniform_color_bits_per_pixel(); // 0 if the target planes differ
  if (target_bpp <= 8 || target_bpp > 16) {
    return {};
  }

  std::vector<ColorStateWithCost> states;

  ColorState output_state;

  // --- increase bit depth

  output_state = input_state;
  output_state.set_color_bits_per_pixel(target_bpp);
  if (output_state.has_alpha()) {
    output_state.bits_per_pixel_alpha = target_bpp;
  }

  states.emplace_back(output_state, SpeedCosts_Unoptimized);

  return states;
}


Result<std::shared_ptr<HeifPixelImage>>
Op_to_hdr_planes::convert_colorspace(const std::shared_ptr<const HeifPixelImage>& input,
                                     const ColorState& input_state,
                                     const ColorState& target_state,
                                     const heif_color_conversion_options& options,
                                     const heif_color_conversion_options_ext& options_ext,
                                     const heif_security_limits* limits) const
{
  auto outimg = std::make_shared<HeifPixelImage>();

  outimg->create(input->get_width(),
                 input->get_height(),
                 input->get_colorspace(),
                 input->get_chroma_format());

  for (heif_channel channel : {heif_channel_Y,
                               heif_channel_Cb,
                               heif_channel_Cr,
                               heif_channel_R,
                               heif_channel_G,
                               heif_channel_B,
                               heif_channel_Alpha}) {
    if (input->has_channel(channel)) {
      uint32_t width = input->get_width(channel);
      uint32_t height = input->get_height(channel);
      if (auto err = outimg->add_channel(channel, width, height, target_state.get_uniform_color_bits_per_pixel(), limits)) {
        return err;
      }

      int input_bits = input->get_bits_per_pixel(channel);
      int output_bits = target_state.get_uniform_color_bits_per_pixel();

      // Guard against unsupported bit-depth combinations. state_after_conversion()
      // only offers this operation for 8-bit input and 8 < output <= 16, but a
      // caller may invoke convert_colorspace() directly. Outside that range the
      // bit-replication formula below would use a negative or oversized shift
      // exponent (undefined behavior), so reject it instead.
      if (input_bits != 8 || output_bits <= input_bits || output_bits > 2 * input_bits) {
        return Error{heif_error_Unsupported_feature,
                     heif_suberror_Unsupported_color_conversion,
                     "Op_to_hdr_planes: unsupported bit depth conversion"};
      }

      int shift1 = output_bits - input_bits;
      int shift2 = 2 * input_bits - output_bits;

      const uint8_t* p_in;
      size_t stride_in;
      p_in = input->get_channel_memory(channel, &stride_in);

      uint16_t* p_out;
      size_t stride_out;
      p_out = (uint16_t*) outimg->get_channel_memory(channel, &stride_out);
      stride_out /= 2;

      for (uint32_t y = 0; y < height; y++)
        for (uint32_t x = 0; x < width; x++) {
          int in = p_in[y * stride_in + x];
          // TODO: support for <8 bpp may need more than two copies of the input bit pattern
          p_out[y * stride_out + x] = (uint16_t) ((in << shift1) | (in >> shift2));
        }
    }
  }

  return outimg;
}


std::vector<ColorStateWithCost>
Op_to_sdr_planes::state_after_conversion(const ColorState& input_state,
                                         const ColorState& target_state,
                                         const heif_color_conversion_options& options,
                                         const heif_color_conversion_options_ext& options_ext) const
{
  if (input_state.chroma != heif_chroma_monochrome &&
      input_state.chroma != heif_chroma_420 &&
      input_state.chroma != heif_chroma_422 &&
      input_state.chroma != heif_chroma_444) {
    return {};
  }

  // A Bayer image (colorspace filter_array with chroma planar, which has the same value as
  // heif_chroma_monochrome) passes the chroma test above, but the loop below only handles
  // the Y/Cb/Cr/R/G/B/alpha planes and would return an image without any plane. Decline it,
  // so that the Bayer operator demosaics first and the depth change applies to its RGB result.
  if (input_state.colorspace == heif_colorspace_filter_array) {
    return {};
  }

  // Nothing to do when every colour plane is already 8 bits. The planes may differ from each
  // other ('unci' declares a depth per component); the loop below handles each plane on its
  // own, so a mixed image such as 8/8/16 is equalized to 8/8/8 here. For such an image
  // get_uniform_color_bits_per_pixel() is 0, which does not match the 8, so it is offered.
  if (input_state.get_uniform_color_bits_per_pixel() == 8) {
    return {};
  }

  if (target_state.get_uniform_color_bits_per_pixel() != 8) {
    return {};
  }

  // Every channel, alpha included, is read as uint8_t or uint16_t samples.
  if (input_state.get_max_bytes_per_sample() > 2) {
    return {};
  }

  std::vector<ColorStateWithCost> states;

  ColorState output_state;

  // --- output bit depth = 8

  output_state = input_state;
  output_state.set_color_bits_per_pixel(8);
  if (output_state.has_alpha()) {
    output_state.bits_per_pixel_alpha = 8;
  }

  states.emplace_back(output_state, SpeedCosts_Unoptimized);

  return states;
}


Result<std::shared_ptr<HeifPixelImage>>
Op_to_sdr_planes::convert_colorspace(const std::shared_ptr<const HeifPixelImage>& input,
                                     const ColorState& input_state,
                                     const ColorState& target_state,
                                     const heif_color_conversion_options& options,
                                     const heif_color_conversion_options_ext& options_ext,
                                     const heif_security_limits* limits) const
{

  auto outimg = std::make_shared<HeifPixelImage>();

  outimg->create(input->get_width(),
                 input->get_height(),
                 input->get_colorspace(),
                 input->get_chroma_format());

  for (heif_channel channel : {heif_channel_Y,
                               heif_channel_Cb,
                               heif_channel_Cr,
                               heif_channel_R,
                               heif_channel_G,
                               heif_channel_B,
                               heif_channel_Alpha}) {
    if (input->has_channel(channel)) {
      int input_bits = input->get_bits_per_pixel(channel);
      int input_bytes = bytes_per_sample_for_bit_depth(input_bits);

      if (input_bytes == 2) {
        uint32_t width = input->get_width(channel);
        uint32_t height = input->get_height(channel);
        if (auto err = outimg->add_channel(channel, width, height, 8, limits)) {
          return err;
        }

        int shift = input_bits - 8;

        const uint16_t* p_in;
        size_t stride_in;
        p_in = (uint16_t*) input->get_channel_memory(channel, &stride_in);
        stride_in /= 2;

        uint8_t* p_out;
        size_t stride_out;
        p_out = outimg->get_channel_memory(channel, &stride_out);

        for (uint32_t y = 0; y < height; y++)
          for (uint32_t x = 0; x < width; x++) {
            int in = p_in[y * stride_in + x];
            p_out[y * stride_out + x] = (uint8_t) (in >> shift); // TODO: I think no rounding here, but am not sure.
          }
      } else if (input_bits < 8) {
        uint32_t width = input->get_width(channel);
        uint32_t height = input->get_height(channel);
        if (auto err = outimg->add_channel(channel, width, height, 8, limits)) {
          return err;
        }

        // We also want to support converting inputs with < 4 bits per pixel covering the whole output range.
        // E.g. a 1-bit input should map to the output 0x00 / 0xFF.
        // We do so by constructing a fixed-point multiplication factor that effectively shifts and combines the input to
        // a string of bits that completely fills the output.
        //
        // Example: input 3 bit.
        // Factor (binary): 00100100|10010010
        // Input copies:    AAABBBCC|CDDDEEE0
        //                  \      /
        //                   output

        assert(input_bits > 0 && input_bits < 8);
        auto bit = static_cast<uint16_t>(1 << (16 - input_bits));
        uint16_t mulFactor = bit;

        for (;;) {
          bit >>= input_bits;
          if (!bit) {
            break;
          }

          mulFactor |= bit;
        }

        size_t stride_in;
        const uint8_t* p_in = input->get_channel_memory(channel, &stride_in);

        size_t stride_out;
        uint8_t* p_out = outimg->get_channel_memory(channel, &stride_out);

        for (uint32_t y = 0; y < height; y++)
          for (uint32_t x = 0; x < width; x++) {
            int in = p_in[y * stride_in + x];
            p_out[y * stride_out + x] = (uint8_t) ((in * mulFactor) >> 8);
          }
      } else if (input_bits == 8) {
        if (auto err = outimg->copy_new_channel_from(input, channel, channel, limits)) {
          return err;
        }
      } else {
        return Error{heif_error_Unsupported_feature,
                     heif_suberror_Unsupported_bit_depth,
                     "Op_to_sdr_planes: only 8- and 16-bit sample storage is supported"};
      }
    }
  }

  return outimg;
}

