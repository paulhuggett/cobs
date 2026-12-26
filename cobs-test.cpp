/// \file cobs-test.cpp
/// \brief Unit tests for the COBS codec.

// DUT
#include "cobs.hpp"

#include <algorithm>
#include <concepts>
#include <cstddef>
#include <iterator>
#include <limits>
#include <list>
#include <ostream>
#include <ranges>
#include <span>
#include <sstream>
#include <vector>

// Google test
#include <gmock/gmock.h>
#include <gtest/gtest.h>

namespace cobs {

/// \brief Writes the name of a status. Found by Google Test to describe a failure.
///
/// \param status  The status to be written.
/// \param os  The stream to which the name is written.
void PrintTo(decode_status const status, std::ostream* const os) {
  switch (status) {
  case decode_status::complete: *os << "complete"; return;
  case decode_status::no_delimiter: *os << "no_delimiter"; return;
  case decode_status::incomplete: *os << "incomplete"; return;
  case decode_status::output_full: *os << "output_full"; return;
  case decode_status::malformed: *os << "malformed"; return;
  }
  *os << "unknown decode_status";
}

}  // end namespace cobs

namespace {

/// \brief A sequence of bytes.
using bytes = std::vector<std::byte>;
using enum cobs::decode_status;

/// \brief A std::byte literal. Fails to compile if the value is out of range.
///
/// \param arg  The value of the literal.
/// \returns The value as a std::byte.
consteval std::byte operator""_b(unsigned long long arg) {
  if (arg > 0xFFU) {
    throw "byte literal out of range";  // Fails to compile
  }
  return static_cast<std::byte>(arg);
}

/// \brief Returns the values in the range [from, to), each modulo 256.
///
/// \param from  The first value.
/// \param to  One past the last value.
/// \returns The sequence of values.
bytes iota(unsigned const from, unsigned const to) {
  auto const values = std::views::iota(from, to) |
                      std::views::transform([](unsigned const v) { return static_cast<std::byte>(v % 256U); });
  return bytes(values.begin(), values.end());
}

/// \brief Joins sequences of bytes.
///
/// \tparam Parts  The type of each sequence: always bytes.
/// \param parts  The sequences to be joined.
/// \returns The contents of each of \p parts in order.
template <std::same_as<bytes>... Parts> bytes concat(Parts const&... parts) {
  bytes result;
  (result.insert(std::end(result), std::begin(parts), std::end(parts)), ...);
  return result;
}

/// \brief An output of fixed capacity, followed by guard bytes that detect an overrun.
class guarded_output {
public:
  /// \param capacity  The size of the output in bytes.
  /// \param guard_size  The number of guard bytes.
  guarded_output(std::size_t const capacity, std::size_t const guard_size)
      : capacity_{capacity}, buffer_(capacity + guard_size, guard) {}

