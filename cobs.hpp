/// \file cobs.hpp
/// \brief A Consistent Overhead Byte Stuffing (COBS) encoder and decoder.
//
// SPDX-FileCopyrightText: Copyright © 2026 Paul Bowen-Huggett
// SPDX-License-Identifier: MIT

#ifndef COBS_HPP
#define COBS_HPP

#include <algorithm>
#include <concepts>
#include <cstddef>
#include <iterator>
#include <limits>
#include <ranges>
#include <utility>

/// \brief The COBS encoder and decoder.
namespace cobs {

/// \brief Returns the maximum encoded size of an input of \p N bytes. This does not include a delimiter.
///
/// Each block of up to 254 input bytes adds one code byte, and there is always
/// at least one block: \f[ N + \max(1, \left\lceil \frac{N}{254} \right\rceil) \f]
///
/// \param N  The number of input bytes.
/// \returns The maximum encoded size in bytes, or the largest std::size_t if it can't be represented.
constexpr std::size_t required_size(std::size_t const N) {
  auto const overhead = N / 254U + (N == 0U || N % 254U != 0U ? 1U : 0U);
  constexpr auto max = std::numeric_limits<std::size_t>::max();
  return N > max - overhead ? max : N + overhead;
}

/// \brief Returns the maximum encoded size of an input range. This does not include a delimiter.
///
/// \tparam Range  A sized range.
/// \param r  The input.
/// \returns The maximum encoded size in bytes, or the largest std::size_t if it can't be represented.
template <std::ranges::sized_range Range> constexpr std::size_t required_size(Range const & r) {
  return required_size(static_cast<std::size_t>(std::ranges::size(r)));
}

/// \brief COBS encodes the input.
///
/// An output of required_size() bytes is always large enough. If the output is too
/// small, encoding stops early.
///
/// \note The zero delimiter that separates frames is not written.
///
/// \tparam I  An input iterator whose values are convertible to std::byte.
/// \tparam S  A sentinel for \p I.
/// \tparam O  A forward iterator to which std::byte can be written.
/// \tparam OutS  A sentinel for \p O.
/// \param first  The start of the input.
/// \param last  The end of the input.
/// \param d_first  The start of the output.
/// \param d_last  The end of the output.
/// \returns 'in' is the first byte that was not encoded; 'out' is the end of the data written.
template <std::input_iterator I, std::sentinel_for<I> S, std::forward_iterator O, std::sentinel_for<O> OutS>
  requires std::convertible_to<std::iter_reference_t<I>, std::byte> && std::indirectly_writable<O, std::byte>
constexpr std::ranges::in_out_result<I, O> encode(I first, S last, O d_first, OutS d_last) {
  if (d_first == d_last) {
    // No room for even a code byte
    return {std::move(first), std::move(d_first)};
  }
  auto code_pos = d_first++;  // Output code pointer
  auto code = 1U;             // Code value
  while (first != last && d_first != d_last) {
    if (code == 255U) {
      // Block completed and there is more input, start another
      *code_pos = static_cast<std::byte>(code);
      code_pos = d_first++;
      code = 1U;
      continue;  // Re-check the remaining output space
    }
    auto const byte = *first;
    ++first;
    if (byte == std::byte{0}) {
      // Input is zero, restart
      *code_pos = static_cast<std::byte>(code);
      code_pos = d_first++;
      code = 1U;
    } else {
      // Byte not zero, write it
      *(d_first++) = byte;
      ++code;
    }
  }
  *code_pos = static_cast<std::byte>(code);  // Write final code value
  return {std::move(first), std::move(d_first)};
}

/// \brief COBS encodes the input range.
///
/// \tparam In  An input range whose values are convertible to std::byte.
/// \tparam Out  A forward range to which std::byte can be written.
/// \param in  The input.
/// \param out  The output. If it is too small, encoding stops early.
/// \returns As for the iterator overload of encode().
template <std::ranges::input_range In, typename Out>
  requires std::ranges::forward_range<Out> && std::ranges::output_range<Out, std::byte> &&
           std::convertible_to<std::ranges::range_reference_t<In>, std::byte>
constexpr std::ranges::in_out_result<std::ranges::borrowed_iterator_t<In>, std::ranges::borrowed_iterator_t<Out>>
encode(In&& in, Out&& out) {
  return encode(std::ranges::begin(in), std::ranges::end(in), std::ranges::begin(out), std::ranges::end(out));
}

/// \brief The outcome of decoding a frame.
enum class decode_status {
  complete,      ///< A whole frame and its delimiter were decoded
  no_delimiter,  ///< The input ended between blocks: the frame may have been cut short
  incomplete,    ///< The input ended inside a block: the frame was cut short
  output_full,   ///< The output was too small for the decoded frame
  malformed,     ///< A zero was found inside a block: the frame is corrupt
};

/// \brief The result of decode().
///
/// \tparam I  The input iterator type.
/// \tparam O  The output iterator type.
template <typename I, typename O> struct decode_result {
  I in;                  ///< Where decoding stopped in the input. Its meaning depends on 'status': see decode()
  O out;                 ///< The end of the data written
  decode_status status;  ///< The outcome
};

/// \brief Decodes a single COBS frame.
///
/// The frame ends at a zero delimiter. If the input ends between blocks before a
/// delimiter is found, the result is 'no_delimiter'. A delimiter with nothing before
/// it yields 'complete' and no output.
///
/// \tparam I  An input iterator whose values are convertible to std::byte.
/// \tparam S  A sentinel for \p I.
/// \tparam O  An output iterator to which std::byte can be written.
/// \tparam OutS  A sentinel for \p O.
/// \param first  The start of the input.
/// \param last  The end of the input.
/// \param d_first  The start of the output.
/// \param d_last  The end of the output.
/// \returns 'out' is the end of the data written and 'in' depends on the status:
///   - complete, malformed: just past the delimiter; the start of the next frame.
///   - no_delimiter, incomplete: the end of the input. Decoding can't be resumed
///     from here.
///   - output_full: the first byte that was not decoded. Decoding can't be resumed
///     from here. Skip past the next zero to find the next frame.
template <std::input_iterator I, std::sentinel_for<I> S, std::output_iterator<std::byte> O, std::sentinel_for<O> OutS>
  requires std::convertible_to<std::iter_reference_t<I>, std::byte>
constexpr decode_result<I, O> decode(I first, S last, O d_first, OutS d_last) {
  auto const finish = [&first, &d_first](decode_status const status) {
    return decode_result<I, O>{std::move(first), std::move(d_first), status};
  };
  using enum decode_status;
  auto pending_zero = false;  // Is there a zero between the last block and the next?
  while (first != last) {
    std::byte const code = *first;  // Fetch next code
    if (code == std::byte{0}) {
      ++first;  // Delimiter found
      return finish(complete);
    }
    if (pending_zero) {
      if (d_first == d_last) {
        return finish(output_full);
      }
      *d_first = std::byte{0};  // Encoded zero
      ++d_first;
    }
    ++first;
    // Copy the block's data bytes
    for (auto remaining = std::to_integer<unsigned>(code) - 1U; remaining > 0U; --remaining) {
      if (first == last) {
        return finish(incomplete);
      }
      std::byte const byte = *first;
      if (byte == std::byte{0}) {
        ++first;  // Unexpected delimiter
        return finish(malformed);
      }
      if (d_first == d_last) {
        return finish(output_full);
      }
      *d_first = byte;
      ++d_first;
      ++first;
    }
    pending_zero = code != std::byte{0xFF};
  }
  return finish(no_delimiter);
}

/// \brief Decodes a single COBS frame from the input range.
///
/// \tparam In  An input range whose values are convertible to std::byte.
/// \tparam Out  An output range to which std::byte can be written.
/// \param in  The input.
/// \param out  The output.
/// \returns As for the iterator overload of decode().
template <std::ranges::input_range In, typename Out>
  requires std::ranges::output_range<Out, std::byte> &&
           std::convertible_to<std::ranges::range_reference_t<In>, std::byte>
constexpr decode_result<std::ranges::borrowed_iterator_t<In>, std::ranges::borrowed_iterator_t<Out>> decode(In&& in,
                                                                                                            Out&& out) {
  auto result = decode(std::ranges::begin(in), std::ranges::end(in), std::ranges::begin(out), std::ranges::end(out));
  return {std::move(result.in), std::move(result.out), result.status};
}

}  // end namespace cobs

#endif  // COBS_HPP
