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
#include "libheif/heif.h"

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
