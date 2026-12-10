#ifndef SMOLQLITE_LRU_CACHE_HPP
#define SMOLQLITE_LRU_CACHE_HPP

#include <concepts>
#include <cstddef>
#include <functional>
#include <list>
#include <type_traits>
#include <unordered_map>
#include <utility>

namespace smolqlite {

template <typename V>
concept Weighed = requires(const V& value) {
  { value.SizeBytes() } noexcept -> std::same_as<std::size_t>;
};

template <typename K, Weighed V>
class LruCache {
 public:
  [[nodiscard]] explicit LruCache(std::size_t budgetBytes) noexcept
      : budget_bytes_(budgetBytes) {}

  LruCache(const LruCache&) = delete;
  LruCache(LruCache&&) noexcept = default;
  auto operator=(const LruCache&) -> LruCache& = delete;
  auto operator=(LruCache&&) noexcept -> LruCache& = default;
  ~LruCache() = default;

  template <std::invocable F>
    requires std::same_as<std::invoke_result_t<F>, V>
  [[nodiscard]] auto GetOrInsert(const K& key, F&& make) -> const V& {
    if (const auto found = index_.find(key); found != index_.end()) {
      entries_.splice(entries_.begin(), entries_, found->second);
      return found->second->Value;
    }

    std::list<Entry> made;
    made.push_back({.Key = key, .Value = std::invoke(std::forward<F>(make))});
    index_.emplace(key, made.begin());
    entries_.splice(entries_.begin(), made);
    bytes_ += entries_.front().Value.SizeBytes();
    Evict();
    return entries_.front().Value;
  }

  void Clear() noexcept {
    index_.clear();
    entries_.clear();
    bytes_ = 0;
  }

 private:
  struct Entry {
    K Key;
    V Value;
  };

  void Evict() {
    while (bytes_ > budget_bytes_ && entries_.size() > 1) {
      index_.erase(entries_.back().Key);
      bytes_ -= entries_.back().Value.SizeBytes();
      entries_.pop_back();
    }
  }

  std::size_t budget_bytes_;
  std::size_t bytes_ = 0;
  std::list<Entry> entries_;
  std::unordered_map<K, typename std::list<Entry>::iterator> index_;
};

}  // namespace smolqlite

#endif  // SMOLQLITE_LRU_CACHE_HPP