  /// \returns The output, excluding the guard bytes.
  std::span<std::byte> span() { return std::span{buffer_}.first(capacity_); }
  /// \brief Returns the data written. Checks that nothing was written beyond the capacity.
  ///
  /// \param end  The end of the data written.
  /// \returns The output up to \p end.
  bytes written(std::span<std::byte>::iterator const end) {
    EXPECT_THAT(std::span{buffer_}.subspan(capacity_), testing::Each(guard)) << "wrote beyond the end of the output";
    return {std::begin(span()), end};
  }

private:
  static constexpr auto guard = std::byte{0xA5};  ///< The value of each guard byte
  std::size_t capacity_;                          ///< The size of the output in bytes
  bytes buffer_;                                  ///< The output followed by the guard bytes
};

/// \brief The result of encode().
struct encoded {
  bytes output;             ///< The data written
  std::ptrdiff_t consumed;  ///< The number of input bytes consumed
};

/// \brief Encodes into an output of exactly \p capacity bytes.
///
/// \param src  The data to be encoded.
/// \param capacity  The size of the output in bytes.
/// \returns The encoded data and the amount of input consumed.
encoded encode(bytes const& src, std::size_t const capacity) {
  guarded_output out{capacity, cobs::required_size(src)};
  auto const [ein, eout] = cobs::encode(src, out.span());
  return {.output = out.written(eout), .consumed = std::distance(std::begin(src), ein)};
}

/// \brief The result of decode().
struct decoded {
  cobs::decode_status status;  ///< The outcome
  bytes output;                ///< The data written
  std::ptrdiff_t consumed;     ///< The number of input bytes consumed
};

/// \brief Decodes into an output of exactly \p capacity bytes.
///
/// \param src  The frame to be decoded.
/// \param capacity  The size of the output in bytes.
/// \returns The status, the decoded data, and the amount of input consumed.
decoded decode(bytes const& src, std::size_t const capacity) {
  guarded_output out{capacity, src.size()};
  auto const [din, dout, status] = cobs::decode(src, out.span());
  return {.status = status, .output = out.written(dout), .consumed = std::distance(std::begin(src), din)};
}

// ---- Data and its encoded form: each is tested in both directions ----

/// \brief Data and its encoded form.
struct example {
  char const* name;  ///< The name of the example
  bytes plain;       ///< The data
  bytes encoded;     ///< The data's encoded form, without a delimiter

