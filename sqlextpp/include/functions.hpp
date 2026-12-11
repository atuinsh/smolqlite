#ifndef SQLEXTPP_FUNCTIONS_HPP
#define SQLEXTPP_FUNCTIONS_HPP

#include <concepts>
#include <cstddef>
#include <string>
#include <string_view>
#include <type_traits>
#include <variant>
#include <vector>

#include "sqlextpp/sql3/any_value.hpp"
#include "sqlextpp/sql3/context.hpp"
#include "sqlextpp/sql3/string.hpp"
#include "sqlextpp/sql3/types.hpp"
#include "sqlextpp/sql3/value.hpp"

namespace sqlextpp {

struct FunctionFlags {
  bool Deterministic = false;
  bool Innocuous = false;
  bool DirectOnly = false;
};

namespace detail {

inline constexpr std::size_t kMaxNameBytes = 255;
inline constexpr std::size_t kMaxArity = 127;

template <typename T>
concept ArgumentValue = SqlValue<T> || Integer<T> || std::same_as<T, AnyValue>;

template <typename T>
concept ScalarArgument =
    ArgumentValue<T> || std::same_as<T, Value> ||
    (kIsOptional<T> && ArgumentValue<typename T::value_type>);

template <typename T>
concept SingleResult =
    SqlValue<T> || std::same_as<T, std::string> ||
    std::same_as<T, std::vector<std::byte>> || std::same_as<T, AnyValue> ||
    std::same_as<T, EncodedTextView> || std::same_as<T, Value>;

template <typename T>
inline constexpr bool kIsResultVariant = false;

template <typename... Ts>
inline constexpr bool kIsResultVariant<std::variant<Ts...>> =
    (SingleResult<Ts> && ...);

template <typename... Ts>
auto AsVariant(const std::variant<Ts...>& value) -> const std::variant<Ts...>&;

template <typename T>
concept ResultVariant = requires(const T& value) {
  requires kIsResultVariant<std::remove_cvref_t<decltype(AsVariant(value))>>;
};

template <typename T>
concept ResultValue = SingleResult<T> || ResultVariant<T>;

template <typename T>
concept ScalarResult = std::is_void_v<T> || ResultValue<T> ||
                       (kIsOptional<T> && ResultValue<typename T::value_type>);

template <typename... Ts>
struct TypeList {};

template <typename T>
struct CallOperator {};

template <typename C, typename R, typename... Args>
struct CallOperator<R (C::*)(Args...) const> {
  using Result = R;
  using Arguments = TypeList<Args...>;
};

template <typename C, typename R, typename... Args>
struct CallOperator<R (C::*)(Args...) const noexcept>
    : CallOperator<R (C::*)(Args...) const> {};

template <typename F>
using CallOperatorOf = CallOperator<decltype(&F::operator())>;

template <typename... Args>
struct ArgumentPack {
  static constexpr bool kValid = (ScalarArgument<Args> && ...);
  static constexpr std::size_t kArity = sizeof...(Args);
};

template <typename List>
struct SqlArguments;

template <typename... Args>
struct SqlArguments<TypeList<Args...>> : ArgumentPack<Args...> {};

template <typename... Args>
struct SqlArguments<TypeList<Context&, Args...>> : ArgumentPack<Args...> {};

template <typename F>
inline constexpr std::size_t kArity =
    SqlArguments<typename CallOperatorOf<F>::Arguments>::kArity;

template <typename F>
concept Stateless = std::is_empty_v<F> && std::default_initializable<F>;

template <typename F>
concept Named = requires {
  { F::kName } -> std::convertible_to<std::string_view>;
  requires(std::string_view{F::kName}.size() <= kMaxNameBytes);
};

template <typename F>
concept Flagged = requires {
  { F::kFunctionFlags } -> std::convertible_to<FunctionFlags>;
  requires !(static_cast<FunctionFlags>(F::kFunctionFlags).Innocuous &&
             static_cast<FunctionFlags>(F::kFunctionFlags).DirectOnly);
};

template <typename F>
concept SingleConstCall = requires { typename CallOperatorOf<F>::Result; };

template <typename F>
concept ScalarSignature =
    SingleConstCall<F> && ScalarResult<typename CallOperatorOf<F>::Result> &&
    SqlArguments<typename CallOperatorOf<F>::Arguments>::kValid &&
    SqlArguments<typename CallOperatorOf<F>::Arguments>::kArity <= kMaxArity;

}  // namespace detail

template <typename F>
concept Scalar = detail::Stateless<F> && detail::Named<F> &&
                 detail::Flagged<F> && detail::ScalarSignature<F>;

template <typename F>
concept Function = Scalar<F>;

template <Function... Fs>
struct Functions {};

}  // namespace sqlextpp

#endif  // SQLEXTPP_FUNCTIONS_HPP
