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

template <typename K, Weighed V, typename Hash = std::hash<K>>
class LruCache {
 public:
  [[nodiscard]] explicit LruCache(std::size_t budgetBytes) noexcept
      : budget_bytes_(budgetBytes) {}

  LruCache(const LruCache&) = delete;
  LruCache(LruCache&&) noexcept = default;
  auto operator=(const LruCache&) -> LruCache& = delete;
  auto operator=(LruCache&&) noexcept -> LruCache& = default;
  ~LruCache() = default;

  template <typename Source, std::invocable F>
    requires std::constructible_from<K, const Source&> &&
             std::same_as<std::invoke_result_t<F>, V>
  [[nodiscard]] auto GetOrInsert(const Source& source, F&& make) -> const V& {
    if (!entries_.empty() && entries_.front().Key == source) {
      return entries_.front().Value;
    }

    const K key{source};

    if (const auto found = index_.find(key); found != index_.end()) {
      entries_.splice(entries_.begin(), entries_, found->second);
      return found->second->Value;
    }

    std::list<Entry> made;
    made.push_back({.Key = key, .Value = std::invoke(std::forward<F>(make))});
    index_.emplace(key, made.begin());
    entries_.splice(entries_.begin(), made);
    bytes_ += Bytes(entries_.front());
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

  static constexpr std::size_t kKeyCopies = 2;

  [[nodiscard]] static auto Bytes(const Entry& entry) noexcept -> std::size_t {
    if constexpr (Weighed<K>) {
      return (kKeyCopies * entry.Key.SizeBytes()) + entry.Value.SizeBytes();
    } else {
      return entry.Value.SizeBytes();
    }
  }

  void Evict() {
    while (bytes_ > budget_bytes_ && entries_.size() > 1) {
      index_.erase(entries_.back().Key);
      bytes_ -= Bytes(entries_.back());
      entries_.pop_back();
    }
  }

  std::size_t budget_bytes_;
  std::size_t bytes_ = 0;
  std::list<Entry> entries_;
  std::unordered_map<K, typename std::list<Entry>::iterator, Hash> index_;
};

}  // namespace smolqlite

#endif  // SMOLQLITE_LRU_CACHE_HPP
