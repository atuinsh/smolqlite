#include "sqlextpp/sql3/string.hpp"

#include <algorithm>
#include <cstddef>
#include <functional>
#include <initializer_list>
#include <numeric>
#include <ranges>
#include <span>
#include <string_view>
#include <utility>

#include "sqlextpp/sql3/memory.hpp"

namespace sqlextpp {

String::String(std::string_view text) : String(Uninitialized(text.size())) {
  std::ranges::copy(text, ptr_);
}

String::~String() {
  if (ptr_ != nullptr) {
    sql3::Allocator<char>{}.deallocate(ptr_, len_ + 1);
  }
}

auto String::release() -> char* {
  if (ptr_ == nullptr) {
    *this = Uninitialized(0);
  }
  len_ = 0;
  return std::exchange(ptr_, nullptr);
}

auto String::Uninitialized(std::size_t len) -> String {
  String result{sql3::Allocator<char>{}.allocate(
                    std::saturating_add(len, std::size_t{1})),
                len};
  result.ptr_[len] = '\0';
  return result;
}

EncodedText::EncodedText(
    TextEncoding encoding,
    std::initializer_list<std::span<const std::byte>> pieces)
    : bytes_(String::Uninitialized(std::transform_reduce(
          pieces.begin(), pieces.end(), std::size_t{0}, std::plus{},
          [](std::span<const std::byte> piece) -> std::size_t {
            return piece.size();
          }))),
      encoding_(encoding) {
  std::ranges::copy(pieces | std::views::join,
                    reinterpret_cast<std::byte*>(bytes_.ptr_));
}

}  // namespace sqlextpp