  /// \brief Writes the example's name. Used for the test's name and to describe a failure.
  ///
  /// \param e  The example.
  /// \param os  The stream to which the name is written.
  friend void PrintTo(example const& e, std::ostream* const os) { *os << e.name; }
};

/// \brief Tests that are run for each example.
class Example : public testing::TestWithParam<example> {};

TEST_P(Example, Encode) {
  auto const& [name, plain, encoded] = GetParam();
  auto const [output, consumed] = encode(plain, cobs::required_size(plain));
  EXPECT_EQ(output, encoded);
  EXPECT_EQ(consumed, std::ssize(plain));
}

TEST_P(Example, DecodeWithoutDelimiter) {
  auto const& [name, plain, encoded] = GetParam();
  auto const [status, output, consumed] = decode(encoded, plain.size());
  EXPECT_EQ(status, no_delimiter);
  EXPECT_EQ(output, plain);
  EXPECT_EQ(consumed, std::ssize(encoded));
}

TEST_P(Example, DecodeWithDelimiter) {
  auto const& [name, plain, encoded] = GetParam();
  auto const [status, output, consumed] = decode(concat(encoded, bytes{0x00_b}), plain.size());
  EXPECT_EQ(status, complete);
  EXPECT_EQ(output, plain);
  EXPECT_EQ(consumed, std::ssize(encoded) + 1);
}

INSTANTIATE_TEST_SUITE_P(
    Cobs, Example,
    testing::Values(
        // 00 -> 01 01
        example{"OneZero", {0x00_b}, {0x01_b, 0x01_b}},
        // 00 00 -> 01 01 01
        example{"TwoZeros", {0x00_b, 0x00_b}, {0x01_b, 0x01_b, 0x01_b}},
        // 00 11 00 -> 01 02 11 01
        example{"DataBetweenZeros", {0x00_b, 0x11_b, 0x00_b}, {0x01_b, 0x02_b, 0x11_b, 0x01_b}},
        // 11 22 00 33 -> 03 11 22 02 33
        example{"ZeroBetweenData", {0x11_b, 0x22_b, 0x00_b, 0x33_b}, {0x03_b, 0x11_b, 0x22_b, 0x02_b, 0x33_b}},
        // 11 22 33 44 -> 05 11 22 33 44
        example{"NoZeros", {0x11_b, 0x22_b, 0x33_b, 0x44_b}, {0x05_b, 0x11_b, 0x22_b, 0x33_b, 0x44_b}},
        // 11 00 00 00 -> 02 11 01 01 01
        example{"TrailingZeros", {0x11_b, 0x00_b, 0x00_b, 0x00_b}, {0x02_b, 0x11_b, 0x01_b, 0x01_b, 0x01_b}},
        // 01 02 03 ... FD FE -> FF 01 02 03 ... FD FE
        example{"FullBlock", iota(0x01, 0xFF), concat(bytes{0xFF_b}, iota(0x01, 0xFF))},
        // 00 01 02 ... FC FD FE -> 01 FF 01 02 ... FC FD FE
        example{"ZeroThenFullBlock", iota(0x00, 0xFF), concat(bytes{0x01_b, 0xFF_b}, iota(0x01, 0xFF))},
        // 01 02 03 ... FD FE FF -> FF 01 02 03 ... FD FE 02 FF
        example{"FullBlockThenData", iota(0x01, 0x100), concat(bytes{0xFF_b}, iota(0x01, 0xFF), bytes{0x02_b, 0xFF_b})},
        // 02 03 04 ... FE FF 00 -> FF 02 03 04 ... FE FF 01 01
        example{"FullBlockThenZero", iota(0x02, 0x101),
                concat(bytes{0xFF_b}, iota(0x02, 0x100), bytes{0x01_b, 0x01_b})},
        // 03 04 05 ... FF 00 01 -> FE 03 04 05 ... FF 02 01
        example{"ZeroEndsBlockOneByteShortOfFull", iota(0x03, 0x102),
                concat(bytes{0xFE_b}, iota(0x03, 0x100), bytes{0x02_b, 0x01_b})}),
    testing::PrintToStringParamName());

// ---- Encoding to an output of limited size ----

TEST(Encode, FullBlockFitsOutputExactly) {
  auto const actual = encode(iota(0x01, 0xFF), 255);
  EXPECT_EQ(actual.output, concat(bytes{0xFF_b}, iota(0x01, 0xFF)));
  EXPECT_EQ(actual.consumed, 254);
}

TEST(Encode, OutputFilledByFullBlockWithMoreInput) {
  auto const actual = encode(bytes(600, 0x11_b), 255);
  EXPECT_EQ(actual.output, concat(bytes{0xFF_b}, bytes(254, 0x11_b)));
  EXPECT_EQ(actual.consumed, 254);
}

// There is room for the next code byte, but not for any data.
TEST(Encode, OneSpareByteAfterFullBlockWithMoreInput) {
  auto const actual = encode(bytes(600, 0x11_b), 256);
  EXPECT_EQ(actual.output, concat(bytes{0xFF_b}, bytes(254, 0x11_b), bytes{0x01_b}));
  EXPECT_EQ(actual.consumed, 254);
}

TEST(Encode, NoOutputSpace) {
  auto const actual = encode({0x11_b}, 0);
  EXPECT_EQ(actual.output, bytes{});
  EXPECT_EQ(actual.consumed, 0);
}

TEST(Encode, NoInputAndNoOutputSpace) {
  auto const actual = encode({}, 0);
  EXPECT_EQ(actual.output, bytes{});
  EXPECT_EQ(actual.consumed, 0);
}

// ---- Encode's iterator requirements ----

TEST(Encode, SinglePassInputAndForwardOnlyOutput) {
  std::istringstream stream{"ab"};
  std::list<std::byte> out(3);
  cobs::encode(
      std::views::istream<char>(stream) | std::views::transform([](char const c) { return static_cast<std::byte>(c); }),
      out);
  EXPECT_THAT(out, testing::ElementsAre(0x03_b, 0x61_b, 0x62_b));
}

/// \brief True if encode() accepts the same iterator for its input and output.
///
/// \tparam T  The iterator type.
template <typename T>
concept encodable_to_itself = requires(T p) { cobs::encode(p, p, p, p); };

TEST(Encode, OutputMustBeWritable) {
  static_assert(encodable_to_itself<std::byte*>);
  static_assert(!encodable_to_itself<std::byte const*>);
}

// ---- Decoding ----

TEST(Decode, DelimiterIsConsumedWithoutSpareOutput) {
  auto const actual = decode({0x02_b, 0x11_b, 0x00_b}, 1);
  EXPECT_EQ(actual.status, complete);
  EXPECT_EQ(actual.output, bytes{0x11_b});
  EXPECT_EQ(actual.consumed, 3);
}

TEST(Decode, DelimiterIsConsumedWithSpareOutput) {
  auto const actual = decode({0x02_b, 0x11_b, 0x00_b}, 2);
  EXPECT_EQ(actual.status, complete);
  EXPECT_EQ(actual.output, bytes{0x11_b});
  EXPECT_EQ(actual.consumed, 3);
}

TEST(Decode, EmptyFrameNeedsNoOutput) {
  auto const actual = decode({0x01_b, 0x00_b}, 0);
  EXPECT_EQ(actual.status, complete);
  EXPECT_EQ(actual.output, bytes{});
  EXPECT_EQ(actual.consumed, 2);
}

TEST(Decode, StopsAtEndOfFirstFrame) {
  auto const actual = decode({0x02_b, 0x11_b, 0x00_b, 0x02_b, 0x22_b, 0x00_b}, 8);
  EXPECT_EQ(actual.status, complete);
  EXPECT_EQ(actual.output, bytes{0x11_b});
  EXPECT_EQ(actual.consumed, 3);
}

TEST(Decode, OnlyDelimiter) {
  auto const actual = decode({0x00_b}, 1);
  EXPECT_EQ(actual.status, complete);
  EXPECT_EQ(actual.output, bytes{});
  EXPECT_EQ(actual.consumed, 1);
}

TEST(Decode, NoInput) {
  auto const actual = decode({}, 1);
  EXPECT_EQ(actual.status, no_delimiter);
  EXPECT_EQ(actual.output, bytes{});
  EXPECT_EQ(actual.consumed, 0);
}

TEST(Decode, TrailingOneAfterFullBlockAddsNothing) {
  auto const actual = decode(concat(bytes{0xFF_b}, bytes(254, 0x11_b), bytes{0x01_b}), 254);
  EXPECT_EQ(actual.status, no_delimiter);
  EXPECT_EQ(actual.output, bytes(254, 0x11_b));
  EXPECT_EQ(actual.consumed, 256);
}

TEST(Decode, InputEndsInsideBlock) {
  auto const actual = decode({0x05_b, 0x11_b, 0x22_b}, 8);
  EXPECT_EQ(actual.status, incomplete);
  EXPECT_EQ(actual.output, (bytes{0x11_b, 0x22_b}));
  EXPECT_EQ(actual.consumed, 3);
}

TEST(Decode, ZeroInsideBlockEndsFrame) {
  auto const actual = decode({0x05_b, 0x11_b, 0x00_b, 0x02_b, 0x33_b, 0x00_b}, 8);
  EXPECT_EQ(actual.status, malformed);
  EXPECT_EQ(actual.output, bytes{0x11_b});
  EXPECT_EQ(actual.consumed, 3);
}

TEST(Decode, OutputFillsInsideBlock) {
  auto const actual = decode({0x03_b, 0x11_b, 0x22_b}, 1);
  EXPECT_EQ(actual.status, output_full);
  EXPECT_EQ(actual.output, bytes{0x11_b});
  EXPECT_EQ(actual.consumed, 2);
}

TEST(Decode, OutputFillsBeforeEncodedZero) {
  auto const actual = decode({0x02_b, 0x11_b, 0x02_b, 0x22_b}, 1);
  EXPECT_EQ(actual.status, output_full);
  EXPECT_EQ(actual.output, bytes{0x11_b});
  EXPECT_EQ(actual.consumed, 2);
}

// ---- The frame 03 11 22 02 33 00 cut short at each point. Only the whole frame is 'complete' ----

TEST(DecodeCutFrame, AfterFirstCode) {
  auto const actual = decode({0x03_b}, 8);
  EXPECT_EQ(actual.status, incomplete);
  EXPECT_EQ(actual.output, bytes{});
  EXPECT_EQ(actual.consumed, 1);
}

TEST(DecodeCutFrame, InsideFirstBlock) {
  auto const actual = decode({0x03_b, 0x11_b}, 8);
  EXPECT_EQ(actual.status, incomplete);
  EXPECT_EQ(actual.output, bytes{0x11_b});
  EXPECT_EQ(actual.consumed, 2);
}

TEST(DecodeCutFrame, BetweenBlocks) {
  auto const actual = decode({0x03_b, 0x11_b, 0x22_b}, 8);
  EXPECT_EQ(actual.status, no_delimiter);
  EXPECT_EQ(actual.output, (bytes{0x11_b, 0x22_b}));
  EXPECT_EQ(actual.consumed, 3);
}

TEST(DecodeCutFrame, AfterSecondCode) {
  auto const actual = decode({0x03_b, 0x11_b, 0x22_b, 0x02_b}, 8);
  EXPECT_EQ(actual.status, incomplete);
  EXPECT_EQ(actual.output, (bytes{0x11_b, 0x22_b, 0x00_b}));
  EXPECT_EQ(actual.consumed, 4);
}

TEST(DecodeCutFrame, BeforeDelimiter) {
  auto const actual = decode({0x03_b, 0x11_b, 0x22_b, 0x02_b, 0x33_b}, 8);
  EXPECT_EQ(actual.status, no_delimiter);
  EXPECT_EQ(actual.output, (bytes{0x11_b, 0x22_b, 0x00_b, 0x33_b}));
  EXPECT_EQ(actual.consumed, 5);
}

TEST(DecodeCutFrame, WholeFrame) {
  auto const actual = decode({0x03_b, 0x11_b, 0x22_b, 0x02_b, 0x33_b, 0x00_b}, 8);
  EXPECT_EQ(actual.status, complete);
  EXPECT_EQ(actual.output, (bytes{0x11_b, 0x22_b, 0x00_b, 0x33_b}));
  EXPECT_EQ(actual.consumed, 6);
}

// ---- Decoding in pieces ----

/// \brief Passes each chunk in turn to a decoder. Each must be consumed in full.
///
/// \param decoder  The decoder.
/// \param chunks  The pieces of the input.
/// \returns The status from the last chunk, all of the decoded data, and the total amount of input consumed.
decoded decode_chunks(cobs::decoder& decoder, std::vector<bytes> const& chunks) {
  decoded result{.status = no_delimiter, .output = {}, .consumed = 0};
  for (auto const& chunk : chunks) {
    guarded_output out{chunk.size(), 1};
    auto const [in, end, status] = decoder.decode(chunk, out.span());
    EXPECT_EQ(in, std::end(chunk));
    result.status = status;
    result.output = concat(result.output, out.written(end));
    result.consumed += std::distance(std::begin(chunk), in);
  }
  return result;
}

TEST_P(Example, DecodeSplitAtEachPosition) {
  auto const& [name, plain, encoded] = GetParam();
  auto const frame = concat(encoded, bytes{0x00_b});
  cobs::decoder decoder;
  for (auto pos = std::begin(frame); pos != std::end(frame); ++pos) {
    auto const actual = decode_chunks(decoder, {bytes(std::begin(frame), pos), bytes(pos, std::end(frame))});
    EXPECT_EQ(actual.status, complete);
    EXPECT_EQ(actual.output, plain);
    EXPECT_EQ(actual.consumed, std::ssize(frame));
  }
}

// Each output is a single byte, so it fills before every data byte and every encoded zero.
TEST_P(Example, DecodeToOneByteOutputs) {
  auto const& [name, plain, encoded] = GetParam();
  auto const frame = concat(encoded, bytes{0x00_b});
  cobs::decoder decoder;
  bytes output;
  auto pos = std::begin(frame);
  auto status = output_full;
  while (status == output_full) {
    guarded_output out{1, 1};
    auto const result = decoder.decode(pos, std::end(frame), std::begin(out.span()), std::end(out.span()));
    auto const written = out.written(result.out);
    ASSERT_FALSE(result.status == output_full && written.empty()) << "no progress was made";
    output = concat(output, written);
    pos = result.in;
    status = result.status;
  }
  EXPECT_EQ(status, complete);
  EXPECT_EQ(output, plain);
  EXPECT_EQ(pos, std::end(frame));
}

TEST(Decoder, StatusAfterEachByte) {
  cobs::decoder decoder;
  EXPECT_EQ(decode_chunks(decoder, {{}}).status, no_delimiter);
  EXPECT_EQ(decode_chunks(decoder, {{0x03_b}}).status, incomplete);
  EXPECT_EQ(decode_chunks(decoder, {{0x11_b}}).status, incomplete);
  EXPECT_EQ(decode_chunks(decoder, {{}}).status, incomplete);
  EXPECT_EQ(decode_chunks(decoder, {{0x22_b}}).status, no_delimiter);
  EXPECT_EQ(decode_chunks(decoder, {{0x02_b}}).status, incomplete);
  EXPECT_EQ(decode_chunks(decoder, {{0x33_b}}).status, no_delimiter);
  EXPECT_EQ(decode_chunks(decoder, {{0x00_b}}).status, complete);
}

// If the zero owed after the first frame's block were not forgotten, it would start the second frame.
TEST(Decoder, StartsNewFrameAfterComplete) {
  cobs::decoder decoder;
  EXPECT_EQ(decode_chunks(decoder, {{0x02_b, 0x11_b}, {0x00_b}}).status, complete);
  auto const actual = decode_chunks(decoder, {{0x02_b, 0x22_b}, {0x00_b}});
  EXPECT_EQ(actual.status, complete);
  EXPECT_EQ(actual.output, bytes{0x22_b});
}

TEST(Decoder, StartsNewFrameAfterMalformed) {
  cobs::decoder decoder;
  EXPECT_EQ(decode_chunks(decoder, {{0x05_b, 0x11_b}, {0x00_b}}).status, malformed);
  auto const actual = decode_chunks(decoder, {{0x02_b, 0x22_b}, {0x00_b}});
  EXPECT_EQ(actual.status, complete);
  EXPECT_EQ(actual.output, bytes{0x22_b});
}

TEST(Decoder, ResetAbandonsFrame) {
  for (auto const& start : {bytes{0x05_b, 0x11_b}, bytes{0x02_b, 0x11_b}}) {  // Inside a block; between blocks
    cobs::decoder decoder;
    decode_chunks(decoder, {start});
    decoder.reset();
    auto const actual = decode_chunks(decoder, {{0x02_b, 0x22_b, 0x00_b}});
    EXPECT_EQ(actual.status, complete);
    EXPECT_EQ(actual.output, bytes{0x22_b});
  }
}

TEST(Decoder, ConstantExpression) {
  static_assert([] {
    std::byte const first[] = {0x02_b, 0x11_b};
    std::byte const second[] = {0x02_b, 0x22_b, 0x00_b};
    std::byte out[3] = {};
    cobs::decoder decoder;
    auto const r1 = decoder.decode(first, out);
    auto const r2 = decoder.decode(std::begin(second), std::end(second), r1.out, std::end(out));
    return r1.status == no_delimiter && r2.status == complete && r2.out == std::end(out) && out[0] == 0x11_b &&
           out[1] == 0x00_b && out[2] == 0x22_b;
  }());
}

// ---- The maximum encoded size ----

TEST(RequiredSize, NoInputNeedsOneCodeByte) {
  static_assert(cobs::required_size(0) == 1);
}

TEST(RequiredSize, OneBlock) {
  static_assert(cobs::required_size(1) == 2);
  static_assert(cobs::required_size(253) == 254);
  static_assert(cobs::required_size(254) == 255);
}

TEST(RequiredSize, SeveralBlocks) {
  static_assert(cobs::required_size(255) == 257);
  static_assert(cobs::required_size(508) == 510);
  static_assert(cobs::required_size(509) == 512);
}

TEST(RequiredSize, SaturatesWhenNotRepresentable) {
  constexpr auto max = std::numeric_limits<std::size_t>::max();
  static_assert(cobs::required_size(max) == max);
}

}  // end anonymous namespace
