#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <vector>

// Memorizza quattro valori da 2 bit in ogni byte. Ogni riga ha uno stato
// 0..3: bit 0 = modificata dall'apertura, bit 1 = modificata dal salvataggio.
// Le operazioni insert/erase mantengono l'ordine delle righe.
class PackedLineFlags
{
public:
    std::size_t size() const noexcept { return size_; }
    bool empty() const noexcept { return size_ == 0; }
    void clear() noexcept { bytes_.clear(); size_ = 0; }

    std::uint8_t get(std::size_t index) const noexcept
    {
        if (index >= size_) return 0;
        const unsigned shift = static_cast<unsigned>((index & 3u) * 2u);
        return static_cast<std::uint8_t>((bytes_[index >> 2u] >> shift) & 0x03u);
    }

    void set(std::size_t index, std::uint8_t value) noexcept
    {
        if (index >= size_) return;
        const unsigned shift = static_cast<unsigned>((index & 3u) * 2u);
        const std::uint8_t mask = static_cast<std::uint8_t>(0x03u << shift);
        auto& byte = bytes_[index >> 2u];
        byte = static_cast<std::uint8_t>((byte & static_cast<std::uint8_t>(~mask)) |
                                         static_cast<std::uint8_t>((value & 0x03u) << shift));
    }

    void assign(std::size_t count, std::uint8_t value = 0)
    {
        size_ = count;
        const std::uint8_t packed = static_cast<std::uint8_t>((value & 0x03u) * 0x55u);
        bytes_.assign((count + 3u) / 4u, packed);
        clearUnusedBits();
    }

    void resize(std::size_t count, std::uint8_t value = 0)
    {
        if (count < size_) {
            erase(count, size_ - count);
            return;
        }
        if (count == size_) return;
        const std::size_t oldSize = size_;
        size_ = count;
        bytes_.resize((count + 3u) / 4u, 0);
        if (value != 0)
            for (std::size_t i = oldSize; i < count; ++i) set(i, value);
    }

    void insert(std::size_t position, std::size_t count, std::uint8_t value)
    {
        if (count == 0) return;
        position = std::min(position, size_);
        const std::size_t oldSize = size_;
        const std::size_t sourceBit = position * 2u;
        const std::size_t destinationBit = (position + count) * 2u;
        const std::size_t bitsToMove = (oldSize - position) * 2u;
        size_ += count;
        bytes_.resize((size_ + 3u) / 4u, 0);

        // Sposta il suffisso a blocchi di byte, dal fondo verso l'inizio.
        // Non esegue un get/set per ogni singola riga.
        if (bitsToMove != 0) {
            const std::size_t firstByte = destinationBit / 8u;
            const std::size_t lastByte = (destinationBit + bitsToMove - 1u) / 8u;
            for (std::size_t byte = lastByte + 1u; byte-- > firstByte;) {
                const std::size_t begin = std::max(destinationBit, byte * 8u);
                const std::size_t end = std::min(destinationBit + bitsToMove, byte * 8u + 8u);
                const unsigned width = static_cast<unsigned>(end - begin);
                const std::uint8_t chunk = readBits(sourceBit + (begin - destinationBit), width);
                writeBits(begin, width, chunk);
            }
        }
        for (std::size_t i = 0; i < count; ++i)
            set(position + i, value);
    }

    void erase(std::size_t position, std::size_t count)
    {
        if (position >= size_ || count == 0) return;
        count = std::min(count, size_ - position);
        const std::size_t sourceBit = (position + count) * 2u;
        const std::size_t destinationBit = position * 2u;
        const std::size_t bitsToMove = (size_ - position - count) * 2u;

        // Sposta il suffisso verso sinistra, dall'inizio alla fine.
        if (bitsToMove != 0) {
            const std::size_t firstByte = destinationBit / 8u;
            const std::size_t lastByte = (destinationBit + bitsToMove - 1u) / 8u;
            for (std::size_t byte = firstByte; byte <= lastByte; ++byte) {
                const std::size_t begin = std::max(destinationBit, byte * 8u);
                const std::size_t end = std::min(destinationBit + bitsToMove, byte * 8u + 8u);
                const unsigned width = static_cast<unsigned>(end - begin);
                const std::uint8_t chunk = readBits(sourceBit + (begin - destinationBit), width);
                writeBits(begin, width, chunk);
            }
        }
        size_ -= count;
        bytes_.resize((size_ + 3u) / 4u);
        clearUnusedBits();
    }

private:
    std::uint8_t readBits(std::size_t bitPosition, unsigned width) const noexcept
    {
        std::uint16_t result = 0;
        unsigned written = 0;
        while (written < width) {
            const std::size_t byteIndex = bitPosition / 8u;
            const unsigned offset = static_cast<unsigned>(bitPosition & 7u);
            const unsigned take = std::min(width - written, 8u - offset);
            const unsigned mask = (1u << take) - 1u;
            const unsigned part = (bytes_[byteIndex] >> offset) & mask;
            result = static_cast<std::uint16_t>(result | static_cast<std::uint16_t>(part << written));
            bitPosition += take;
            written += take;
        }
        return static_cast<std::uint8_t>(result);
    }

    void writeBits(std::size_t bitPosition, unsigned width, std::uint8_t value) noexcept
    {
        unsigned consumed = 0;
        while (consumed < width) {
            const std::size_t byteIndex = bitPosition / 8u;
            const unsigned offset = static_cast<unsigned>(bitPosition & 7u);
            const unsigned take = std::min(width - consumed, 8u - offset);
            const unsigned lowMask = (1u << take) - 1u;
            const auto mask = static_cast<std::uint8_t>(lowMask << offset);
            const auto part = static_cast<std::uint8_t>(((value >> consumed) & lowMask) << offset);
            bytes_[byteIndex] = static_cast<std::uint8_t>((bytes_[byteIndex] & static_cast<std::uint8_t>(~mask)) | part);
            bitPosition += take;
            consumed += take;
        }
    }
    void clearUnusedBits() noexcept
    {
        const unsigned used = static_cast<unsigned>((size_ & 3u) * 2u);
        if (used != 0 && !bytes_.empty()) {
            const std::uint8_t mask = static_cast<std::uint8_t>((1u << used) - 1u);
            bytes_.back() &= mask;
        }
    }

    std::vector<std::uint8_t> bytes_;
    std::size_t size_ = 0;
};
