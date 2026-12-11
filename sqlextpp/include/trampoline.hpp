#ifndef SQLEXTPP_TRAMPOLINE_HPP
#define SQLEXTPP_TRAMPOLINE_HPP

#include <sqlite3ext.h>
#include <concepts>
#include <cstddef>
#include <exception>
#include <new>
#include <type_traits>
#include <utility>

#include "sqlextpp/exception.hpp"
#include "sqlextpp/functions.hpp"
#include "sqlextpp/sql3/context.hpp"
#include "sqlextpp/sql3/value.hpp"

namespace sqlextpp::detail {

template <typename T>
auto ReadArgument(sqlite3_value** argv, std::size_t index) -> T {
  if constexpr (std::same_as<T, Value>) {
    return Value{argv[index]};
  } else {
    try {
      return Value{argv[index]}.As<T>();
    } catch (const exception::TypeMismatch& err) {
      throw exception::TypeMismatch{index + 1, err};
    } catch (const exception::OutOfRange& err) {
      throw exception::OutOfRange{index + 1, err};
    }
  }
}

template <typename F, typename... Args, std::size_t... Is>
auto Call(Context& /*context*/, sqlite3_value** argv,
          TypeList<Args...> /*arguments*/,
          std::index_sequence<Is...> /*indices*/) {
  return F{}(ReadArgument<Args>(argv, Is)...);
}

template <typename F, typename... Args, std::size_t... Is>
auto Call(Context& context, sqlite3_value** argv,
          TypeList<Context&, Args...> /*arguments*/,
          std::index_sequence<Is...> /*indices*/) {
  return F{}(context, ReadArgument<Args>(argv, Is)...);
}

template <typename F>
void Trampoline(sqlite3_context* ctx, int /*argc*/,
                sqlite3_value** argv) noexcept {
  static_assert(Function<F>);

  using Arguments = CallOperatorOf<F>::Arguments;
  using Indices = std::make_index_sequence<SqlArguments<Arguments>::kArity>;

  Context context{ctx};
  try {
    if constexpr (std::is_void_v<typename CallOperatorOf<F>::Result>) {
      Call<F>(context, argv, Arguments{}, Indices{});
    } else {
      context.SetResult(Call<F>(context, argv, Arguments{}, Indices{}));
    }
  } catch (const std::bad_alloc&) {
    context.SetOutOfMemory();
  } catch (const exception::Sqlite& err) {
    context.SetError(err.what(), err.Code());
  } catch (const std::exception& err) {
    context.SetError(err.what());
  } catch (...) {
    context.SetError(
        "unhandled exception. why are you throwing non-exceptions? evil.");
  }
}

}  // namespace sqlextpp::detail

#endif  // SQLEXTPP_TRAMPOLINE_HPP
