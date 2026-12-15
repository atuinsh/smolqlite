#ifndef SMOLQLITE_COMPRESSORS_COMPRESSORS_HPP
#define SMOLQLITE_COMPRESSORS_COMPRESSORS_HPP

#include <concepts>
#include <cstddef>
#include <span>
#include <stdexcept>

namespace smolqlite {

struct CompressorError : public std::runtime_error {
  using std::runtime_error::runtime_error;
};

template <typename C>
concept Compressor = requires(C& comp, std::span<const std::byte> src,
                              std::span<std::byte> dst) {
  { comp.CompressBound(src.size()) } -> std::same_as<std::size_t>;
  { comp.Compress(src, dst) } -> std::same_as<std::span<std::byte>>;
};

template <typename D>
concept Decompressor = requires(D& decoder, std::span<const std::byte> src,
                                std::span<std::byte> dst) {
  { decoder.DecompressedSize(src) } -> std::same_as<std::size_t>;
  { decoder.Decompress(src, dst) } -> std::same_as<std::span<std::byte>>;
};

}  // namespace smolqlite

#endif  // SMOLQLITE_COMPRESSORS_COMPRESSORS_HPP
