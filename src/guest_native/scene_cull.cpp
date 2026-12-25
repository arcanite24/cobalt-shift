// FM3 CPresentationView scene/mesh frustum & LOD culling bypass when Native 3D
// renderer owns the 3D scene (Stages 2..4).
//
// Verified FM3 culling functions:
// - sub_82836508 (3804 B, 0x8CDD67769FA8A43E): main scene/mesh frustum + LOD cull
// - sub_82838518 (1440 B, 0x8FC1979419FA3A5A): outer world pass cull dispatcher

#include <cstdint>

#include <rex/cvar.h>
#include <rex/ppc/context.h>

#include "guest_native/guest_native.h"
#include "native_renderer/forzatech_bridge/forzatech_bridge.h"

REXCVAR_DEFINE_BOOL(cobalt_native_scene_cull_bypass, true, "Cobalt Shift",
                    "Skip guest CPresentationView 3D frustum/LOD culling while the Shift Engine "
                    "native renderer is actively bypassing guest 3D display lists")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);

namespace cobalt::guest_native {
namespace {

bool CullBypassEnabled() {
  return REXCVAR_GET(cobalt_native_scene_cull_bypass) &&
         cobalt::native_renderer::forzatech_bridge::ShouldBypassGuest3dDisplayLists();
}

bool SkipWorldCull(PPCContext&, uint8_t*) { return true; }

Replacement scene_mesh_cull = {
    .name = "scene.mesh_cull",
    .guest_address = 0x82836508u,
    .guest_code_size = 3804,
    .guest_code_fnv1a = 0x8CDD67769FA8A43Eull,
    .returns = kReturnNone,
    .enabled = CullBypassEnabled,
    .native = SkipWorldCull,
    .written = nullptr,
};

Replacement scene_pass_cull = {
    .name = "scene.pass_cull",
    .guest_address = 0x82838518u,
    .guest_code_size = 1440,
    .guest_code_fnv1a = 0x8FC1979419FA3A5Aull,
    .returns = kReturnNone,
    .enabled = CullBypassEnabled,
    .native = SkipWorldCull,
    .written = nullptr,
};

}  // namespace
}  // namespace cobalt::guest_native

COBALT_GUEST_NATIVE(82836508, ::cobalt::guest_native::scene_mesh_cull)
COBALT_GUEST_NATIVE(82838518, ::cobalt::guest_native::scene_pass_cull)
