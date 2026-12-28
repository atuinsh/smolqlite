#ifndef SMOLQLITE_ALGOS_HPP
#define SMOLQLITE_ALGOS_HPP

#include <algorithm>
#include <cstddef>
#include <ranges>
#include <utility>

namespace smolqlite {

template <std::ranges::viewable_range R>
  requires std::ranges::sized_range<R> &&
           std::ranges::random_access_range<const std::views::all_t<R>>
[[nodiscard]] constexpr auto Slices(R&& range, std::size_t size) {
  const std::size_t total = std::ranges::size(range);
  return std::views::iota(0UZ, (total + size - 1) / size) |
         std::views::transform([view = std::views::all(std::forward<R>(range)),
                                total, size](std::size_t index) -> auto {
           const std::size_t offset = index * size;
           return std::views::counted(std::ranges::begin(view) + offset,
                                      std::min(size, total - offset));
         });
}

template <typename B, typename T>
concept BatchOf =
    std::copyable<B> && requires(B& batch, const B& filled, const T& item) {
      { filled.Empty() } -> std::same_as<bool>;
      { filled.Accepts(item) } -> std::same_as<bool>;
      batch.Append(item);
    };

template <std::input_iterator I, std::sentinel_for<I> S,
          BatchOf<typename std::iter_value_t<I>::value_type> B>
class BatchIterator {
 public:
  using iterator_concept = std::input_iterator_tag;
  using value_type = B;
  using difference_type = std::ptrdiff_t;

  [[nodiscard]] constexpr BatchIterator(I current, S end, B empty)
      : current_(std::move(current)),
        end_(std::move(end)),
        empty_(std::move(empty)),
        batch_(empty_) {
    ++*this;
  }

  [[nodiscard]] constexpr auto operator*() const noexcept -> const B& {
    return batch_;
  }

  constexpr auto operator++() -> BatchIterator& {
    batch_ = empty_;
    for (; current_ != end_; ++current_) {
      const auto& item = *current_;
      if (item && batch_.Accepts(*item)) {
        batch_.Append(*item);
      } else if (!batch_.Empty()) {
        break;
      }
    }

    return *this;
  }

  constexpr void operator++(int) { ++*this; }

  [[nodiscard]] constexpr auto operator==(std::default_sentinel_t /*end*/) const
      -> bool {
    return batch_.Empty();
  }

 private:
  I current_;
  S end_;
  B empty_;
  B batch_;
};

template <std::ranges::input_range R,
          BatchOf<typename std::ranges::range_value_t<R>::value_type> B>
[[nodiscard]] constexpr auto Batched(R& range, B empty) {
  return std::ranges::subrange(
      BatchIterator(std::ranges::begin(range), std::ranges::end(range),
                    std::move(empty)),
      std::default_sentinel);
}

template <typename C, std::ranges::input_range R>
constexpr void AppendRange(C& container, const R& range) {
  if constexpr (requires { container.append_range(range); }) {
    container.append_range(range);
  } else {
    container.insert(container.end(), std::ranges::begin(range),
                     std::ranges::end(range));
  }
}

template <typename... Ts>
// NOLINTNEXTLINE(misc-multiple-inheritance)
struct Overloaded : Ts... {
  using Ts::operator()...;
};

}  // namespace smolqlite

#endif  // SMOLQLITE_ALGOS_HPP
