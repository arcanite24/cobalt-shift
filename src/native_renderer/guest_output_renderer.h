#pragma once

namespace rex::system {
class IGraphicsSystem;
}

namespace cobalt::native_renderer {

void InstallGuestOutputRenderer(rex::system::IGraphicsSystem* graphics_system);
void UninstallGuestOutputRenderer(rex::system::IGraphicsSystem* graphics_system);

}  // namespace cobalt::native_renderer
