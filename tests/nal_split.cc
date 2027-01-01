/*
  libheif unit tests - NAL unit splitter

  MIT License

  Copyright (c) 2026 Dirk Farin <dirk.farin@gmail.com>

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
#include "codecs/avc_boxes.h"
#include "codecs/avc_dec.h"
#include "codecs/decoder.h"
#include "codecs/hevc_boxes.h"
#include "codecs/hevc_dec.h"
#include "codecs/vvc_boxes.h"
#include "codecs/vvc_dec.h"

#include <cstdint>
#include <memory>
#include <vector>

TEST_CASE("split_nal_units: two well-formed NAL units") {
  std::vector<uint8_t> buf{
      0x00, 0x00, 0x00, 0x03, 0xAA, 0xBB, 0xCC,   // NAL of 3 bytes
      0x00, 0x00, 0x00, 0x02, 0xDD, 0xEE};        // NAL of 2 bytes
  auto units = split_nal_units_4byte_length_prefixed(buf.data(), buf.size());
  REQUIRE(units.size() == 2);
  REQUIRE(units[0].second == 3);
  REQUIRE(units[0].first[0] == 0xAA);
  REQUIRE(units[1].second == 2);
  REQUIRE(units[1].first[0] == 0xDD);
}

TEST_CASE("split_nal_units: length running past the end stops cleanly") {
  // First NAL is fine; second declares 100 bytes but only 2 remain.
  std::vector<uint8_t> buf{
      0x00, 0x00, 0x00, 0x01, 0xAA,
      0x00, 0x00, 0x00, 0x64, 0xBB, 0xCC};
  auto units = split_nal_units_4byte_length_prefixed(buf.data(), buf.size());
  REQUIRE(units.size() == 1);
  REQUIRE(units[0].second == 1);
  REQUIRE(units[0].first[0] == 0xAA);
}

TEST_CASE("split_nal_units: zero-length NAL is skipped, parsing continues") {
  std::vector<uint8_t> buf{
      0x00, 0x00, 0x00, 0x00,                     // zero-length NAL
      0x00, 0x00, 0x00, 0x01, 0x7E};              // 1-byte NAL
  auto units = split_nal_units_4byte_length_prefixed(buf.data(), buf.size());
  REQUIRE(units.size() == 1);
  REQUIRE(units[0].second == 1);
  REQUIRE(units[0].first[0] == 0x7E);
}

TEST_CASE("split_nal_units: a lone truncated length prefix yields nothing") {
  std::vector<uint8_t> buf{0x00, 0x00, 0x00};  // fewer than 4 bytes
  auto units = split_nal_units_4byte_length_prefixed(buf.data(), buf.size());
  REQUIRE(units.empty());
}

TEST_CASE("split_nal_units: empty input yields nothing") {
  auto units = split_nal_units_4byte_length_prefixed(nullptr, 0);
  REQUIRE(units.empty());
}


// Decoder configured with a NAL unit length size as it can be declared in the avcC/hvcC/vvcC.
static std::unique_ptr<Decoder> decoder_with_nal_length_size(heif_compression_format format, uint8_t length_size)
{
  if (format == heif_compression_AVC) {
    auto avcC = std::make_shared<Box_avcC>();
    avcC->get_configuration().lengthSize = length_size;
    return std::make_unique<Decoder_AVC>(avcC);
  }
  else if (format == heif_compression_HEVC) {
    auto hvcC = std::make_shared<Box_hvcC>();
    hvcC->get_configuration().m_length_size = length_size;
    return std::make_unique<Decoder_HEVC>(hvcC);
  }
  else {
    auto vvcC = std::make_shared<Box_vvcC>();
    vvcC->get_configuration().LengthSizeMinusOne = static_cast<uint8_t>(length_size - 1);
    return std::make_unique<Decoder_VVC>(vvcC);
  }
}

TEST_CASE("NAL unit lengths of the image data are expanded to 4 bytes") {
  const std::vector<uint8_t> config{0x00, 0x00, 0x00, 0x02, 0x11, 0x22};
  const std::vector<std::vector<uint8_t>> nals{{0xAA, 0xBB, 0xCC}, {0xDD, 0xEE}};

  auto format = GENERATE(heif_compression_AVC, heif_compression_HEVC, heif_compression_VVC);
  uint8_t length_size = GENERATE(uint8_t{1}, uint8_t{2}, uint8_t{3}, uint8_t{4});
  CAPTURE(format, int{length_size});

  std::vector<uint8_t> data = config;
  std::vector<uint8_t> expected = config;
  for (const auto& nal : nals) {
    data.insert(data.end(), length_size - 1, 0);
    data.push_back(static_cast<uint8_t>(nal.size()));
    data.insert(data.end(), nal.begin(), nal.end());

    expected.insert(expected.end(), 3, 0);
    expected.push_back(static_cast<uint8_t>(nal.size()));
    expected.insert(expected.end(), nal.begin(), nal.end());
  }

  auto decoder = decoder_with_nal_length_size(format, length_size);
  REQUIRE(!decoder->prepare_compressed_data_for_decoding(data, config.size()));
  REQUIRE(data == expected);
}

TEST_CASE("Truncated image data with 2-byte NAL unit lengths is rejected") {
  auto decoder = decoder_with_nal_length_size(heif_compression_HEVC, 2);

  std::vector<uint8_t> truncated_nal{0x00, 0x03, 0xAA, 0xBB};
  REQUIRE(decoder->prepare_compressed_data_for_decoding(truncated_nal, 0));

  std::vector<uint8_t> truncated_length{0x00, 0x01, 0xAA, 0x00};
  REQUIRE(decoder->prepare_compressed_data_for_decoding(truncated_length, 0));
}

TEST_CASE("Image data with too many short NAL units is rejected") {
  auto decoder = decoder_with_nal_length_size(heif_compression_HEVC, 1);

  std::vector<uint8_t> data(2 * 65536, 1);  // 65536 NAL units of 1 byte
  std::vector<uint8_t> one_more(2 * 65537, 1);

  REQUIRE(!decoder->prepare_compressed_data_for_decoding(data, 0));
  REQUIRE(decoder->prepare_compressed_data_for_decoding(one_more, 0));
}
