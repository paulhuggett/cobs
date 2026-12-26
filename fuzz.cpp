/// \file fuzz.cpp
/// \brief Fuzz tests for the COBS codec.
///
/// These are part of cobs-test if the COBS_FUZZTEST CMake option is on. Each FUZZ_TEST normally runs for about a
/// second. To fuzz one for longer, also turn on FUZZTEST_FUZZING_MODE and use, for example:
/// \code{.sh}
/// cobs-test --fuzz=Fuzz.RoundTrip --fuzz_for=60s
/// \endcode
///
/// Each buffer is a heap allocation of exactly the right size so that the address sanitizer, which is enabled by
/// FUZZTEST_FUZZING_MODE, can detect an overrun of a single byte.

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

void PrintTo(decode_status status, std::ostream* os);  // Defined in cobs-test.cpp

}  // end namespace cobs

namespace {

/// \brief A sequence of bytes.
using bytes = std::vector<std::byte>;
using enum cobs::decode_status;

/// \brief The frame delimiter.
constexpr auto zero = std::byte{0};

// ---- Helpers ----

/// \brief The result of encode().
struct encoded {
  bytes output;          ///< The data written
  std::size_t consumed;  ///< The number of input bytes consumed
};

/// \brief Encodes into an output of exactly \p capacity bytes.
///
/// \param src  The data to be encoded.
/// \param capacity  The size of the output in bytes.
/// \returns The encoded data and the amount of input consumed.
encoded encode(bytes const& src, std::size_t const capacity) {
  bytes const in{src};  // Has no spare capacity
  bytes out(capacity);
  auto const [ein, eout] = cobs::encode(in, out);
  return {.output = {std::begin(out), eout}, .consumed = static_cast<std::size_t>(ein - std::begin(in))};
}

/// \brief Encodes the whole of \p src.
///
/// \param src  The data to be encoded.
/// \returns The encoded data, without a delimiter.
bytes encode(bytes const& src) {
  return encode(src, cobs::required_size(src)).output;
}

/// \brief The result of decode().
struct decoded {
  cobs::decode_status status;  ///< The outcome
  bytes output;                ///< The data written
  std::size_t consumed;        ///< The number of input bytes consumed
};

/// \brief Decodes into an output of exactly \p capacity bytes.
///
/// \param src  The frame to be decoded.
/// \param capacity  The size of the output in bytes.
/// \returns The status, the decoded data, and the amount of input consumed.
decoded decode(bytes const& src, std::size_t const capacity) {
  bytes const in{src};  // Has no spare capacity
  bytes out(capacity);
  auto const [din, dout, status] = cobs::decode(in, out);
  return {
      .status = status, .output = {std::begin(out), dout}, .consumed = static_cast<std::size_t>(din - std::begin(in))};
}

/// \brief Returns the start of a sequence.
///
/// \param src  The sequence.
/// \param size  The number of bytes wanted.
/// \returns The first \p size bytes of \p src, or all of it if there are fewer.
bytes prefix(bytes const& src, std::size_t const size) {
  return src | std::views::take(size) | std::ranges::to<std::vector>();
}

// ---- Properties ----

/// \brief Encoding then decoding gives the original data.
///
/// \param src  The data to be tested.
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

/// \brief Encoding then decoding a delimited frame gives the original data.
///
/// \param src  The data to be tested.
void RoundTripWithDelimiter(bytes const& src) {
  auto frame = encode(src);
  frame.push_back(zero);
  auto const dec = decode(frame, src.size());
  EXPECT_EQ(dec.status, complete);
  EXPECT_EQ(dec.output, src);
  EXPECT_EQ(dec.consumed, frame.size());
}

/// \brief An output of exactly the encoded size is large enough.
///
/// \param src  The data to be tested.
void EncodeToExactSize(bytes const& src) {
  auto const expected = encode(src);
  auto const enc = encode(src, expected.size());
  EXPECT_EQ(enc.output, expected);
  EXPECT_EQ(enc.consumed, src.size());
}

/// \brief Encoding to an empty output does nothing.
///
/// \param src  The data to be tested.
void EncodeToNoSpace(bytes const& src) {
  auto const enc = encode(src, 0);
  EXPECT_EQ(enc.output, bytes{});
  EXPECT_EQ(enc.consumed, 0U);
}

/// \brief Encoding to an output that is too small gives the encoding of a prefix.
///
/// \param src  The data to be tested.
/// \param missing  Selects how much too small the output is.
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

/// \brief Decoding to an output that is too small gives a prefix of the data.
///
/// \param src  The data to be tested. Must not be empty.
/// \param missing  Selects how much too small the output is.
void DecodeToShortOutput(bytes const& src, std::size_t const missing) {
  auto const frame = encode(src);
  auto const capacity = src.size() - 1 - missing % src.size();  // In the range [0, src.size())
  auto const dec = decode(frame, capacity);
  EXPECT_EQ(dec.status, output_full);
  EXPECT_EQ(dec.output, prefix(src, capacity));
  EXPECT_LT(dec.consumed, frame.size());
}

/// \brief Decoding a frame that was cut short gives a prefix and is never 'complete'.
///
/// \param src  The data to be tested.
/// \param missing  Selects how much of the frame is cut.
void DecodeCutFrame(bytes const& src, std::size_t const missing) {
  auto const frame = encode(src);
  auto const cut = prefix(frame, frame.size() - 1 - missing % frame.size());
  auto const dec = decode(cut, src.size());
  EXPECT_TRUE(dec.status == incomplete || dec.status == no_delimiter) << testing::PrintToString(dec.status);
  EXPECT_EQ(dec.output, prefix(src, dec.output.size()));
  EXPECT_EQ(dec.consumed, cut.size());
}

/// \brief A frame can be decoded into its own buffer.
///
/// \param src  The data to be tested.
void DecodeInPlace(bytes const& src) {
  auto buffer = encode(src);
  auto const dec = cobs::decode(buffer, buffer);
  EXPECT_EQ(dec.status, no_delimiter);
  EXPECT_EQ(bytes(std::begin(buffer), dec.out), src);
}

/// \brief The codec works with the weakest iterators that are allowed.
///
/// \param src  The data to be tested.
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

/// \brief Appends a frame and its delimiter to a stream.
///
/// \param stream  The stream to be extended.
/// \param encoded  The encoded frame, without a delimiter.
void append_frame(bytes& stream, bytes const& encoded) {
  stream.append_range(encoded);
  stream.push_back(zero);
}

/// \brief Decodes every frame in a stream.
///
/// \param stream  A sequence of delimited frames.
/// \returns The result of decoding each frame.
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

/// \brief Every frame in a stream can be decoded.
///
/// \param frames  The data for each frame.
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

/// \brief A way to damage a frame.
enum class damage {
  replace,  ///< Replace a byte
  remove,   ///< Remove a byte
  insert    ///< Insert a byte
};

/// \brief Damages a frame.
///
/// \param kind  The type of damage.
/// \param frame  The frame to be damaged. Must not be empty.
/// \param position  Selects the byte to be damaged.
/// \param value  The byte to be written. Not used by damage::remove.
void apply(damage const kind, bytes& frame, std::size_t const position, std::byte const value) {
  auto const pos = std::begin(frame) + static_cast<std::ptrdiff_t>(position % frame.size());
  switch (kind) {
  case damage::replace: *pos = value; break;
  case damage::remove: frame.erase(pos); break;
  case damage::insert: frame.insert(pos, value); break;
  }
}

/// \brief Damage to one byte of a frame, other than its delimiter, does not affect the other frames.
///
/// \param before  The data for each frame before the damaged one.
/// \param damaged  The data for the damaged frame.
/// \param after  The data for each frame after the damaged one.
/// \param kind  The type of damage.
/// \param position  Selects the byte to be damaged.
/// \param value  The byte to be written. Not used by damage::remove.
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

/// \brief Decoding a stream in pieces gives the same results as decoding each whole frame.
///
/// \param stream  The stream to be decoded. Any bytes are allowed: the frames may be malformed or cut short.
/// \param in_sizes  The size of each piece of input. Used in rotation. Must not be empty.
/// \param out_sizes  The size of each output. Used in rotation. Must not be empty or contain zero.
void DecodeInPieces(bytes const& stream, std::vector<std::size_t> const& in_sizes,
                    std::vector<std::size_t> const& out_sizes) {
  cobs::decoder decoder;
  std::size_t pos = 0;  // The start of the next piece
  std::size_t in_count = 0;
  std::size_t out_count = 0;
  while (pos < stream.size()) {
    auto const expected =
        decode(bytes(std::begin(stream) + static_cast<std::ptrdiff_t>(pos), std::end(stream)), stream.size());
    auto const start = pos;
    bytes output;
    auto status = no_delimiter;
    do {
      auto const remaining = stream.size() - pos;
      // A piece may be empty, but only if the next isn't
      auto const wanted = in_sizes[in_count % in_sizes.size()] + in_count % 2U;
      ++in_count;
      auto const in_begin = std::begin(stream) + static_cast<std::ptrdiff_t>(pos);
      bytes const in(in_begin, in_begin + static_cast<std::ptrdiff_t>(std::min(wanted, remaining)));
      bytes out(out_sizes[out_count++ % out_sizes.size()]);
      auto const result = decoder.decode(in, out);
      output.insert(std::end(output), std::begin(out), result.out);
      pos += static_cast<std::size_t>(result.in - std::begin(in));
      status = result.status;
      if (status == no_delimiter || status == incomplete) {
        ASSERT_EQ(result.in, std::end(in));
      } else if (status == output_full) {
        ASSERT_EQ(result.out, std::end(out));
      }
    } while (status != complete && status != malformed && pos < stream.size());
    EXPECT_EQ(status, expected.status);
    EXPECT_EQ(output, expected.output);
    ASSERT_EQ(pos - start, expected.consumed);
  }
}

// ---- Input domains ----

/// \brief A run of non-zero bytes followed by some zeros.
struct run {
  std::size_t length;  ///< The number of non-zero bytes
  std::size_t zeros;   ///< The number of zeros
};

/// \brief Converts runs to the bytes that they describe.
///
/// \param runs  The runs to be converted.
/// \returns The contents of each run in order.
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

/// \brief Runs of any length up to a few blocks, but often within a byte or two of a whole number of blocks.
///
/// \returns A domain of bytes.
auto Runs() {
  auto const length = fuzztest::OneOf(fuzztest::InRange<std::size_t>(0, 600), fuzztest::InRange<std::size_t>(252, 256),
                                      fuzztest::InRange<std::size_t>(506, 510));
  auto const zeros = fuzztest::InRange<std::size_t>(0, 2);
  return fuzztest::Map(expand, fuzztest::VectorOf(fuzztest::StructOf<run>(length, zeros)).WithMaxSize(10));
}

/// \brief Data of any kind, including values and lengths that are significant to the codec.
///
/// \returns A domain of bytes.
auto Bytes() {
  return fuzztest::OneOf(
      fuzztest::Arbitrary<bytes>(),
      fuzztest::VectorOf(fuzztest::ElementOf({zero, std::byte{1}, std::byte{0xFE}, std::byte{0xFF}})), Runs());
}

/// \brief As Bytes(), but never empty.
///
/// \returns A domain of bytes.
auto NonEmptyBytes() {
  return fuzztest::Filter([](bytes const& b) { return !b.empty(); }, Bytes());
}

/// \brief The data for up to four frames.
///
/// \returns A domain of vectors of bytes.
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
FUZZ_TEST(Fuzz, DecodeInPieces)
    .WithDomains(Bytes(), fuzztest::VectorOf(fuzztest::InRange<std::size_t>(0, 300)).WithMinSize(1).WithMaxSize(8),
                 fuzztest::VectorOf(fuzztest::InRange<std::size_t>(1, 300)).WithMinSize(1).WithMaxSize(8));
FUZZ_TEST(Fuzz, DamagedStream)
    .WithDomains(Frames(), Bytes(), Frames(), fuzztest::ElementOf({damage::replace, damage::remove, damage::insert}),
                 fuzztest::Arbitrary<std::size_t>(),
                 fuzztest::OneOf(fuzztest::Just(zero), fuzztest::Arbitrary<std::byte>()));

// ---- Exhaustive tests of fixed sets of inputs ----

/// \brief Checks every property of a single input.
///
/// \param src  The data to be tested.
/// \param missing  Selects how much too small the short outputs and the cut frame are.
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
      DecodeInPieces(src, {1}, {1});
      DecodeInPieces(src, {0, 2}, {1, 3});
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
  for (auto size = std::size_t{1}; size <= 520U; ++size) {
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
