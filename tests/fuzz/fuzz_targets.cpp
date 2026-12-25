// libFuzzer targets for the untrusted-input parsers (architecture §9). One source, one target per
// IE_FUZZ_TARGET value. A target must never crash, hang or trip AddressSanitizer on any input;
// rejecting the input with an Error is the expected outcome for almost all of them.
#include <cstddef>
#include <cstdint>
#include <span>

#include "ie/format/image.h"
#include "ie/format/pack.h"

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
  const std::span<const uint8_t> in(data, size);
#if IE_FUZZ_TARGET == 1  // fuzz_pack: the whole reader, small budgets so hostile sizes stay cheap
  ie::format::ReadOptions o;
  o.maxDecodedBytes = 64ull << 20;
  o.maxPagePixels = 4ull << 20;
  (void)ie::format::readPack(in, o);
#elif IE_FUZZ_TARGET == 2  // fuzz_json: strict JSON, then manifest structure + semantics
  if (auto text = ie::format::decodeUtf8Strict(in))
    if (auto json = ie::format::parseStrictJson(*text)) {
      (void)ie::format::readManifest(*json);
      (void)ie::format::validateSilhouette(*json, 16, 4);
    }
#elif IE_FUZZ_TARGET == 3  // fuzz_png
  (void)ie::format::decodePng(in, 4ull << 20);
#elif IE_FUZZ_TARGET == 4  // fuzz_webp: header checks, then libwebp
  (void)ie::format::decodeWebp(in, 4ull << 20);
#else
#error "IE_FUZZ_TARGET must be 1..4"
#endif
  return 0;
}
