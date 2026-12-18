#pragma once

#include <algorithm>
#include <array>
#include <cstdint>
#include <span>

namespace radiata::audio
{
    // Csd 0x3080 and 0x27a4: arithmetic-coded transform coefficients.
    // These are NOT PCM; the EE performs the subsequent audio transform.
    class CsiCoefficients
    {
    public:
        using Block = std::array<int16_t, 2048>;

        static uint16_t word(std::span<const uint8_t> bytes, size_t at)
        {
            return uint16_t(bytes[at]) | (uint16_t(bytes[at + 1u]) << 8u);
        }

        static uint16_t crc(std::span<const uint8_t> bytes)
        {
            uint16_t value = 0xffffu;
            for (uint8_t byte : bytes)
            {
                value ^= uint16_t(byte) << 8u;
                for (unsigned bit = 0u; bit < 8u; ++bit)
                    value = static_cast<uint16_t>((value << 1u) ^ ((value & 0x8000u) ? 0x1021u : 0u));
            }
            return value ^ 0xffffu;
        }

        bool configure(std::span<const uint8_t> bytes, size_t &consumed)
        {
            std::array<uint16_t, 256> frequencies{};
            std::array<uint32_t, 257> cumulative{};
            size_t cursor = 0u;
            for (size_t i = 0u; i < frequencies.size(); ++i)
            {
                if (cursor >= bytes.size()) return false;
                uint16_t value = bytes[cursor++];
                if (value >= 0x80u)
                {
                    if (cursor >= bytes.size()) return false;
                    value = (value & 0x7fu) | (uint16_t(bytes[cursor++]) << 7u);
                }
                frequencies[i] = value;
                cumulative[i + 1u] = cumulative[i] + value;
            }
            if (cumulative.back() != 0x3fffu) return false;
            m_frequency = frequencies;
            m_cumulative = cumulative;
            m_history = {};
            m_ready = true;
            consumed = cursor;
            return true;
        }

        bool decode(std::span<const uint8_t> frame, Block &output,
            std::array<uint32_t, 2> &counts)
        {
            if (!m_ready || frame.size() < 12u || frame.size() != (word(frame, 2u) & 0x7fffu) + 8u ||
                crc(frame.subspan(4u)) != word(frame, 0u)) return false;
            Range range{frame};
            auto history = m_history;
            Block block{};
            std::array<uint32_t, 2> lengths{};
            const bool delta = (word(frame, 2u) & 0x8000u) != 0u;
            for (size_t channel = 0u; channel < 2u; ++channel)
            {
                uint32_t count = 28u;
                for (uint32_t i = 0u; i < count; ++i)
                {
                    const uint32_t unit = range.width >> 14u;
                    if (!unit) return false;
                    const uint32_t position = (range.code - range.low) / unit;
                    if (position >= 0x3fffu) return false;
                    const size_t symbol = static_cast<size_t>(std::upper_bound(m_cumulative.begin(),
                        m_cumulative.end(), position) - m_cumulative.begin() - 1);
                    range.low += m_cumulative[symbol] * unit;
                    range.width = m_frequency[symbol] * unit;
                    if (!range.normalize()) return false;
                    uint32_t encoded = static_cast<uint32_t>(symbol);
                    if (symbol == 0xfeu)
                    {
                        if (!range.uniform(8u, encoded)) return false;
                        encoded += 0xfeu;
                    }
                    else if (symbol == 0xffu && !range.uniform(13u, encoded)) return false;
                    int32_t value = (encoded & 1u) ? -static_cast<int32_t>((encoded + 1u) / 2u)
                                                   : static_cast<int32_t>(encoded / 2u);
                    if (i < 28u)
                    {
                        if (delta) value += history[channel][i];
                        // Explicit MIPS halfword wrap, with no signed overflow.
                        value = static_cast<int32_t>(static_cast<uint16_t>(value));
                        if (value >= 0x8000) value -= 0x10000;
                        history[channel][i] = static_cast<int16_t>(value);
                        if (i && value) count += 32u;
                    }
                    if (count > 892u) return false;
                    block[channel * 1024u + 6u + i] = static_cast<int16_t>(value);
                }
                lengths[channel] = count;
            }
            if (range.cursor != frame.size()) return false;
            m_history = history;
            output = block;
            counts = lengths;
            return true;
        }

    private:
        struct Range
        {
            std::span<const uint8_t> bytes;
            uint32_t code = 0u, low = 0u, width = 0xffffffffu;
            size_t cursor = 12u;
            explicit Range(std::span<const uint8_t> frame) : bytes(frame)
            {
                for (size_t i = 8u; i < 12u; ++i) code = (code << 8u) | bytes[i];
            }
            bool next()
            {
                if (cursor >= bytes.size()) return false;
                code = (code << 8u) | bytes[cursor++];
                return true;
            }
            bool normalize()
            {
                while ((low ^ (low + width)) <= 0xffffffu)
                {
                    if (!next()) return false;
                    width <<= 8u;
                    low <<= 8u;
                }
                while (width <= 0xffffu)
                {
                    if (!next()) return false;
                    width = ((0u - low) & 0xffffu) << 8u;
                    low <<= 8u;
                }
                return true;
            }
            bool uniform(unsigned bits, uint32_t &value)
            {
                width >>= bits;
                if (!width) return false;
                value = (code - low) / width;
                if (value >= (1u << bits)) return false;
                low += value * width;
                return normalize();
            }
        };
        bool m_ready = false;
        std::array<uint16_t, 256> m_frequency{};
        std::array<uint32_t, 257> m_cumulative{};
        std::array<std::array<int16_t, 28>, 2> m_history{};
    };
}
