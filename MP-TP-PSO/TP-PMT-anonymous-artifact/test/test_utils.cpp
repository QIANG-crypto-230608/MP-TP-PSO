#include "test_utils.h"

#include <algorithm>
#include <cstdint>
#include <random>
#include <stdexcept>

namespace tp_pmt {

std::size_t ElementHash::operator()(const Element& value) const noexcept {
    const std::uint64_t lo = value.get<std::uint64_t>(0);
    const std::uint64_t hi = value.get<std::uint64_t>(1);
    std::uint64_t x = lo ^ (hi + 0x9e3779b97f4a7c15ULL + (lo << 6U) + (lo >> 2U));
    x ^= x >> 33U;
    x *= 0xff51afd7ed558ccdULL;
    x ^= x >> 33U;
    x *= 0xc4ceb9fe1a85ec53ULL;
    x ^= x >> 33U;
    return static_cast<std::size_t>(x);
}

Element element_from_index(std::size_t index) {
    return oc::toBlock(static_cast<std::uint64_t>(0), static_cast<std::uint64_t>(index));
}

void generate_test_sets(
    std::size_t n,
    std::size_t intersection_size,
    std::size_t sigma,
    std::vector<Element>* x1,
    std::vector<Element>* x2
) {
    if (intersection_size > n) {
        throw std::invalid_argument("intersection size must be <= set size");
    }
    ensure_sigma_capacity(n, intersection_size, sigma);

    x1->clear();
    x2->clear();
    x1->reserve(n);
    x2->reserve(n);

    for (std::size_t i = 0; i < intersection_size; ++i) {
        x1->push_back(element_from_index(i));
        x2->push_back(element_from_index(i));
    }
    for (std::size_t i = intersection_size; i < n; ++i) {
        x1->push_back(element_from_index(i));
    }
    for (std::size_t i = intersection_size; i < n; ++i) {
        x2->push_back(element_from_index(n + i - intersection_size));
    }

    std::mt19937_64 rng1(0x54502d504d540001ULL);
    std::mt19937_64 rng2(0x54502d504d540002ULL);
    std::shuffle(x1->begin(), x1->end(), rng1);
    std::shuffle(x2->begin(), x2->end(), rng2);
}

}  // namespace tp_pmt
