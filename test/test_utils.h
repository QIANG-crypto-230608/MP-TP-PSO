#pragma once

#include "protocol_common.h"

#include <cstddef>

namespace tp_pmt {

struct ElementHash {
    std::size_t operator()(const Element& value) const noexcept;
};

Element element_from_index(std::size_t index);
void generate_test_sets(
    std::size_t n,
    std::size_t intersection_size,
    std::size_t sigma,
    std::vector<Element>* x1,
    std::vector<Element>* x2
);

}  // namespace tp_pmt
