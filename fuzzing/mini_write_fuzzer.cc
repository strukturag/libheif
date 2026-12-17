/*
 * HEIF codec.
 * Copyright (c) 2026 Google LLC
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

/*
 * Fuzz harness for the compact 'mini' box write direction
 * (heif_context_set_write_mini_format(), heif_context_write()) and the
 * resulting read-back path (Box_mini creation, 'mini' box serialisation and
 * re-expansion).  No existing target writes files at all, so the entire
 * write half of file.cc / mini.cc / context.cc is dark in the coverage
 * reports (mini.cc alone: 757 dark lines at 20261126).
 *
 * Threat model: applications save images with libheif from content that can
 * be attacker-influenced; the writer must never corrupt memory, hang or
 * produce a file that misrepresents the stored image, whatever data it is
 * given.  The harness fuzzes the pixel content and a few bounded producer
 * parameters (dimensions, codec choice among the installed mini-compatible
 * encoders, mini on/off, decode re-check).
 *
 * Invariant checked: a file written from a context re-reads with the same
 * primary-image dimensions, both for the compact 'mini' format and for the
 * standard fallback format.  The written 'mini' box must also re-expand to a
 * decodable image.  A violation is a real logic bug in the write/convert
 * path, not an accepted-production-behaviour quirk: the mini format is
 * documented as a lossless container-level alternative representation.
 */

#include <fuzzer/FuzzedDataProvider.h>

#include <cstdint>
#include <vector>

#include "libheif/heif.h"

namespace {

constexpr int kMinDim = 16;
constexpr int kMaxDim = 96;

class MemoryWriter
{
public:
  heif_error write(const void* data, size_t size)
  {
    try {
      m_buffer.insert(m_buffer.end(), static_cast<const uint8_t*>(data),
                      static_cast<const uint8_t*>(data) + size);
      return heif_error{heif_error_Ok, heif_suberror_Unspecified, nullptr};
    }
    catch (...) {
      return heif_error{heif_error_Encoding_error, heif_suberror_Unspecified, "oom"};
    }
  }

  const std::vector<uint8_t>& buffer() const { return m_buffer; }

private:
  std::vector<uint8_t> m_buffer;
};

heif_error writer_callback(heif_context*, const void* data, size_t size, void* userdata)
{
  return static_cast<MemoryWriter*>(userdata)->write(data, size);
}

heif_error write_context(heif_context* ctx, std::vector<uint8_t>* out)
{
  MemoryWriter writer;
  heif_writer writer_iface;
  writer_iface.writer_api_version = 1;
  writer_iface.write = writer_callback;
  heif_error err = heif_context_write(ctx, &writer_iface, &writer);
  if (err.code == heif_error_Ok) {
    *out = writer.buffer();
  }
  return err;
}

}  // namespace

// The checksum intentionally relies on unsigned FNV-1a wrap-around.  The
// fuzzing build enables the integer sanitizer with recovery disabled
// (FUZZING_COMPILE_OPTIONS in CMakeLists.txt), which would otherwise abort
// the target on every successful decode before the write path is reached;
// exempt the hashing helpers from that instrumentation.
#if defined(__clang__)
#define LIBHEIF_FUZZ_NO_SANITIZE_INTEGER __attribute__((no_sanitize("integer")))
#elif defined(__GNUC__)
#define LIBHEIF_FUZZ_NO_SANITIZE_INTEGER __attribute__((no_sanitize_integer))
#else
#define LIBHEIF_FUZZ_NO_SANITIZE_INTEGER
#endif

// Computes a checksum over the decoded image planes (plane geometry included).
// Two decodes of the same coded image must produce identical pixels; the mini
// format is documented as a container-level lossless representation, so the
// decoded planes of a file written in mini format must match the standard
// format reference exactly.
static LIBHEIF_FUZZ_NO_SANITIZE_INTEGER std::vector<uint8_t> hash_decoded_planes(heif_image* image)
{
  uint64_t h = 1469598103934665603ULL;
  auto mix = [&h](const uint8_t* bytes, size_t n) LIBHEIF_FUZZ_NO_SANITIZE_INTEGER {
    for (size_t i = 0; i < n; i++) {
      h ^= bytes[i];
      h *= 1099511628211ULL;
    }
  };

  const heif_channel channels[3] = {heif_channel_Y, heif_channel_Cb, heif_channel_Cr};
  for (heif_channel channel : channels) {
    int plane_width = heif_image_get_width(image, channel);
    int plane_height = heif_image_get_height(image, channel);
    int stride = 0;
    uint8_t* plane = heif_image_get_plane(image, channel, &stride);
    if (!plane || stride <= 0) {
      continue;
    }

    // Fold the plane geometry into the checksum so that a plane delivered
    // with a different size or layout cannot cancel out in the data.
    uint8_t geometry[12];
    for (int i = 0; i < 4; i++) {
      geometry[i] = static_cast<uint8_t>((plane_width >> (8 * i)) & 0xff);
      geometry[4 + i] = static_cast<uint8_t>((plane_height >> (8 * i)) & 0xff);
      geometry[8 + i] = static_cast<uint8_t>((stride >> (8 * i)) & 0xff);
    }
    mix(geometry, sizeof(geometry));
    for (int y = 0; y < plane_height; y++) {
      mix(plane + static_cast<size_t>(y) * static_cast<size_t>(stride),
          static_cast<size_t>(plane_width));
    }
  }

  std::vector<uint8_t> checksum(8);
  for (int i = 0; i < 8; i++) {
    checksum[i] = static_cast<uint8_t>((h >> (8 * i)) & 0xff);
  }
  return checksum;
}

