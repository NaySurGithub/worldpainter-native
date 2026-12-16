#pragma once

#include "terrain.h"

#include <optional>

class QWidget;

namespace wp {

// The Custom Objects layer editor: name, colour, density, grid and displacement, and the objects with their
// placement attributes. Returns the edited layer, or nothing when cancelled.
std::optional<CustomObjectLayer> editCustomObjectLayer(QWidget *parent, CustomObjectLayer layer);

} // namespace wp
