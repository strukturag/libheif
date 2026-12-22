/*
  libheif unit tests

  MIT License

  Copyright (c) 2026 Dirk Farin <dirk.farin@gmail.com>

  Permission is hereby granted, free of charge, to any person obtaining a copy
  of this software and associated files (the "Software"), to deal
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

// Regression test for iloc extents with an implicit length (extent_length == 0).
//
// Per ISO/IEC 14496-12, an extent_length of 0 means the length is implicit:
// for construction_method 0 the data runs to the end of the file, and for
// construction_method 1 to the end of the 'idat' box. libheif used to treat
// a parsed extent with length 0 as in-memory data, so such items decoded as
// empty and the file was rejected (see the "implied_grid" sample in issue #1983).
//
// This builds a 4x2 monochrome uncompressed ('unci') image with a single
// 4x2 tile, once with the data in 'idat' (construction_method=1) and once
// with the data in 'mdat' at the end of the file (construction_method=0),
// both with extent_length == 0, and checks that decoding yields the
// expected pixels.

#include "catch_amalgamated.hpp"
#include "libheif/heif.h"
#include "test_utils.h"

#include <cstdint>
#include <vector>

namespace {

constexpr uint32_t WIDTH = 4;
constexpr uint32_t HEIGHT = 2;

// Row-major pixel data: row0: 10 11 12 13, row1: 20 21 22 23.
const std::vector<uint8_t> kPixelData = {10, 11, 12, 13, 20, 21, 22, 23};

constexpr uint8_t kExpected[HEIGHT][WIDTH] = {
    {10, 11, 12, 13},
    {20, 21, 22, 23}};

std::vector<uint8_t> make_ftyp() {
  std::vector<uint8_t> payload;
  append_fourcc(payload, "mif1");
  put_u32_be(payload, 0);
  append_fourcc(payload, "mif1");
  append_fourcc(payload, "heic");
  return make_box("ftyp", payload);
}

std::vector<uint8_t> make_meta_common() {
  std::vector<uint8_t> hdlr_payload;
  put_u32_be(hdlr_payload, 0);
  append_fourcc(hdlr_payload, "pict");
  put_u32_be(hdlr_payload, 0);
  put_u32_be(hdlr_payload, 0);
  put_u32_be(hdlr_payload, 0);
  hdlr_payload.push_back(0);
  auto hdlr = make_box("hdlr", hdlr_payload, /*full=*/true);

  std::vector<uint8_t> pitm_payload;
  put_u16_be(pitm_payload, 1);
  auto pitm = make_box("pitm", pitm_payload, /*full=*/true);

  std::vector<uint8_t> infe_payload;
  put_u16_be(infe_payload, 1);
  put_u16_be(infe_payload, 0);
  append_fourcc(infe_payload, "unci");
  append_cstr(infe_payload, "");
  auto infe = make_box("infe", infe_payload, /*full=*/true, /*version=*/2);

  std::vector<uint8_t> iinf_payload;
  put_u16_be(iinf_payload, 1);
  append(iinf_payload, infe);
  auto iinf = make_box("iinf", iinf_payload, /*full=*/true);

  std::vector<uint8_t> ispe_payload;
  put_u32_be(ispe_payload, WIDTH);
  put_u32_be(ispe_payload, HEIGHT);
  auto ispe = make_box("ispe", ispe_payload, /*full=*/true);

  std::vector<uint8_t> cmpd_payload;
  put_u32_be(cmpd_payload, 1);
  put_u16_be(cmpd_payload, 0);
  auto cmpd = make_box("cmpd", cmpd_payload);

  std::vector<uint8_t> uncC_payload;
  put_u32_be(uncC_payload, 0); // profile
  put_u32_be(uncC_payload, 1); // component_count
  put_u16_be(uncC_payload, 0); // component_index
  uncC_payload.push_back(7);   // component_bit_depth_minus_one -> 8 bit
  uncC_payload.push_back(0);   // component_format (unsigned)
  uncC_payload.push_back(0);   // component_align_size
  uncC_payload.push_back(0);   // sampling_type (no subsampling)
  uncC_payload.push_back(0);   // interleave_type (component)
  uncC_payload.push_back(0);   // block_size
  uncC_payload.push_back(0);   // flags
  put_u32_be(uncC_payload, 0); // pixel_size
  put_u32_be(uncC_payload, 0); // row_align_size
  put_u32_be(uncC_payload, 0); // tile_align_size
  put_u32_be(uncC_payload, 0); // tile_widths_minus_one (single tile)
  put_u32_be(uncC_payload, 0); // tile_heights_minus_one
  auto uncC = make_box("uncC", uncC_payload, /*full=*/true);

  std::vector<uint8_t> ipco_payload;
  append(ipco_payload, ispe);
  append(ipco_payload, cmpd);
  append(ipco_payload, uncC);
  auto ipco = make_box("ipco", ipco_payload);

  std::vector<uint8_t> ipma_payload;
  put_u32_be(ipma_payload, 1); // entry_count
  put_u16_be(ipma_payload, 1); // item_ID 1
  ipma_payload.push_back(3);   // association_count
  ipma_payload.push_back(0x80 | 1); // essential, ispe
  ipma_payload.push_back(0x80 | 2); // essential, cmpd
  ipma_payload.push_back(0x80 | 3); // essential, uncC
  auto ipma = make_box("ipma", ipma_payload, /*full=*/true);

  std::vector<uint8_t> iprp_payload;
  append(iprp_payload, ipco);
  append(iprp_payload, ipma);
  auto iprp = make_box("iprp", iprp_payload);

  std::vector<uint8_t> meta_payload;
  append(meta_payload, hdlr);
  append(meta_payload, pitm);
  append(meta_payload, iinf);
  append(meta_payload, iprp);
  return meta_payload;
}

