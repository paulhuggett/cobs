# cobs

A header-only C++20 encoder and decoder for [Consistent Overhead Byte Stuffing](https://en.wikipedia.org/wiki/Consistent_Overhead_Byte_Stuffing) (COBS).

COBS removes every zero byte from a block of data so that a zero can be used to mark the end of each frame. This makes
it easy to split a stream, such as a serial link, into frames and to find the start of the next frame after an error.
The cost is small and predictable: at most one byte for every 254 bytes of data (or part thereof), plus the delimiter.

- Works with iterators or ranges of `std::byte`
- Never allocates memory and never writes beyond the end of the output
- Can be used in constant expressions

## Usage

Either copy [cobs.hpp](cobs.hpp) to your project or, with CMake 3.21 or later, use `FetchContent`:

```cmake
include(FetchContent)
FetchContent_Declare(
  cobs
  GIT_REPOSITORY https://github.com/paulhuggett/cobs.git
  GIT_TAG main  # A commit hash is better: it gives repeatable builds
)
FetchContent_MakeAvailable(cobs)

target_link_libraries(my-app PRIVATE cobs)
```

Then include `cobs.hpp`.

### Encode and decode

`cobs::required_size()` gives the largest possible encoded size. `cobs::encode()` doesn't write the zero delimiter, so
leave room to add it.

```cpp
constexpr std::array data{std::byte{0x11}, std::byte{0x00}, std::byte{0x22}};

// Encode
std::array<std::byte, cobs::required_size(data.size()) + 1> frame;
auto const encoded = cobs::encode(data, frame);
*encoded.out = std::byte{0};  // frame is now 02 11 02 22 00

// Decode
std::array<std::byte, data.size()> output;
auto const decoded = cobs::decode(frame, output);
if (decoded.status == cobs::decode_status::complete) {
  // The data is in the range [output.begin(), decoded.out)
}
```

### Data of any size

```cpp
std::vector<std::byte> make_frame(std::span<std::byte const> data) {
  std::vector<std::byte> frame(cobs::required_size(data) + 1);
  auto const end = cobs::encode(data, frame).out;
  *end = std::byte{0};
  frame.erase(std::next(end), frame.end());
  return frame;
}
```

For other types of data, use `std::as_bytes()`. For example, `make_frame(std::as_bytes(std::span{text}))` where `text`
is a `std::string`.

### Decode a stream of frames

`cobs::decode()` decodes one frame. The `in` member of its result is the start of the next.

```cpp
void decode_stream(std::span<std::byte const> stream,
                   std::function<void(std::span<std::byte const>)> const& handler) {
  std::vector<std::byte> output(stream.size());
  while (!stream.empty()) {
    auto const [in, out, status] = cobs::decode(stream, output);
    if (status == cobs::decode_status::complete) {
      handler({output.begin(), out});
    } else if (status != cobs::decode_status::malformed) {
      break;  // The last frame has been cut short
    }
    stream = {in, stream.end()};  // Skips a malformed frame
  }
}
```

### Decode data as it arrives

`cobs::decode()` needs a whole frame. If yours arrive in pieces, `cobs::decoder` remembers its position within the frame
from one call to the next. It can also resume after `output_full`, so a frame can be larger than the output.

```cpp
class receiver {
public:
  // Call with each piece of input. It may hold part of a frame, or several frames.
  void receive(std::span<std::byte const> input) {
    while (!input.empty()) {
      std::array<std::byte, 64> output;
      auto const [in, out, status] = decoder_.decode(input, output);
      frame_.insert(frame_.end(), output.begin(), out);
      if (status == cobs::decode_status::complete) {
        handle(frame_);
      }
      if (status == cobs::decode_status::complete || status == cobs::decode_status::malformed) {
        frame_.clear();  // The decoder is ready for the next frame
      }
      input = {in, input.end()};
    }
  }

private:
  cobs::decoder decoder_;
  std::vector<std::byte> frame_;
};
```

Call `reset()` to abandon a frame, for example after a timeout. The next input must then be the start of a frame.

### Decoder status

| Status         | Meaning                                                              |
| -------------- | -------------------------------------------------------------------- |
| `complete`     | A whole frame and its delimiter were decoded                         |
| `no_delimiter` | The input ended between blocks: the frame may have been cut short    |
| `incomplete`   | The input ended inside a block: the frame was cut short              |
| `output_full`  | The output was too small for the decoded frame                       |
| `malformed`    | A zero was found inside a block: the frame is corrupt                |

A `cobs::decoder` can continue after `no_delimiter`, `incomplete`, or `output_full`: call it again with more input or a
new output.

COBS finds the boundaries between frames but doesn't detect every error within them. Add a checksum to your data if you
need that.

## Tests

The tests need CMake 3.23 or later and a C++23 compiler.

```sh
cmake -S . -B build
cmake --build build
ctest --test-dir build
```

There are also fuzz tests, which use [FuzzTest](https://github.com/google/fuzztest) and need Clang:

```sh
cmake -S . -B build_fuzz -DCOBS_FUZZTEST=ON -DFUZZTEST_FUZZING_MODE=ON
cmake --build build_fuzz --target cobs-test
build_fuzz/cobs-test --fuzz_for=10s
```

## Documentation

Run `doxygen`, then open `html/index.html`.

## License

[MIT](https://spdx.org/licenses/MIT.html)
