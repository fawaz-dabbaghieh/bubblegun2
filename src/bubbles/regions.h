#ifndef BUBBLEGUN_CPP_BUBBLES_REGIONS_H
#define BUBBLEGUN_CPP_BUBBLES_REGIONS_H

#include <vector>

#include "bubbles/bubbles.h"

namespace bubblegun::bubbles {

// Appends the complex bubbles and the hairpins (docs/definitions.md) to
// `bubbles`, which must hold all simple bubbles, insertions and superbubbles.
void add_regions(const graph::PackedGraph& graph, std::vector<Bubble>& bubbles);

}  // namespace bubblegun::bubbles

#endif  // BUBBLEGUN_CPP_BUBBLES_REGIONS_H
