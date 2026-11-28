#include "LoginQr.h"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

namespace yaozhu {
namespace {

constexpr int kSize = LoginQr::size;
constexpr size_t kDataBytes = 274;
constexpr size_t kParityBytes = 18;

uint8_t Multiply(uint8_t a, uint8_t b)
{
    unsigned value = 0;
    for (int bit = 7; bit >= 0; --bit) {
        value = (value << 1) ^ ((value >> 7) * 0x11du);
        value ^= ((b >> bit) & 1u) * a;
    }
    return static_cast<uint8_t>(value);
}

using Parity = std::array<uint8_t, kParityBytes>;

Parity Generator()
{
    Parity polynomial{};
    polynomial.back() = 1;
    uint8_t root = 1;
    for (size_t i = 0; i < polynomial.size(); ++i) {
        for (size_t j = 0; j < polynomial.size(); ++j) {
            polynomial[j] = Multiply(polynomial[j], root);
            if (j + 1 < polynomial.size()) polynomial[j] ^= polynomial[j + 1];
        }
        root = Multiply(root, 2);
    }
    return polynomial;
}

std::vector<uint8_t> Codewords(std::string_view text)
{
    std::array<uint8_t, kDataBytes> bytes{};
    size_t cursor = 0;
    const auto append = [&](unsigned value, int length) {
        for (int bit = length - 1; bit >= 0; --bit, ++cursor) {
            if ((value >> bit) & 1u) bytes[cursor / 8] |= static_cast<uint8_t>(1u << (7 - cursor % 8));
        }
    };
    append(4, 4);
    append(static_cast<unsigned>(text.size()), 16);
    for (const auto character : text) append(static_cast<uint8_t>(character), 8);
    cursor = (cursor + std::min<size_t>(4, bytes.size() * 8 - cursor) + 7) / 8;
    for (auto pad = uint8_t{0xec}; cursor < bytes.size(); pad ^= 0xec ^ 0x11) bytes[cursor++] = pad;

    constexpr size_t offsets[]{0, 68, 136, 205, 274};
    const auto polynomial = Generator();
    std::array<Parity, 4> parity{};
    for (size_t block = 0; block < parity.size(); ++block) {
        auto& remainder = parity[block];
        for (size_t index = offsets[block]; index < offsets[block + 1]; ++index) {
            const auto factor = static_cast<uint8_t>(bytes[index] ^ remainder.front());
            std::shift_left(remainder.begin(), remainder.end(), 1);
            remainder.back() = 0;
            for (size_t i = 0; i < remainder.size(); ++i) remainder[i] ^= Multiply(polynomial[i], factor);
        }
    }
    std::vector<uint8_t> stream;
    stream.reserve(kDataBytes + parity.size() * kParityBytes);
    for (size_t index = 0; index < 69; ++index)
        for (size_t block = 0; block < parity.size(); ++block)
            if (offsets[block] + index < offsets[block + 1]) stream.push_back(bytes[offsets[block] + index]);
    for (size_t index = 0; index < kParityBytes; ++index)
        for (const auto& block : parity) stream.push_back(block[index]);
    return stream;
}

bool Bit(unsigned value, int index) { return ((value >> index) & 1u) != 0; }

}

std::optional<LoginQr> EncodeLoginQr(std::string_view text)
{
    if (text.empty() || text.size() > 271) return {};
    LoginQr qr;
    std::array<bool, kSize * kSize> fixed{};
    const auto set = [&](int x, int y, bool dark) {
        if (x < 0 || y < 0 || x >= kSize || y >= kSize) return;
        const auto at = static_cast<size_t>(y * kSize + x);
        qr.dark[at] = dark;
        fixed[at] = true;
    };
    for (int i = 0; i < kSize; ++i) {
        set(i, 6, i % 2 == 0);
        set(6, i, i % 2 == 0);
    }
    const auto finder = [&](int x, int y) {
        for (int dy = -4; dy <= 4; ++dy) for (int dx = -4; dx <= 4; ++dx) {
            const auto distance = std::max(std::abs(dx), std::abs(dy));
            set(x + dx, y + dy, distance != 2 && distance != 4);
        }
    };
    finder(3, 3);
    finder(kSize - 4, 3);
    finder(3, kSize - 4);
    for (const int y : {6, 28, 50}) for (const int x : {6, 28, 50}) {
        if ((x == 6 && (y == 6 || y == 50)) || (x == 50 && y == 6)) continue;
        for (int dy = -2; dy <= 2; ++dy) for (int dx = -2; dx <= 2; ++dx)
            set(x + dx, y + dy, std::max(std::abs(dx), std::abs(dy)) != 1);
    }

    // Fixed mask 0 and error correction L, including their BCH format and version fields.
    constexpr unsigned format = 0x77c4;
    constexpr unsigned version = 0x0a4d3;
    for (int i = 0; i < 6; ++i) set(8, i, Bit(format, i));
    set(8, 7, Bit(format, 6));
    set(8, 8, Bit(format, 7));
    set(7, 8, Bit(format, 8));
    for (int i = 9; i < 15; ++i) set(14 - i, 8, Bit(format, i));
    for (int i = 0; i < 8; ++i) set(kSize - 1 - i, 8, Bit(format, i));
    for (int i = 8; i < 15; ++i) set(8, kSize - 15 + i, Bit(format, i));
    set(8, kSize - 8, true);
    for (int i = 0; i < 18; ++i) {
        const auto v = kSize - 11 + i % 3;
        set(v, i / 3, Bit(version, i));
        set(i / 3, v, Bit(version, i));
    }
    const auto stream = Codewords(text);
    size_t bit = 0;
    for (int right = kSize - 1; right >= 1; right -= 2) {
        if (right == 6) --right;
        for (int row = 0; row < kSize; ++row) {
            const auto y = ((right + 1) & 2) == 0 ? kSize - 1 - row : row;
            for (int column = 0; column < 2; ++column) {
                const auto x = right - column;
                const auto idx = static_cast<size_t>(y * kSize + x);
                if (fixed[idx]) continue;
                const bool data = bit < stream.size() * 8 && Bit(stream[bit / 8], static_cast<int>(7 - bit % 8));
                qr.dark[idx] = data != ((x + y) % 2 == 0);
                ++bit;
            }
        }
    }
    return qr;
}

}
