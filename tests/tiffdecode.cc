/*
  libheifio TIFF decode unit tests

  MIT License

  Copyright (c) 2024 Brad Hards <bradh@frogmouth.net>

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
#include <cstdint>
#include <tiffio.h>
#include <iostream>
#include "heifio/decoder.h"
#include "heifio/decoder_tiff.h"
#include "test_utils.h"
#include "libheif/heif.h"
#include "libheif/api_structs.h"

void checkMono(InputImage input_image) {
  REQUIRE(input_image.orientation == heif_orientation_normal);
  REQUIRE(input_image.image != nullptr);
  const heif_image* image = input_image.image.get();
  REQUIRE(heif_image_get_colorspace(image) == heif_colorspace_monochrome);
  REQUIRE(heif_image_get_chroma_format(image) == heif_chroma_monochrome);
  REQUIRE(heif_image_get_width(image, heif_channel_Y) == 128);
  REQUIRE(heif_image_get_height(image, heif_channel_Y) == 64);
  REQUIRE(heif_image_get_bits_per_pixel(image, heif_channel_Y) == 8);
  REQUIRE(heif_image_get_bits_per_pixel_range(image, heif_channel_Y) == 8);
  REQUIRE(heif_image_has_channel(image, heif_channel_Y) == 1);
  REQUIRE(heif_image_has_channel(image, heif_channel_R) == 0);
  REQUIRE(heif_image_has_channel(image, heif_channel_G) == 0);
  REQUIRE(heif_image_has_channel(image, heif_channel_B) == 0);
  REQUIRE(heif_image_has_channel(image, heif_channel_interleaved) == 0);
  REQUIRE(heif_image_has_channel(image, heif_channel_Cr) == 0);
  REQUIRE(heif_image_has_channel(image, heif_channel_Cb) == 0);
}

TEST_CASE("mono8") {
  InputImage input_image;
  std::string path = get_path_for_heifio_test_file("mono.tif");
  heif_error err = loadTIFF(path.c_str(), 10, &input_image);
  REQUIRE(err.code == heif_error_Ok);
  checkMono(input_image);
}

TEST_CASE("mono8planar") {
  InputImage input_image;
  std::string path = get_path_for_heifio_test_file("mono_planar.tif");
  heif_error err = loadTIFF(path.c_str(), 10, &input_image);
  REQUIRE(err.code == heif_error_Ok);
  checkMono(input_image);
}

void checkRGB(InputImage input_image) {
  REQUIRE(input_image.orientation == heif_orientation_normal);
  REQUIRE(input_image.image != nullptr);
  const struct heif_image* image = input_image.image.get();
  REQUIRE(heif_image_get_colorspace(image) == heif_colorspace_RGB);
  REQUIRE(heif_image_get_chroma_format(image) == heif_chroma_interleaved_RGB);
  REQUIRE(heif_image_get_width(image, heif_channel_interleaved) == 32);
  REQUIRE(heif_image_get_height(image, heif_channel_interleaved) == 10);
  REQUIRE(heif_image_get_bits_per_pixel(image, heif_channel_interleaved) == 24);
  REQUIRE(heif_image_get_bits_per_pixel_range(image, heif_channel_interleaved) == 8);
  REQUIRE(heif_image_has_channel(image, heif_channel_Y) == 0);
  REQUIRE(heif_image_has_channel(image, heif_channel_R) == 0);
  REQUIRE(heif_image_has_channel(image, heif_channel_G) == 0);
  REQUIRE(heif_image_has_channel(image, heif_channel_B) == 0);
  REQUIRE(heif_image_has_channel(image, heif_channel_interleaved) == 1);
  REQUIRE(heif_image_has_channel(image, heif_channel_Cr) == 0);
  REQUIRE(heif_image_has_channel(image, heif_channel_Cb) == 0);
}

TEST_CASE("rgb") {
  InputImage input_image;
  std::string path = get_path_for_heifio_test_file("rgb.tif");
  heif_error err = loadTIFF(path.c_str(), 10, &input_image);
  REQUIRE(err.code == heif_error_Ok);
  checkRGB(input_image);
}

TEST_CASE("rgb_planar") {
  InputImage input_image;
  std::string path = get_path_for_heifio_test_file("rgb_planar.tif");
  heif_error err = loadTIFF(path.c_str(), 10, &input_image);
  REQUIRE(err.code == heif_error_Ok);
  checkRGB(input_image);
}


TEST_CASE("16-bit Deflate RGB strips") {
  if (!TIFFIsCODECConfigured(COMPRESSION_ADOBE_DEFLATE)) {
    SKIP("TIFF Deflate codec unavailable");
  }

  // Both 3x5 fixtures use two rows per strip and end with a one-row strip.
  for (const char* name : {"rgb16-zip-contiguous.tif", "rgb16-zip-separate.tif"}) {
    CAPTURE(name);
    InputImage input;
    const auto path = get_path_for_heifio_test_file(name);
    REQUIRE(loadTIFF(path.c_str(), 10, &input).code == heif_error_Ok);
    const auto* image = input.image.get();
    REQUIRE(heif_image_get_width(image, heif_channel_interleaved) == 3);
    REQUIRE(heif_image_get_height(image, heif_channel_interleaved) == 5);
    size_t stride;
    const auto* plane = heif_image_get_plane_readonly2(image, heif_channel_interleaved, &stride);
    REQUIRE(plane != nullptr);
    for (int y = 0; y < 5; ++y) {
      const auto* row = reinterpret_cast<const uint16_t*>(plane + y * stride);
      for (int x = 0; x < 3; ++x) {
        for (int c = 0; c < 3; ++c) {
          REQUIRE(row[3 * x + c] == (c + 1) * 128 + y * 8 + x);
        }
      }
    }
  }
}

TEST_CASE("Deflate strip fallback matches scanline decoding") {
  if (!TIFFIsCODECConfigured(COMPRESSION_ADOBE_DEFLATE)) {
    SKIP("TIFF Deflate codec unavailable");
  }

  // Same pixels as rgb16-zip-contiguous.tif. The middle strip uses a stored
  // Deflate block with the final byte of its zlib trailer omitted.
  const auto path = get_path_for_heifio_test_file("rgb16-zip-short-trailer.tif");
  std::unique_ptr<TIFF, decltype(&TIFFClose)> reference(TIFFOpen(path.c_str(), "r"), &TIFFClose);
  REQUIRE(reference != nullptr);
  uint16_t expected[5][9];
  REQUIRE(TIFFScanlineSize(reference.get()) == sizeof(expected[0]));
  InputImage input;
  const auto err = loadTIFF(path.c_str(), 16, &input);
  for (uint32_t y = 0; y < 5; ++y) {
    if (TIFFReadScanline(reference.get(), expected[y], y, 0) < 0) {
      // Some codec versions reject the short trailer even in scanline mode.
      REQUIRE(err.code == heif_error_Invalid_input);
      return;
    }
  }

  REQUIRE(err.code == heif_error_Ok);
  REQUIRE(heif_image_get_width(input.image.get(), heif_channel_interleaved) == 3);
  REQUIRE(heif_image_get_height(input.image.get(), heif_channel_interleaved) == 5);
  size_t stride;
  const auto* plane = heif_image_get_plane_readonly2(input.image.get(), heif_channel_interleaved, &stride);
  REQUIRE(plane != nullptr);
  for (size_t y = 0; y < 5; ++y) {
    const auto* row = reinterpret_cast<const uint16_t*>(plane + y * stride);
    for (size_t i = 0; i < 9; ++i) {
      REQUIRE(row[i] == expected[y][i]);
    }
  }
}

void checkRGBA(InputImage input_image) {
  REQUIRE(input_image.orientation == heif_orientation_normal);
  REQUIRE(input_image.image != nullptr);
  const heif_image* image = input_image.image.get();
  REQUIRE(heif_image_get_colorspace(image) == heif_colorspace_RGB);
  REQUIRE(heif_image_get_chroma_format(image) == heif_chroma_interleaved_RGBA);
  REQUIRE(heif_image_get_width(image, heif_channel_interleaved) == 32);
  REQUIRE(heif_image_get_height(image, heif_channel_interleaved) == 10);
  REQUIRE(heif_image_get_bits_per_pixel(image, heif_channel_interleaved) == 32);
  REQUIRE(heif_image_get_bits_per_pixel_range(image, heif_channel_interleaved) == 8);
  REQUIRE(heif_image_has_channel(image, heif_channel_Y) == 0);
  REQUIRE(heif_image_has_channel(image, heif_channel_R) == 0);
  REQUIRE(heif_image_has_channel(image, heif_channel_G) == 0);
  REQUIRE(heif_image_has_channel(image, heif_channel_B) == 0);
  REQUIRE(heif_image_has_channel(image, heif_channel_interleaved) == 1);
  REQUIRE(heif_image_has_channel(image, heif_channel_Cr) == 0);
  REQUIRE(heif_image_has_channel(image, heif_channel_Cb) == 0);
}

TEST_CASE("rgba") {
  InputImage input_image;
  std::string path = get_path_for_heifio_test_file("rgba.tif");
  heif_error err = loadTIFF(path.c_str(), 10, &input_image);
  REQUIRE(err.code == heif_error_Ok);
  checkRGBA(input_image);
}

TEST_CASE("rgba_planar") {
  InputImage input_image;
  std::string path = get_path_for_heifio_test_file("rgba_planar.tif");
  heif_error err = loadTIFF(path.c_str(), 10, &input_image);
  REQUIRE(err.code == heif_error_Ok);
  checkRGBA(input_image);
}