// Re-reads a written file and checks the primary image still has the encoded
// dimensions; optionally decodes it (exercises 'mini' box re-expansion and
// the image decode path).  When decoded_checksum is not null and the image
// was decoded, it receives a checksum over the decoded planes so the caller
// can compare the standard-format reference against the mini output.
static void check_roundtrip(const std::vector<uint8_t>& file, int width, int height,
                            bool decode_check, std::vector<uint8_t>* decoded_checksum = nullptr)
{
  heif_context* rctx = heif_context_alloc();
  if (!rctx) {
    abort();  // cannot even allocate a read context: real bug
  }
  if (heif_context_read_from_memory(rctx, file.data(), file.size(), nullptr).code !=
      heif_error_Ok) {
    heif_context_free(rctx);
    // check_roundtrip() runs only after heif_context_write() reported
    // success, so a read error here means the writer emitted output that
    // libheif itself cannot consume: real serialization bug.
    abort();  // successfully written output cannot be reread
  }

  heif_image_handle* handle = nullptr;
  if (heif_context_get_primary_image_handle(rctx, &handle).code != heif_error_Ok ||
      !handle) {
    heif_context_free(rctx);
    // A successful read does not guarantee a usable image: a writer
    // regression can leave invalid codec properties behind, in which case
    // the primary item is retained as an error item and the handle lookup
    // fails. Accepting that would skip every invariant below.
    abort();  // written output has no usable primary image
  }

  int rw = heif_image_handle_get_width(handle);
  int rh = heif_image_handle_get_height(handle);

  // Container-level invariant: the written file must describe an image of
  // the same dimensions we encoded, in both mini and standard format.
  if (rw != width || rh != height) {
    heif_image_handle_release(handle);
    heif_context_free(rctx);
    abort();  // write/read round trip changed the image geometry: real bug
  }

  if (decode_check) {
    heif_image* image = nullptr;
    heif_error derr = heif_decode_image(handle, &image, heif_colorspace_YCbCr,
                                        heif_chroma_420, nullptr);
    if (derr.subcode == heif_suberror_No_matching_decoder_installed) {
      // No decoder plugin for this codec in the current build: the
      // decodability invariant cannot be checked here.  An encoder-only
      // build reaches this through Decoder::require_decoder_plugin(),
      // which reports Plugin_loading_error + this subcode, so the
      // exemption must match on the subcode alone.
      heif_image_handle_release(handle);
      heif_context_free(rctx);
      return;
    }
    if (derr.code != heif_error_Ok || !image) {
      heif_image_handle_release(handle);
      heif_context_free(rctx);
      // decode_check was requested and a decoder is available, so a decode
      // failure means the written coded data is corrupt: real bug.
      abort();  // written image failed to decode
    }
    if (heif_image_get_width(image, heif_channel_Y) != width ||
        heif_image_get_height(image, heif_channel_Y) != height) {
      heif_image_release(image);
      heif_image_handle_release(handle);
      heif_context_free(rctx);
      abort();  // decoded geometry differs from the encoded geometry
    }
    if (decoded_checksum != nullptr) {
      *decoded_checksum = hash_decoded_planes(image);
    }
    heif_image_release(image);
  }
  heif_image_handle_release(handle);
  heif_context_free(rctx);
}

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size)
{
  FuzzedDataProvider fdp(data, size);

  const int width = fdp.ConsumeIntegralInRange<int>(kMinDim, kMaxDim);
  const int height = fdp.ConsumeIntegralInRange<int>(kMinDim, kMaxDim);
  const bool decode_check = fdp.ConsumeBool();
  // Preference between the installed mini-compatible codecs (0: AV1,
  // 1: HEVC). Consumed here, before the payload swallows the rest of the
  // input, so both mini branches stay reachable.
  const uint8_t codec_pick = fdp.ConsumeIntegralInRange<uint8_t>(0, 1);
  std::vector<uint8_t> payload = fdp.ConsumeRemainingBytes<uint8_t>();

  heif_context* ctx = heif_context_alloc();
  if (!ctx) {
    return 0;
  }

  // Build the source image.
  heif_image* image = nullptr;
  if (heif_image_create(width, height, heif_colorspace_YCbCr, heif_chroma_420,
                        &image).code != heif_error_Ok) {
    heif_context_free(ctx);
    return 0;
  }

  const int cw = (width + 1) / 2;
  const int ch = (height + 1) / 2;
  bool ok = heif_image_add_plane(image, heif_channel_Y, width, height, 8).code ==
                heif_error_Ok &&
            heif_image_add_plane(image, heif_channel_Cb, cw, ch, 8).code ==
                heif_error_Ok &&
            heif_image_add_plane(image, heif_channel_Cr, cw, ch, 8).code ==
                heif_error_Ok;

  if (ok) {
    const struct
    {
      heif_channel channel;
      int w;
      int h;
    } planes[3] = {{heif_channel_Y, width, height},
                   {heif_channel_Cb, cw, ch},
                   {heif_channel_Cr, cw, ch}};
    for (const auto& p : planes) {
      int stride = 0;
      uint8_t* plane = heif_image_get_plane(image, p.channel, &stride);
      if (!plane) {
        ok = false;
        break;
      }
      for (int y = 0; y < p.h; y++) {
        for (int x = 0; x < p.w; x++) {
          size_t idx = (static_cast<size_t>(y) * static_cast<size_t>(p.w) +
                        static_cast<size_t>(x)) %
                       (payload.empty() ? 1 : payload.size());
          plane[static_cast<size_t>(y) * stride + x] =
              payload.empty() ? static_cast<uint8_t>(x ^ y) : payload[idx];
        }
      }
    }
  }

  if (!ok) {
    heif_image_release(image);
    heif_context_free(ctx);
    return 0;
  }

  // 'Box_mini::can_convert_to_mini()' only accepts av01/hvc1 primary items.
  // The input picks the starting codec among the installed AV1/HEVC encoders
  // so both 'mini' branches (av01 and hvc1) are reachable; if neither codec
  // is built in, fall back to the uncompressed encoder, whose output stays
  // on the standard-box write path.
  const heif_compression_format codecs[2] = {heif_compression_AV1,
                                             heif_compression_HEVC};
  heif_encoder* encoder = nullptr;
  for (uint8_t i = 0; i < 2; ++i) {
    const heif_compression_format codec = codecs[(codec_pick + i) % 2];
    if (heif_context_get_encoder_for_format(ctx, codec, &encoder).code ==
            heif_error_Ok &&
        encoder) {
      break;
    }
  }
  if (!encoder) {
    if (heif_context_get_encoder_for_format(ctx, heif_compression_uncompressed,
                                            &encoder).code != heif_error_Ok) {
      encoder = nullptr;
    }
  }
  if (encoder) {
    if (heif_context_encode_image(ctx, image, encoder, nullptr, nullptr).code !=
        heif_error_Ok) {
      ok = false;
    }
    heif_encoder_release(encoder);
  }
  else {
    ok = false;
  }
  heif_image_release(image);
  if (!ok) {
    heif_context_free(ctx);
    return 0;
  }

  // Write the standard-format reference first: a successful 'mini' write
  // re-brands the context's ftyp to 'mif3' and does not undo that when the
  // flag is turned back off, so writing the reference second would inherit
  // the 'mif3' brand and not be a clean standard-format file.
  heif_context_set_write_mini_format(ctx, 0);
  std::vector<uint8_t> std_file;
  std::vector<uint8_t> std_pixels;
  {
    heif_error err = write_context(ctx, &std_file);
    if (err.code != heif_error_Ok || std_file.empty()) {
      heif_context_free(ctx);
      // The context is fully encoded and bounded and the in-process writer
      // only fails on allocation, so an error or empty output is a
      // serialization regression: real bug.
      abort();  // standard-format write produced no usable output
    }
    check_roundtrip(std_file, width, height, decode_check, &std_pixels);
  }

  // ... and then in the compact 'mini' format (falls back to standard boxes
  // if the content cannot be represented as 'mini').
  heif_context_set_write_mini_format(ctx, 1);
  std::vector<uint8_t> mini_file;
  std::vector<uint8_t> mini_pixels;
  {
    heif_error err = write_context(ctx, &mini_file);
    if (err.code != heif_error_Ok || mini_file.empty()) {
      heif_context_free(ctx);
      // See the standard write above: this context must serialize.
      abort();  // mini write produced no usable output
    }
    check_roundtrip(mini_file, width, height, decode_check, &mini_pixels);
  }

  // The mini format stores the same coded image in a compact container, so
  // when both files decode, the decoded pixels must be identical.  A
  // checksum mismatch means the mini write path altered the image content.
  // An empty checksum means the image was not decoded (no decoder installed
  // for the codec in this build), in which case the comparison is skipped.
  if (!std_pixels.empty() && !mini_pixels.empty() && std_pixels != mini_pixels) {
    heif_context_free(ctx);
    abort();  // mini conversion changed the decoded pixels
  }

  heif_context_free(ctx);
  return 0;
}
