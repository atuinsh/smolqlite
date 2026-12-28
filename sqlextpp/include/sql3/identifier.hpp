#ifndef SQLEXTPP_SQL3_IDENTIFIER_HPP
#define SQLEXTPP_SQL3_IDENTIFIER_HPP

#include <fmt/format.h>

#include <string>
#include <string_view>

namespace sqlextpp {

struct Identifier {
  [[nodiscard]] explicit Identifier(std::string name);

  [[nodiscard]] auto Quoted() const -> std::string;

  // NOLINTNEXTLINE(*-explicit-constructor)
  constexpr explicit(false) operator std::string_view() const noexcept {
    return name_;
  }

  [[nodiscard]] friend auto operator==(const Identifier&, const Identifier&)
      -> bool = default;

 private:
  std::string name_;
};

}  // namespace sqlextpp

template <>
struct fmt::formatter<sqlextpp::Identifier> : fmt::formatter<std::string_view> {
  constexpr auto format(const sqlextpp::Identifier& identifier,
                        auto& ctx) const {
    return fmt::formatter<std::string_view>::format(identifier, ctx);
  }
};

#endif  // SQLEXTPP_SQL3_IDENTIFIER_HPP
