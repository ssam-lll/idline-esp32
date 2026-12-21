#ifndef IDLINE_NATIVE_ARDUINO_MOCK_H
#define IDLINE_NATIVE_ARDUINO_MOCK_H

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <type_traits>

template <typename A, typename L, typename H>
constexpr auto constrain(A amt, L low, H high) {
    using T = std::common_type_t<A, L, H>;
    return (static_cast<T>(amt) < static_cast<T>(low))
               ? static_cast<T>(low)
               : ((static_cast<T>(amt) > static_cast<T>(high))
                      ? static_cast<T>(high)
                      : static_cast<T>(amt));
}

#endif // IDLINE_NATIVE_ARDUINO_MOCK_H