// iloc (version 1) for item 1, one extent with implicit length (0).
std::vector<uint8_t> make_iloc(uint8_t construction_method, uint32_t extent_offset) {
  std::vector<uint8_t> payload;
  put_u16_be(payload, (4 << 12) | (4 << 8) | (0 << 4) | 0); // offset_size=4, length_size=4
  put_u16_be(payload, 1);          // item_count
  put_u16_be(payload, 1);          // item_ID
  put_u16_be(payload, construction_method);
  put_u16_be(payload, 0);          // data_reference_index
  put_u16_be(payload, 1);          // extent_count
  put_u32_be(payload, extent_offset);
  put_u32_be(payload, 0);          // extent_length: implicit
  return make_box("iloc", payload, /*full=*/true, /*version=*/1);
}

void check_pixels(heif_image* img) {
  REQUIRE(heif_image_get_width(img, heif_channel_Y) == static_cast<int>(WIDTH));
  REQUIRE(heif_image_get_height(img, heif_channel_Y) == static_cast<int>(HEIGHT));

  int stride = 0;
  const uint8_t* plane = heif_image_get_plane_readonly(img, heif_channel_Y, &stride);
  REQUIRE(plane != nullptr);

  for (uint32_t y = 0; y < HEIGHT; y++) {
    for (uint32_t x = 0; x < WIDTH; x++) {
      INFO("pixel (" << x << "," << y << ")");
      REQUIRE(static_cast<int>(plane[y * stride + x]) == static_cast<int>(kExpected[y][x]));
    }
  }
}

void decode_and_check(const std::vector<uint8_t>& file) {
  heif_context* ctx = heif_context_alloc();
  REQUIRE(ctx != nullptr);

  heif_error err = heif_context_read_from_memory_without_copy(ctx, file.data(), file.size(), nullptr);
  REQUIRE(err.code == heif_error_Ok);

  heif_image_handle* handle = nullptr;
  err = heif_context_get_primary_image_handle(ctx, &handle);
  REQUIRE(err.code == heif_error_Ok);
  REQUIRE(handle != nullptr);

  heif_image* img = nullptr;
  err = heif_decode_image(handle, &img,
                          heif_colorspace_monochrome, heif_chroma_monochrome,
                          nullptr);
  INFO("decode error code: " << err.code);
  REQUIRE(err.code == heif_error_Ok);
  REQUIRE(img != nullptr);

  check_pixels(img);

  heif_image_release(img);
  heif_image_handle_release(handle);
  heif_context_free(ctx);
}

std::vector<uint8_t> build_idat_file() {
  std::vector<uint8_t> meta_payload = make_meta_common();
  append(meta_payload, make_iloc(1, 0));
  append(meta_payload, make_box("idat", kPixelData));
  auto meta = make_box("meta", meta_payload, /*full=*/true);

  std::vector<uint8_t> file;
  append(file, make_ftyp());
  append(file, meta);
  return file;
}

std::vector<uint8_t> build_mdat_file() {
  // The extent offset depends on the meta box size, which is fixed once the
  // iloc payload shape is fixed (changing the offset value does not change
  // the byte length), so measure it with a placeholder offset first.
  std::vector<uint8_t> meta_payload = make_meta_common();
  append(meta_payload, make_iloc(0, 0));
  auto meta = make_box("meta", meta_payload, /*full=*/true);
  const uint32_t mdat_payload_offset =
      static_cast<uint32_t>(make_ftyp().size() + meta.size() + 8); // + 8 for the mdat header

  meta_payload = make_meta_common();
  append(meta_payload, make_iloc(0, mdat_payload_offset));
  meta = make_box("meta", meta_payload, /*full=*/true);

  std::vector<uint8_t> file;
  append(file, make_ftyp());
  append(file, meta);
  append(file, make_box("mdat", kPixelData));
  return file;
}

} // namespace

TEST_CASE("iloc extent_length 0 in idat decodes correctly") {
  decode_and_check(build_idat_file());
}

TEST_CASE("iloc extent_length 0 in mdat decodes correctly") {
  decode_and_check(build_mdat_file());
}
