#pragma once

#include <array>
#include <optional>
#include <string_view>

namespace yaozhu {

// Bilibili scan links fit in QR version 10-L without a runtime QR dependency.
struct LoginQr {
    static constexpr int size = 57;
    std::array<bool, size * size> dark{};
};

std::optional<LoginQr> EncodeLoginQr(std::string_view text);

}
