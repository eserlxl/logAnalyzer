// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Eser KUBALI

#ifndef UTILS_IP_ADDRESS_H
#define UTILS_IP_ADDRESS_H

#include <string>
#include <optional>
#include <array>
#include <variant> // For std::variant

// Include for inet_pton
#include <arpa/inet.h>
#include <sys/socket.h>

namespace Utils {

struct IpAddress {
    // Using std::array to store raw byte representation of IP addresses
    // IPv4 address length is 4 bytes, IPv6 is 16 bytes
    std::variant<std::array<unsigned char, 4>, std::array<unsigned char, 16>> addressBytes;
    int family = AF_UNSPEC; // AF_INET for IPv4, AF_INET6 for IPv6

    IpAddress() = default;

    // Constructor for IPv4
    explicit IpAddress(std::array<unsigned char, 4> bytes) : addressBytes(bytes), family(AF_INET) {}
    // Constructor for IPv6
    explicit IpAddress(std::array<unsigned char, 16> bytes) : addressBytes(bytes), family(AF_INET6) {}

    // Comparison operators
    bool operator==(const IpAddress& other) const;
    bool operator!=(const IpAddress& other) const;
    bool operator<(const IpAddress& other) const;
    bool operator<=(const IpAddress& other) const;
    bool operator>(const IpAddress& other) const;
    bool operator>=(const IpAddress& other) const;
};

std::optional<IpAddress> parseIpAddress(const std::string& ipStr);

} // namespace Utils

#endif // UTILS_IP_ADDRESS_H
