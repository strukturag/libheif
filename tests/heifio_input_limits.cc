/*
  libheifio input loader tests: files whose header asks for more than the limits allow.

  MIT License

  Copyright (c) 2026 Ilyas Mallah <github@ilyasm.dev>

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
#include "heifio/decoder.h"
#include "heifio/decoder_y4m.h"
#if HAVE_LIBTIFF
#include "heifio/decoder_tiff.h"
#endif
#include "libheif/heif.h"

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>


namespace {

// Writes the bytes to a file that is removed again at the end of the scope.
struct TempFile
{
  explicit TempFile(const std::string& name, const std::vector<uint8_t>& data) : path(name)
  {
    FILE* f = fopen(path.c_str(), "wb");
    REQUIRE(f != nullptr);
    fwrite(data.data(), 1, data.size(), f);
    fclose(f);
  }

  ~TempFile()
  {
    remove(path.c_str());
  }

  std::string path;
};

std::vector<uint8_t> y4m_file(const std::string& header, size_t frame_bytes)
{
  std::string text = "YUV4MPEG2 " + header + "\nFRAME\n";
  std::vector<uint8_t> data(text.begin(), text.end());
  data.resize(data.size() + frame_bytes, 0x55);
  return data;
}

}


TEST_CASE("y4m 4:2:0 frame")
{
  TempFile file("heifio_input_limits_ok.y4m", y4m_file("W5 H3 F25:1 C420jpeg", 5 * 3 + 2 * 3 * 2));

  InputImage input;
  heif_error err = loadY4M(file.path.c_str(), &input);
  REQUIRE(err.code == heif_error_Ok);
  REQUIRE(input.image != nullptr);

  const heif_image* image = input.image.get();
  REQUIRE(heif_image_get_width(image, heif_channel_Y) == 5);
  REQUIRE(heif_image_get_height(image, heif_channel_Y) == 3);
  REQUIRE(heif_image_get_width(image, heif_channel_Cb) == 3);
  REQUIRE(heif_image_get_height(image, heif_channel_Cb) == 2);
  REQUIRE(heif_image_get_width(image, heif_channel_Cr) == 3);
  REQUIRE(heif_image_get_height(image, heif_channel_Cr) == 2);

  size_t stride;
  const uint8_t* y = heif_image_get_plane_readonly2(image, heif_channel_Y, &stride);
  REQUIRE(y != nullptr);
  REQUIRE(y[2 * stride + 4] == 0x55);
}


TEST_CASE("y4m frame size at the limit of int")
{
  // This width is above the image size limit, and (w + 1) / 2 overflows for it.
  TempFile file("heifio_input_limits_intmax.y4m", y4m_file("W2147483647 H1 F25:1", 16));

  InputImage input;
  heif_error err = loadY4M(file.path.c_str(), &input);
  REQUIRE(err.code != heif_error_Ok);
  REQUIRE(input.image == nullptr);
}


TEST_CASE("y4m frame larger than the image size limit")
{
  TempFile file("heifio_input_limits_huge.y4m", y4m_file("W100000 H100000 F25:1", 16));

  InputImage input;
  heif_error err = loadY4M(file.path.c_str(), &input);
  REQUIRE(err.code == heif_error_Memory_allocation_error);
  REQUIRE(err.subcode == heif_suberror_Security_limit_exceeded);
  REQUIRE(input.image == nullptr);
}


TEST_CASE("y4m frame without size")
{
  TempFile zero("heifio_input_limits_zero.y4m", y4m_file("W0 H4 F25:1", 16));

  InputImage input;
  REQUIRE(loadY4M(zero.path.c_str(), &input).code != heif_error_Ok);
  REQUIRE(input.image == nullptr);
}


#if HAVE_LIBTIFF

namespace {

struct TiffEntry
{
  uint16_t tag;
  uint16_t type; // 3 = SHORT, 4 = LONG
  uint32_t value; // with a count of 2, two SHORT values in the low and high half
  uint32_t count = 1;
};

void put16(std::vector<uint8_t>& v, uint16_t x)
{
  v.push_back(uint8_t(x & 0xFF));
  v.push_back(uint8_t(x >> 8));
}

void put32(std::vector<uint8_t>& v, uint32_t x)
{
  put16(v, uint16_t(x & 0xFFFF));
  put16(v, uint16_t(x >> 16));
}

// A little-endian TIFF with one IFD whose values fit into the entries, followed by 'payload'.
std::vector<uint8_t> tiff_file(std::vector<TiffEntry> entries, const std::vector<uint8_t>& payload)
{
  std::sort(entries.begin(), entries.end(), [](const TiffEntry& a, const TiffEntry& b) { return a.tag < b.tag; });

  std::vector<uint8_t> v = {'I', 'I', 42, 0};
  put32(v, uint32_t(8 + payload.size()));
  v.insert(v.end(), payload.begin(), payload.end());
  put16(v, uint16_t(entries.size()));
  for (const TiffEntry& e : entries) {
    put16(v, e.tag);
    put16(v, e.type);
    put32(v, e.count);
    if (e.type == 3) {
      put16(v, uint16_t(e.value));
      put16(v, e.count == 2 ? uint16_t(e.value >> 16) : 0);
    }
    else {
      put32(v, e.value);
    }
  }
  put32(v, 0);
  return v;
}

// The 89 GB tile does not fit into the signed 32-bit tmsize_t of a 32-bit build. There libtiff reports a tile
// size of 0 or refuses the directory, and the loader rejects the file as invalid input.
void require_tile_rejected(const heif_error& err)
{
  if (sizeof(size_t) >= 8) {
    REQUIRE(err.code == heif_error_Memory_allocation_error);
    REQUIRE(err.subcode == heif_suberror_Security_limit_exceeded);
  }
  else {
    REQUIRE((err.code == heif_error_Memory_allocation_error || err.code == heif_error_Invalid_input));
  }
}

}


TEST_CASE("tiff tile that is far larger than the image")
{
  // 17x3 pixels, but a tile of 32 x 2801795088 pixels: 89 GB for a buffer of one tile in a file of 670 bytes.
  const std::vector<uint8_t> tile_data(512, 0);
  TempFile file("heifio_input_limits_tile.tif", tiff_file({
    {256, 4, 17}, {257, 4, 3}, {258, 3, 8}, {259, 3, 1}, {262, 3, 0}, {277, 3, 1}, {284, 3, 2},
    {322, 4, 32}, {323, 4, 2801795088u}, {324, 4, 8}, {325, 4, uint32_t(tile_data.size())}}, tile_data));

  InputImage input;
  heif_error err = loadTIFF(file.path.c_str(), 10, &input);
  require_tile_rejected(err);
  REQUIRE(input.image == nullptr);

  heif_error open_err{};
  std::unique_ptr<TiledTiffReader> reader = TiledTiffReader::open(file.path.c_str(), &open_err);
  if (reader) {
    heif_image* image = nullptr;
    err = reader->readTile(0, 0, 10, &image);
    require_tile_rejected(err);
    REQUIRE(image == nullptr);
  }
}


TEST_CASE("tiff YCbCr with 4:1:1 subsampling")
{
  // libheif has no chroma format with a horizontal subsampling of 4, so adding the Cb plane fails.
  const std::vector<uint8_t> strip(64, 0x80);
  TempFile file("heifio_input_limits_ycbcr411.tif", tiff_file({
    {256, 4, 5}, {257, 4, 4}, {258, 3, 8}, {259, 3, 1}, {262, 3, 6}, {273, 4, 8}, {277, 3, 3},
    {278, 4, 4}, {279, 4, uint32_t(strip.size())}, {284, 3, 1}, {530, 3, 4 | (1 << 16), 2}}, strip));

  InputImage input;
  heif_error err = loadTIFF(file.path.c_str(), 8, &input);
  REQUIRE(err.code == heif_error_Usage_error);
  REQUIRE(input.image == nullptr);
}


TEST_CASE("tiff scanline that is larger than the image size limit")
{
  // An uncompressed gray TIFF of 400000 x 400000 pixels with one strip of data.
  const std::vector<uint8_t> strip(64, 0);
  TempFile file("heifio_input_limits_dims.tif", tiff_file({
    {256, 4, 400000}, {257, 4, 400000}, {258, 3, 8}, {259, 3, 1}, {262, 3, 1}, {273, 4, 8},
    {277, 3, 1}, {278, 4, 400000}, {279, 4, uint32_t(strip.size())}}, strip));

  InputImage input;
  heif_error err = loadTIFF(file.path.c_str(), 10, &input);
  REQUIRE(err.code == heif_error_Memory_allocation_error);
  REQUIRE(err.subcode == heif_suberror_Security_limit_exceeded);
  REQUIRE(input.image == nullptr);
}

#endif
