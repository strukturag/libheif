/*
  SPDX-License-Identifier: MIT

  Permission is hereby granted, free of charge, to any person obtaining a copy
  of this software and associated documentation files (the "Software"), to deal
  in the Software without restriction, including without limitation the rights
  to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
  copies of the Software, and to permit persons to whom the Software is
  furnished to do so, subject to the following conditions:

  The above copyright notice and this permission notice shall be included in all
  copies or substantial portions of the Software.

  THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
  IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
  FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
  AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
  LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
  OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
  SOFTWARE.
*/

#include "catch_amalgamated.hpp"
#include "test_utils.h"

#include <cstring>

TEST_CASE("AV1 encoding uses explicit RGB colorimetry from an ICC cicp tag", "[av1][icc]")
{
  // Exercise the ICC header and tag table without depending on a color management library.
  uint8_t icc[156]{};
  icc[3] = sizeof(icc);
  icc[8] = 4;
  icc[9] = 0x40; // ICC v4.4
  std::memcpy(icc + 12, "mntrRGB ", 8);
  std::memcpy(icc + 36, "acsp", 4);
  icc[131] = 1;
  std::memcpy(icc + 132, "cicp", 4);
  icc[139] = 144;
  icc[143] = 12;
  std::memcpy(icc + 144, "cicp", 4);
  icc[152] = 12;
  icc[153] = 16;
  icc[155] = 1;

  auto expected_cp = heif_color_primaries_SMPTE_EG_432_1;
  auto expected_tc = heif_transfer_characteristic_ITU_R_BT_2100_0_PQ;
  heif_color_profile_nclx supplied{};
  bool use_input_profile = false;
  bool use_output_profile = false;
  SECTION("ICC alone") {}
  SECTION("tag offset outside the profile") {
    icc[136] = 0xff;
    expected_cp = heif_color_primaries_ITU_R_BT_709_5;
    expected_tc = heif_transfer_characteristic_IEC_61966_2_1;
  }
  SECTION("explicit input profile") { use_input_profile = true; }
  SECTION("explicit output profile") { use_output_profile = true; }
  if (use_input_profile || use_output_profile) {
    supplied.version = 1;
    expected_cp = heif_color_primaries_ITU_R_BT_2020_2_and_2100_0;
    supplied.color_primaries = expected_cp;
    expected_tc = heif_transfer_characteristic_ITU_R_BT_2100_0_HLG;
    supplied.transfer_characteristics = expected_tc;
    supplied.matrix_coefficients = heif_matrix_coefficients_ITU_R_BT_601_6;
    supplied.full_range_flag = 1;
  }

  if (!heif_have_decoder_for_format(heif_compression_AV1)) {
    SKIP("AV1 decoder unavailable");
  }
  heif_encoder* encoder = get_encoder_or_skip_test(heif_compression_AV1);
  heif_image* image;
  REQUIRE(heif_image_create(32, 32, heif_colorspace_RGB, heif_chroma_444, &image).code == heif_error_Ok);
  for (auto channel : {heif_channel_R, heif_channel_G, heif_channel_B}) {
    fill_new_plane(image, channel, 32, 32);
  }
  REQUIRE(heif_image_set_raw_color_profile(image, "prof", icc, sizeof(icc)).code == heif_error_Ok);
  if (use_input_profile) {
    REQUIRE(heif_image_set_nclx_color_profile(image, &supplied).code == heif_error_Ok);
  }
  auto* ctx = heif_context_alloc();
  auto* options = use_output_profile ? heif_encoding_options_alloc() : nullptr;
  if (options) {
    options->output_nclx_profile = &supplied;
  }
  REQUIRE(heif_context_encode_image(ctx, image, encoder, options, nullptr).code == heif_error_Ok);
  const auto path = get_tests_output_file_path("av1_icc_cicp.avif");
  REQUIRE(heif_context_write_to_file(ctx, path.c_str()).code == heif_error_Ok);
  if (options) {
    heif_encoding_options_free(options);
  }
  heif_context_free(ctx);
  heif_image_release(image);
  heif_encoder_release(encoder);

  auto* reader = get_context_for_local_file(path);
  auto* handle = get_primary_image_handle(reader);
  REQUIRE(heif_image_handle_get_raw_color_profile_size(handle) == sizeof(icc));
  heif_color_profile_nclx* profile = nullptr;
  REQUIRE(heif_image_handle_get_nclx_color_profile(handle, &profile).code == heif_error_Color_profile_does_not_exist);

  // Read the AV1 sequence header's color description without converting the decoder output.
  auto* decode_options = heif_decoding_options_alloc();
  decode_options->output_image_nclx_profile_passthrough = true;
  heif_image* decoded = nullptr;
  REQUIRE(heif_decode_image(handle, &decoded, heif_colorspace_undefined, heif_chroma_undefined, decode_options).code == heif_error_Ok);
  heif_decoding_options_free(decode_options);
  REQUIRE(heif_image_get_nclx_color_profile(decoded, &profile).code == heif_error_Ok);
  CHECK(profile->color_primaries == expected_cp);
  CHECK(profile->transfer_characteristics == expected_tc);
  CHECK(profile->matrix_coefficients == heif_matrix_coefficients_ITU_R_BT_601_6);
  CHECK(profile->full_range_flag == 1);
  heif_nclx_color_profile_free(profile);
  heif_image_release(decoded);
  heif_image_handle_release(handle);
  heif_context_free(reader);
}
