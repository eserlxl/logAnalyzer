// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Eser KUBALI

#include "utils/ip_address.h"
#include <tuple>

namespace Utils {

std::optional<IpAddress> parseIpAddress(const std::string& ipStr) {
    // inet_pton stops at the first NUL and would accept a valid prefix.
    if (ipStr.contains('\0')) return std::nullopt;

    // Try parsing as IPv4
    std::array<unsigned char, 4> ipv4Bytes;
    if (inet_pton(AF_INET, ipStr.c_str(), ipv4Bytes.data()) == 1) {
        return IpAddress(ipv4Bytes);
    }

    // Try parsing as IPv6
    std::array<unsigned char, 16> ipv6Bytes;
    if (inet_pton(AF_INET6, ipStr.c_str(), ipv6Bytes.data()) == 1) {
        return IpAddress(ipv6Bytes);
    }

    return std::nullopt; // Failed to parse as either IPv4 or IPv6
}

std::string IpAddress::toString() const {
    char str[INET6_ADDRSTRLEN];
    // The members are public, so the family may not fit the bytes.
    const void* bytes = std::get_if<std::array<unsigned char, 4>>(&addressBytes);
    if (family != AF_INET) bytes = std::get_if<std::array<unsigned char, 16>>(&addressBytes);
    return bytes && inet_ntop(family, bytes, str, sizeof(str)) ? str : "";
}

// Comparison operators
bool IpAddress::operator==(const IpAddress& other) const {
    return family == other.family && addressBytes == other.addressBytes;
}

bool IpAddress::operator!=(const IpAddress& other) const {
    return !(*this == other);
}

bool IpAddress::operator<(const IpAddress& other) const {
    return std::tie(family, addressBytes) < std::tie(other.family, other.addressBytes);
}

bool IpAddress::operator<=(const IpAddress& other) const {
    return !(other < *this);
}

bool IpAddress::operator>(const IpAddress& other) const {
    return other < *this;
}

bool IpAddress::operator>=(const IpAddress& other) const {
    return !(*this < other);
}

} // namespace Utils
