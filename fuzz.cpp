// Fuzz tests for the COBS codec.
//
// These are part of cobs-test if the COBS_FUZZTEST CMake option is on. Each FUZZ_TEST normally runs for about a second.
// To fuzz one for longer, also turn on FUZZTEST_FUZZING_MODE and use, for example:
//   cobs-test --fuzz=Fuzz.RoundTrip --fuzz_for=60s
//
// Each buffer is a heap allocation of exactly the right size so that the address sanitizer, which is enabled by
// FUZZTEST_FUZZING_MODE, can detect an overrun of a single byte.

#include <gtest/gtest.h>

#include <algorithm>
#include <cstddef>
#include <forward_list>
#include <iterator>
#include <ostream>
#include <ranges>
#include <sstream>
#include <string>
#include <vector>

#include "cobs.hpp"
#include "fuzztest/fuzztest.h"

namespace cobs {

void PrintTo(decode_status status, std::ostream* os);  // Defined in main.cpp

}  // end namespace cobs

namespace {

using bytes = std::vector<std::byte>;
using enum cobs::decode_status;

constexpr auto zero = std::byte{0};

// ---- Helpers ----

struct encoded {
  bytes output;
  std::size_t consumed;  // The number of input bytes consumed
};

// Encodes src into an output of exactly 'capacity' bytes.
encoded encode(bytes const& src, std::size_t const capacity) {
  bytes const in{src};  // Has no spare capacity
  bytes out(capacity);
  auto const [ein, eout] = cobs::encode(in, out);
  return {.output = {std::begin(out), eout}, .consumed = static_cast<std::size_t>(ein - std::begin(in))};
}

// Returns the whole of src encoded, without a delimiter.
bytes encode(bytes const& src) {
  return encode(src, cobs::required_size(src)).output;
}

struct decoded {
  cobs::decode_status status;
  bytes output;
  std::size_t consumed;  // The number of input bytes consumed
};

// Decodes src into an output of exactly 'capacity' bytes.
decoded decode(bytes const& src, std::size_t const capacity) {
  bytes const in{src};  // Has no spare capacity
  bytes out(capacity);
  auto const [din, dout, status] = cobs::decode(in, out);
  return {
      .status = status, .output = {std::begin(out), dout}, .consumed = static_cast<std::size_t>(din - std::begin(in))};
}

// Returns the first 'size' bytes of src, or all of it if there are fewer.
bytes prefix(bytes const& src, std::size_t const size) {
  return src | std::views::take(size) | std::ranges::to<std::vector>();
}

// ---- Properties ----

void RoundTrip(bytes const& src) {
  auto const enc = encode(src, cobs::required_size(src));
  EXPECT_EQ(enc.consumed, src.size());
  EXPECT_GT(enc.output.size(), src.size());
  EXPECT_FALSE(std::ranges::contains(enc.output, zero));

  auto const dec = decode(enc.output, src.size());
  EXPECT_EQ(dec.status, no_delimiter);
  EXPECT_EQ(dec.output, src);
  EXPECT_EQ(dec.consumed, enc.output.size());
}

void RoundTripWithDelimiter(bytes const& src) {
  auto frame = encode(src);
  frame.push_back(zero);
  auto const dec = decode(frame, src.size());
  EXPECT_EQ(dec.status, complete);
  EXPECT_EQ(dec.output, src);
  EXPECT_EQ(dec.consumed, frame.size());
}

void EncodeToExactSize(bytes const& src) {
  auto const expected = encode(src);
  auto const enc = encode(src, expected.size());
  EXPECT_EQ(enc.output, expected);
  EXPECT_EQ(enc.consumed, src.size());
}

void EncodeToNoSpace(bytes const& src) {
  auto const enc = encode(src, 0);
  EXPECT_EQ(enc.output, bytes{});
  EXPECT_EQ(enc.consumed, 0U);
}

// Encoding to an output that is too small gives the encoding of a prefix. 'missing' selects how much too small.
void EncodeToShortOutput(bytes const& src, std::size_t const missing) {
  auto const full_size = encode(src).size();
  auto const capacity = full_size - missing % full_size;  // In the range [1, full_size]
  auto const enc = encode(src, capacity);
  EXPECT_EQ(enc.consumed == src.size(), capacity == full_size);

  auto const dec = decode(enc.output, enc.consumed);
  EXPECT_EQ(dec.status, no_delimiter);
  EXPECT_EQ(dec.output.size(), enc.consumed);
  EXPECT_EQ(dec.output, prefix(src, enc.consumed));
}

// Decoding to an output that is too small gives a prefix of the data. 'src' must not be empty.
void DecodeToShortOutput(bytes const& src, std::size_t const missing) {
  auto const frame = encode(src);
  auto const capacity = src.size() - 1 - missing % src.size();  // In the range [0, src.size())
  auto const dec = decode(frame, capacity);
  EXPECT_EQ(dec.status, output_full);
  EXPECT_EQ(dec.output, prefix(src, capacity));
  EXPECT_LT(dec.consumed, frame.size());
}

// Decoding a frame that was cut short gives a prefix and is never 'complete'.
void DecodeCutFrame(bytes const& src, std::size_t const missing) {
  auto const frame = encode(src);
  auto const cut = prefix(frame, frame.size() - 1 - missing % frame.size());
  auto const dec = decode(cut, src.size());
  EXPECT_TRUE(dec.status == incomplete || dec.status == no_delimiter) << testing::PrintToString(dec.status);
  EXPECT_EQ(dec.output, prefix(src, dec.output.size()));
  EXPECT_EQ(dec.consumed, cut.size());
}

void DecodeInPlace(bytes const& src) {
  auto buffer = encode(src);
  auto const dec = cobs::decode(buffer, buffer);
  EXPECT_EQ(dec.status, no_delimiter);
  EXPECT_EQ(bytes(std::begin(buffer), dec.out), src);
}

// Uses the weakest iterators that are allowed.
void WeakIterators(bytes const& src) {
  auto const expected = encode(src);
  std::istringstream stream{src | std::views::transform([](std::byte const b) { return static_cast<char>(b); }) |
                            std::ranges::to<std::string>()};
  stream >> std::noskipws;
  std::forward_list<std::byte> frame(expected.size());
  auto const enc = cobs::encode(
      std::views::istream<char>(stream) | std::views::transform([](char const c) { return static_cast<std::byte>(c); }),
      frame);
  EXPECT_EQ(enc.out, std::end(frame));
  EXPECT_EQ(bytes(std::begin(frame), std::end(frame)), expected);

  bytes output;
  auto const dec =
      cobs::decode(std::begin(frame), std::end(frame), std::back_inserter(output), std::unreachable_sentinel);
  EXPECT_EQ(dec.status, no_delimiter);
  EXPECT_EQ(output, src);
}

// ---- Streams of delimited frames ----

void append_frame(bytes& stream, bytes const& encoded) {
  stream.append_range(encoded);
  stream.push_back(zero);
}

// Decodes every frame in the stream.
std::vector<decoded> decode_stream(bytes const& stream) {
  std::vector<decoded> results;
  for (auto rest = stream; !rest.empty();) {
    auto const& result = results.emplace_back(decode(rest, stream.size()));
    EXPECT_TRUE(result.status == complete || result.status == malformed) << testing::PrintToString(result.status);
    if (result.consumed == 0 || rest[result.consumed - 1] != zero) {
      ADD_FAILURE() << "decoding did not stop just past a delimiter";
      break;
    }
    rest.erase(std::begin(rest), std::begin(rest) + static_cast<std::ptrdiff_t>(result.consumed));
  }
  return results;
}

void Stream(std::vector<bytes> const& frames) {
  bytes stream;
  for (auto const& frame : frames) {
    append_frame(stream, encode(frame));
  }
  auto const results = decode_stream(stream);
  ASSERT_EQ(results.size(), frames.size());
  for (auto const& [result, frame] : std::views::zip(results, frames)) {
    EXPECT_EQ(result.status, complete);
    EXPECT_EQ(result.output, frame);
  }
}

enum class damage { replace, remove, insert };

void apply(damage const kind, bytes& frame, std::size_t const position, std::byte const value) {
  auto const pos = std::begin(frame) + static_cast<std::ptrdiff_t>(position % frame.size());
  switch (kind) {
  case damage::replace: *pos = value; break;
  case damage::remove: frame.erase(pos); break;
  case damage::insert: frame.insert(pos, value); break;
  }
}

// One byte of one frame is damaged, but not its delimiter. All of the other frames must survive.
void DamagedStream(std::vector<bytes> const& before, bytes const& damaged, std::vector<bytes> const& after,
                   damage const kind, std::size_t const position, std::byte const value) {
  bytes stream;
  for (auto const& frame : before) {
    append_frame(stream, encode(frame));
  }
  auto damaged_frame = encode(damaged);
  apply(kind, damaged_frame, position, value);
  append_frame(stream, damaged_frame);
  for (auto const& frame : after) {
    append_frame(stream, encode(frame));
  }

  auto const results = decode_stream(stream);
  // The damage can split a frame in two, so match the frames after it from the end
  ASSERT_GE(results.size(), before.size() + 1 + after.size());
  for (auto const& [result, frame] : std::views::zip(results, before)) {
    EXPECT_EQ(result.status, complete);
    EXPECT_EQ(result.output, frame);
  }
  for (auto const& [result, frame] : std::views::zip(results | std::views::reverse, after | std::views::reverse)) {
    EXPECT_EQ(result.status, complete);
    EXPECT_EQ(result.output, frame);
  }
}

// ---- Input domains ----

// A run of non-zero bytes followed by some zeros.
struct run {
  std::size_t length;
  std::size_t zeros;
};

bytes expand(std::vector<run> const& runs) {
  bytes result;
  for (auto const& [length, zeros] : runs) {
    for (auto const i : std::views::iota(std::size_t{0}, length)) {
      result.push_back(static_cast<std::byte>(1U + i % 255U));
    }
    result.insert(std::end(result), zeros, zero);
  }
  return result;
}

// Runs of any length up to a few blocks, but often within a byte or two of a whole number of blocks.
auto Runs() {
  auto const length = fuzztest::OneOf(fuzztest::InRange<std::size_t>(0, 600), fuzztest::InRange<std::size_t>(252, 256),
                                      fuzztest::InRange<std::size_t>(506, 510));
  auto const zeros = fuzztest::InRange<std::size_t>(0, 2);
  return fuzztest::Map(expand, fuzztest::VectorOf(fuzztest::StructOf<run>(length, zeros)).WithMaxSize(10));
}

auto Bytes() {
  return fuzztest::OneOf(
      fuzztest::Arbitrary<bytes>(),
      fuzztest::VectorOf(fuzztest::ElementOf({zero, std::byte{1}, std::byte{0xFE}, std::byte{0xFF}})), Runs());
}

auto NonEmptyBytes() {
  return fuzztest::Filter([](bytes const& b) { return !b.empty(); }, Bytes());
}

auto Frames() {
  return fuzztest::VectorOf(Bytes()).WithMaxSize(4);
}

FUZZ_TEST(Fuzz, RoundTrip).WithDomains(Bytes());
FUZZ_TEST(Fuzz, RoundTripWithDelimiter).WithDomains(Bytes());
FUZZ_TEST(Fuzz, EncodeToExactSize).WithDomains(Bytes());
FUZZ_TEST(Fuzz, EncodeToNoSpace).WithDomains(Bytes());
FUZZ_TEST(Fuzz, EncodeToShortOutput).WithDomains(Bytes(), fuzztest::Arbitrary<std::size_t>());
FUZZ_TEST(Fuzz, DecodeToShortOutput).WithDomains(NonEmptyBytes(), fuzztest::Arbitrary<std::size_t>());
FUZZ_TEST(Fuzz, DecodeCutFrame).WithDomains(Bytes(), fuzztest::Arbitrary<std::size_t>());
FUZZ_TEST(Fuzz, DecodeInPlace).WithDomains(Bytes());
FUZZ_TEST(Fuzz, WeakIterators).WithDomains(Bytes());
FUZZ_TEST(Fuzz, Stream).WithDomains(Frames());
FUZZ_TEST(Fuzz, DamagedStream)
    .WithDomains(Frames(), Bytes(), Frames(), fuzztest::ElementOf({damage::replace, damage::remove, damage::insert}),
                 fuzztest::Arbitrary<std::size_t>(),
                 fuzztest::OneOf(fuzztest::Just(zero), fuzztest::Arbitrary<std::byte>()));

// ---- Exhaustive tests of fixed sets of inputs ----

// Checks every property of a single input. 'missing' is how much too small the short outputs and the cut frame are.
void check_all(bytes const& src, std::size_t const missing) {
  SCOPED_TRACE("input: " + testing::PrintToString(src));
  RoundTrip(src);
  RoundTripWithDelimiter(src);
  EncodeToExactSize(src);
  EncodeToNoSpace(src);
  EncodeToShortOutput(src, missing);
  if (!src.empty()) {
    DecodeToShortOutput(src, missing);
  }
  DecodeCutFrame(src, missing);
  DecodeInPlace(src);
  WeakIterators(src);
}

// Every sequence of 00, 01, and FF of up to 10 bytes.
TEST(Exhaustive, ShortSequences) {
  constexpr std::byte values[] = {zero, std::byte{1}, std::byte{0xFF}};
  std::size_t combinations = 1;
  for (std::size_t size = 0; size <= 10; ++size, combinations *= std::size(values)) {
    for (std::size_t n = 0; n < combinations; ++n) {
      bytes src(size);
      auto rest = n;
      for (auto& b : src) {
        b = values[rest % std::size(values)];
        rest /= std::size(values);
      }
      check_all(src, n);
      ASSERT_FALSE(HasFailure());  // Stop at the first input that fails
    }
  }
}

// Every length of non-zero data across several blocks.
TEST(Exhaustive, NonZeroLengths) {
  for (auto size = std::size_t{0}; size <= 1100U; ++size) {
    check_all(bytes(size, std::byte{7}), 1);
    check_all(bytes(size, std::byte{7}), size / 2U);
    ASSERT_FALSE(HasFailure());
  }
}

// A single zero in every position.
TEST(Exhaustive, SingleZeroPositions) {
  for (auto_t size = std::size_t{1}; size <= 520U; ++size) {
    for (auto pos = std::size_t{0}; pos < size; ++pos) {
      bytes src(size, std::byte{7});
      src[pos] = zero;
      RoundTrip(src);
      RoundTripWithDelimiter(src);
      ASSERT_FALSE(HasFailure()) << "size " << size << ", position " << pos;
    }
  }
}

}  // end anonymous namespace
