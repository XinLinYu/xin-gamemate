#pragma once
#include "overlay_protocol.h"
namespace gamemate::overlay {
// The same bounded channel and callback lifetime as DXGI. The Layer keeps only
// Vulkan object metadata until the host connects to an imported game.
Shared* BeginVulkanFrame();
void EndVulkanFrame();
void BeginVulkanPresentation();
void EndVulkanPresentation();
bool VulkanLayerLoaded();
void VulkanHostDisconnected();
}
