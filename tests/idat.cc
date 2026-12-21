/*
  libheif Item Data Box (idat) unit tests

  MIT License

  Copyright (c) 2023 Brad Hards <bradh@frogmouth.net>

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
#include "box.h"
#include <cstdint>
#include <iostream>

TEST_CASE("idat bad") {
  std::vector<uint8_t> testData{0x00, 0x00, 0x00, 0x00, 'i',
                                'd',  'a',  't',  0x65};
  auto reader = std::make_shared<StreamReader_memory>(testData.data(),
                                                      testData.size(), false);

  BitstreamRange range(reader, testData.size());
  for (;;) {
    std::shared_ptr<Box> box;
    Error error = Box::read(range, &box, heif_get_global_security_limits());
    if (error != Error::Ok || range.error()) {
      break;
    }

    box->get_type();
    box->get_type_string();
    Indent indent;
    box->dump_to_string(indent);
  }
}


static std::shared_ptr<Box_idat> parse_idat(const std::vector<uint8_t>& data,
                                            std::shared_ptr<StreamReader>& reader)
{
  reader = std::make_shared<StreamReader_memory>(data.data(), data.size(), false);
  BitstreamRange range(reader, data.size());

  std::shared_ptr<Box> box;
  Error error = Box::read(range, &box, heif_get_global_security_limits());
  REQUIRE(error == Error::Ok);

  auto idat = std::dynamic_pointer_cast<Box_idat>(box);
  REQUIRE(idat);
  return idat;
}


TEST_CASE("idat read is bounded by the payload") {
  const heif_security_limits* limits = heif_get_global_security_limits();

  // idat with a 4-byte payload, followed by a 'free' box
  std::vector<uint8_t> testData{0x00, 0x00, 0x00, 0x0c, 'i', 'd', 'a', 't',
                                'd', 'a', 't', 'a',
                                0x00, 0x00, 0x00, 0x0c, 'f', 'r', 'e', 'e',
                                'n', 'e', 'x', 't'};

  std::shared_ptr<StreamReader> reader;
  auto idat = parse_idat(testData, reader);

  std::vector<uint8_t> out;
  REQUIRE(idat->read_data(reader, 0, 4, out, limits) == Error::Ok);
  REQUIRE(out == std::vector<uint8_t>{'d', 'a', 't', 'a'});

  out.clear();
  REQUIRE(idat->read_data(reader, 4, 0, out, limits) == Error::Ok);
  REQUIRE(out.empty());

  // these ranges extend into the following box
  REQUIRE(idat->read_data(reader, 0, 5, out, limits).error_code == heif_error_Invalid_input);
  REQUIRE(idat->read_data(reader, 4, 4, out, limits).error_code == heif_error_Invalid_input);
  REQUIRE(idat->read_data(reader, 2, 12, out, limits).error_code == heif_error_Invalid_input);
  REQUIRE(idat->read_data(reader, 5, 0, out, limits).error_code == heif_error_Invalid_input);
  REQUIRE(out.empty());
}


TEST_CASE("idat read with 64-bit box size is bounded by the payload") {
  const heif_security_limits* limits = heif_get_global_security_limits();

  // empty idat with a 16-byte header (largesize), followed by a 'free' box
  std::vector<uint8_t> testData{0x00, 0x00, 0x00, 0x01, 'i', 'd', 'a', 't',
                                0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x10,
                                0x00, 0x00, 0x00, 0x10, 'f', 'r', 'e', 'e',
                                'n', 'e', 'x', 't', 'b', 'o', 'x', '!'};

  std::shared_ptr<StreamReader> reader;
  auto idat = parse_idat(testData, reader);

  std::vector<uint8_t> out;
  REQUIRE(idat->read_data(reader, 0, 0, out, limits) == Error::Ok);
  REQUIRE(idat->read_data(reader, 0, 16, out, limits).error_code == heif_error_Invalid_input);
  REQUIRE(idat->read_data(reader, 0, 1, out, limits).error_code == heif_error_Invalid_input);
  REQUIRE(out.empty());
}
