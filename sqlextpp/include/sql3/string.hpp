#ifndef SQLEXTPP_SQL3_STRING_HPP
#define SQLEXTPP_SQL3_STRING_HPP

#include <algorithm>
#include <compare>
#include <cstddef>
#include <format>
#include <numeric>
#include <string_view>
#include <utility>

#include "sqlextpp/sql3/memory.hpp"

namespace sqlextpp {

/// @brief Strings managed within sqlite3.
///
/// Aims to be similar to `std::string`. Deviations:
///   - May contain `NUL` characters.
///   - Does not SSO.
struct String {
 public:
  constexpr String() noexcept = default;

  constexpr explicit String(std::string_view text)
      : String(Uninitialized(text.size())) {
    std::ranges::copy(text, ptr_);
  }

  template <typename... Args>
  [[nodiscard]] static constexpr auto Format(
      std::format_string<const Args&...> fmt, const Args&... args) -> String {
    String result = Uninitialized(std::formatted_size(fmt, args...));
    std::format_to(result.ptr_, fmt, args...);
    return result;
  }

  constexpr String(const String& other) : String(other.view()) {}

  constexpr String(String&& other) noexcept
      : ptr_(std::exchange(other.ptr_, nullptr)),
        len_(std::exchange(other.len_, 0)) {}

  constexpr auto operator=(const String& other) -> String& {
    String copy{other};
    swap(*this, copy);
    return *this;
  }

  constexpr auto operator=(String&& other) noexcept -> String& {
    String moved{std::move(other)};
    swap(*this, moved);
    return *this;
  }

  constexpr ~String() {
    if (ptr_ != nullptr) {
      sql3::Allocator<char>{}.deallocate(ptr_, len_ + 1);
    }
  }

  [[nodiscard]] constexpr auto size() const noexcept -> std::size_t {
    return len_;
  }

  [[nodiscard]] constexpr auto empty() const noexcept -> bool {
    return len_ == 0;
  }

  [[nodiscard]] constexpr auto data() const noexcept -> const char* {
    return ptr_ == nullptr ? "" : ptr_;
  }

  [[nodiscard]] constexpr auto c_str() const noexcept -> const char* {
    return data();
  }

  [[nodiscard]] constexpr auto view() const noexcept -> std::string_view {
    return {data(), len_};
  }

  // NOLINTNEXTLINE(*-explicit-constructor)
  constexpr explicit(false) operator std::string_view() const noexcept {
    return view();
  }

  [[nodiscard]] constexpr auto release() -> char* {
    if (ptr_ == nullptr) {
      *this = Uninitialized(0);
    }
    len_ = 0;
    return std::exchange(ptr_, nullptr);
  }

  friend constexpr void swap(String& lhs, String& rhs) noexcept {
    std::swap(lhs.ptr_, rhs.ptr_);
    std::swap(lhs.len_, rhs.len_);
  }

  [[nodiscard]] friend constexpr auto operator==(const String& lhs,
                                                 const String& rhs) noexcept
      -> bool {
    return lhs.view() == rhs.view();
  }

  [[nodiscard]] friend constexpr auto operator<=>(const String& lhs,
                                                  const String& rhs) noexcept
      -> std::strong_ordering {
    return lhs.view() <=> rhs.view();
  }

  [[nodiscard]] friend constexpr auto operator==(const String& lhs,
                                                 std::string_view rhs) noexcept
      -> bool {
    return lhs.view() == rhs;
  }

  [[nodiscard]] friend constexpr auto operator<=>(const String& lhs,
                                                  std::string_view rhs) noexcept
      -> std::strong_ordering {
    return lhs.view() <=> rhs;
  }

 private:
  constexpr String(char* ptr, std::size_t len) noexcept
      : ptr_(ptr), len_(len) {}

  [[nodiscard]] static constexpr auto Uninitialized(std::size_t len) -> String {
    String result{sql3::Allocator<char>{}.allocate(
                      std::saturating_add(len, std::size_t{1})),
                  len};
    result.ptr_[len] = '\0';
    return result;
  }

  char* ptr_ = nullptr;
  std::size_t len_ = 0;
};

}  // namespace sqlextpp

template <>
struct std::formatter<sqlextpp::String> : std::formatter<std::string_view> {
  constexpr auto format(const sqlextpp::String& str, auto& ctx) const {
    return std::formatter<std::string_view>::format(str.view(), ctx);
  }
};

#endif  // SQLEXTPP_SQL3_STRING_HPP
