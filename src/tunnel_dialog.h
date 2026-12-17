#pragma once

#include "terrain.h"

#include <optional>

class QWidget;

namespace wp {

// The Custom Cave/Tunnel layer editor: floor and roof shape, walls, materials, flooding, fill and biome. The materials
// come from the world's custom terrain. Returns the edited layer, or nothing when cancelled.
std::optional<TunnelLayer> editTunnelLayer(QWidget *parent, TunnelLayer layer, const World &world);

} // namespace wp
