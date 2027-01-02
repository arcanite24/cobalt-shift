#include "native_renderer/forzatech_bridge/forzatech_bridge.h"

#include "diagnostics.h"
#include "fm3_render_test.h"
#include "guest_native/guest_native.h"
#include "native_audio/forzatech_audio_bridge.h"
#if defined(COBALT_SHIFT_HAS_FORZATECH_AUDIO) && COBALT_SHIFT_HAS_FORZATECH_AUDIO
#include "native_audio/fm3_audio_c7.h"
#endif
#include "native_renderer/forzatech_bridge/bridge_view_policy.h"
#include "native_renderer/forzatech_bridge/coherent_pose_snapshot.h"
#if defined(COBALT_SHIFT_HAS_FORZATECH_RENDER) && COBALT_SHIFT_HAS_FORZATECH_RENDER
#include "native_renderer/forzatech_bridge/fm3_auth_lighting.h"
#include "native_renderer/forzatech_bridge/fm3_c8_promotion.h"
#include "native_renderer/forzatech_bridge/fm3_car_c4.h"
#include "native_renderer/forzatech_bridge/fm3_hud_c6.h"
#include "native_renderer/forzatech_bridge/fm3_vfx_c5.h"
#include "native_renderer/forzatech_bridge/fm3_world_oids.h"
#endif
#include "native_renderer/forzatech_bridge/parity_bundle_writer.h"
#include "native_renderer/forzatech_bridge/readable_page_cache.h"
#include "native_renderer/forzatech_bridge/ui4_stream_latch.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <cctype>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

#include <rex/cvar.h>
#include <rex/kernel/xboxkrnl/io.h>
#include <rex/kernel/xboxkrnl/module.h>
#include <rex/logging/macros.h>
#include <rex/memory.h>
#include <rex/ppc/context.h>
#include <rex/ppc/func.h>
#include <rex/system/interfaces/graphics.h>
#include <rex/system/kernel_state.h>
#include <rex/system/xmemory.h>
#include <rex/types.h>
#include <rex/ui/overlay/debug_overlay.h>
#include <rex/ui/presenter.h>
#include <imgui.h>

namespace rex::kernel::xam {
bool xeXamIsUIActive();
}

#if defined(COBALT_SHIFT_HAS_FORZATECH_RENDER) && COBALT_SHIFT_HAS_FORZATECH_RENDER
#include <shift/forzatech_render_api.h>
#include <shift/forzatech_session_api.h>
static_assert(SHIFT_FORZATECH_RENDER_ABI_VERSION >= 28u,
              "cobalt-shift native render bridge requires ForzaTech Render ABI v28+");
#include <vulkan/vulkan.h>
#include "native_renderer/ui4_bridge/ui4_passive_hooks.h"
#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <dlfcn.h>
#endif
#endif

REXCVAR_DEFINE_DOUBLE(cobalt_fov_scale, 1.0, "Graphics",
                      "Vertical field-of-view scale multiplier for the native ForzaTech renderer")
    .range(0.5, 2.0)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);

REXCVAR_DEFINE_STRING(
    cobalt_native_renderer, "native", "Graphics",
    "3D world/car renderer backend: 'native' (promoted Shift Engine Vulkan 1.3 ForzaTech "
    "renderer on the borrowed VkDevice) or 'xenos' (Xenos PM4 executor for bisecting)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(cobalt_native_renderer_msaa, 4, "Graphics",
                      "MSAA sample count for native ForzaTech renderer (1, 2, or 4)")
    .range(1, 4)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(cobalt_native_renderer_shadow_size, 2048, "Graphics",
                      "Sun shadow cascade resolution for native ForzaTech renderer")
    .range(0, 4096)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(cobalt_native_renderer_shadow_cascades, 3, "Graphics",
                      "Sun shadow cascade count for native ForzaTech renderer (2 or 3)")
    .range(2, 3)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(
    cobalt_native_renderer_quality, 4, "Graphics",
    "Native ForzaTech renderer quality preset (0=Low, 1=Medium, 2=High, 3=Ultra, 4=Retail Pure, 5=Custom)")
    .range(0, 5)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(cobalt_native_renderer_rt, 0, "Graphics",
                      "Native ForzaTech hardware ray tracing (0=Off, 1=Hybrid, 2=PathTrace)")
    .range(0, 2)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(
    cobalt_native_renderer_bypass_stage, 4, "Graphics",
    "Native ForzaTech guest PM4 bypass stage (1=GPU skip only, 2=+RunCommandBuffer skip, "
    "3=+direct D3D draw elision with Xenos HUD, "
    "4=+native Stage 4 HUD zero-Xenos driving bypass [promoted default])")
    .range(1, 4)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(cobalt_native_bloom, true, "Graphics",
                    "Enable retail bloom on the Native ForzaTech renderer")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(cobalt_native_dof, true, "Graphics",
                    "Enable depth of field on the Native ForzaTech renderer")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(cobalt_native_motion_blur, true, "Graphics",
                    "Enable velocity motion blur on the Native ForzaTech renderer")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(cobalt_native_target_width, 0, "Graphics",
                      "Native ForzaTech output target width in pixels (0 = Native/Match)")
    .range(0, 7680)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(cobalt_native_target_height, 0, "Graphics",
                      "Native ForzaTech output target height in pixels (0 = Native/Match)")
    .range(0, 4320)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_STRING(cobalt_native_aspect, "auto", "Graphics",
                      "Native ForzaTech aspect ratio override: auto, 16:9, 16:10, 21:9, 32:9")
    .allowed({"auto", "16:9", "16:10", "21:9", "32:9"})
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(cobalt_native_render_scale_pct, 100, "Graphics",
                      "Native ForzaTech internal render scale percentage (33..200)")
    .range(33, 200)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(cobalt_native_anisotropy, 16, "Graphics",
                      "Native ForzaTech anisotropic filtering level (1..16)")
    .range(1, 16)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(cobalt_native_texture_cap, 0, "Graphics",
                      "Native ForzaTech max texture cap (0=Full, 1=2048, 2=1024, 3=512)")
    .range(0, 3)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_DOUBLE(cobalt_native_mip_bias, 0.0, "Graphics",
                      "Native ForzaTech texture mip LOD bias (-1.0..+0.5)")
    .range(-1.0, 0.5)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(cobalt_native_ssao, 0, "Graphics",
                      "Native ForzaTech GTAO/SSAO quality (0=Off, 1=Low, 2=Med, 3=High)")
    .range(0, 3)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(cobalt_native_contact_shadows, false, "Graphics",
                    "Native ForzaTech screen-space contact shadows")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(cobalt_native_ssr, 0, "Graphics",
                      "Native ForzaTech screen-space reflections (0=Off, 1=Low, 2=High)")
    .range(0, 2)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(cobalt_native_volumetric_fog, 0, "Graphics",
                      "Native ForzaTech volumetric fog quality (0=Off, 1=Low, 2=High)")
    .range(0, 2)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(cobalt_native_shadow_pcss, false, "Graphics",
                    "Native ForzaTech PCSS soft shadows")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(cobalt_native_shadow_distance, 0, "Graphics",
                      "Native ForzaTech shadow distance (0=Default, 1=Far, 2=Ultra)")
    .range(0, 2)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(cobalt_native_velocity_blur, 1, "Graphics",
                      "Native ForzaTech camera/velocity motion blur (0=Off, 1=Low, 2=High)")
    .range(0, 2)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(cobalt_native_vrs, false, "Graphics",
                    "Native ForzaTech variable rate shading")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(cobalt_native_tonemapper, 0, "Graphics",
                      "Native ForzaTech tonemapper (0=Hable, 1=ACES, 2=AgX, 3=Reinhard)")
    .range(0, 3)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(cobalt_native_car_detail, false, "Graphics",
                    "Native ForzaTech ultra car LOD detail")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(cobalt_native_hex_tiling, false, "Graphics",
                    "Native ForzaTech stochastic hex-tiling anti-repetition")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(cobalt_native_model_lod, 2, "Graphics",
                      "Native ForzaTech model LOD quality (0=Low, 1=Medium, 2=High, 3=Ultra)")
    .range(0, 3)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(cobalt_native_draw_distance, 2, "Graphics",
                      "Native ForzaTech draw distance quality (0=Low, 1=Medium, 2=High, 3=Ultra)")
    .range(0, 3)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(cobalt_native_max_lod, false, "Graphics",
                    "Native ForzaTech force max LOD0 meshes & mip-0 textures")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(cobalt_native_rt_bounces, 2, "Graphics",
                      "Native ForzaTech RT bounce count (1..4)")
    .range(1, 4)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(cobalt_native_rt_spp, 1, "Graphics",
                      "Native ForzaTech RT samples per pixel (1..4)")
    .range(1, 4)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(cobalt_native_rt_denoise, true, "Graphics",
                    "Native ForzaTech RT denoiser")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(
    cobalt_native_renderer_compare, 0, "Graphics",
    "Lockstep Xenos vs Native ForzaTech visual comparison (0=Off, 1=Half-Half Xenos|Native, "
    "2=Xenos|Diff Heatmap, 3=Full-Res Side-by-Side 2xW, 4=HUD-Only Lockstep Diff, "
    "5=Full-Res HUD-Only Side-by-Side 2xW)")
    .range(0, 5)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_DOUBLE(
    cobalt_native_renderer_compare_split, 0.5, "Graphics",
    "Horizontal split ratio [0.05..0.95] for 3D renderer comparison mode")
    .range(0.05, 0.95)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_STRING(
    cobalt_native_renderer_dll, "", "Graphics",
    "Optional explicit path to shift_forzatech_render.dll / libshift_forzatech_render.so")
    .lifecycle(rex::cvar::Lifecycle::kRequiresRestart);
REXCVAR_DEFINE_BOOL(
    cobalt_native_fmv, true, "Graphics",
    "Decode fullscreen WMV9 movies natively via Shift Engine VFS without guest hand-back")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(
    cobalt_native_negate_world_z, false, "Graphics",
    "Negate world Z coordinates (false = raw FM3 CircuitTrackBackend coordinates)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_DOUBLE(
    cobalt_native_car_y_offset, 0.0, "Graphics",
    "Optional extra vertical chassis offset (meters); default 0.0 uses exact FM3 CPhysicsBody "
    "pos_CG + R * local_origin_offset (sub_82741F78 / exact_chassis_transform=1)")
    .range(-2.0, 2.0)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);

namespace cobalt::native_renderer::forzatech_bridge {
namespace {

std::atomic<float> g_aspect_scale{1.0f};
std::atomic<float> g_native_active_aspect{0.0f};
std::atomic<bool> g_narrow_view{true};
std::atomic<bool> g_game_view_active{false};
std::atomic<bool> g_map_view_active{false};
std::atomic<bool> g_pause_menu_open{false};
std::atomic<bool> g_bypass_active{false};
std::atomic<bool> g_full_bypass_active{false};
std::atomic<bool> g_renderer_ready{false};
std::atomic<bool> g_native_fmv_active{false};
std::atomic<bool> g_native_fmv_finished{false};
std::atomic<uint64_t> g_bypassed_cmdbufs{0};

std::mutex g_obs_mutex;
std::string g_observed_track = "LagunaSeca";
std::string g_observed_ribbon = "ribbon_00";
std::string g_observed_player_car;
bool g_observed_track_is_showroom = false;
uint64_t g_observed_track_gen = 0;
std::atomic<uint64_t> g_observed_track_gen_atomic{0u};
#if defined(COBALT_SHIFT_HAS_FORZATECH_RENDER) && COBALT_SHIFT_HAS_FORZATECH_RENDER
Fm3AuthLightingStore g_auth_lighting_store{};
fm3_world_oids::Fm3WorldOidsStore g_world_oids_store{};
fm3_vfx_c5::Fm3PresentationPtrStore g_pres_ptr_store{};
std::atomic<uint64_t> g_world_oids_last_seq{UINT64_MAX};
std::atomic<uint64_t> g_world_oids_last_gen{UINT64_MAX};
thread_local uint32_t g_tl_main_track_render_track = 0u;
#endif

struct ObservedCamera {
  std::mutex mtx;
  float view_mat[16]{};
  float fov_rad = 0.0f;
  float near_plane = 0.25f;
  float far_plane = 20000.0f;
  float aspect = 16.0f / 9.0f;
  uint32_t camera_mode = 0u;
  uint64_t frame_stamp = 0u;
  bool from_race_director = false;
  bool valid = false;
};
ObservedCamera g_obs_cam;

struct ObservedShowroomCar {
  std::mutex mtx;
  uint32_t pres_addr = 0u;
  float mat[16]{};
  float paint_rgb[3]{0.188f, 0.412f, 0.675f};
  uint8_t paint_finish = 0u;
  bool has_paint = false;
  uint64_t frame_stamp = 0u;
  bool valid = false;
};
ObservedShowroomCar g_obs_showroom_car;

std::atomic<uint64_t> g_vdswap_seq{0};
std::atomic<uint32_t> g_obs_race_session_addr{0};
std::atomic<uint64_t> g_obs_race_session_frame{0};
CoherentPoseRing<CoherentSimPoseSnapshot> g_coherent_pose_ring{};
std::atomic<uint64_t> g_coherent_sim_step_seq{0};
thread_local ReadablePageCache g_tl_page_cache{};

std::mutex g_race_stats_mutex;
GuestRaceStatsSnapshot g_race_stats_snapshot{};
GuestProfileHudSettings g_profile_hud_settings{};

std::string LowerAscii(std::string_view s) {
  std::string out(s);
  for (char& c : out) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  return out;
}

bool IsShowroomTrackName(std::string_view track) {
  const std::string lo = LowerAscii(track);
  return lo == "uitrack" || lo == "uiwhite" || lo == "uilivery" || lo == "uiupgrades" ||
         lo == "uithumbig" || lo == "uithumbnail" || lo == "homespace";
}

void OnGuestFileOpened(std::string_view guest_path) {
  cobalt::fm3_render_test::ObserveFileOpened(guest_path);
  std::string norm(guest_path);
  for (char& c : norm) {
    if (c == '\\') c = '/';
  }
  const std::string lo = LowerAscii(norm);

  // Detect active FM3 track and ribbon from Media/Tracks/<Track>/ribbon_<NN>/... or bin.zip opens.
  constexpr std::string_view kTracksNeedle = "media/tracks/";
  if (const size_t pos = lo.find(kTracksNeedle); pos != std::string::npos) {
    const size_t t0 = pos + kTracksNeedle.size();
    const size_t slash1 = norm.find('/', t0);
    if (slash1 != std::string::npos && slash1 > t0) {
      const std::string track = norm.substr(t0, slash1 - t0);
      const std::string tlo = LowerAscii(track);
      // Ignore thumbnail/livery offscreen helper tracks so we don't replace the active world.
      if (tlo != "uithumbnail" && tlo != "uithumbig" && tlo != "uilivery") {
        std::string ribbon;
        const size_t r0 = slash1 + 1;
        const size_t slash2 = norm.find('/', r0);
        if (slash2 != std::string::npos && slash2 > r0) {
          const std::string seg = LowerAscii(norm.substr(r0, slash2 - r0));
          if (seg.rfind("ribbon_", 0) == 0) {
            ribbon = seg;
          }
        }
        const bool is_col_or_pvs = (lo.find(".col") != std::string::npos ||
                                    lo.find(".pvs") != std::string::npos ||
                                    lo.find("bin.zip") != std::string::npos);
        if (is_col_or_pvs) {
          std::lock_guard lock(g_obs_mutex);
          const std::string next_rib = ribbon.empty()
                                           ? (LowerAscii(g_observed_track) == tlo ? g_observed_ribbon : "ribbon_00")
                                           : ribbon;
          if (LowerAscii(g_observed_track) != tlo || g_observed_ribbon != next_rib) {
            g_observed_track = track;
            g_observed_ribbon = next_rib;
            g_observed_track_is_showroom = IsShowroomTrackName(track);
            ++g_observed_track_gen;
            g_observed_track_gen_atomic.store(g_observed_track_gen, std::memory_order_release);
#if defined(COBALT_SHIFT_HAS_FORZATECH_RENDER) && COBALT_SHIFT_HAS_FORZATECH_RENDER
            g_auth_lighting_store.InvalidateForTrackSwitch(g_observed_track_gen);
            g_world_oids_store.Reset();
            g_pres_ptr_store.InvalidateForTrackSwitch(g_observed_track_gen);
#endif
            REXLOG_INFO("ForzaTech FM3 observed track load: {}/{} (showroom={})", track, next_rib,
                        g_observed_track_is_showroom);
          }
        }
      }
    }
  }

  // Detect player/active car media name from Media/Cars/<car_media>/<car_media>.carbin or .zip opens.
  constexpr std::string_view kCarsNeedle = "media/cars/";
  if (const size_t pos = lo.find(kCarsNeedle); pos != std::string::npos) {
    const size_t c0 = pos + kCarsNeedle.size();
    const size_t slash1 = norm.find('/', c0);
    std::string car_stem;
    if (slash1 != std::string::npos && slash1 > c0) {
      car_stem = norm.substr(c0, slash1 - c0);
    } else if (lo.size() > c0 + 4 && lo.substr(lo.size() - 4) == ".zip") {
      car_stem = norm.substr(c0, norm.size() - c0 - 4);
    }
    const std::string clo = LowerAscii(car_stem);
    if (!car_stem.empty() && clo != "null" && clo != "common" && clo != "textures" &&
        clo != "shadersettings" && clo != "driver" && clo != "rims" && clo != "tires" &&
        clo != "shared" && clo != "wheels" && clo != "interior" && clo != "cockpit" &&
        clo != "decals" && clo != "vinyls" && clo != "liveries" &&
        clo.find('_') != std::string::npos && clo.find('.') == std::string::npos) {
      std::lock_guard lock(g_obs_mutex);
      if (g_observed_player_car.empty()) {
        g_observed_player_car = car_stem;
        REXLOG_INFO("ForzaTech FM3 observed initial car media: {}", car_stem);
      }
    }
  }
}

bool GuestReadable(rex::memory::Memory* mem, uint32_t addr, uint32_t size) {
  if (!mem) return false;
  return g_tl_page_cache.CheckReadable(addr, size, [mem](uint32_t low, uint32_t high) {
    auto* heap = mem->LookupHeap(low);
    return heap && heap->QueryRangeAccess(low, high) != rex::memory::PageAccess::kNoAccess;
  });
}

uint32_t ReadBeU32(rex::memory::Memory* mem, uint32_t addr) {
  const uint8_t* p = mem->TranslateVirtual<const uint8_t*>(addr);
  if (!p) return 0u;
  uint32_t v = 0;
  std::memcpy(&v, p, sizeof(v));
  return rex::byte_swap(v);
}

uint16_t ReadBeU16(rex::memory::Memory* mem, uint32_t addr) {
  const uint8_t* p = mem->TranslateVirtual<const uint8_t*>(addr);
  if (!p) return 0u;
  uint16_t v = 0;
  std::memcpy(&v, p, sizeof(v));
  return rex::byte_swap(v);
}

uint8_t ReadU8(rex::memory::Memory* mem, uint32_t addr) {
  const uint8_t* p = mem->TranslateVirtual<const uint8_t*>(addr);
  return p ? *p : 0u;
}

float ReadBeF32(rex::memory::Memory* mem, uint32_t addr) {
  return std::bit_cast<float>(ReadBeU32(mem, addr));
}

uint32_t ReadGuestPtr(rex::memory::Memory* mem, uint32_t addr, uint32_t min_size) {
  if ((addr & 3u) != 0u || !GuestReadable(mem, addr, 4u)) return 0u;
  const uint32_t ptr = ReadBeU32(mem, addr);
  if ((ptr & 3u) != 0u || !GuestReadable(mem, ptr, min_size)) return 0u;
  return ptr;
}

bool ExtractFm3LiveryColor(rex::memory::Memory* mem, uint32_t clivery, ShiftCarState& cs,
                           uint32_t& out_argb) {
  constexpr uint32_t kVtblLiveryColor = 0x820A4768u;
  if (!GuestReadable(mem, clivery, 160u)) return false;
  // FM3 CLivery::GetRegionColor(0) reads *(CLivery + 8) -> CLiveryColor* (vtable 0x820A4768).
  for (uint32_t ofs = 8u; ofs + 4u <= 144u; ofs += 4u) {
    const uint32_t reg = ReadGuestPtr(mem, clivery + ofs, 44u);
    if (!reg || ReadBeU32(mem, reg) != kVtblLiveryColor) continue;
    if (ReadU8(mem, reg + 8u) != 0u) {
      const uint32_t argb = ReadBeU32(mem, reg + 12u);
      cs.paint_rgb[0] = float((argb >> 16) & 0xFFu) / 255.0f;
      cs.paint_rgb[1] = float((argb >> 8) & 0xFFu) / 255.0f;
      cs.paint_rgb[2] = float(argb & 0xFFu) / 255.0f;
      cs.has_paint_override = 1u;
      const uint32_t fin = ReadBeU32(mem, reg + 36u);
      cs.paint_finish = (fin == 1u) ? 1u : ((fin == 3u) ? 2u : 0u);
      out_argb = argb;
      return true;
    }
  }
  return false;
}

uint32_t ResolveFm3CarPresentation(rex::memory::Memory* mem, uint32_t car_addr) {
  if (!mem || !car_addr) return 0u;
  const uint32_t iface = ReadGuestPtr(mem, car_addr + 11156u, 16u);
  if (!iface) return 0u;
  const uint32_t vt = ReadBeU32(mem, iface);
  if (vt == 0x8200310Cu || vt == 0x82100D9Cu || vt == 0x82100E00u || vt == 0x82100C84u) {
    for (uint32_t sub : {4u, 8u, 12u, 16u}) {
      const uint32_t inner = ReadGuestPtr(mem, iface + sub, 512u);
      if (inner && inner != iface) {
        const uint32_t ivt = ReadBeU32(mem, inner);
        if (ivt >= 0x82000000u && ivt < 0x84000000u && ivt != 0x8200310Cu &&
            ivt != 0x82100D9Cu && ivt != 0x82100E00u && ivt != 0x82100C84u) {
          return inner;
        }
      }
    }
  }
  return iface;
}

bool ReadFm3CarPaint(rex::memory::Memory* mem, uint32_t car_addr, ShiftCarState& cs,
                     uint32_t& out_found_ofs, uint32_t& out_argb) {
  constexpr uint32_t kVtblCarLiveryRes = 0x820A437Cu;
  constexpr uint32_t kVtblCarLivery = 0x820A4280u;
  constexpr uint32_t kVtblLivery = 0x820A4AA8u;
  constexpr uint32_t kVtblLiveryLock = 0x8200BAB8u;
  constexpr uint32_t kVtblLiveryLock2 = 0x8200FDA0u;
  auto try_from_res = [&](uint32_t res) -> bool {
    if ((res & 3u) != 0u || !GuestReadable(mem, res, 168u)) return false;
    const uint32_t vt = ReadBeU32(mem, res);
    if (vt == kVtblCarLiveryRes) {
      // CCarLivery embedded at +144; sub_8275F9E0 reads CLivery* at CCarLivery + 4 (= res + 148).
      const uint32_t cliv = ReadGuestPtr(mem, res + 148u, 160u);
      if (cliv && ExtractFm3LiveryColor(mem, cliv, cs, out_argb)) return true;
      const uint32_t cliv2 = ReadGuestPtr(mem, res + 156u, 160u);
      if (cliv2 && ExtractFm3LiveryColor(mem, cliv2, cs, out_argb)) return true;
    } else if (vt == kVtblCarLivery) {
      const uint32_t cliv = ReadGuestPtr(mem, res + 4u, 160u);
      if (cliv && ExtractFm3LiveryColor(mem, cliv, cs, out_argb)) return true;
      const uint32_t cliv2 = ReadGuestPtr(mem, res + 12u, 160u);
      if (cliv2 && ExtractFm3LiveryColor(mem, cliv2, cs, out_argb)) return true;
    } else if (vt == kVtblLivery) {
      if (ExtractFm3LiveryColor(mem, res, cs, out_argb)) return true;
    }
    return false;
  };
  auto try_ptr_or_handle = [&](uint32_t p) -> bool {
    if (try_from_res(p)) return true;
    // TResourceHandle<CCarLiveryResource> embeds a 28-byte RTL_CRITICAL_SECTION then CCarLiveryResource* at +28.
    const uint32_t p28 = ReadGuestPtr(mem, p + 28u, 168u);
    if (p28 && try_from_res(p28)) return true;
    // Sub-object holding TResourceHandle at +448 (sub_822805E8 -> handle+28 = +476).
    const uint32_t p476 = ReadGuestPtr(mem, p + 476u, 168u);
    if (p476 && try_from_res(p476)) return true;
    const uint32_t p0 = ReadGuestPtr(mem, p, 168u);
    if (p0 && try_from_res(p0)) return true;
    return false;
  };
  auto scan_obj = [&](uint32_t base, uint32_t max_ofs, uint32_t tag_bits) -> bool {
    if (!base || !GuestReadable(mem, base, std::min(max_ofs, 256u))) return false;
    for (uint32_t ofs = 0u; ofs + 4u <= max_ofs; ofs += 4u) {
      if (!GuestReadable(mem, base + ofs, 4u)) break;
      const uint32_t w = ReadBeU32(mem, base + ofs);
      if ((w & 3u) == 0u && GuestReadable(mem, w, 44u) && try_ptr_or_handle(w)) {
        out_found_ofs = tag_bits | ofs;
        return true;
      }
    }
    return false;
  };

  static std::atomic<uint32_t> cached_ofs{0u};
  const uint32_t c_ofs = cached_ofs.load(std::memory_order_acquire);
  auto resolve_real_pres = [&]() -> uint32_t { return ResolveFm3CarPresentation(mem, car_addr); };

  if (c_ofs != 0u) {
    const uint32_t tag = c_ofs & 0xC0000000u;
    const uint32_t ofs = c_ofs & 0x3FFFFFFFu;
    uint32_t base = car_addr;
    if (tag == 0x40000000u) base = resolve_real_pres();
    else if (tag == 0x80000000u) base = ReadGuestPtr(mem, car_addr + 11936u, 512u);
    const uint32_t p = base ? ReadGuestPtr(mem, base + ofs, 44u) : 0u;
    if (p && try_ptr_or_handle(p)) {
      out_found_ofs = c_ofs;
      return true;
    }
  }
  const uint32_t real_pres = resolve_real_pres();
  if (real_pres && GuestReadable(mem, real_pres + 2416u, 144u * 8u)) {
    // FM3 CCarPresentation@Presentation_Unified::SetMaterial (sub_82596280) stores
    // up to 14 CCarMaterial entries (144 bytes each) at real_pres + 2416:
    //   +32: uint8 has_primary_color, +48: float4 primary_color (BE RGBA)
    //   +64: uint8 has_secondary_color, +80: float4 secondary_color
    //   +96/+100, +104/+108, +112/+116: finish floats.
    // Slot 0 is primary body paint. Log the first few cars once for verification.
    static std::atomic<uint32_t> logged_mats{0u};
    const uint32_t log_idx = logged_mats.fetch_add(1u, std::memory_order_relaxed);
    for (uint32_t slot = 0u; slot < 8u; ++slot) {
      const uint32_t m = real_pres + 2416u + slot * 144u;
      const uint8_t has_c1 = ReadU8(mem, m + 32u);
      const float r = ReadBeF32(mem, m + 48u);
      const float g = ReadBeF32(mem, m + 52u);
      const float b = ReadBeF32(mem, m + 56u);
      const float a = ReadBeF32(mem, m + 60u);
      const uint32_t mtype = ReadBeU32(mem, m + 28u);
      if (log_idx < 8u && slot < 4u && (has_c1 != 0u || mtype != 0u)) {
        REXLOG_INFO("ForzaTech FM3 car_mat[{}]: car={:08X} slot={} type={} has1={} rgba=({:.3f},{:.3f},{:.3f},{:.3f})",
                    log_idx, car_addr, slot, mtype, unsigned(has_c1), r, g, b, a);
      }
      if (slot == 0u && has_c1 != 0u && std::isfinite(r) && std::isfinite(g) && std::isfinite(b) &&
          r >= 0.0f && r <= 1.5f && g >= 0.0f && g <= 1.5f && b >= 0.0f && b <= 1.5f) {
        const float cr = std::clamp(r, 0.0f, 1.0f);
        const float cg = std::clamp(g, 0.0f, 1.0f);
        const float cb = std::clamp(b, 0.0f, 1.0f);
        cs.paint_rgb[0] = cr;
        cs.paint_rgb[1] = cg;
        cs.paint_rgb[2] = cb;
        cs.has_paint_override = 1u;
        // FM3 CCarMaterial+28: type 1 = metallic paint, type 0 = solid/gloss.
        const uint8_t has_met = ReadU8(mem, m + 104u);
        const float met_v = has_met ? ReadBeF32(mem, m + 108u) : 0.0f;
        cs.paint_finish = (mtype == 1u || (has_met && std::isfinite(met_v) && met_v > 0.35f)) ? 1u : 0u;
        out_argb = 0xFF000000u | (uint32_t(cr * 255.0f) << 16) |
                   (uint32_t(cg * 255.0f) << 8) | uint32_t(cb * 255.0f);
        out_found_ofs = 0x40000000u | (2416u + slot * 144u);
        return true;
      }
    }
    // Also check direct CCarLiveryResource* at real_pres + 2344 + 28 (= 2372).
    const uint32_t liv_res = ReadGuestPtr(mem, real_pres + 2372u, 168u);
    if (liv_res && try_from_res(liv_res)) {
      out_found_ofs = 0x40000000u | 2372u;
      return true;
    }
  }
  if (real_pres && scan_obj(real_pres, 26708u, 0x40000000u)) {
    cached_ofs.store(out_found_ofs, std::memory_order_release);
    return true;
  }
  const uint32_t setup_ptr = ReadGuestPtr(mem, car_addr + 11936u, 512u);
  if (setup_ptr && scan_obj(setup_ptr, 2048u, 0x80000000u)) {
    cached_ofs.store(out_found_ofs, std::memory_order_release);
    return true;
  }
  if (scan_obj(car_addr, 12500u, 0x00000000u)) {
    cached_ofs.store(out_found_ofs, std::memory_order_release);
    return true;
  }
  static std::atomic<bool> logged_miss{false};
  if (!logged_miss.exchange(true, std::memory_order_relaxed)) {
    const uint32_t iface = ReadGuestPtr(mem, car_addr + 11156u, 16u);
    REXLOG_INFO("ForzaTech FM3 paint miss: car={:08X} iface={:08X}(vt={:08X}) real_pres={:08X}(vt={:08X}) setup={:08X}(vt={:08X})",
                car_addr, iface, iface ? ReadBeU32(mem, iface) : 0u,
                real_pres, real_pres ? ReadBeU32(mem, real_pres) : 0u,
                setup_ptr, setup_ptr ? ReadBeU32(mem, setup_ptr) : 0u);
  }
  return false;
}

float LoadBeF32Raw(const uint8_t* base, uint32_t addr) {
  uint32_t v = 0;
  std::memcpy(&v, base + addr + rex::memory::detail::PhysicalHostOffset(addr), 4);
  return std::bit_cast<float>(rex::byte_swap(v));
}

uint32_t LoadBeU32Raw(const uint8_t* base, uint32_t addr) {
  uint32_t v = 0;
  std::memcpy(&v, base + addr + rex::memory::detail::PhysicalHostOffset(addr), 4);
  return rex::byte_swap(v);
}

void BasisRowsToQuat(const float rx[3], const float ry[3], const float rz[3], float out_q[4]) {
  const float r00 = rx[0], r01 = ry[0], r02 = rz[0];
  const float r10 = rx[1], r11 = ry[1], r12 = rz[1];
  const float r20 = rx[2], r21 = ry[2], r22 = rz[2];
  const float trace = r00 + r11 + r22;
  if (trace > 0.0f) {
    const float s = std::sqrt(trace + 1.0f) * 2.0f;
    out_q[3] = 0.25f * s;
    out_q[0] = (r21 - r12) / s;
    out_q[1] = (r02 - r20) / s;
    out_q[2] = (r10 - r01) / s;
  } else if (r00 > r11 && r00 > r22) {
    const float s = std::sqrt(std::max(1.0f + r00 - r11 - r22, 1e-8f)) * 2.0f;
    out_q[3] = (r21 - r12) / s;
    out_q[0] = 0.25f * s;
    out_q[1] = (r01 + r10) / s;
    out_q[2] = (r02 + r20) / s;
  } else if (r11 > r22) {
    const float s = std::sqrt(std::max(1.0f + r11 - r00 - r22, 1e-8f)) * 2.0f;
    out_q[3] = (r02 - r20) / s;
    out_q[0] = (r01 + r10) / s;
    out_q[1] = 0.25f * s;
    out_q[2] = (r12 + r21) / s;
  } else {
    const float s = std::sqrt(std::max(1.0f + r22 - r00 - r11, 1e-8f)) * 2.0f;
    out_q[3] = (r10 - r01) / s;
    out_q[0] = (r02 + r20) / s;
    out_q[1] = (r12 + r21) / s;
    out_q[2] = 0.25f * s;
  }
  const float len = std::sqrt(out_q[0] * out_q[0] + out_q[1] * out_q[1] +
                              out_q[2] * out_q[2] + out_q[3] * out_q[3]);
  if (len > 1e-6f) {
    for (int i = 0; i < 4; ++i) out_q[i] /= len;
  } else {
    out_q[0] = out_q[1] = out_q[2] = 0.0f;
    out_q[3] = 1.0f;
  }
}

bool IsValidGuestViewMatrix(const float v_guest[16], const double eye[3]) {
  for (int i = 0; i < 16; ++i) {
    if (!std::isfinite(v_guest[i])) return false;
  }
  for (int i = 0; i < 3; ++i) {
    if (!std::isfinite(eye[i])) return false;
  }
  const double r2 = double(v_guest[0]) * v_guest[0] + double(v_guest[4]) * v_guest[4] +
                    double(v_guest[8]) * v_guest[8];
  const double u2 = double(v_guest[1]) * v_guest[1] + double(v_guest[5]) * v_guest[5] +
                    double(v_guest[9]) * v_guest[9];
  const double f2 = double(v_guest[2]) * v_guest[2] + double(v_guest[6]) * v_guest[6] +
                    double(v_guest[10]) * v_guest[10];
  if (r2 < 0.25 || r2 > 4.0 || u2 < 0.25 || u2 > 4.0 || f2 < 0.25 || f2 > 4.0) return false;
  const double e2 = eye[0] * eye[0] + eye[1] * eye[1] + eye[2] * eye[2];
  return e2 > 0.01 && e2 < 1.0e11;
}

void BuildVulkanVpFromGuestView(const float v_guest[16], float fov_rad, float aspect,
                                double near_plane, double far_plane, bool negate_world_z,
                                double out_vp[16], double out_eye[3], float& out_proj00,
                                float& out_proj11) {
  // Guest row-vector world-to-camera matrix (columns = right, up, fwd).
  const double zs = negate_world_z ? -1.0 : 1.0;
  const double rx = v_guest[0], ry = v_guest[4], rz = v_guest[8] * zs, rt = v_guest[12];
  const double ux = v_guest[1], uy = v_guest[5], uz = v_guest[9] * zs, ut = v_guest[13];
  const double fx = v_guest[2], fy = v_guest[6], fz = v_guest[10] * zs, ft = v_guest[14];
  out_eye[0] = -(rt * rx + ut * ux + ft * fx);
  out_eye[1] = -(rt * ry + ut * uy + ft * fy);
  out_eye[2] = -(rt * rz + ut * uz + ft * fz);

  double view[16]{};
  view[0] = rx;
  view[4] = ry;
  view[8] = rz;
  view[12] = rt;
  view[1] = ux;
  view[5] = uy;
  view[9] = uz;
  view[13] = ut;
  view[2] = -fx;
  view[6] = -fy;
  view[10] = -fz;
  view[14] = -ft;
  view[15] = 1.0;

  constexpr double kMaxFov = 170.0 * 3.14159265358979323846 / 180.0;
  const double scale = REXCVAR_GET(cobalt_fov_scale);
  double eff_fov = double(fov_rad);
  if (!(eff_fov > 0.05 && eff_fov < 3.05)) eff_fov = 60.0 * 3.14159265358979323846 / 180.0;
  if (scale != 1.0) eff_fov = std::min(eff_fov * scale, std::max(eff_fov, kMaxFov));
  const double f = 1.0 / std::tan(eff_fov * 0.5);
  const double safe_aspect = std::max(double(aspect), 0.25);
  const double zn = std::clamp(near_plane, 0.05, 5.0);
  const double zf = std::clamp(far_plane, 500.0, 50000.0);
  double proj[16]{};
  proj[0] = f / safe_aspect;
  proj[5] = -f;
  // Match Xbox 360 D3D9 half-pixel center (-0.5 guest px at 1280x720).
  proj[8] = 1.0 / 1280.0;
  proj[9] = 1.0 / 720.0;
  proj[10] = zn / (zf - zn);
  proj[11] = -1.0;
  proj[14] = (zf * zn) / (zf - zn);
  out_proj00 = float(proj[0]);
  out_proj11 = float(proj[5]);

  for (int c = 0; c < 4; ++c) {
    for (int r = 0; r < 4; ++r) {
      out_vp[c * 4 + r] = proj[0 * 4 + r] * view[c * 4 + 0] + proj[1 * 4 + r] * view[c * 4 + 1] +
                          proj[2 * 4 + r] * view[c * 4 + 2] + proj[3 * 4 + r] * view[c * 4 + 3];
    }
  }
}

#if defined(COBALT_SHIFT_HAS_FORZATECH_RENDER) && COBALT_SHIFT_HAS_FORZATECH_RENDER

struct RenderApi {
#if defined(_WIN32)
  HMODULE handle = nullptr;
#else
  void* handle = nullptr;
#endif
  decltype(&shift_render_create) create = nullptr;
  decltype(&shift_render_destroy) destroy = nullptr;
  decltype(&shift_render_mount_content) mount_content = nullptr;
  decltype(&shift_render_set_world) set_world = nullptr;
  decltype(&shift_render_prewarm) prewarm = nullptr;
  decltype(&shift_render_prewarm_ex) prewarm_ex = nullptr;
  decltype(&shift_render_has_car_asset) has_car_asset = nullptr;
  decltype(&shift_render_prewarm_car) prewarm_car = nullptr;
  decltype(&shift_render_prime_spawn) prime_spawn = nullptr;
  decltype(&shift_render_reset_auto_exposure) reset_auto_exposure = nullptr;
  decltype(&shift_render_get_title_caps) get_title_caps = nullptr;
  decltype(&shift_render_set_car_livery_rgba) set_car_livery_rgba = nullptr;
  decltype(&shift_render_set_car_livery_blocks) set_car_livery_blocks = nullptr;
  decltype(&shift_render_compose_car_livery) compose_car_livery = nullptr;
  decltype(&shift_render_clear_car_livery) clear_car_livery = nullptr;
  decltype(&shift_render_set_car_digital_gauge_rgba) set_car_digital_gauge_rgba = nullptr;
  decltype(&shift_render_set_car_digital_gauge_blocks) set_car_digital_gauge_blocks = nullptr;
  decltype(&shift_render_clear_car_digital_gauge) clear_car_digital_gauge = nullptr;
  decltype(&shift_render_set_car_damage) set_car_damage = nullptr;
  decltype(&shift_render_set_car_damage_ex) set_car_damage_ex = nullptr;
  decltype(&shift_render_trigger_collision_vfx) trigger_collision_vfx = nullptr;
  decltype(&shift_render_trigger_collision_vfx_ex) trigger_collision_vfx_ex = nullptr;
  decltype(&shift_render_trigger_world_vfx) trigger_world_vfx = nullptr;
  decltype(&shift_render_record_frame) record_frame = nullptr;
  decltype(&shift_render_record_hud_overlay) record_hud_overlay = nullptr;
  decltype(&shift_render_submit_ui4_stream) submit_ui4_stream = nullptr;
  decltype(&shift_render_set_quality) set_quality = nullptr;
  decltype(&shift_render_set_graphics) set_graphics = nullptr;
  decltype(&shift_render_trim_caches) trim_caches = nullptr;
  decltype(&shift_render_get_debug_stats) get_debug_stats = nullptr;
  decltype(&shift_render_dump_frame_manifest) dump_frame_manifest = nullptr;
  decltype(&shift_render_get_parity_summary) get_parity_summary = nullptr;
  decltype(&shift_render_set_session_recording) set_session_recording = nullptr;
  decltype(&shift_render_drain_missing_events) drain_missing_events = nullptr;
  decltype(&shift_fmv_open_file) fmv_open_file = nullptr;
  decltype(&shift_fmv_open_vfs) fmv_open_vfs = nullptr;
  decltype(&shift_fmv_close) fmv_close = nullptr;
  decltype(&shift_fmv_update) fmv_update = nullptr;
  decltype(&shift_fmv_read_audio_stereo) fmv_read_audio_stereo = nullptr;
  decltype(&shift_fmv_record_frame) fmv_record_frame = nullptr;

  bool Load() {
    if (handle) return true;
    std::vector<std::filesystem::path> candidates;
    const std::string override_path = REXCVAR_GET(cobalt_native_renderer_dll);
    if (!override_path.empty()) candidates.emplace_back(override_path);
#if defined(_WIN32)
    wchar_t exe_buf[MAX_PATH]{};
    if (GetModuleFileNameW(nullptr, exe_buf, MAX_PATH) > 0) {
      candidates.push_back(std::filesystem::path(exe_buf).parent_path() / "shift_forzatech_render.dll");
    }
    if (const char* env = std::getenv("COBALT_SHIFT_FORZATECH_RENDER_DLL"); env && *env) {
      candidates.emplace_back(env);
    }
#if defined(COBALT_SHIFT_FORZATECH_RENDER_DEFAULT_DLL)
    candidates.emplace_back(COBALT_SHIFT_FORZATECH_RENDER_DEFAULT_DLL);
#endif
#else
    if (const char* env = std::getenv("COBALT_SHIFT_FORZATECH_RENDER_DLL"); env && *env) {
      candidates.emplace_back(env);
    }
    candidates.emplace_back("libshift_forzatech_render.so");
#endif
    for (const auto& path : candidates) {
      std::error_code ec;
      if (path.is_absolute() && !std::filesystem::exists(path, ec)) continue;
#if defined(_WIN32)
      handle = LoadLibraryW(path.c_str());
#else
      handle = dlopen(path.c_str(), RTLD_NOW | RTLD_LOCAL);
      if (!handle) {
        const char* err = dlerror();
        REXLOG_WARN("ForzaTech native renderer dlopen('{}') failed: {}", path.string(),
                    err ? err : "unknown");
      }
#endif
      if (handle) {
        REXLOG_INFO("ForzaTech native renderer loaded: {}", path.string());
        break;
      }
    }
    if (!handle) {
      REXLOG_WARN("ForzaTech native renderer DLL not found (tried {} candidates)", candidates.size());
      return false;
    }
    auto sym = [this](const char* name) -> void* {
#if defined(_WIN32)
      return reinterpret_cast<void*>(GetProcAddress(handle, name));
#else
      return dlsym(handle, name);
#endif
    };
    create = reinterpret_cast<decltype(create)>(sym("shift_render_create"));
    destroy = reinterpret_cast<decltype(destroy)>(sym("shift_render_destroy"));
    mount_content = reinterpret_cast<decltype(mount_content)>(sym("shift_render_mount_content"));
    set_world = reinterpret_cast<decltype(set_world)>(sym("shift_render_set_world"));
    prewarm = reinterpret_cast<decltype(prewarm)>(sym("shift_render_prewarm"));
    prewarm_ex = reinterpret_cast<decltype(prewarm_ex)>(sym("shift_render_prewarm_ex"));
    has_car_asset = reinterpret_cast<decltype(has_car_asset)>(sym("shift_render_has_car_asset"));
    prewarm_car = reinterpret_cast<decltype(prewarm_car)>(sym("shift_render_prewarm_car"));
    prime_spawn = reinterpret_cast<decltype(prime_spawn)>(sym("shift_render_prime_spawn"));
    reset_auto_exposure =
        reinterpret_cast<decltype(reset_auto_exposure)>(sym("shift_render_reset_auto_exposure"));
    get_title_caps =
        reinterpret_cast<decltype(get_title_caps)>(sym("shift_render_get_title_caps"));
    set_car_livery_rgba =
        reinterpret_cast<decltype(set_car_livery_rgba)>(sym("shift_render_set_car_livery_rgba"));
    set_car_livery_blocks = reinterpret_cast<decltype(set_car_livery_blocks)>(
        sym("shift_render_set_car_livery_blocks"));
    compose_car_livery =
        reinterpret_cast<decltype(compose_car_livery)>(sym("shift_render_compose_car_livery"));
    clear_car_livery =
        reinterpret_cast<decltype(clear_car_livery)>(sym("shift_render_clear_car_livery"));
    set_car_digital_gauge_rgba = reinterpret_cast<decltype(set_car_digital_gauge_rgba)>(
        sym("shift_render_set_car_digital_gauge_rgba"));
    set_car_digital_gauge_blocks = reinterpret_cast<decltype(set_car_digital_gauge_blocks)>(
        sym("shift_render_set_car_digital_gauge_blocks"));
    clear_car_digital_gauge = reinterpret_cast<decltype(clear_car_digital_gauge)>(
        sym("shift_render_clear_car_digital_gauge"));
    set_car_damage = reinterpret_cast<decltype(set_car_damage)>(sym("shift_render_set_car_damage"));
    set_car_damage_ex =
        reinterpret_cast<decltype(set_car_damage_ex)>(sym("shift_render_set_car_damage_ex"));
    trigger_collision_vfx = reinterpret_cast<decltype(trigger_collision_vfx)>(
        sym("shift_render_trigger_collision_vfx"));
    trigger_collision_vfx_ex = reinterpret_cast<decltype(trigger_collision_vfx_ex)>(
        sym("shift_render_trigger_collision_vfx_ex"));
    trigger_world_vfx =
        reinterpret_cast<decltype(trigger_world_vfx)>(sym("shift_render_trigger_world_vfx"));
    record_frame = reinterpret_cast<decltype(record_frame)>(sym("shift_render_record_frame"));
    record_hud_overlay =
        reinterpret_cast<decltype(record_hud_overlay)>(sym("shift_render_record_hud_overlay"));
    submit_ui4_stream =
        reinterpret_cast<decltype(submit_ui4_stream)>(sym("shift_render_submit_ui4_stream"));
    set_quality = reinterpret_cast<decltype(set_quality)>(sym("shift_render_set_quality"));
    set_graphics = reinterpret_cast<decltype(set_graphics)>(sym("shift_render_set_graphics"));
    trim_caches = reinterpret_cast<decltype(trim_caches)>(sym("shift_render_trim_caches"));
    get_debug_stats =
        reinterpret_cast<decltype(get_debug_stats)>(sym("shift_render_get_debug_stats"));
    dump_frame_manifest =
        reinterpret_cast<decltype(dump_frame_manifest)>(sym("shift_render_dump_frame_manifest"));
    get_parity_summary =
        reinterpret_cast<decltype(get_parity_summary)>(sym("shift_render_get_parity_summary"));
    set_session_recording = reinterpret_cast<decltype(set_session_recording)>(
        sym("shift_render_set_session_recording"));
    drain_missing_events = reinterpret_cast<decltype(drain_missing_events)>(
        sym("shift_render_drain_missing_events"));
    fmv_open_file = reinterpret_cast<decltype(fmv_open_file)>(sym("shift_fmv_open_file"));
    fmv_open_vfs = reinterpret_cast<decltype(fmv_open_vfs)>(sym("shift_fmv_open_vfs"));
    fmv_close = reinterpret_cast<decltype(fmv_close)>(sym("shift_fmv_close"));
    fmv_update = reinterpret_cast<decltype(fmv_update)>(sym("shift_fmv_update"));
    fmv_read_audio_stereo =
        reinterpret_cast<decltype(fmv_read_audio_stereo)>(sym("shift_fmv_read_audio_stereo"));
    fmv_record_frame = reinterpret_cast<decltype(fmv_record_frame)>(sym("shift_fmv_record_frame"));
    return create && destroy && mount_content && record_frame;
  }

  void Unload() {
    if (!handle) return;
#if defined(_WIN32)
    FreeLibrary(handle);
#else
    dlclose(handle);
#endif
    handle = nullptr;
  }
};

struct VkColorTarget {
  VkImage image = VK_NULL_HANDLE;
  VkDeviceMemory memory = VK_NULL_HANDLE;
  VkImageView view = VK_NULL_HANDLE;
  VkFormat format = VK_FORMAT_A2B10G10R10_UNORM_PACK32;
  uint32_t width = 0;
  uint32_t height = 0;
};

ShiftNativeGraphicsDesc BuildNativeGraphicsDesc() {
  ShiftNativeGraphicsDesc d{};
  d.struct_size = sizeof(ShiftNativeGraphicsDesc);
  const uint8_t q = uint8_t(REXCVAR_GET(cobalt_native_renderer_quality));
  d.quality_preset = q;
  d.apply_overrides = (q == SHIFT_RENDER_QUALITY_CUSTOM) ? 1u : 0u;
  d.msaa = uint8_t(REXCVAR_GET(cobalt_native_renderer_msaa));
  d.shadow_cascades = uint8_t(REXCVAR_GET(cobalt_native_renderer_shadow_cascades));
  d.shadow_size = REXCVAR_GET(cobalt_native_renderer_shadow_size);
  d.anisotropy = float(REXCVAR_GET(cobalt_native_anisotropy));
  d.mip_bias = float(REXCVAR_GET(cobalt_native_mip_bias));
  d.texture_cap = uint8_t(REXCVAR_GET(cobalt_native_texture_cap));
  d.ssao = uint8_t(REXCVAR_GET(cobalt_native_ssao));
  d.contact_shadows = REXCVAR_GET(cobalt_native_contact_shadows) ? 1u : 0u;
  d.ssr = uint8_t(REXCVAR_GET(cobalt_native_ssr));
  d.volumetric_fog = uint8_t(REXCVAR_GET(cobalt_native_volumetric_fog));
  d.shadow_pcss = REXCVAR_GET(cobalt_native_shadow_pcss) ? 1u : 0u;
  d.shadow_distance = uint8_t(REXCVAR_GET(cobalt_native_shadow_distance));
  d.velocity_blur = uint8_t(REXCVAR_GET(cobalt_native_velocity_blur));
  d.vrs = REXCVAR_GET(cobalt_native_vrs) ? 1u : 0u;
  d.tonemapper = uint8_t(REXCVAR_GET(cobalt_native_tonemapper));
  d.car_detail = REXCVAR_GET(cobalt_native_car_detail) ? 1u : 0u;
  d.hex_tiling = REXCVAR_GET(cobalt_native_hex_tiling) ? 1u : 0u;
  d.model_lod = uint8_t(REXCVAR_GET(cobalt_native_model_lod));
  d.draw_distance = uint8_t(REXCVAR_GET(cobalt_native_draw_distance));
  d.max_lod = REXCVAR_GET(cobalt_native_max_lod) ? 1u : 0u;
  d.rt_mode = uint8_t(REXCVAR_GET(cobalt_native_renderer_rt));
  d.rt_bounces = uint8_t(REXCVAR_GET(cobalt_native_rt_bounces));
  d.rt_spp = uint8_t(REXCVAR_GET(cobalt_native_rt_spp));
  d.rt_denoise = REXCVAR_GET(cobalt_native_rt_denoise) ? 1u : 0u;
  if (IsParityStrictRetailEnabled()) {
    ApplyStrictRetailGraphics(d);
  }
  return d;
}

uint8_t MapFm3GameplayPhase(bool is_showroom, uint32_t game_mode) {
  if (is_showroom) return uint8_t(SHIFT_GAMEPLAY_PHASE_SHOWROOM);
  if (game_mode == 2u) return uint8_t(SHIFT_GAMEPLAY_PHASE_PRERACE_GRID);
  if (game_mode == 0u) return uint8_t(SHIFT_GAMEPLAY_PHASE_RACING);
  if (game_mode == 4u) return uint8_t(SHIFT_GAMEPLAY_PHASE_CUTSCENE);
  return uint8_t(SHIFT_GAMEPLAY_PHASE_FREEROAM);
}

struct SceneSnapshot {
  static constexpr uint32_t kMaxCars = 16u;
  uint64_t seq = 0;
  bool valid_3d = false;
  bool pure_driving_stage4 = false;
  bool is_paused = false;
  bool is_showroom = false;
  bool is_rewinding = false;
  bool player_finished = false;
  bool race_started = true;
  uint32_t track_id = 0;
  uint32_t game_mode = 0;
  uint32_t camera_mode = 0;
  uint32_t frame_flags = 0;
  float fov_y = 1.0472f;
  float near_plane = 0.25f;
  float far_plane = 20000.0f;
  float proj00 = 1.0f;
  float proj11 = -1.7778f;
  float time_of_day_sec = 45000.0f;
  float real_time_sec = 0.0f;
  float dt_sec = 1.0f / 60.0f;
  float race_time_s = 0.0f;
  double view_proj_d[16]{};
  double eye_d[3]{};
  bool rearview_mirror_enabled = false;
  float mirror_vp[16]{};
  float mirror_eye[3]{};
  uint32_t car_count = 0;
  ShiftCarState cars[kMaxCars]{};
  fm3_car_c4::Fm3GuestTextureDesc liveries[kMaxCars]{};
  fm3_car_c4::Fm3CarDamageSnapshot car_damages[kMaxCars]{};
  fm3_car_c4::Fm3GuestTextureDesc player_digital_gauge{};
  ShiftDrivingHudState hud{};
  ShiftCircuitHudExt circuit_hud_ext{};
  ShiftMinimapBlip hud_blips[kMaxCars]{};
  ShiftHudLeaderboardRow hud_leaderboard[kMaxCars]{};
  uint32_t hud_leaderboard_count = 0u;
  ShiftAuthLightingState auth_lighting{};
  float auth_c222_sky_scale[4]{};
  float auth_c223_road_spec[4]{};
  float auth_c247_dark_color[4]{};
  float auth_track_lightmap_params[4]{};
  float auth_sh_l1_r[4]{};
  float auth_sh_l1_g[4]{};
  float auth_sh_l1_b[4]{};
  bool auth_has_extended = false;
  bool auth_has_sh_l1 = false;
  std::vector<uint32_t> hidden_world_oids;
  uint64_t hidden_world_oids_hash = 0u;
  std::vector<ShiftSmashableBodyState> smashable_bodies;
  bool guest_smashables_authoritative = false;
  uint32_t pvs_total_instances = 0u;
  uint32_t pvs_visible_instances = 0u;
  uint32_t pvs_disturbed_coll_objs = 0u;
  std::array<int32_t, fm3_world_oids::kTrackMaxActivePvsZones> pvs_active_zones{-1, -1, -1,
                                                                                 -1, -1, -1};
  std::vector<ShiftCrowdSpectatorState> crowd_spectators;
  uint64_t crowd_layout_hash = 0u;
  std::vector<ShiftAnimatedObjectState> animated_objects;
  std::vector<ShiftAnimBone32> anim_bones;
  std::vector<ShiftParticleEmitterState> particle_emitters;
  std::vector<ShiftParticleState> particles;
  uint64_t particle_layout_hash = 0u;
  std::vector<ShiftSkidQuadState> skid_quads;
  uint64_t skid_layout_hash = 0u;
  std::vector<ShiftDrivingLineVertex> driving_line_vertices;
  std::string track_name;
  std::string ribbon_name;
  std::string world_spec;
  uint64_t track_gen = 0;
};

struct RecordPayload {
  class BridgeState* self = nullptr;
  VkColorTarget target{};
  VkColorTarget hud_target{};
  SceneSnapshot snap{};
  bool is_fmv = false;
  bool want_motion = false;
  bool camera_cut = false;
  bool exposure_reset = false;
  bool draw_native_hud = false;
  bool separate_hud_overlay = false;
  bool hud_only_diff = false;
  uint64_t ui4_frame_seq = 0u;
  bool ui4_lockstep_exact = false;
  float jitter_x = 0.0f;
  float jitter_y = 0.0f;
};

class BridgeState {
 public:
  void Install(rex::system::IGraphicsSystem* gs, const MountConfig& mount) {
    std::lock_guard<std::mutex> lock(lifecycle_mutex_);
    graphics_system_ = gs;
    mount_ = mount;
    rex::kernel::xboxkrnl::SetGuestFileOpenObserver(&OnGuestFileOpened);
    if (!gs) return;
    rex::system::NativeSceneBridge bridge{};
    bridge.user = this;
    bridge.on_device_ready = &OnDeviceReadyThunk;
    bridge.on_device_shutdown = &OnDeviceShutdownThunk;
    bridge.on_prepare_swap = &OnPrepareSwapThunk;
    bridge.on_finish_swap = &OnFinishSwapThunk;
    gs->SetNativeSceneBridge(&bridge);
    rex::ui::RegisterDebugOverlaySection("shift_native", [this] { DrawDebugOverlaySection(); });
  }

  void Uninstall(rex::system::IGraphicsSystem* gs) {
    rex::ui::UnregisterDebugOverlaySection("shift_native");
    std::lock_guard<std::mutex> lock(lifecycle_mutex_);
    shutting_down_.store(true, std::memory_order_release);
    CloseNativeFmv();
    rex::kernel::xboxkrnl::SetGuestFileOpenObserver(nullptr);
    g_coherent_pose_ring.Reset();
    g_coherent_sim_step_seq.store(0u, std::memory_order_release);
    SetBypassState(false, false);
    SyncDynamicReadbackExemptions(/*need_readback=*/true);
    if (gs) gs->SetNativeSceneBridge(nullptr);
    OnDeviceShutdown();
    graphics_system_ = nullptr;
  }

  void ObserveVdSwap(uint64_t seq) {
    g_vdswap_seq.store(seq, std::memory_order_release);
    auto& ui4_bridge = cobalt::native_renderer::ui4_bridge::Ui4PassiveBridge::Instance();
    if (ui4_bridge.IsCaptureEnabled()) {
      const uint32_t fi = static_cast<uint32_t>(seq);
      const auto stream = ui4_bridge.recorder().BuildCommandStream(/*projection_mode=*/0u);
      // Always publish (including empty frames) keyed by exact VdSwap frame_index so lockstep
      // compare=4/5 selects dt == 0 streams and clears cleanly on UI-off transitions.
      ui4_stream_latch_.Publish(stream);
      ui4_bridge.FlushFrameDump(fi, /*projection_mode=*/0u);
      ui4_bridge.recorder().ResetFrame(fi + 1u, 1280u, 720u);
      if ((seq % 300u) == 0u) {
        const auto ls = ui4_stream_latch_.Stats();
        const auto rd = ui4_bridge.recorder().diagnostics();
        REXLOG_INFO("[ui4-elide] frame={} ready={} elide={} elided={} submitted={} "
                    "clear_depth={} z_draws={} "
                    "latch(pub={},exact={},older={},future_rej={},miss={},latest={})",
                    seq, ui4_bridge.IsNativeExecutorReady() ? 1 : 0,
                    ui4_bridge.IsNativeElideEnabled() ? 1 : 0,
                    ui4_bridge.xenos_ui4_draws_elided(),
                    ui4_bridge.xenos_ui4_draws_submitted(),
                    rd.clear_depth_cmds, rd.z_enable_draws,
                    ls.published, ls.exact_hits, ls.older_fallbacks,
                    ls.future_rejected, ls.misses, ls.latest_fallbacks);
      }
    }
    const bool want_native = (REXCVAR_GET(cobalt_native_renderer) == "native");
    const uint32_t cap_st = dual_cap_state_.load(std::memory_order_acquire);
    const bool parity_force = ShouldForceLockstepForParity(seq);
    const uint32_t compare_mode =
        (cap_st != 0u || parity_force)
            ? 3u
            : (want_native ? REXCVAR_GET(cobalt_native_renderer_compare) : 0u);
    SceneSnapshot snap{};
    snap.seq = seq;
    CaptureGuestScene(snap);

    {
      const size_t slot = size_t(seq % kRingSize);
      std::lock_guard<std::mutex> rl(ring_mutex_);
      ring_[slot] = snap;
      latest_ring_seq_.store(seq, std::memory_order_release);
    }

    const bool already_lockstep =
        (compare_mode == 1u || compare_mode == 2u || compare_mode == 3u || compare_mode == 5u);
    OnVdSwapParity(seq, snap.valid_3d, already_lockstep);

    if (!want_native && cap_st == 0u && !parity_force) {
      SetBypassState(false, false);
      SyncDynamicReadbackExemptions(/*need_readback=*/true);
      return;
    }
    const bool ready = g_renderer_ready.load(std::memory_order_acquire);
    const bool want_present = snap.valid_3d && ready;
    const bool can_bypass =
        (compare_mode == 0u || compare_mode == 4u) && want_present && cap_st == 0u && !parity_force;
    bool full_stage4 = false;
    {
      std::lock_guard<std::mutex> sl(stage4_mutex_);
      full_stage4 = stage4_policy_.StepVdSwap(
          can_bypass, compare_mode, REXCVAR_GET(cobalt_native_renderer_bypass_stage),
          snap.pure_driving_stage4);
    }
    SetBypassState(can_bypass, full_stage4);
    if (snap.track_gen != readback_track_gen_) {
      readback_track_gen_ = snap.track_gen;
      frames_since_track_load_ = 0u;
    } else if (snap.valid_3d && !snap.is_showroom) {
      if (frames_since_track_load_ < 1000000u) ++frames_since_track_load_;
    } else {
      frames_since_track_load_ = 0u;
    }
    // Verified FM3 sub_821E9B50 (camera.race_handoff): cam_mode == 2 is Cockpit view
    // (0=ChaseNear, 1=ChaseFar, 2=Cockpit, 3=Hood, 4=Bumper).
    const bool need_readback = fm3_c8_promotion::ShouldEnableFm3ReadbackExemptions(
        full_stage4, snap.camera_mode == 2u, frames_since_track_load_);
    SyncDynamicReadbackExemptions(need_readback);
  }

  void SyncDynamicReadbackExemptions(bool need_readback) {
    if (readback_exemptions_enabled_ == need_readback) return;
    readback_exemptions_enabled_ = need_readback;
    if (need_readback) {
      rex::cvar::SetFlagByName("fh1_readback_resolve_sizes",
                               fm3_c8_promotion::kDefaultReadbackResolveSizes);
      rex::cvar::SetFlagByName("fh1_readback_enclosing_sizes",
                               fm3_c8_promotion::kDefaultReadbackEnclosingSizes);
    } else {
      rex::cvar::SetFlagByName("fh1_readback_resolve_sizes", "");
      rex::cvar::SetFlagByName("fh1_readback_enclosing_sizes", "");
    }
  }

  void TriggerCollisionVfx(const double pos[3], const float normal[3], const float vel[3],
                           float rel_speed_mps, bool should_spark, bool glass_shatter) {
    std::lock_guard<std::mutex> cl(ctx_mutex_);
    if (ctx_ && api_.trigger_collision_vfx) {
      api_.trigger_collision_vfx(ctx_, pos, normal, vel, rel_speed_mps, should_spark ? 1u : 0u,
                                 glass_shatter ? 1u : 0u);
    }
  }

  void TriggerCollisionVfxEx(const double pos[3], const float normal[3], const float vel[3],
                             float rel_speed_mps, int32_t surface_index, bool is_scrape,
                             bool glass_shatter) {
    std::lock_guard<std::mutex> cl(ctx_mutex_);
    if (!ctx_) return;
    if (api_.trigger_collision_vfx_ex) {
      api_.trigger_collision_vfx_ex(ctx_, pos, normal, vel, rel_speed_mps, surface_index,
                                    is_scrape ? 1u : 0u, glass_shatter ? 1u : 0u);
    } else if (api_.trigger_collision_vfx) {
      api_.trigger_collision_vfx(ctx_, pos, normal, vel, rel_speed_mps, is_scrape ? 1u : 0u,
                                 glass_shatter ? 1u : 0u);
    }
  }

  bool SetCarLiveryBlocks(uint64_t stable_id, const uint8_t* data, size_t data_bytes,
                          uint32_t width, uint32_t height, uint32_t format) {
    std::lock_guard<std::mutex> cl(ctx_mutex_);
    if (!ctx_ || !api_.set_car_livery_blocks || !data || data_bytes == 0u) return false;
    char err[256]{};
    return api_.set_car_livery_blocks(ctx_, stable_id, data, data_bytes, width, height, format, err,
                                      sizeof(err)) == 0;
  }

  bool SetCarDigitalGaugeRgba(uint64_t stable_id, const uint8_t* rgba, uint32_t width,
                              uint32_t height) {
    std::lock_guard<std::mutex> cl(ctx_mutex_);
    if (!ctx_ || !api_.set_car_digital_gauge_rgba || !rgba) return false;
    char err[256]{};
    return api_.set_car_digital_gauge_rgba(ctx_, stable_id, rgba, width, height, err,
                                           sizeof(err)) == 0;
  }

  bool SetCarDigitalGaugeBlocks(uint64_t stable_id, const uint8_t* data, size_t data_bytes,
                                uint32_t width, uint32_t height, uint32_t format) {
    std::lock_guard<std::mutex> cl(ctx_mutex_);
    if (!ctx_ || !api_.set_car_digital_gauge_blocks || !data || data_bytes == 0u) return false;
    char err[256]{};
    return api_.set_car_digital_gauge_blocks(ctx_, stable_id, data, data_bytes, width, height,
                                             format, err, sizeof(err)) == 0;
  }

  void ClearCarDigitalGauge(uint64_t stable_id) {
    std::lock_guard<std::mutex> cl(ctx_mutex_);
    if (ctx_ && api_.clear_car_digital_gauge) {
      api_.clear_car_digital_gauge(ctx_, stable_id);
    }
  }

  void SetCarDamageEx(uint64_t stable_id, float body_dirt, float tyre_dirt, float overall_damage,
                      uint32_t detached_mask, uint32_t glass_broken_mask,
                      const float glass_damage[5]) {
    std::lock_guard<std::mutex> cl(ctx_mutex_);
    if (!ctx_) return;
    if (api_.set_car_damage_ex) {
      ShiftCarDamageDesc desc{};
      desc.body_dirt = body_dirt;
      desc.tyre_dirt = tyre_dirt;
      desc.overall_damage = overall_damage;
      desc.detached_mask = detached_mask;
      desc.glass_broken_mask = glass_broken_mask;
      if (glass_damage) {
        for (int i = 0; i < 5; ++i) desc.glass_damage[i] = glass_damage[i];
      }
      api_.set_car_damage_ex(ctx_, stable_id, &desc);
    } else if (api_.set_car_damage) {
      api_.set_car_damage(ctx_, stable_id, body_dirt, tyre_dirt, overall_damage, detached_mask);
    }
  }

  void ResetAutoExposure() {
    std::lock_guard<std::mutex> cl(ctx_mutex_);
    if (ctx_ && api_.reset_auto_exposure) {
      api_.reset_auto_exposure(ctx_);
    }
  }

  bool BeginDualCapture(std::string* reason_out) {
    if (!have_device_) {
      if (reason_out) *reason_out = "Vulkan device not initialized";
      return false;
    }
    if (IsNativeFmvActive()) {
      if (reason_out) *reason_out = "Cannot capture during video playback";
      return false;
    }
    if (g_map_view_active.load(std::memory_order_acquire)) {
      if (reason_out) *reason_out = "Close map before capturing";
      return false;
    }
    uint32_t expected = 0u;
    if (!dual_cap_state_.compare_exchange_strong(expected, 1u, std::memory_order_acq_rel)) {
      if (reason_out) *reason_out = "Dual capture already in progress";
      return false;
    }
    if (!init_started_.load(std::memory_order_acquire)) {
      StartInitAsync();
    }
    {
      std::lock_guard<std::mutex> dlk(dual_cap_mutex_);
      dual_cap_prior_renderer_ = REXCVAR_GET(cobalt_native_renderer);
      dual_cap_meta_ = {};
    }
    dual_cap_warmup_left_ = 3u;
    dual_cap_target_seq_.store(0u, std::memory_order_release);
    return true;
  }

  bool WaitForDualCaptureReady(DualCaptureMeta& out_meta, uint32_t timeout_ms) {
    std::unique_lock<std::mutex> lk(dual_cap_mutex_);
    const bool ok = dual_cap_cv_.wait_for(lk, std::chrono::milliseconds(timeout_ms), [this] {
      const uint32_t st = dual_cap_state_.load(std::memory_order_acquire);
      return st == 3u || st == 0u;
    });
    if (ok && dual_cap_state_.load(std::memory_order_acquire) == 3u && dual_cap_meta_.valid) {
      out_meta = dual_cap_meta_;
      return true;
    }
    return false;
  }

  void EndDualCapture() {
    dual_cap_state_.store(0u, std::memory_order_release);
    dual_cap_cv_.notify_all();
  }

  bool IsDualCaptureActive() const {
    return dual_cap_state_.load(std::memory_order_acquire) != 0u;
  }

  void SetSessionRecordingEnabled(bool enabled) {
    session_recording_enabled_.store(enabled, std::memory_order_release);
    std::lock_guard<std::mutex> cl(ctx_mutex_);
    if (ctx_ && api_.set_session_recording) {
      api_.set_session_recording(ctx_, enabled ? 1u : 0u);
    }
  }

  uint32_t DrainSessionMissingEvents(std::vector<SessionMissingEvent>& out, uint32_t max_events) {
    out.clear();
    if (max_events == 0u) return 0u;
    std::lock_guard<std::mutex> cl(ctx_mutex_);
    if (!ctx_ || !api_.drain_missing_events) return 0u;
    std::vector<ShiftMissingEvent> tmp(max_events);
    const uint32_t n = api_.drain_missing_events(ctx_, tmp.data(), max_events);
    out.reserve(n);
    for (uint32_t i = 0u; i < n; ++i) {
      SessionMissingEvent ev{};
      ev.category = tmp[i].category;
      ev.count = tmp[i].count;
      ev.first_frame = tmp[i].first_frame;
      ev.last_frame = tmp[i].last_frame;
      ev.car_id = tmp[i].car_id;
      std::memcpy(ev.world_pos, tmp[i].world_pos, sizeof(ev.world_pos));
      std::memcpy(ev.key, tmp[i].key, sizeof(ev.key));
      std::memcpy(ev.detail, tmp[i].detail, sizeof(ev.detail));
      ev.key[sizeof(ev.key) - 1u] = '\0';
      ev.detail[sizeof(ev.detail) - 1u] = '\0';
      out.push_back(ev);
    }
    return n;
  }

  bool DumpCurrentFrameManifest(const std::filesystem::path& out_dir, bool include_depth,
                                std::string* err_out) {
    std::lock_guard<std::mutex> cl(ctx_mutex_);
    if (!ctx_ || !api_.dump_frame_manifest) {
      if (err_out) *err_out = "shift_render_dump_frame_manifest unavailable";
      return false;
    }
    std::error_code ec;
    std::filesystem::create_directories(out_dir, ec);
    const uint32_t flags =
        SHIFT_PARITY_DUMP_MANIFEST | (include_depth ? SHIFT_PARITY_DUMP_DEPTH : 0u);
    char err[256]{};
    const int32_t rc = api_.dump_frame_manifest(ctx_, out_dir.string().c_str(), flags, err,
                                                sizeof(err));
    if (rc != 0 && err_out) *err_out = err;
    return rc == 0;
  }

  void GetBookmarkContextSnapshot(BookmarkContextSnapshot& out) {
    out = {};
    NativeRenderUiSnapshot ui{};
    GetUiSnapshot(ui);
    out.upload_queue = ui.upload_queue;
    out.car_procedural_fallbacks = ui.car_procedural_fallbacks;
    out.tod_hours = ui.tod_hours;
    out.gpu_frame_ms = ui.gpu_frame_ms;
    out.vram_mb = static_cast<float>(double(ui.vram_used_bytes) / (1024.0 * 1024.0));
    std::memcpy(out.world_pos, ui.world_pos, sizeof(out.world_pos));
    out.gameplay_3d = ui.native_active;
    const std::string want_r = REXCVAR_GET(cobalt_native_renderer);
    std::snprintf(out.renderer, sizeof(out.renderer), "%s",
                  ui.native_active ? "native" : (want_r == "xenos" ? "xenos" : "xenos"));
    if (ui.native_active == false && want_r == "native" &&
        REXCVAR_GET(cobalt_native_renderer_bypass_stage) >= 4u &&
        ui.renderer_ready && !g_map_view_active.load(std::memory_order_acquire) &&
        !g_pause_menu_open.load(std::memory_order_acquire) &&
        !g_native_fmv_active.load(std::memory_order_acquire)) {
      std::lock_guard<std::mutex> rl(ring_mutex_);
      const uint64_t latest = latest_ring_seq_.load(std::memory_order_acquire);
      if (latest > 0u && ring_[size_t(latest % kRingSize)].valid_3d &&
          !ring_[size_t(latest % kRingSize)].is_paused) {
        out.unexpected_xenos_fallback = true;
        std::snprintf(out.fallback_reason, sizeof(out.fallback_reason),
                      "stage4_3d_dropped_to_xenos");
      }
    }
    {
      std::lock_guard<std::mutex> rl(ring_mutex_);
      const uint64_t latest = latest_ring_seq_.load(std::memory_order_acquire);
      if (latest > 0u) {
        const auto& s = ring_[size_t(latest % kRingSize)];
        out.frame_seq = s.seq;
        out.camera_mode = s.camera_mode;
        out.gameplay_3d = out.gameplay_3d || s.valid_3d;
        if (s.car_count > 0u) {
          out.car_id = s.cars[0].car_id;
          std::snprintf(out.car_media, sizeof(out.car_media), "%s", s.cars[0].media_name);
        }
        std::snprintf(out.world_name, sizeof(out.world_name), "%s", s.world_spec.c_str());
      }
    }
    if (out.world_name[0] == '\0') {
      std::lock_guard lock(g_obs_mutex);
      std::snprintf(out.world_name, sizeof(out.world_name), "%s/%s", g_observed_track.c_str(),
                    g_observed_ribbon.c_str());
    }
    if (out.car_media[0] == '\0') {
      std::lock_guard lock(g_obs_mutex);
      std::snprintf(out.car_media, sizeof(out.car_media), "%s", g_observed_player_car.c_str());
    }
  }

  void PrewarmPlayerCar(int32_t car_id, const char* media_name, uint64_t stable_id) {
    std::lock_guard<std::mutex> cl(ctx_mutex_);
    if (ctx_ && api_.prewarm_car) {
      api_.prewarm_car(ctx_, car_id, media_name, stable_id);
    }
  }

  void GetUiSnapshot(NativeRenderUiSnapshot& out) {
    out = {};
    out.dll_loaded = api_.handle != nullptr;
    out.renderer_ready = g_renderer_ready.load(std::memory_order_acquire);
    out.native_active = g_bypass_active.load(std::memory_order_acquire);
    out.full_bypass = g_full_bypass_active.load(std::memory_order_acquire);
    std::lock_guard<std::mutex> cl(ctx_mutex_);
    if (ctx_ && api_.get_debug_stats) {
      ShiftRenderDebugStats st{};
      if (api_.get_debug_stats(ctx_, &st) == 0) {
        out.has_stats = true;
        out.render_w = st.render_w;
        out.render_h = st.render_h;
        out.output_w = st.output_w;
        out.output_h = st.output_h;
        out.msaa = st.msaa;
        out.resident_draws = st.resident_draws;
        out.draws_drawn = st.draws_drawn;
        out.draws_culled = st.draws_culled;
        out.hiz_culled = st.hiz_culled;
        out.shadow_draws = st.shadow_draws;
        out.world_triangles = st.world_triangles;
        out.world_chunks = st.world_chunks;
        out.world_tex_count = st.world_tex_count;
        out.upload_queue = st.upload_queue;
        out.loaded_cars = st.loaded_cars;
        out.car_procedural_fallbacks = st.car_procedural_fallbacks;
        out.live_particles = st.live_particles;
        out.skid_segments = st.skid_segments;
        out.crowd_spectators = st.crowd_spectators;
        out.active_debris = st.active_debris;
        out.broken_props = st.broken_props;
        out.vram_used_bytes = st.vram_used_bytes;
        out.vram_budget_bytes = st.vram_budget_bytes;
        out.world_tex_bytes = st.world_tex_bytes;
        out.tod_hours = st.tod_hours;
        out.adapted_luminance = st.adapted_luminance;
        out.gpu_frame_ms = st.gpu_frame_ms;
        std::memcpy(out.world_pos, st.world_pos, sizeof(out.world_pos));
        std::memcpy(out.device_name, st.device_name, sizeof(out.device_name));
        std::memcpy(out.features, st.features, sizeof(out.features));
      }
    }
  }

  bool IsDllLoaded() const { return api_.handle != nullptr; }

  bool OpenNativeFmv(std::string_view guest_path, bool skip_requested) {
    return TryOpenNativeFmv(guest_path, skip_requested);
  }
  void StopNativeFmv() { CloseNativeFmv(); }
  void ReadF3TelemetrySnapshot(NativeF3TelemetrySnapshot& out) {
    GetF3TelemetrySnapshot(out);
  }

 private:
  static constexpr size_t kRingSize = 8u;
  static constexpr size_t kTargetCount = 3u;

  void SetBypassState(bool active, bool full_bypass) {
    const bool prev = g_bypass_active.exchange(active, std::memory_order_acq_rel);
    if (prev != active && graphics_system_) {
      graphics_system_->SetNative3dBypassActive(active);
    }
    const bool eff_full = active && full_bypass;
    const bool prev_full = g_full_bypass_active.exchange(eff_full, std::memory_order_acq_rel);
    if (prev_full != eff_full && graphics_system_) {
      graphics_system_->SetNativeFullBypassActive(eff_full);
    }
  }

  void CaptureGuestScene(SceneSnapshot& out) {
    auto* ks = rex::system::kernel_state();
    auto* mem = ks ? ks->memory() : nullptr;
    if (!mem) return;
    ScopedReadablePageCache page_cache_scope(g_tl_page_cache, mem, mem->access_epoch(),
                                             mem->access_epochs());

    const auto now = std::chrono::steady_clock::now();
    if (!has_clock_) {
      start_time_ = now;
      last_time_ = now;
      has_clock_ = true;
    }
    out.real_time_sec = std::chrono::duration<float>(now - start_time_).count();
    out.dt_sec = std::clamp(std::chrono::duration<float>(now - last_time_).count(), 0.001f, 0.25f);
    last_time_ = now;

    // Read live CRaceSession captured from CobaltRaceIntroRateA/B (sub_8226E050 / sub_821F51C8).
    // session + 360 = game_mode (0=active race, 2=pre-race intro, 4=replay), + 364 = photo_mode/paused.
    uint32_t game_mode = 99u;
    bool paused = false;
    uint32_t race_sess = g_obs_race_session_addr.load(std::memory_order_acquire);
    const uint64_t race_sess_frame = g_obs_race_session_frame.load(std::memory_order_acquire);
    if (race_sess && out.seq <= race_sess_frame + 30u && GuestReadable(mem, race_sess, 400u)) {
      game_mode = ReadBeU32(mem, race_sess + 360u);
      paused = ReadU8(mem, race_sess + 364u) != 0u;
    } else {
      race_sess = 0u;
    }
    out.game_mode = game_mode;
    out.is_paused = paused || g_pause_menu_open.load(std::memory_order_relaxed) ||
                    rex::kernel::xam::xeXamIsUIActive();
    cobalt::fm3_render_test::ObserveGameMode(game_mode);

    std::string obs_track;
    std::string obs_ribbon;
    std::string obs_car;
    bool obs_showroom = false;
    {
      std::lock_guard lock(g_obs_mutex);
      obs_track = g_observed_track;
      obs_ribbon = g_observed_ribbon;
      obs_car = g_observed_player_car;
      obs_showroom = g_observed_track_is_showroom;
      out.track_gen = g_observed_track_gen;
    }
    out.track_name = obs_track;
    out.ribbon_name = obs_ribbon;
    out.world_spec = obs_track + "/" + obs_ribbon;
    out.is_showroom = obs_showroom;

    // Grab latest camera observed from sub_821E9B50 (race director) or CPresentationCamera.
    float v_guest[16]{};
    float fov_rad = 1.0472f;
    float near_p = 0.25f;
    float far_p = 20000.0f;
    float cam_aspect = 16.0f / 9.0f;
    bool have_cam = false;
    {
      std::lock_guard lock(g_obs_cam.mtx);
      if (g_obs_cam.valid && (out.seq <= g_obs_cam.frame_stamp + 6u)) {
        std::memcpy(v_guest, g_obs_cam.view_mat, sizeof(v_guest));
        fov_rad = g_obs_cam.fov_rad;
        near_p = g_obs_cam.near_plane;
        far_p = g_obs_cam.far_plane;
        cam_aspect = g_obs_cam.aspect;
        out.camera_mode = g_obs_cam.camera_mode;
        have_cam = true;
      }
    }
    if (!have_cam) {
      cobalt::native_audio::forzatech_audio_bridge::NotifyNotDriving();
      return;
    }

    const float native_aspect = g_native_active_aspect.load(std::memory_order_relaxed);
    const float eff_aspect =
        (native_aspect > 0.25f) ? native_aspect
                                : (cam_aspect > 0.25f ? cam_aspect : (16.0f / 9.0f));
    const bool neg_z = REXCVAR_GET(cobalt_native_negate_world_z);
    out.fov_y = (std::isfinite(fov_rad) && fov_rad > 0.05f && fov_rad < 3.05f) ? fov_rad : 1.0472f;
    // Retail FM3 carattribs.xml uses CockpitNearPlane=0.10m for Cockpit camera (cam_mode==2);
    // never let the track camera's 0.30m near plane clip the cockpit roof/A-pillar headliner.
    if (out.camera_mode == 2u && near_p > 0.10f) {
      near_p = 0.10f;
    }
    out.near_plane = std::clamp(near_p, 0.05f, 5.0f);
    out.far_plane = std::clamp(far_p, 500.0f, 50000.0f);
    BuildVulkanVpFromGuestView(v_guest, out.fov_y, eff_aspect, out.near_plane, out.far_plane,
                               neg_z, out.view_proj_d, out.eye_d, out.proj00, out.proj11);
    if (!IsValidGuestViewMatrix(v_guest, out.eye_d)) {
      cobalt::native_audio::forzatech_audio_bridge::NotifyNotDriving();
      return;
    }

    // Capture ALL race cars from CRaceSession:
    //   [session + 116 .. session + 120) = std::vector<CCar*>
    //   session + 200 -> player_view -> +12 -> slot -> +16 -> player CCar*
    //   CCar + 11152 (0x2B90) = ICarDynamics* (CPhysicsBody at dyn - 2400)
    //   CCar + 11156 (0x2B94) = CCarPresentation*
    const double zs = neg_z ? -1.0 : 1.0;
    const float zsf = neg_z ? -1.0f : 1.0f;
    cobalt::native_audio::forzatech_audio_bridge::DrivingAudioInput audio_in{};
    float player_audio_damage = 0.0f;
    uint32_t player_audio_detached_mask = 0u;
#if defined(COBALT_SHIFT_HAS_FORZATECH_AUDIO) && COBALT_SHIFT_HAS_FORZATECH_AUDIO
    ShiftAudioWheelState player_audio_wheels[4]{};
#endif
    if (race_sess) {
      const uint32_t pview = ReadGuestPtr(mem, race_sess + 200u, 32u);
      const uint32_t car_slot = pview ? ReadGuestPtr(mem, pview + 12u, 32u) : 0u;
      const uint32_t player_car_addr = car_slot ? ReadGuestPtr(mem, car_slot + 16u, 12000u) : 0u;

      const uint32_t cars_begin = ReadGuestPtr(mem, race_sess + 116u, 4u);
      const uint32_t cars_end = ReadBeU32(mem, race_sess + 120u);
      std::vector<uint32_t> car_addrs;
      if (cars_begin && cars_end > cars_begin && (cars_end - cars_begin) <= 4u * 32u &&
          GuestReadable(mem, cars_begin, cars_end - cars_begin)) {
        for (uint32_t ea = cars_begin; ea < cars_end; ea += 4u) {
          const uint32_t caddr = ReadGuestPtr(mem, ea, 12500u);
          if (caddr) car_addrs.push_back(caddr);
        }
      } else if (player_car_addr) {
        car_addrs.push_back(player_car_addr);
      }

      // Put player car at index 0 if found so HUD/audio/priming always see player at cars[0].
      if (player_car_addr && car_addrs.size() > 1u) {
        for (size_t i = 1; i < car_addrs.size(); ++i) {
          if (car_addrs[i] == player_car_addr) {
            std::swap(car_addrs[0], car_addrs[i]);
            break;
          }
        }
      }

      const uint64_t now_ns = uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(
                                           std::chrono::steady_clock::now().time_since_epoch())
                                           .count());
      constexpr uint64_t kCoherentPoseMaxAgeNs = 500000000ull;  // 500 ms
      CoherentSimPoseSnapshot coherent_pose{};
      const bool have_coherent_pose =
          g_coherent_pose_ring.ReadLatest(coherent_pose, race_sess, 0u, now_ns,
                                          kCoherentPoseMaxAgeNs) &&
          coherent_pose.valid != 0u && coherent_pose.car_count > 0u;

      auto rd_u32 = [&](uint32_t addr, uint32_t& val) -> bool {
        if (!GuestReadable(mem, addr, 4u)) return false;
        val = ReadBeU32(mem, addr);
        return true;
      };
      auto rd_u8 = [&](uint32_t addr, uint8_t& val) -> bool {
        if (!GuestReadable(mem, addr, 1u)) return false;
        val = ReadU8(mem, addr);
        return true;
      };
      auto rd_f32 = [&](uint32_t addr, float& val) -> bool {
        if (!GuestReadable(mem, addr, 4u)) return false;
        val = ReadBeF32(mem, addr);
        return true;
      };

      static std::atomic<bool> logged_car_probe{false};
      uint32_t leader_car_addr = 0u;
      for (uint32_t car_addr : car_addrs) {
        if (out.car_count >= SceneSnapshot::kMaxCars) break;
        const uint32_t dyn = ReadGuestPtr(mem, car_addr + 11152u, 3440u + 4u * 1040u);
        if (!dyn || dyn <= 2400u || !GuestReadable(mem, dyn - 2400u, 2400u + 3440u + 4u * 1040u)) {
          continue;
        }
        // Strictly read verified FM3 CCar+11892 (media_name), +11264 (car_id),
        // +11860 (race_slot_index), and +12004 (is_null_car). Retires the old
        // 11160..12500 heuristic string scan completely.
        fm3_car_c4::Fm3CarIdentity car_id_info{};
        const bool have_car_id = fm3_car_c4::ReadFm3CarIdentity(car_addr, rd_u32, rd_u8, car_id_info);
        if (car_id_info.is_null_car) {
          continue;
        }
        const bool is_player =
            (player_car_addr != 0u) ? (car_addr == player_car_addr) : (out.car_count == 0u);

        const uint32_t car_slot_idx = out.car_count;
        ShiftCarState& cs = out.cars[car_slot_idx];
        cs = {};
        cs.bone_offset = 0u;
        cs.bone_count = 0u;
        cs.stable_id = car_addr;
        cs.car_id = car_id_info.car_id;
        cs.is_player = is_player ? 1u : 0u;
        // Verified FM3 sub_821E9B50: *(u32*)(director+8) == 2 is Cockpit camera.
        cs.is_cockpit_view = (is_player && out.camera_mode == 2u) ? 1u : 0u;
        cs.fade_alpha = 1.0f;
        cs.paint_rgb[0] = 0.80f;
        cs.paint_rgb[1] = 0.10f;
        cs.paint_rgb[2] = 0.10f;
        uint32_t paint_ofs = 0u;
        uint32_t paint_argb = 0u;
        const bool got_paint = ReadFm3CarPaint(mem, car_addr, cs, paint_ofs, paint_argb);

        if (have_car_id && !car_id_info.media_name.empty()) {
          std::snprintf(cs.media_name, sizeof(cs.media_name), "%s", car_id_info.media_name.c_str());
        } else if (is_player && !obs_car.empty()) {
          std::snprintf(cs.media_name, sizeof(cs.media_name), "%s", obs_car.c_str());
        } else {
          continue;
        }

        const float pos_cg[3] = {ReadBeF32(mem, dyn - 2384u), ReadBeF32(mem, dyn - 2380u),
                                 ReadBeF32(mem, dyn - 2376u)};
        const float px = pos_cg[0];
        const float py = pos_cg[1];
        const float pz = pos_cg[2];
        if (!std::isfinite(px) || !std::isfinite(py) || !std::isfinite(pz)) {
          continue;
        }
        static std::atomic<uint32_t> logged_paints{0u};
        if (got_paint && logged_paints.fetch_add(1u, std::memory_order_relaxed) < 8u) {
          REXLOG_INFO("ForzaTech FM3 car paint: media='{}' id={} slot={} player={} ofs={:X} argb={:08X} fin={}",
                      cs.media_name, cs.car_id, car_id_info.race_slot, is_player, paint_ofs,
                      paint_argb, cs.paint_finish);
        }

        const float rx_raw[3] = {ReadBeF32(mem, dyn - 2368u), ReadBeF32(mem, dyn - 2364u),
                                 ReadBeF32(mem, dyn - 2360u)};
        const float ry_raw[3] = {ReadBeF32(mem, dyn - 2352u), ReadBeF32(mem, dyn - 2348u),
                                 ReadBeF32(mem, dyn - 2344u)};
        const float rz_raw[3] = {ReadBeF32(mem, dyn - 2336u), ReadBeF32(mem, dyn - 2332u),
                                 ReadBeF32(mem, dyn - 2328u)};
        const float local_origin[3] = {ReadBeF32(mem, dyn - 2064u), ReadBeF32(mem, dyn - 2060u),
                                       ReadBeF32(mem, dyn - 2056u)};
        float rx[3] = {rx_raw[0], rx_raw[1], rx_raw[2] * zsf};
        float ry[3] = {ry_raw[0], ry_raw[1], ry_raw[2] * zsf};
        float rz[3] = {rz_raw[0], rz_raw[1], rz_raw[2] * zsf};
        if (neg_z) {
          rz[0] = -rz[0];
          rz[1] = -rz[1];
          rz[2] = -rz[2];
        }
        // Prefer atomic CoherentPoseRing chassis transform (sub_828035F8) when matched by
        // verified CCar+11860 race_slot_index and within 2.5m of live CPhysicsBody; otherwise
        // compute exact ICarDynamics[147] pos_CG + R * local_origin_offset (dyn-2064).
        const double extra_y_ofs = REXCVAR_GET(cobalt_native_car_y_offset);
        bool used_coherent_pose = false;
        if (have_coherent_pose && car_id_info.race_slot >= 0) {
          for (uint32_t pi = 0u; pi < coherent_pose.car_count; ++pi) {
            const auto& cp = coherent_pose.cars[pi];
            if (int32_t(cp.race_slot) != car_id_info.race_slot) continue;
            const double cdx = cp.position[0] - double(px);
            const double cdy = cp.position[1] - double(py);
            const double cdz = cp.position[2] - double(pz);
            if (cdx * cdx + cdy * cdy + cdz * cdz < 6.25) {
              rx[0] = cp.rx[0]; rx[1] = cp.rx[1]; rx[2] = cp.rx[2] * zsf;
              ry[0] = cp.ry[0]; ry[1] = cp.ry[1]; ry[2] = cp.ry[2] * zsf;
              rz[0] = cp.rz[0]; rz[1] = cp.rz[1]; rz[2] = cp.rz[2] * zsf;
              if (neg_z) {
                rz[0] = -rz[0]; rz[1] = -rz[1]; rz[2] = -rz[2];
              }
              fm3_world_oids::BasisRowsToQuatFm3(rx, ry, rz, cs.orientation_quat);
              cs.position[0] = cp.position[0] + double(ry[0]) * extra_y_ofs;
              cs.position[1] = cp.position[1] + double(ry[1]) * extra_y_ofs;
              cs.position[2] = cp.position[2] * zs + double(ry[2]) * extra_y_ofs;
              cs.exact_chassis_transform = 1u;
              used_coherent_pose = true;
            }
            break;
          }
        }
        if (!used_coherent_pose) {
          if (!fm3_world_oids::ComputeFm3RaceChassisOrigin(
                  pos_cg, rx_raw, ry_raw, rz_raw, local_origin, neg_z, extra_y_ofs, cs.position,
                  cs.orientation_quat, cs.exact_chassis_transform)) {
            continue;
          }
        }

        // Probe CCarPresentation -> CCarModel (+4872) for BC1/BC3 livery, damage_ex,
        // and player 512x288 Dash_*.zip DigitalGaugeTexture (submat == 16u).
        const uint32_t real_pres = ResolveFm3CarPresentation(mem, car_addr);
        const uint32_t car_model =
            real_pres ? ReadGuestPtr(mem, real_pres + fm3_car_c4::kCarPresCarModelPtr, 34000u) : 0u;
        if (car_model) {
          (void)fm3_car_c4::ReadFm3CarLiveryDescriptor(car_model, cs.stable_id, rd_u32, rd_u8,
                                                       out.liveries[car_slot_idx]);
          (void)fm3_car_c4::ReadFm3CarDamageState(car_addr, car_model, cs.stable_id, rd_u32, rd_u8,
                                                  rd_f32, out.car_damages[car_slot_idx]);
        }
        if (is_player) {
          (void)fm3_car_c4::ReadFm3DigitalGaugeDescriptor(car_addr, real_pres, car_model,
                                                          cs.stable_id, rd_u32,
                                                          out.player_digital_gauge);
        }

        cs.velocity[0] = ReadBeF32(mem, dyn - 2320u);
        cs.velocity[1] = ReadBeF32(mem, dyn - 2316u);
        cs.velocity[2] = ReadBeF32(mem, dyn - 2312u) * zsf;

        const float speed_mps = ReadBeF32(mem, dyn + 2792u);
        // Verified via CCarDynamics::GetEngineRpm (sub_822117E8): dyn + 324 = live rad/s, dyn + 452 = redline rad/s.
        const float rpm_rads = ReadBeF32(mem, dyn + 324u);
        const float red_rads = ReadBeF32(mem, dyn + 452u);
        const float idle_rads = ReadBeF32(mem, dyn + 1680u);
        const uint8_t gear_raw = ReadU8(mem, dyn + 1936u);
        const float gas_in = ReadBeF32(mem, dyn + 3408u);
        const float brake_in = ReadBeF32(mem, dyn + 3412u);
        const float steer_in = ReadBeF32(mem, dyn + 3416u);
        const float handbrake_in = ReadBeF32(mem, dyn + 3424u);

        const float real_rpm =
            (std::isfinite(rpm_rads) && rpm_rads > 0.0f) ? (rpm_rads * 9.5492966f) : 900.0f;
        const float red_rpm =
            (std::isfinite(red_rads) && red_rads > 100.0f) ? (red_rads * 9.5492966f) : 7500.0f;
        const float idle_rpm =
            (std::isfinite(idle_rads) && idle_rads > 20.0f) ? (idle_rads * 9.5492966f) : 900.0f;

        cs.speed_mps = std::isfinite(speed_mps) ? std::fabs(speed_mps) : 0.0f;
        cs.throttle = std::isfinite(gas_in) ? std::clamp(gas_in, 0.0f, 1.0f) : 0.0f;
        cs.rpm_norm = std::clamp(real_rpm / std::max(red_rpm, 1000.0f), 0.0f, 1.05f);
        cs.gear = (gear_raw == 0u) ? int8_t(-1) : int8_t(std::min<uint32_t>(gear_raw, 8u));
        cs.handbrake = (std::isfinite(handbrake_in) && handbrake_in > 0.25f) ? 1u : 0u;
        // Authoritative damped steering wheel angle: CCar+14496 (sub_822091F8 -> sub_821F93D8 ->
        // vt[29] pres+4640), never raw SCarControls.steer (dyn+3416) when guest angle is valid.
        fm3_car_c4::Fm3RaceSteerWheelSource sw_src = fm3_car_c4::Fm3RaceSteerWheelSource::kZero;
        cs.steer_wheel_rad = fm3_car_c4::ReadFm3RaceSteerWheelRad(
            car_addr, real_pres, steer_in, rd_f32, &sw_src);
        cs.has_lamp_vectors = 1u;
        // Verified FM3 sub_8280D400 (CCarModel::UploadConstants) & sub_8258D6F0/sub_8258D708:
        //   carModel + 16100 = brakeAmount (PS c198.x; drives taillightL/R & winga 3rd brake)
        //   carModel + 16104 = reverseAmount (PS c198.y)
        // Fallback only before carModel loads: CCar + 14430 (sub_822091F8 authoritative brake flag).
        float guest_brake_amt = -1.0f;
        float guest_reverse_amt = -1.0f;
        if (car_model && GuestReadable(mem, car_model + 16100u, 8u)) {
          const float b = ReadBeF32(mem, car_model + 16100u);
          const float r = ReadBeF32(mem, car_model + 16104u);
          if (std::isfinite(b) && b >= 0.0f && b <= 2.0f) guest_brake_amt = std::clamp(b, 0.0f, 1.0f);
          if (std::isfinite(r) && r >= 0.0f && r <= 2.0f) guest_reverse_amt = std::clamp(r, 0.0f, 1.0f);
        }
        if (guest_brake_amt < 0.0f) {
          const uint8_t brake_flag = GuestReadable(mem, car_addr + 14430u, 1u)
                                         ? ReadU8(mem, car_addr + 14430u)
                                         : 0u;
          guest_brake_amt = (brake_flag != 0u) ? 1.0f : 0.0f;
        }
        if (guest_reverse_amt < 0.0f) {
          guest_reverse_amt = (cs.gear < 0) ? 1.0f : 0.0f;
        }
        cs.dynamic_lights_amount[0] = guest_brake_amt;
        cs.dynamic_lights_amount[1] = guest_reverse_amt;

        // 4 wheels at dyn + 3440 + w*1040 (FL=0, FR=1, RL=2, RR=3 -> Shift order FL,FR,RR,RL).
        // Verified offsets: wa+8 spin_rad, wa+12 omega_rads, wa+44 steer_rad,
        // wa+512 slip_ratio, wa+536 slip_angle, wa+812 contact, wa+832 radius.
        constexpr int kGuestWheelForShift[4] = {0, 1, 3, 2};
        const float front_steer_fallback =
            std::isfinite(steer_in) ? std::clamp(steer_in * 0.52f, -0.65f, 0.65f) : 0.0f;
        for (int sw = 0; sw < 4; ++sw) {
          const uint32_t wa = dyn + 3440u + uint32_t(kGuestWheelForShift[sw]) * 1040u;
          auto& dst_w = cs.wheels[sw];
          const float spin = ReadBeF32(mem, wa + 8u);
          const float om = ReadBeF32(mem, wa + 12u);
          const float w_steer = ReadBeF32(mem, wa + 44u);
          const float slip_r = ReadBeF32(mem, wa + 512u);
          const float slip_a = ReadBeF32(mem, wa + 536u);
          const uint8_t grounded = ReadU8(mem, wa + 812u);
          const float rad = ReadBeF32(mem, wa + 832u);
          dst_w.spin_rad = std::isfinite(spin) ? spin : 0.0f;
          dst_w.steer_rad = (sw == 0 || sw == 1)
                                ? ((std::isfinite(w_steer) && std::fabs(w_steer) < 1.2f)
                                       ? w_steer
                                       : front_steer_fallback)
                                : 0.0f;
          dst_w.omega_rad_s = (std::isfinite(om) && std::fabs(om) < 500.0f) ? om : 0.0f;
          dst_w.slip_ratio = (std::isfinite(slip_r) && std::fabs(slip_r) < 10.0f) ? slip_r : 0.0f;
          dst_w.slip_angle = (std::isfinite(slip_a) && std::fabs(slip_a) < 10.0f) ? slip_a : 0.0f;
          dst_w.radius = (std::isfinite(rad) && rad > 0.15f && rad < 0.75f) ? rad : 0.33f;
          dst_w.right_side = (sw == 1 || sw == 2) ? 1u : 0u;
          dst_w.contact = grounded ? 1u : 0u;
        }

        ++out.car_count;

        if (is_player) {
          // Verified FM3 sub_821E9B50: Cockpit camera is strictly cam_mode == 2u
          // (retired guessed <1.85m sphere which falsely triggered cockpit on Hood cam_mode==3!).
          if (cs.is_cockpit_view != 0u) {
            static std::atomic<bool> logged_cockpit_steer{false};
            if (!logged_cockpit_steer.exchange(true, std::memory_order_relaxed)) {
              float dbg_car_sw = 0.0f, dbg_pres_sw = 0.0f;
              (void)rd_f32(car_addr + fm3_car_c4::kCarSteerWheelRad, dbg_car_sw);
              if (real_pres) (void)rd_f32(real_pres + fm3_car_c4::kCarPresSteerWheelRad, dbg_pres_sw);
              REXLOG_INFO("ForzaTech FM3 cockpit steer car='{}' sw={:.3f} src={} ccar14496={:.3f} pres4640={:.3f} steer_in={:.3f} w=({:.3f},{:.3f}) gear={} spd={:.1f}",
                          cs.media_name, cs.steer_wheel_rad, static_cast<int>(sw_src), dbg_car_sw,
                          dbg_pres_sw, steer_in, cs.wheels[0].steer_rad, cs.wheels[1].steer_rad,
                          static_cast<int>(cs.gear), cs.speed_mps);
            }
            // Verified FM3 rearview mirror frustum (sub_827FC5E0 / sub_827FC7B8 / sub_827FBD50):
            // 384x128, fovY=15 deg, aspect=4.5, near=0.2, far=5000, eye=pos+(0,1,0)-0.75*fwd, no flip.
            if (fm3_car_c4::ComputeFm3RearviewMirrorCamera(cs.position, rx, ry, rz, out.mirror_eye,
                                                           out.mirror_vp)) {
              out.rearview_mirror_enabled = true;
            }
          }
          cobalt::fm3_render_test::ObserveVehiclePose(px, py, pz);

          // Slice C6: Guest-authoritative FM3 scoring (0x82C21100), end condition (0x82C2111C /
          // CRaceSession+128 -> CGameMode+8 -> CNumLapsEndCondition), CTrackProgress, CPitState,
          // and ICarDynamics telemetry -> ShiftDrivingHudState + ShiftCircuitHudExt (AUTH_HUD).
          // Retires the old hardcoded 3-lap fallback and last-element scoring probe completely.
          fm3_hud_c6::Fm3EndConditionInfo end_cond{};
          (void)fm3_hud_c6::ReadFm3EndCondition(
              race_sess, fm3_hud_c6::kRaceManagerGlobal, rd_u32, rd_u8, end_cond);
          fm3_hud_c6::Fm3ScoringSnapshot sc_snap{};
          (void)fm3_hud_c6::ReadFm3ScoringState(
              fm3_hud_c6::kScoringManagerGlobal, car_addr, rd_u32, rd_u8, sc_snap);
          fm3_hud_c6::Fm3PlayerHudTelemetry tel{};
          const float body_dmg = out.car_damages[car_slot_idx].valid
                                     ? out.car_damages[car_slot_idx].overall_damage
                                     : 0.0f;
          (void)fm3_hud_c6::ReadFm3PlayerTelemetry(car_addr, dyn, body_dmg, rd_u32, rd_u8, rd_f32,
                                                   tel);

          out.is_rewinding = tel.is_rewinding;
          out.player_finished = tel.has_finished_race || sc_snap.finished_or_dnf;
          leader_car_addr = sc_snap.leader_car_addr;

          out.hud.enabled = (!out.is_showroom && !out.is_paused && !out.is_rewinding &&
                             !out.player_finished && (game_mode == 0u || game_mode == 2u))
                                ? 1u
                                : 0u;
          out.hud.in_race = (game_mode == 0u || game_mode == 2u) ? 1u : 0u;
          out.hud.circuit = 1u;
          out.hud.show_minimap = 1u;
          out.hud.speed_mps = cs.speed_mps;
          out.hud.rpm = real_rpm;
          out.hud.redline_rpm = red_rpm;
          out.hud.max_rpm = std::ceil((red_rpm + 1000.0f) / 1000.0f) * 1000.0f;
          out.hud.gear = cs.gear;
          out.hud.player_x = cs.position[0];
          out.hud.player_z = cs.position[2];
          out.hud.player_heading_rad = std::atan2(rz[0], rz[2]);
          {
            std::lock_guard sl(g_race_stats_mutex);
            out.hud.metric_units = g_profile_hud_settings.valid ? g_profile_hud_settings.metric_units : 0u;
            out.hud.tcs_enabled = g_profile_hud_settings.tcs_enabled;
            out.hud.stm_enabled = g_profile_hud_settings.stm_enabled;
          }

          fm3_hud_c6::ApplyFm3HudAndCircuitExt(
              end_cond, sc_snap, tel, out.player_digital_gauge.valid, out.hud, out.circuit_hud_ext);
          fm3_hud_c6::Fm3CountdownState cd_snap{};
          if (fm3_hud_c6::ReadFm3CountdownState(
                  fm3_hud_c6::kC321ComponentGlobal, sc_snap.valid ? sc_snap.race_time_s : -1.0,
                  rd_u32, rd_u8, rd_f32, cd_snap) &&
              cd_snap.valid) {
            out.hud.countdown_digit = cd_snap.countdown_digit;
            out.hud.countdown_progress_01 = cd_snap.countdown_progress_01;
          }
          if (sc_snap.valid) {
            out.race_time_s = float(sc_snap.race_time_s);
            const uint32_t lb_n = static_cast<uint32_t>(
                std::min<size_t>(sc_snap.leaderboard.size(), SceneSnapshot::kMaxCars));
            for (uint32_t li = 0u; li < lb_n; ++li) {
              out.hud_leaderboard[li] = sc_snap.leaderboard[li];
            }
            out.hud_leaderboard_count = lb_n;
            out.hud.leaderboard_count = lb_n;
          }
          if (sc_snap.valid || end_cond.valid || tel.valid) {
            out.frame_flags |= SHIFT_FRAME_FLAG_AUTH_HUD;
            static uint64_t s_logged_hud_track_gen = UINT64_MAX;
            if (sc_snap.valid && s_logged_hud_track_gen != out.track_gen) {
              s_logged_hud_track_gen = out.track_gen;
              REXLOG_INFO(
                  "ForzaTech FM3 AUTH_HUD active ({}): place={}/{} lap={}/{} p2p={} rt={:.2f}s "
                  "fuel={:.2f} clean={} pit={} split={:+.3f}s ec_vtbl={:08X}",
                  out.world_spec, out.hud.place, out.hud.total_cars, out.hud.lap,
                  out.hud.total_laps, end_cond.is_point_to_point, out.hud.race_time_s,
                  out.circuit_hud_ext.fuel_fraction, unsigned(out.circuit_hud_ext.clean_lap),
                  unsigned(out.circuit_hud_ext.in_pit_lane), out.circuit_hud_ext.lap_split_delta_s,
                  end_cond.vtable);
            }
          }

          // Populate Native Audio bridge telemetry (Slice C7: full wheels[4], camera listener pose,
          // forced induction / drivetrain / damage, rewind state, and multi-car other_cars[32]).
          audio_in.valid_driving = !out.is_showroom && (game_mode == 0u || game_mode == 2u);
          audio_in.pure_driving = audio_in.valid_driving && !out.is_paused;
          audio_in.is_paused = out.is_paused;
          audio_in.is_rewinding = out.is_rewinding;
          audio_in.in_race = (game_mode == 0u || game_mode == 2u);
          audio_in.pre_event = (game_mode == 2u);
          {
            auto rd_u32_vo = [&](uint32_t addr, uint32_t& val) -> bool {
              if (!GuestReadable(mem, addr, 4u)) return false;
              val = ReadBeU32(mem, addr);
              return true;
            };
            auto rd_f32_vo = [&](uint32_t addr, float& val) -> bool {
              if (!GuestReadable(mem, addr, 4u)) return false;
              val = ReadBeF32(mem, addr);
              return true;
            };
            const auto vo_st =
                cobalt::native_audio::fm3_audio_c7::ReadFm3GuestVoDuckingState(
                    cobalt::guest_native::IsGuestVoSpeechEnergyActive(), audio_in.pre_event,
                    audio_in.is_paused, audio_in.is_rewinding, rd_u32_vo, rd_f32_vo);
            audio_in.vo_ducking = vo_st.vo_ducking;
          }
          audio_in.is_cockpit = cs.is_cockpit_view != 0u;
          audio_in.countdown_active =
              (out.hud.countdown_digit >= 1u && out.hud.countdown_digit <= 3u);
          // Map verified FM3 cam_mode (0/1=Chase, 2=Cockpit, 3=Hood, 4=Bumper) -> ShiftAudioVehicleFrame:
          audio_in.camera_view = (out.camera_mode == 2u)
                                     ? 1u
                                     : ((out.camera_mode == 3u)
                                            ? 2u
                                            : ((out.camera_mode == 4u) ? 3u : 0u));
          audio_in.world_name = obs_track;
          audio_in.ribbon_name = obs_ribbon;
          audio_in.car_media = cs.media_name[0] ? cs.media_name : obs_car;
          audio_in.position[0] = float(cs.position[0]);
          audio_in.position[1] = float(cs.position[1]);
          audio_in.position[2] = float(cs.position[2]);
          audio_in.velocity[0] = cs.velocity[0];
          audio_in.velocity[1] = cs.velocity[1];
          audio_in.velocity[2] = cs.velocity[2];
          audio_in.right[0] = rx[0];
          audio_in.right[1] = rx[1];
          audio_in.right[2] = rx[2];
          audio_in.forward[0] = rz[0];
          audio_in.forward[1] = rz[1];
          audio_in.forward[2] = rz[2];
          audio_in.has_camera_pose = true;
          audio_in.camera_position[0] = float(out.eye_d[0]);
          audio_in.camera_position[1] = float(out.eye_d[1]);
          audio_in.camera_position[2] = float(out.eye_d[2]);
          audio_in.camera_right[0] = v_guest[0];
          audio_in.camera_right[1] = v_guest[4];
          audio_in.camera_right[2] = v_guest[8] * zsf;
          audio_in.camera_forward[0] = v_guest[2];
          audio_in.camera_forward[1] = v_guest[6];
          audio_in.camera_forward[2] = v_guest[10] * zsf;
          audio_in.rpm = real_rpm;
          audio_in.idle_rpm = idle_rpm;
          audio_in.redline_rpm = red_rpm;
          audio_in.throttle = cs.throttle;
          audio_in.speed_mps = cs.speed_mps;
          audio_in.gear = cs.gear;
          audio_in.dt_sec = out.dt_sec;
          player_audio_damage = body_dmg;
          player_audio_detached_mask = out.car_damages[car_slot_idx].valid
                                           ? out.car_damages[car_slot_idx].detached_mask
                                           : 0u;
#if defined(COBALT_SHIFT_HAS_FORZATECH_AUDIO) && COBALT_SHIFT_HAS_FORZATECH_AUDIO
          {
            cobalt::native_audio::fm3_audio_c7::Fm3DrivetrainAudioState dt_st{};
            if (cobalt::native_audio::fm3_audio_c7::ReadFm3PlayerDrivetrainAudio(
                    dyn, rd_u32, rd_f32, dt_st)) {
              audio_in.has_turbo = dt_st.has_turbo;
              audio_in.has_supercharger = dt_st.has_supercharger;
              audio_in.bov_open = dt_st.bov_open;
              audio_in.turbo_psi = dt_st.turbo_psi;
              audio_in.turbo_norm_rpm = dt_st.turbo_norm_rpm;
              audio_in.clutch_pos = dt_st.clutch_pos;
              audio_in.engine_damage = dt_st.engine_damage;
              audio_in.drivetrain_damage = dt_st.drivetrain_damage;
              audio_in.engine_torque = dt_st.engine_torque;
              audio_in.has_engine_torque = true;
            }
            if (cobalt::native_audio::fm3_audio_c7::ReadFm3WheelAudioState(
                    dyn, rd_u8, rd_f32, player_audio_wheels)) {
              for (int w = 0; w < 4; ++w) {
                audio_in.wheels[w].slip_ratio = player_audio_wheels[w].slip_ratio;
                audio_in.wheels[w].slip_angle = player_audio_wheels[w].slip_angle;
                audio_in.wheels[w].wheel_rpm = player_audio_wheels[w].wheel_rpm;
                audio_in.wheels[w].load = player_audio_wheels[w].load;
                audio_in.wheels[w].bottom_out_force = player_audio_wheels[w].bottom_out_force;
                audio_in.wheels[w].susp_vel = player_audio_wheels[w].susp_vel;
                audio_in.wheels[w].surface_index = player_audio_wheels[w].surface_index;
                audio_in.wheels[w].surface_group = player_audio_wheels[w].surface_group;
                audio_in.wheels[w].contact = player_audio_wheels[w].contact;
              }
            }
          }
#endif
        } else if (audio_in.other_cars.size() < 32u) {
#if defined(COBALT_SHIFT_HAS_FORZATECH_AUDIO) && COBALT_SHIFT_HAS_FORZATECH_AUDIO
          float max_slip = 0.0f;
          for (int sw = 0; sw < 4; ++sw) {
            max_slip = std::max(max_slip, std::fabs(cs.wheels[sw].slip_ratio));
            max_slip = std::max(max_slip, std::fabs(cs.wheels[sw].slip_angle));
          }
          ShiftAudioOtherCar oc_abi{};
          if (cobalt::native_audio::fm3_audio_c7::BuildFm3OtherCarAudio(
                  cs.media_name, cs.position, cs.velocity, real_rpm, idle_rpm, red_rpm,
                  cs.speed_mps, cs.throttle, max_slip, oc_abi)) {
            cobalt::native_audio::forzatech_audio_bridge::OtherCarInput oci{};
            oci.car_id = uint32_t(std::max<int32_t>(cs.car_id, 0));
            std::snprintf(oci.media_name, sizeof(oci.media_name), "%s", oc_abi.media_name);
            oci.idle_rpm = oc_abi.idle_rpm;
            oci.redline_rpm = oc_abi.redline_rpm;
            for (int k = 0; k < 3; ++k) {
              oci.position[k] = oc_abi.position[k];
              oci.velocity[k] = oc_abi.velocity[k];
            }
            oci.rpm = oc_abi.rpm;
            oci.speed_mph = oc_abi.speed_mph;
            oci.throttle = oc_abi.throttle;
            oci.slip = oc_abi.slip;
            audio_in.other_cars.push_back(oci);
          }
#endif
        }
      }
      // Populate opponent minimap blips from all non-player cars (kind=2 gold leader,
      // kind=1 high-contrast red-orange opponent so dots stand out over the gray track ribbon).
      out.hud.blip_count = fm3_hud_c6::BuildFm3MinimapBlips(
          out.cars, out.car_count, leader_car_addr, out.hud_blips, SceneSnapshot::kMaxCars);
    }

    // Outdoor UITrack showroom showcase: use live CCarPresentation@Presentation_Unified::SetTransform
    // pose & CCarMaterial[0] paint when observed, falling back to CarPositioning (0,0,0).
    if (out.is_showroom && out.car_count == 0u && !obs_car.empty()) {
      ShiftCarState& cs = out.cars[0];
      cs = {};
      cs.bone_offset = 0u;
      cs.bone_count = 0u;
      cs.stable_id = 0x5549545241434Bull;
      cs.is_player = 1u;
      cs.fade_alpha = 1.0f;
      std::snprintf(cs.media_name, sizeof(cs.media_name), "%s", obs_car.c_str());
      cs.position[0] = 0.0;
      cs.position[1] = 0.31;
      cs.position[2] = 0.0;
      cs.orientation_quat[3] = 1.0f;
      bool got_showroom_xform = false;
      uint32_t showroom_pres_addr = 0u;
      {
        std::lock_guard lock(g_obs_showroom_car.mtx);
        if (g_obs_showroom_car.valid && (out.seq <= g_obs_showroom_car.frame_stamp + 600u)) {
          showroom_pres_addr = g_obs_showroom_car.pres_addr;
          // Verified FM3 sub_8230E880 -> CCarPresentation::SetTransform (pres+80) already computes
          // exact tire-grounded .carbin origin (base_y - avg_tire_bottom_y). Pass raw m[12..14]
          // with exact_chassis_transform = 1u (retired kShowroomGroundLift = 0.15 hack).
          if (fm3_world_oids::ComputeFm3ShowroomChassisTransform(
                  g_obs_showroom_car.mat, neg_z, cs.position, cs.orientation_quat,
                  cs.exact_chassis_transform)) {
            if (g_obs_showroom_car.has_paint) {
              cs.paint_rgb[0] = g_obs_showroom_car.paint_rgb[0];
              cs.paint_rgb[1] = g_obs_showroom_car.paint_rgb[1];
              cs.paint_rgb[2] = g_obs_showroom_car.paint_rgb[2];
              cs.paint_finish = g_obs_showroom_car.paint_finish;
              cs.has_paint_override = 1u;
            }
            got_showroom_xform = true;
          }
        }
      }
      if (showroom_pres_addr) {
        auto rd_u32 = [&](uint32_t addr, uint32_t& val) -> bool {
          if (!GuestReadable(mem, addr, 4u)) return false;
          val = ReadBeU32(mem, addr);
          return true;
        };
        auto rd_u8 = [&](uint32_t addr, uint8_t& val) -> bool {
          if (!GuestReadable(mem, addr, 1u)) return false;
          val = ReadU8(mem, addr);
          return true;
        };
        auto rd_f32 = [&](uint32_t addr, float& val) -> bool {
          if (!GuestReadable(mem, addr, 4u)) return false;
          val = ReadBeF32(mem, addr);
          return true;
        };
        const uint32_t sr_model =
            ReadGuestPtr(mem, showroom_pres_addr + fm3_car_c4::kCarPresCarModelPtr, 34000u);
        if (sr_model) {
          (void)fm3_car_c4::ReadFm3CarLiveryDescriptor(sr_model, cs.stable_id, rd_u32, rd_u8,
                                                       out.liveries[0]);
        }
        fm3_car_c4::Fm3ShowroomSteerAngles sr_steer{};
        if (fm3_car_c4::ReadFm3PresentationSteerAngles(showroom_pres_addr, rd_f32, sr_steer)) {
          if (sr_steer.has_front_steer[0]) cs.wheels[0].steer_rad = sr_steer.front_steer_rad[0];
          if (sr_steer.has_front_steer[1]) cs.wheels[1].steer_rad = sr_steer.front_steer_rad[1];
          if (sr_steer.has_steer_wheel) cs.steer_wheel_rad = sr_steer.steer_wheel_rad;
        }
      }
      for (int sw = 0; sw < 4; ++sw) {
        cs.wheels[sw].radius = 0.31f;
        cs.wheels[sw].right_side = (sw == 1 || sw == 2) ? 1u : 0u;
        cs.wheels[sw].contact = 1u;
      }
      out.car_count = 1u;
      static std::atomic<bool> logged_showroom_eye{false};
      if (got_showroom_xform && !logged_showroom_eye.exchange(true, std::memory_order_relaxed)) {
        const float* m = g_obs_showroom_car.mat;
        REXLOG_INFO("ForzaTech FM3 UITrack showroom car='{}' pos=({:.2f},{:.2f},{:.2f}) rx=({:.3f},{:.3f},{:.3f}) ry=({:.3f},{:.3f},{:.3f}) rz=({:.3f},{:.3f},{:.3f}) eye=({:.2f},{:.2f},{:.2f}) fov={:.3f} steer=({:.3f},{:.3f}) sw={:.3f}",
                    cs.media_name, cs.position[0], cs.position[1], cs.position[2],
                    m[0], m[1], m[2], m[4], m[5], m[6], m[8], m[9], m[10],
                    out.eye_d[0], out.eye_d[1], out.eye_d[2], out.fov_y,
                    cs.wheels[0].steer_rad, cs.wheels[1].steer_rad, cs.steer_wheel_rad);
      }
    }

    // Native audio update runs after ExtractFm3WorldCollObjState so real CWorldCollObjMan
    // disturbed transitions drive guest-authoritative collision triggers.

    // Probe FM3 guest-authoritative main-view lighting/fog bank (sub_82AF4AA8 -> sub_827BA1A8)
    // across both race circuits and interactive UI studios (UITrack/UIWhite/UILivery/UIupgrades).
    out.auth_lighting = {};
    out.auth_has_extended = false;
    out.auth_has_sh_l1 = false;
    {
      Fm3ObservedAuthLighting obs_auth{};
      if (g_auth_lighting_store.SnapshotForFrame(out.track_gen, out.seq, obs_auth)) {
        out.auth_lighting = obs_auth.state;
        out.frame_flags |= SHIFT_FRAME_FLAG_AUTH_LIGHTING;
        std::memcpy(out.auth_c222_sky_scale, obs_auth.c222_sky_scale, sizeof(out.auth_c222_sky_scale));
        std::memcpy(out.auth_c223_road_spec, obs_auth.c223_road_spec, sizeof(out.auth_c223_road_spec));
        std::memcpy(out.auth_c247_dark_color, obs_auth.c247_dark_color, sizeof(out.auth_c247_dark_color));
        std::memcpy(out.auth_track_lightmap_params, obs_auth.track_lightmap_params,
                    sizeof(out.auth_track_lightmap_params));
        out.auth_has_extended = true;
        if (obs_auth.has_sh_l1) {
          std::memcpy(out.auth_sh_l1_r, obs_auth.sh_l1_r, sizeof(out.auth_sh_l1_r));
          std::memcpy(out.auth_sh_l1_g, obs_auth.sh_l1_g, sizeof(out.auth_sh_l1_g));
          std::memcpy(out.auth_sh_l1_b, obs_auth.sh_l1_b, sizeof(out.auth_sh_l1_b));
          out.auth_has_sh_l1 = true;
        }
        static uint64_t s_logged_auth_track_gen = UINT64_MAX;
        if (s_logged_auth_track_gen != out.track_gen) {
          s_logged_auth_track_gen = out.track_gen;
          REXLOG_INFO(
              "ForzaTech FM3 AUTH_LIGHTING active ({} showroom={}): "
              "c250=({:.3f},{:.3f},{:.3f}) c251=({:.2f},{:.2f},{:.2f}) "
              "c221=({:.2f},{:.2f},{:.2f}) c247=({:.2f},{:.2f},{:.2f}) "
              "c248=({:.2f},{:.2f},{:.2f}) c241=({:.1f},{:.5f},{:.4f},{:.3f}) "
              "c242=({:.2f},{:.2f},{:.2f})",
              out.world_spec, out.is_showroom,
              obs_auth.state.sun_dir[0], obs_auth.state.sun_dir[1], obs_auth.state.sun_dir[2],
              obs_auth.state.sun_color[0], obs_auth.state.sun_color[1], obs_auth.state.sun_color[2],
              obs_auth.state.amb_color[0], obs_auth.state.amb_color[1], obs_auth.state.amb_color[2],
              obs_auth.c247_dark_color[0], obs_auth.c247_dark_color[1], obs_auth.c247_dark_color[2],
              obs_auth.state.v2_lightmap_col2[0], obs_auth.state.v2_lightmap_col2[1],
              obs_auth.state.v2_lightmap_col2[2],
              obs_auth.state.fog_consts[0], obs_auth.state.fog_consts[1],
              obs_auth.state.fog_consts[2], obs_auth.state.fog_consts[3],
              obs_auth.state.fog_color[0], obs_auth.state.fog_color[1], obs_auth.state.fog_color[2]);
        }
      }
    }

    // Probe FM3 guest-authoritative Ribbon PVS + CWorldCollObjMan dynamic props
    // (SHIFT_FRAME_FLAG_AUTH_WORLD_OIDS). Guarded by (track_gen, ribbon_name, frame_seq).
    out.hidden_world_oids.clear();
    out.hidden_world_oids_hash = 0u;
    out.smashable_bodies.clear();
    out.guest_smashables_authoritative = false;
    out.pvs_total_instances = 0u;
    out.pvs_visible_instances = 0u;
    out.pvs_disturbed_coll_objs = 0u;
    out.pvs_active_zones = {-1, -1, -1, -1, -1, -1};
    {
      fm3_world_oids::Fm3TrackPvsSnapshot pvs_snap{};
      const bool have_pvs = g_world_oids_store.SnapshotForFrame(
          out.track_gen, out.ribbon_name, out.seq, pvs_snap);
      if (have_pvs) {
        out.pvs_total_instances = pvs_snap.total_instances;
        out.pvs_visible_instances = pvs_snap.visible_instances;
        out.pvs_active_zones = pvs_snap.active_zones;
        out.hidden_world_oids = pvs_snap.pvs_hidden_oids;
      }

      std::vector<uint32_t> disturbed_oids;
      uint32_t total_coll_objs = 0u;
      bool have_coll_man = false;
      if (race_sess != 0u) {
        auto rd_u32 = [&](uint32_t addr, uint32_t& val) -> bool {
          if (!GuestReadable(mem, addr, 4u)) return false;
          val = ReadBeU32(mem, addr);
          return true;
        };
        auto rd_u8 = [&](uint32_t addr, uint8_t& val) -> bool {
          if (!GuestReadable(mem, addr, 1u)) return false;
          val = ReadU8(mem, addr);
          return true;
        };
        auto rd_f32 = [&](uint32_t addr, float& val) -> bool {
          if (!GuestReadable(mem, addr, 4u)) return false;
          val = ReadBeF32(mem, addr);
          return true;
        };
        have_coll_man = fm3_world_oids::ExtractFm3WorldCollObjState(
            race_sess, neg_z, rd_u32, rd_u8, rd_f32, disturbed_oids, out.smashable_bodies,
            &total_coll_objs);
        if (have_coll_man) {
          out.guest_smashables_authoritative = true;
          out.pvs_disturbed_coll_objs = static_cast<uint32_t>(disturbed_oids.size());
          out.hidden_world_oids.insert(out.hidden_world_oids.end(), disturbed_oids.begin(),
                                       disturbed_oids.end());
        }
      }

      if (have_pvs || have_coll_man) {
        out.hidden_world_oids_hash = fm3_world_oids::FinalizeHiddenWorldOids(out.hidden_world_oids);
        out.frame_flags |= SHIFT_FRAME_FLAG_AUTH_WORLD_OIDS;
        static uint64_t s_logged_oids_track_gen = UINT64_MAX;
        if (s_logged_oids_track_gen != out.track_gen) {
          s_logged_oids_track_gen = out.track_gen;
          REXLOG_INFO(
              "ForzaTech FM3 AUTH_WORLD_OIDS active ({}): pvs_inst={}/{} hidden_oids={} "
              "coll_objs={} disturbed={} smashables={} hash={:016X} zones=[{},{},{},{},{},{}]",
              out.world_spec, out.pvs_visible_instances, out.pvs_total_instances,
              out.hidden_world_oids.size(), total_coll_objs, out.pvs_disturbed_coll_objs,
              out.smashable_bodies.size(), out.hidden_world_oids_hash, out.pvs_active_zones[0],
              out.pvs_active_zones[1], out.pvs_active_zones[2], out.pvs_active_zones[3],
              out.pvs_active_zones[4], out.pvs_active_zones[5]);
        }
      }
    }

    // Slice C7: Push guest-authoritative driving audio & trigger real FM3 collisions/landings
    // strictly from CWorldCollObjMan disturbed deltas, CCarSubModel damage/detach deltas, and
    // CWheel airborne->grounded transitions (zero fake velocity-decel heuristic!).
    if (audio_in.valid_driving) {
      cobalt::native_audio::forzatech_audio_bridge::UpdateFromGuestScene(audio_in);
#if defined(COBALT_SHIFT_HAS_FORZATECH_AUDIO) && COBALT_SHIFT_HAS_FORZATECH_AUDIO
      if (audio_in.pure_driving && !audio_in.is_rewinding) {
        static cobalt::native_audio::fm3_audio_c7::Fm3GuestCollisionTracker s_coll_tracker;
        const auto coll_ev = s_coll_tracker.Step(
            out.track_gen, out.pvs_disturbed_coll_objs, player_audio_damage,
            player_audio_detached_mask, float(audio_in.speed_mps), player_audio_wheels);
        if (coll_ev.collision) {
          cobalt::native_audio::forzatech_audio_bridge::TriggerCollision(
              coll_ev.rel_speed_mps, audio_in.position, coll_ev.is_vehicle_hit,
              !coll_ev.is_vehicle_hit, int16_t(coll_ev.surface_index), nullptr);
        }
        if (coll_ev.landing) {
          cobalt::native_audio::forzatech_audio_bridge::TriggerLanding(
              coll_ev.landing_speed_mps, 0.35f, audio_in.position, coll_ev.surface_index);
        }
      }
#endif
    } else {
      cobalt::native_audio::forzatech_audio_bridge::NotifyNotDriving();
    }

    // Slice C5: Probe FM3 guest-authoritative grandstand crowds, trackside animated models,
    // particles (Glass/Smoke/Sparks), skidmarks (0x82C23910), and 54-segment driving line.
    out.crowd_spectators.clear();
    out.crowd_layout_hash = 0u;
    out.animated_objects.clear();
    out.anim_bones.clear();
    out.particle_emitters.clear();
    out.particles.clear();
    out.particle_layout_hash = 0u;
    out.skid_quads.clear();
    out.skid_layout_hash = 0u;
    out.driving_line_vertices.clear();
    if (!out.is_showroom) {
      auto rd_u32 = [&](uint32_t addr, uint32_t& val) -> bool {
        if (!GuestReadable(mem, addr, 4u)) return false;
        val = ReadBeU32(mem, addr);
        return true;
      };
      auto rd_u16 = [&](uint32_t addr, uint16_t& val) -> bool {
        if (!GuestReadable(mem, addr, 2u)) return false;
        val = ReadBeU16(mem, addr);
        return true;
      };
      auto rd_u8 = [&](uint32_t addr, uint8_t& val) -> bool {
        if (!GuestReadable(mem, addr, 1u)) return false;
        val = ReadU8(mem, addr);
        return true;
      };
      auto rd_f32 = [&](uint32_t addr, float& val) -> bool {
        if (!GuestReadable(mem, addr, 4u)) return false;
        val = ReadBeF32(mem, addr);
        return true;
      };

      uint32_t pres_addr = 0u, view_addr = 0u;
      const bool have_pres = g_pres_ptr_store.SnapshotForFrame(
          out.track_gen, out.seq, pres_addr, view_addr);
      if (have_pres) {
        if (fm3_vfx_c5::ReadFm3Crowds(pres_addr, neg_z, rd_u32, rd_u16, rd_u8, rd_f32,
                                      out.crowd_spectators, out.crowd_layout_hash)) {
          out.frame_flags |= SHIFT_FRAME_FLAG_AUTH_CROWDS;
        }
        if (fm3_vfx_c5::ReadFm3AnimatedObjects(pres_addr, neg_z, out.real_time_sec,
                                               rd_u32, rd_u8, rd_f32, out.animated_objects)) {
          out.frame_flags |= SHIFT_FRAME_FLAG_AUTH_ANIM_PGEO;
        }
        if (fm3_vfx_c5::ReadFm3Particles(pres_addr, neg_z, rd_u32, rd_u16, rd_u8, rd_f32,
                                         out.particle_emitters, out.particles,
                                         out.particle_layout_hash)) {
          out.frame_flags |= SHIFT_FRAME_FLAG_AUTH_PARTICLES;
        }
      }

      if (fm3_vfx_c5::ReadFm3Skidmarks(fm3_vfx_c5::kSkidMarksGlobal, neg_z,
                                       rd_u32, rd_u16, rd_f32,
                                       out.skid_quads, out.skid_layout_hash)) {
        out.frame_flags |= SHIFT_FRAME_FLAG_AUTH_SKIDMARKS;
      }

      uint32_t rl_render_data = 0u, rl_active = 0u;
      if (rd_u32(fm3_vfx_c5::kRaceLineRenderDataGlobal, rl_render_data) &&
          fm3_vfx_c5::IsPlausibleGuestPtr(rl_render_data)) {
        if (!rd_u32(fm3_vfx_c5::kRaceLineActiveGlobal, rl_active) ||
            !fm3_vfx_c5::IsPlausibleGuestPtr(rl_active)) {
          rl_active = 0u;
          if (have_pres) {
            (void)rd_u32(view_addr + fm3_vfx_c5::kViewRaceLinePtr, rl_active);
          }
        }
        if (fm3_vfx_c5::IsPlausibleGuestPtr(rl_active)) {
          (void)fm3_vfx_c5::ReadFm3DrivingLine(rl_render_data, rl_active, neg_z,
                                               rd_u32, rd_u8, rd_f32,
                                               out.driving_line_vertices);
        }
      }

      static uint64_t s_logged_c5_track_gen = UINT64_MAX;
      if (have_pres && s_logged_c5_track_gen != out.track_gen) {
        s_logged_c5_track_gen = out.track_gen;
        REXLOG_INFO(
            "ForzaTech FM3 C5 VFX active ({}): crowds={} anims={} emitters={} particles={} "
            "skids={} raceline_verts={} flags=0x{:X}",
            out.world_spec, out.crowd_spectators.size(), out.animated_objects.size(),
            out.particle_emitters.size(), out.particles.size(), out.skid_quads.size(),
            out.driving_line_vertices.size(), out.frame_flags);
      }
    }

    const bool host_ui_open = rex::kernel::xam::xeXamIsUIActive();
    out.valid_3d = ShouldAllowNativeValid3d(
        /*has_player=*/out.car_count > 0u || out.is_showroom,
        /*load_game_ready=*/true,
        /*camera_valid=*/have_cam, out.is_showroom, out.is_paused, out.is_rewinding,
        /*game_view_active=*/g_game_view_active.load(std::memory_order_relaxed) || race_sess != 0u,
        g_narrow_view.load(std::memory_order_relaxed), host_ui_open,
        /*world_pass_ever=*/false, /*world_pass_recent=*/false,
        g_map_view_active.load(std::memory_order_relaxed));
    out.pure_driving_stage4 = fm3_hud_c6::Stage4ExitHoldPolicy::IsPureDrivingStage4(
        out.valid_3d, out.is_showroom, out.is_paused, out.is_rewinding, out.player_finished,
        game_mode, out.car_count);
  }

  static void OnDeviceReadyThunk(void* user, const rex::system::NativeVulkanDeviceInfo& info) {
    static_cast<BridgeState*>(user)->OnDeviceReady(info);
  }
  static void OnDeviceShutdownThunk(void* user) {
    static_cast<BridgeState*>(user)->OnDeviceShutdown();
  }
  static bool OnPrepareSwapThunk(void* user, const rex::system::NativePreSwapRequest& req,
                                 rex::system::NativePreSwapResult& out) {
    return static_cast<BridgeState*>(user)->OnPrepareSwap(req, out);
  }
  static void OnFinishSwapThunk(void* user, uint64_t frame_sequence) {
    static_cast<BridgeState*>(user)->OnFinishSwap(frame_sequence);
  }

  void OnDeviceReady(const rex::system::NativeVulkanDeviceInfo& info) {
    vk_info_ = info;
    auto gipa = reinterpret_cast<PFN_vkGetInstanceProcAddr>(info.get_instance_proc_addr);
    auto gdpa = gipa ? reinterpret_cast<PFN_vkGetDeviceProcAddr>(
                           gipa(reinterpret_cast<VkInstance>(info.instance), "vkGetDeviceProcAddr"))
                     : nullptr;
    if (gdpa) {
      auto dev = reinterpret_cast<VkDevice>(info.device);
      vk_create_image_ = reinterpret_cast<PFN_vkCreateImage>(gdpa(dev, "vkCreateImage"));
      vk_destroy_image_ = reinterpret_cast<PFN_vkDestroyImage>(gdpa(dev, "vkDestroyImage"));
      vk_get_mem_reqs_ = reinterpret_cast<PFN_vkGetImageMemoryRequirements>(gdpa(dev, "vkGetImageMemoryRequirements"));
      vk_alloc_mem_ = reinterpret_cast<PFN_vkAllocateMemory>(gdpa(dev, "vkAllocateMemory"));
      vk_free_mem_ = reinterpret_cast<PFN_vkFreeMemory>(gdpa(dev, "vkFreeMemory"));
      vk_bind_mem_ = reinterpret_cast<PFN_vkBindImageMemory>(gdpa(dev, "vkBindImageMemory"));
      vk_create_view_ = reinterpret_cast<PFN_vkCreateImageView>(gdpa(dev, "vkCreateImageView"));
      vk_destroy_view_ = reinterpret_cast<PFN_vkDestroyImageView>(gdpa(dev, "vkDestroyImageView"));
      vk_device_wait_idle_ =
          reinterpret_cast<PFN_vkDeviceWaitIdle>(gdpa(dev, "vkDeviceWaitIdle"));
    }
    if (gipa) {
      vk_get_phys_mem_props_ = reinterpret_cast<PFN_vkGetPhysicalDeviceMemoryProperties>(
          gipa(reinterpret_cast<VkInstance>(info.instance), "vkGetPhysicalDeviceMemoryProperties"));
    }
    have_device_.store(true, std::memory_order_release);
    if (REXCVAR_GET(cobalt_native_renderer) == "native" ||
        dual_cap_state_.load(std::memory_order_acquire) != 0u || IsParityBundleConfigured()) {
      StartInitAsync();
    }
  }

  void StartInitAsync() {
    if (init_started_.exchange(true)) return;
    init_thread_ = std::thread([this]() {
      if (!api_.Load()) return;
      ShiftBorrowedVulkanDesc vk_desc{};
      vk_desc.abi_version = SHIFT_FORZATECH_RENDER_ABI_VERSION;
      vk_desc.instance = vk_info_.instance;
      vk_desc.physical_device = vk_info_.physical_device;
      vk_desc.device = vk_info_.device;
      vk_desc.get_instance_proc_addr =
          reinterpret_cast<ShiftVkGetInstanceProcAddrFn>(vk_info_.get_instance_proc_addr);
      vk_desc.graphics_queue_family = vk_info_.graphics_queue_family;
      vk_desc.graphics_queue = vk_info_.graphics_queue;
      vk_desc.transfer_queue = vk_info_.transfer_queue;
      vk_desc.queue_lock_user = vk_info_.queue_lock_user;
      vk_desc.lock_queue = vk_info_.lock_queue;
      vk_desc.unlock_queue = vk_info_.unlock_queue;
      vk_desc.enabled_features =
          fm3_c8_promotion::ResolveFm3BorrowedVkFeatures(vk_info_.enabled_feature_bits);
      vk_desc.msaa = REXCVAR_GET(cobalt_native_renderer_msaa);
      vk_desc.shadow_size = REXCVAR_GET(cobalt_native_renderer_shadow_size);
      vk_desc.shadow_cascades = REXCVAR_GET(cobalt_native_renderer_shadow_cascades);
      vk_desc.anisotropy = float(REXCVAR_GET(cobalt_native_anisotropy));
      vk_desc.rt_mode = uint8_t(REXCVAR_GET(cobalt_native_renderer_rt));
      vk_desc.quality_preset = uint8_t(REXCVAR_GET(cobalt_native_renderer_quality));
      vk_desc.reverse_z = 1u;
      std::string pcache_u8;
      const auto pcache_path = fm3_c8_promotion::BuildFm3PipelineCachePath(mount_.cache_dir);
      if (!pcache_path.empty()) {
        std::error_code pcec;
        std::filesystem::create_directories(pcache_path.parent_path(), pcec);
        const bool existed = std::filesystem::exists(pcache_path, pcec) &&
                             std::filesystem::file_size(pcache_path, pcec) > 0u;
        pipeline_cache_warm_.store(existed, std::memory_order_relaxed);
        pcache_u8 = pcache_path.string();
        vk_desc.pipeline_cache_path = pcache_u8.c_str();
      }

      ShiftRenderContext* created = nullptr;
      char err[512]{};
      if (api_.create(&vk_desc, &created, err, sizeof(err)) != 0 || !created) {
        REXLOG_ERROR("ForzaTech native renderer create failed: {}", err);
        return;
      }

      std::string game_root_u8 = mount_.game_root.string();
      std::string tu_u8 = mount_.tu_path.string();
      std::string dlc_u8 = mount_.dlc_dir.string();
      std::string disc2_u8 = mount_.disc2_path.string();
      std::vector<std::string> mod_u8;
      const char* mod_ptrs[SHIFT_RENDER_MAX_EXTRA_ROOTS]{};
      for (size_t i = 0; i < mount_.mod_roots.size() && i < SHIFT_RENDER_MAX_EXTRA_ROOTS; ++i) {
        mod_u8.push_back(mount_.mod_roots[i].string());
        mod_ptrs[i] = mod_u8.back().c_str();
      }
      std::string init_track;
      std::string init_ribbon;
      std::string init_car;
      {
        std::lock_guard lock(g_obs_mutex);
        init_track = g_observed_track;
        init_ribbon = g_observed_ribbon;
        init_car = g_observed_player_car;
      }
      const std::string init_world = init_track + "/" + init_ribbon;
      ShiftContentMountDesc md{};
      md.game_root = game_root_u8.c_str();
      md.tu_path = tu_u8.empty() ? nullptr : tu_u8.c_str();
      md.dlc_dir = dlc_u8.empty() ? nullptr : dlc_u8.c_str();
      md.disc2_path = disc2_u8.empty() ? nullptr : disc2_u8.c_str();
      md.mod_root_count = uint32_t(mod_u8.size());
      for (size_t i = 0; i < mod_u8.size(); ++i) md.mod_roots[i] = mod_ptrs[i];
      md.world_name = init_track.c_str();
      md.ribbon_name = init_ribbon.c_str();
      md.title_id = SHIFT_TITLE_FM3;
      md.game_id = "fm3";
      md.tod_index = 0u;
      if (api_.mount_content(created, &md, err, sizeof(err)) != 0) {
        REXLOG_ERROR("ForzaTech FM3 mount_content failed: {}", err);
        api_.destroy(created);
        return;
      }
      if (api_.set_graphics) {
        const ShiftNativeGraphicsDesc init_gfx = BuildNativeGraphicsDesc();
        char gerr[256]{};
        if (api_.set_graphics(created, &init_gfx, gerr, sizeof(gerr)) == 0) {
          applied_gfx_desc_ = init_gfx;
          has_applied_gfx_desc_ = true;
          gfx_debouncer_.MarkApplied(HashGraphicsDesc(init_gfx));
        } else {
          REXLOG_WARN("ForzaTech FM3 init set_graphics warning: {}", gerr);
        }
      }
      if (api_.prewarm_ex) {
        (void)api_.prewarm_ex(created, 1280u, 720u, uint32_t(VK_FORMAT_A2B10G10R10_UNORM_PACK32), 0u,
                              err, sizeof(err));
      }
      if (api_.prime_spawn) {
        uint8_t ready = 0u;
        char perr[256]{};
        if (api_.prime_spawn(created, init_world.c_str(), 0.0, 0.0, 0,
                             init_car.empty() ? nullptr : init_car.c_str(), 0u, &ready, perr,
                             sizeof(perr)) == 0) {
          prime_spawn_ready_.store(ready != 0u, std::memory_order_relaxed);
        }
      }
      if (api_.reset_auto_exposure) {
        api_.reset_auto_exposure(created);
      }
      if (api_.set_session_recording) {
        api_.set_session_recording(created,
                                   session_recording_enabled_.load(std::memory_order_acquire) ? 1u
                                                                                              : 0u);
      }
      {
        std::lock_guard<std::mutex> cl(ctx_mutex_);
        ctx_ = created;
        loaded_world_spec_ = init_world;
      }
      g_renderer_ready.store(true, std::memory_order_release);
      REXLOG_INFO("ForzaTech FM3 native renderer ready (world={}, disc2={})", init_world,
                  disc2_u8.empty() ? "none" : disc2_u8);
    });
  }

  void OnDeviceShutdown() {
    auto& ui4_bridge = cobalt::native_renderer::ui4_bridge::Ui4PassiveBridge::Instance();
    if (ui4_bridge.IsCaptureEnabled()) {
      REXLOG_INFO("[ui4-elide] shutdown elided={} submitted={}",
                  ui4_bridge.xenos_ui4_draws_elided(),
                  ui4_bridge.xenos_ui4_draws_submitted());
    }
    ui4_bridge.SetNativeExecutorReady(false);
    have_device_.store(false, std::memory_order_release);
    g_renderer_ready.store(false, std::memory_order_release);
    dual_cap_state_.store(0u, std::memory_order_release);
    dual_cap_cv_.notify_all();
    if (init_thread_.joinable()) init_thread_.join();
    {
      std::lock_guard<std::mutex> cl(ctx_mutex_);
      if (ctx_ && api_.destroy) {
        api_.destroy(ctx_);
        ctx_ = nullptr;
      }
      has_applied_gfx_desc_ = false;
      gfx_debouncer_.Reset();
      last_damage_by_id_.clear();
      last_livery_by_id_.clear();
      last_livery_hash_by_id_.clear();
      last_gauge_stable_id_ = 0u;
      last_gauge_hash_ = 0u;
    }
    DestroyTargets();
    api_.Unload();
    init_started_.store(false);
  }

  void WaitDeviceIdleLocked() {
    if (vk_device_wait_idle_ && vk_info_.device) {
      if (vk_info_.lock_queue) vk_info_.lock_queue(vk_info_.queue_lock_user, 0u);
      vk_device_wait_idle_(reinterpret_cast<VkDevice>(vk_info_.device));
      if (vk_info_.unlock_queue) vk_info_.unlock_queue(vk_info_.queue_lock_user, 0u);
    }
  }

  bool EnsureTarget(VkColorTarget& t, uint32_t width, uint32_t height, VkFormat format) {
    if (width == 0u || height == 0u) return false;
    if (t.image != VK_NULL_HANDLE && t.width == width && t.height == height &&
        t.format == format) {
      return true;
    }
    auto dev = reinterpret_cast<VkDevice>(vk_info_.device);
    if (!dev || !vk_create_image_ || !vk_alloc_mem_ || !vk_bind_mem_ || !vk_create_view_ ||
        !vk_get_mem_reqs_ || !vk_get_phys_mem_props_) {
      return false;
    }
    if (t.view && vk_destroy_view_) vk_destroy_view_(dev, t.view, nullptr);
    if (t.image && vk_destroy_image_) vk_destroy_image_(dev, t.image, nullptr);
    if (t.memory && vk_free_mem_) vk_free_mem_(dev, t.memory, nullptr);
    t = {};

    VkPhysicalDeviceMemoryProperties mem_props{};
    vk_get_phys_mem_props_(reinterpret_cast<VkPhysicalDevice>(vk_info_.physical_device), &mem_props);

    VkImageCreateInfo ci{};
    ci.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
    ci.imageType = VK_IMAGE_TYPE_2D;
    ci.format = format;
    ci.extent = {width, height, 1};
    ci.mipLevels = 1;
    ci.arrayLayers = 1;
    ci.samples = VK_SAMPLE_COUNT_1_BIT;
    ci.tiling = VK_IMAGE_TILING_OPTIMAL;
    ci.usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT |
               VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    ci.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    ci.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    if (vk_create_image_(dev, &ci, nullptr, &t.image) != VK_SUCCESS) return false;

    VkMemoryRequirements req{};
    vk_get_mem_reqs_(dev, t.image, &req);
    uint32_t mem_type = UINT32_MAX;
    for (uint32_t i = 0; i < mem_props.memoryTypeCount; ++i) {
      if ((req.memoryTypeBits & (1u << i)) &&
          (mem_props.memoryTypes[i].propertyFlags & VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT)) {
        mem_type = i;
        break;
      }
    }
    if (mem_type == UINT32_MAX) {
      vk_destroy_image_(dev, t.image, nullptr);
      t = {};
      return false;
    }
    VkMemoryAllocateInfo ai{};
    ai.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
    ai.allocationSize = req.size;
    ai.memoryTypeIndex = mem_type;
    if (vk_alloc_mem_(dev, &ai, nullptr, &t.memory) != VK_SUCCESS ||
        vk_bind_mem_(dev, t.image, t.memory, 0) != VK_SUCCESS) {
      if (t.memory) vk_free_mem_(dev, t.memory, nullptr);
      vk_destroy_image_(dev, t.image, nullptr);
      t = {};
      return false;
    }
    VkImageViewCreateInfo vi{};
    vi.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
    vi.image = t.image;
    vi.viewType = VK_IMAGE_VIEW_TYPE_2D;
    vi.format = format;
    vi.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    if (vk_create_view_(dev, &vi, nullptr, &t.view) != VK_SUCCESS) {
      vk_free_mem_(dev, t.memory, nullptr);
      vk_destroy_image_(dev, t.image, nullptr);
      t = {};
      return false;
    }
    t.format = format;
    t.width = width;
    t.height = height;
    return true;
  }

  bool EnsureTargets(uint32_t width, uint32_t height) {
    if (width == 0u || height == 0u) return false;
    for (auto& t : targets_) {
      if (!EnsureTarget(t, width, height, VK_FORMAT_A2B10G10R10_UNORM_PACK32)) {
        DestroyTargets();
        return false;
      }
    }
    return true;
  }

  void DestroyTargets() {
    auto dev = reinterpret_cast<VkDevice>(vk_info_.device);
    if (!dev) return;
    for (auto& t : targets_) {
      if (t.view && vk_destroy_view_) vk_destroy_view_(dev, t.view, nullptr);
      if (t.image && vk_destroy_image_) vk_destroy_image_(dev, t.image, nullptr);
      if (t.memory && vk_free_mem_) vk_free_mem_(dev, t.memory, nullptr);
      t = {};
    }
    for (auto& t : hud_targets_) {
      if (t.view && vk_destroy_view_) vk_destroy_view_(dev, t.view, nullptr);
      if (t.image && vk_destroy_image_) vk_destroy_image_(dev, t.image, nullptr);
      if (t.memory && vk_free_mem_) vk_free_mem_(dev, t.memory, nullptr);
      t = {};
    }
  }

  static uint64_t HashGraphicsDesc(const ShiftNativeGraphicsDesc& d) {
    const auto* bytes = reinterpret_cast<const uint8_t*>(&d);
    uint64_t h = 14695981039346656037ull;
    for (size_t i = 0; i < sizeof(d); ++i) {
      h ^= uint64_t(bytes[i]);
      h *= 1099511628211ull;
    }
    return h;
  }

  void SyncHotReloadGraphicsLocked() {
    if (!ctx_ || (!api_.set_graphics && !api_.set_quality)) return;
    if (has_applied_gfx_desc_ && (++gfx_poll_counter_ & 3u) != 0u) return;
    const ShiftNativeGraphicsDesc gfx = BuildNativeGraphicsDesc();
    const uint64_t desired_hash = HashGraphicsDesc(gfx);
    const uint64_t now_ns = uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(
                                         std::chrono::steady_clock::now().time_since_epoch())
                                         .count());
    if (!gfx_debouncer_.ShouldApply(desired_hash, now_ns, fm3_c8_promotion::kGraphicsDebounceNs)) {
      return;
    }
    const bool need_idle =
        !has_applied_gfx_desc_ || gfx.msaa != applied_gfx_desc_.msaa ||
        gfx.shadow_size != applied_gfx_desc_.shadow_size ||
        gfx.shadow_cascades != applied_gfx_desc_.shadow_cascades ||
        gfx.texture_cap != applied_gfx_desc_.texture_cap ||
        gfx.rt_mode != applied_gfx_desc_.rt_mode || gfx.ssr != applied_gfx_desc_.ssr ||
        gfx.ssao != applied_gfx_desc_.ssao ||
        gfx.contact_shadows != applied_gfx_desc_.contact_shadows ||
        gfx.volumetric_fog != applied_gfx_desc_.volumetric_fog ||
        gfx.velocity_blur != applied_gfx_desc_.velocity_blur ||
        gfx.quality_preset != applied_gfx_desc_.quality_preset ||
        std::fabs(gfx.anisotropy - applied_gfx_desc_.anisotropy) > 0.05f ||
        std::fabs(gfx.mip_bias - applied_gfx_desc_.mip_bias) > 1e-3f;
    char err[256]{};
    if (api_.set_graphics) {
      if (need_idle) WaitDeviceIdleLocked();
      if (api_.set_graphics(ctx_, &gfx, err, sizeof(err)) == 0) {
        applied_gfx_desc_ = gfx;
        has_applied_gfx_desc_ = true;
        gfx_debouncer_.MarkApplied(desired_hash);
        if (need_idle) {
          last_depth_view_.store(0u, std::memory_order_relaxed);
          last_motion_view_.store(0u, std::memory_order_relaxed);
        }
      } else {
        REXLOG_WARN("ForzaTech FM3 set_graphics failed: {}", err);
      }
    } else if (api_.set_quality) {
      WaitDeviceIdleLocked();
      if (api_.set_quality(ctx_, gfx.msaa, gfx.shadow_size, gfx.shadow_cascades, gfx.rt_mode,
                           gfx.quality_preset, err, sizeof(err)) == 0) {
        applied_gfx_desc_ = gfx;
        has_applied_gfx_desc_ = true;
        gfx_debouncer_.MarkApplied(desired_hash);
      } else {
        REXLOG_WARN("ForzaTech FM3 set_quality failed: {}", err);
      }
    }
  }

  static int ReadNativeFmvAudioThunk(void* user, float* out_lr, int frames) {
    auto* self = static_cast<BridgeState*>(user);
    if (!self || !g_native_fmv_active.load(std::memory_order_acquire) ||
        !self->api_.fmv_read_audio_stereo) {
      return 0;
    }
    std::lock_guard<std::mutex> cl(self->ctx_mutex_);
    if (!self->ctx_) return 0;
    return self->api_.fmv_read_audio_stereo(self->ctx_, out_lr, frames);
  }

  bool TryOpenNativeFmv(std::string_view guest_path, bool skip_requested) {
    if (!REXCVAR_GET(cobalt_native_fmv) || skip_requested) return false;
    const std::string vpath = fm3_c8_promotion::NormalizeFm3FmvVfsPath(guest_path);
    if (vpath.empty()) return false;
    std::lock_guard<std::mutex> cl(ctx_mutex_);
    if (!ctx_ || !api_.fmv_update || !api_.fmv_record_frame) return false;
    char err[256]{};
    int32_t rc = -1;
    if (api_.fmv_open_vfs) {
      rc = api_.fmv_open_vfs(ctx_, vpath.c_str(), "EN", 1280u, 720u, 0u, err, sizeof(err));
    }
    if (rc != 0 && api_.fmv_open_file && !mount_.game_root.empty()) {
      const auto host_path = mount_.game_root / std::filesystem::path(vpath);
      std::error_code ec;
      if (std::filesystem::exists(host_path, ec)) {
        rc = api_.fmv_open_file(ctx_, host_path.string().c_str(), "EN", 1280u, 720u, 0u, err,
                                sizeof(err));
      }
    }
    if (rc != 0) {
      REXLOG_WARN("ForzaTech FM3 native WMV9 FMV open failed ({}): {}", vpath, err);
      return false;
    }
    has_fmv_clock_ = false;
    g_native_fmv_finished.store(false, std::memory_order_release);
    g_native_fmv_active.store(true, std::memory_order_release);
    cobalt::guest_native::SetNativeFmvAudioSource(&ReadNativeFmvAudioThunk, this);
    REXLOG_INFO("ForzaTech FM3 native WMV9 FMV started via VFS: {}", vpath);
    return true;
  }

  void CloseNativeFmv() {
    const bool was_active = g_native_fmv_active.exchange(false, std::memory_order_acq_rel);
    cobalt::guest_native::SetNativeFmvAudioSource(nullptr, nullptr);
    has_fmv_clock_ = false;
    if (was_active) {
      std::lock_guard<std::mutex> cl(ctx_mutex_);
      if (ctx_ && api_.fmv_close) {
        api_.fmv_close(ctx_);
      }
    }
  }

  void ExecuteRecordFmv(void* vk_cmd, const RecordPayload& p) {
    std::lock_guard<std::mutex> cl(ctx_mutex_);
    if (!ctx_ || !api_.fmv_record_frame) return;
    ShiftRenderTargetDesc td{};
    td.cmd = vk_cmd;
    td.color_image = reinterpret_cast<ShiftVkObject>(p.target.image);
    td.color_view = reinterpret_cast<ShiftVkObject>(p.target.view);
    td.color_format = uint32_t(VK_FORMAT_A2B10G10R10_UNORM_PACK32);
    td.color_final_layout = uint32_t(VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    td.width = p.target.width;
    td.height = p.target.height;
    char err[256]{};
    if (api_.fmv_record_frame(ctx_, &td, err, sizeof(err)) != 0) {
      REXLOG_WARN("ForzaTech FM3 native FMV record_frame failed: {}", err);
    }
  }

  static void RecordCallbackThunk(void* vk_cmd, void* user) {
    auto* p = static_cast<RecordPayload*>(user);
    if (!p || !p->self) return;
    if (p->is_fmv) {
      p->self->ExecuteRecordFmv(vk_cmd, *p);
      return;
    }
    p->self->ExecuteRecord(vk_cmd, *p);
  }

  void ExecuteRecord(void* vk_cmd, const RecordPayload& p) {
    std::lock_guard<std::mutex> cl(ctx_mutex_);
    if (!ctx_ || !api_.record_frame) return;

    SyncHotReloadGraphicsLocked();

    // Hot-swap FM3 circuit track/ribbon when guest loads a new track!
    if (!p.snap.world_spec.empty() && p.snap.world_spec != loaded_world_spec_ && api_.set_world) {
      char werr[256]{};
      if (api_.set_world(ctx_, p.snap.world_spec.c_str(), p.snap.eye_d[0], p.snap.eye_d[2], werr,
                         sizeof(werr)) == 0) {
        loaded_world_spec_ = p.snap.world_spec;
        last_damage_by_id_.clear();
        last_livery_by_id_.clear();
        last_livery_hash_by_id_.clear();
        last_gauge_stable_id_ = 0u;
        last_gauge_hash_ = 0u;
        if (api_.reset_auto_exposure) api_.reset_auto_exposure(ctx_);
        REXLOG_INFO("ForzaTech FM3 switched world to {}", loaded_world_spec_);
      } else {
        REXLOG_WARN("ForzaTech FM3 set_world({}) failed: {}", p.snap.world_spec, werr);
        loaded_world_spec_ = p.snap.world_spec;  // Avoid retrying every frame.
      }
    } else if (p.exposure_reset && api_.reset_auto_exposure) {
      api_.reset_auto_exposure(ctx_);
    }

    // Slice C4: sync per-car damage_ex, BC1/BC3 2048^2/1024^2 liveries, and
    // player 512x288 Dash_*.zip DigitalGaugeTexture (submat == 16u).
    if (p.snap.car_count > 0u) {
      auto* ks = rex::system::kernel_state();
      auto* mem = ks ? ks->memory() : nullptr;
      if (mem) {
        ScopedReadablePageCache page_cache_scope(g_tl_page_cache, mem, mem->access_epoch(),
                                                 mem->access_epochs());
        auto map_guest = [&](uint32_t addr, uint32_t byte_len) -> const uint8_t* {
          if (!addr || !byte_len || !GuestReadable(mem, addr, byte_len)) return nullptr;
          return mem->TranslateVirtual<const uint8_t*>(addr);
        };

        if (api_.set_car_damage_ex || api_.set_car_damage) {
          for (uint32_t ci = 0u; ci < p.snap.car_count; ++ci) {
            const auto& dmg = p.snap.car_damages[ci];
            if (!dmg.valid || !dmg.stable_id) continue;
            if (api_.has_car_asset && api_.has_car_asset(ctx_, dmg.stable_id) == 0) continue;
            const auto it = last_damage_by_id_.find(dmg.stable_id);
            const auto prev = (it != last_damage_by_id_.end()) ? it->second
                                                               : fm3_car_c4::Fm3CarDamageSnapshot{};
            bool glass_changed = false;
            for (int g = 0; g < 5; ++g) {
              if (std::fabs(dmg.glass_damage[g] - prev.glass_damage[g]) > 0.005f) {
                glass_changed = true;
              }
            }
            if (!prev.valid || std::fabs(dmg.overall_damage - prev.overall_damage) > 0.005f ||
                dmg.detached_mask != prev.detached_mask ||
                dmg.glass_broken_mask != prev.glass_broken_mask || glass_changed ||
                std::fabs(dmg.body_dirt - prev.body_dirt) > 0.02f ||
                std::fabs(dmg.tyre_dirt - prev.tyre_dirt) > 0.02f) {
              if (api_.set_car_damage_ex) {
                ShiftCarDamageDesc desc{};
                desc.body_dirt = dmg.body_dirt;
                desc.tyre_dirt = dmg.tyre_dirt;
                desc.overall_damage = dmg.overall_damage;
                desc.detached_mask = dmg.detached_mask;
                desc.glass_broken_mask = dmg.glass_broken_mask;
                for (int g = 0; g < 5; ++g) desc.glass_damage[g] = dmg.glass_damage[g];
                api_.set_car_damage_ex(ctx_, dmg.stable_id, &desc);
              } else if (api_.set_car_damage) {
                api_.set_car_damage(ctx_, dmg.stable_id, dmg.body_dirt, dmg.tyre_dirt,
                                    dmg.overall_damage, dmg.detached_mask);
              }
              last_damage_by_id_[dmg.stable_id] = dmg;
            }
          }
        }

        if (api_.set_car_livery_blocks || api_.set_car_livery_rgba) {
          uint32_t livery_uploads = 0u;
          for (uint32_t ci = 0u; ci < p.snap.car_count && livery_uploads < 1u; ++ci) {
            const auto& liv = p.snap.liveries[ci];
            const uint64_t sid = p.snap.cars[ci].stable_id;
            if (!sid) continue;
            const auto it = last_livery_by_id_.find(sid);
            const auto prev = (it != last_livery_by_id_.end()) ? it->second
                                                               : fm3_car_c4::Fm3GuestTextureDesc{};
            if (liv.valid) {
              if (api_.has_car_asset && api_.has_car_asset(ctx_, sid) == 0) continue;
              const bool desc_changed =
                  (!prev.valid || liv.base_addr != prev.base_addr ||
                   liv.data_format != prev.data_format || liv.width != prev.width ||
                   liv.height != prev.height || liv.pitch_px != prev.pitch_px ||
                   liv.tiled != prev.tiled);
              // Re-check payload periodically (every 30 frames) in case GPU vinyl bake resolved
              // in-place into the same address after initial upload.
              const bool periodic_recheck = ((p.snap.seq + ci) % 30u) == 0u;
              if (!desc_changed && !periodic_recheck) continue;
              uint32_t fmt = SHIFT_LIVERY_FMT_RGBA8;
              if (fm3_car_c4::ExtractFm3XenosTextureBlocks(liv, map_guest, livery_scratch_, fmt)) {
                const uint64_t h = fm3_car_c4::HashTextureSample64(livery_scratch_);
                const auto hit = last_livery_hash_by_id_.find(sid);
                if (!desc_changed && hit != last_livery_hash_by_id_.end() && hit->second == h) {
                  continue;
                }
                char lerr[256]{};
                bool uploaded = false;
                if (api_.set_car_livery_blocks) {
                  uploaded =
                      (api_.set_car_livery_blocks(ctx_, sid, livery_scratch_.data(),
                                                  livery_scratch_.size(), liv.width, liv.height,
                                                  fmt, lerr, sizeof(lerr)) == 0);
                } else if (api_.set_car_livery_rgba && fmt == SHIFT_LIVERY_FMT_RGBA8) {
                  uploaded = (api_.set_car_livery_rgba(ctx_, sid, livery_scratch_.data(), liv.width,
                                                       liv.height, lerr, sizeof(lerr)) == 0);
                }
                if (uploaded) {
                  last_livery_by_id_[sid] = liv;
                  last_livery_hash_by_id_[sid] = h;
                  ++livery_uploads;
                }
              }
            } else if (prev.valid && api_.clear_car_livery) {
              api_.clear_car_livery(ctx_, sid);
              last_livery_by_id_.erase(sid);
              last_livery_hash_by_id_.erase(sid);
            }
          }
        }

        if ((api_.set_car_digital_gauge_rgba || api_.set_car_digital_gauge_blocks) &&
            p.snap.player_digital_gauge.valid && p.snap.player_digital_gauge.stable_id != 0u) {
          const auto& dg = p.snap.player_digital_gauge;
          if (!api_.has_car_asset || api_.has_car_asset(ctx_, dg.stable_id) != 0) {
            uint32_t fmt = SHIFT_LIVERY_FMT_RGBA8;
            if (fm3_car_c4::ExtractFm3XenosTextureBlocks(dg, map_guest, gauge_scratch_, fmt) &&
                fmt == SHIFT_LIVERY_FMT_RGBA8) {
              const uint64_t gh = fm3_car_c4::HashTextureSample64(gauge_scratch_);
              if (dg.stable_id != last_gauge_stable_id_ || gh != last_gauge_hash_) {
                char gerr[256]{};
                int32_t rc = -1;
                if (api_.set_car_digital_gauge_rgba) {
                  rc = api_.set_car_digital_gauge_rgba(ctx_, dg.stable_id, gauge_scratch_.data(),
                                                       dg.width, dg.height, gerr, sizeof(gerr));
                } else if (api_.set_car_digital_gauge_blocks) {
                  rc = api_.set_car_digital_gauge_blocks(ctx_, dg.stable_id, gauge_scratch_.data(),
                                                         gauge_scratch_.size(), dg.width, dg.height,
                                                         fmt, gerr, sizeof(gerr));
                }
                if (rc == 0) {
                  last_gauge_stable_id_ = dg.stable_id;
                  last_gauge_hash_ = gh;
                }
              }
            }
          }
        }
      }
    }

    ShiftFrameDesc fd{};
    fd.frame_seq = p.snap.seq;
    std::memcpy(fd.view_proj_d, p.snap.view_proj_d, sizeof(fd.view_proj_d));
    std::memcpy(fd.eye_d, p.snap.eye_d, sizeof(fd.eye_d));
    fd.near_plane = p.snap.near_plane;
    fd.far_plane = p.snap.far_plane;
    fd.proj00 = p.snap.proj00;
    fd.proj11 = p.snap.proj11;
    if (p.target.width > 0u && p.target.height > 0u) {
      fd.jitter_uv_x = p.jitter_x / float(p.target.width);
      fd.jitter_uv_y = p.jitter_y / float(p.target.height);
    }
    fd.time_of_day_sec = p.snap.time_of_day_sec;
    fd.tod_index = 0u;
    fd.real_time_sec = p.snap.real_time_sec;
    fd.dt_sec = p.snap.dt_sec;
    fd.is_paused = p.snap.is_paused ? 1u : 0u;
    fd.is_showroom = p.snap.is_showroom ? 1u : 0u;
    fd.rearview_mirror_enabled = p.snap.rearview_mirror_enabled ? 1u : 0u;
    fd.want_motion_vectors = p.want_motion ? 1u : 0u;
    fd.track_id = p.snap.track_id;
    fd.game_mode = p.snap.game_mode;
    fd.camera_mode = p.snap.camera_mode;
    fd.gameplay_phase = MapFm3GameplayPhase(p.snap.is_showroom, p.snap.game_mode);
    fd.is_rewinding = p.snap.is_rewinding ? 1u : 0u;
    fd.race_started = p.snap.race_started ? 1u : 0u;
    fd.frame_flags = p.snap.frame_flags;
    uint8_t pfx = 0u;
    if (!REXCVAR_GET(cobalt_native_motion_blur) || p.snap.is_paused || p.snap.is_showroom) {
      pfx |= SHIFT_POST_FX_DISABLE_MOTION_BLUR;
    }
    if (!REXCVAR_GET(cobalt_native_bloom)) pfx |= SHIFT_POST_FX_DISABLE_BLOOM;
    if (!REXCVAR_GET(cobalt_native_dof)) pfx |= SHIFT_POST_FX_DISABLE_DOF;
    if (p.want_motion) pfx |= SHIFT_POST_FX_TEMPORAL_UPSCALER;
    if (p.camera_cut) pfx |= SHIFT_POST_FX_CAMERA_CUT;
    fd.post_fx_flags = pfx;
    fd.hud_only_diff_mode = p.hud_only_diff ? 1u : (p.separate_hud_overlay ? 2u : 0u);
    fd.race_time_s = p.snap.race_time_s;
    if (p.snap.rearview_mirror_enabled) {
      std::memcpy(fd.mirror_vp, p.snap.mirror_vp, sizeof(fd.mirror_vp));
      std::memcpy(fd.mirror_eye, p.snap.mirror_eye, sizeof(fd.mirror_eye));
    }
    fd.car_count = p.snap.car_count;
    fd.cars = p.snap.cars;
    if (p.snap.auth_lighting.valid) {
      fd.auth_lighting = &p.snap.auth_lighting;
    }
    if ((p.snap.frame_flags & SHIFT_FRAME_FLAG_AUTH_WORLD_OIDS) != 0u) {
      fd.hidden_world_oid_count = static_cast<uint32_t>(p.snap.hidden_world_oids.size());
      fd.hidden_world_oids =
          p.snap.hidden_world_oids.empty() ? nullptr : p.snap.hidden_world_oids.data();
      fd.hidden_world_oids_hash = p.snap.hidden_world_oids_hash;
    }
    if (p.snap.guest_smashables_authoritative) {
      fd.guest_smashables_authoritative = 1u;
      fd.smashable_body_count = static_cast<uint32_t>(p.snap.smashable_bodies.size());
      fd.smashable_bodies =
          p.snap.smashable_bodies.empty() ? nullptr : p.snap.smashable_bodies.data();
    }
    if ((p.snap.frame_flags & SHIFT_FRAME_FLAG_AUTH_CROWDS) != 0u) {
      fd.crowd_spectator_count = static_cast<uint32_t>(p.snap.crowd_spectators.size());
      fd.crowd_spectators =
          p.snap.crowd_spectators.empty() ? nullptr : p.snap.crowd_spectators.data();
      fd.crowd_layout_hash = p.snap.crowd_layout_hash;
    }
    if ((p.snap.frame_flags & SHIFT_FRAME_FLAG_AUTH_ANIM_PGEO) != 0u) {
      fd.animated_object_count = static_cast<uint32_t>(p.snap.animated_objects.size());
      fd.animated_objects =
          p.snap.animated_objects.empty() ? nullptr : p.snap.animated_objects.data();
      fd.anim_bone_count = static_cast<uint32_t>(p.snap.anim_bones.size());
      fd.anim_bones = p.snap.anim_bones.empty() ? nullptr : p.snap.anim_bones.data();
    }
    if ((p.snap.frame_flags & SHIFT_FRAME_FLAG_AUTH_PARTICLES) != 0u) {
      fd.particle_emitter_count = static_cast<uint32_t>(p.snap.particle_emitters.size());
      fd.particle_emitters =
          p.snap.particle_emitters.empty() ? nullptr : p.snap.particle_emitters.data();
      fd.particle_count = static_cast<uint32_t>(p.snap.particles.size());
      fd.particles = p.snap.particles.empty() ? nullptr : p.snap.particles.data();
      fd.particle_layout_hash = p.snap.particle_layout_hash;
    }
    if ((p.snap.frame_flags & SHIFT_FRAME_FLAG_AUTH_SKIDMARKS) != 0u) {
      fd.skid_quad_count = static_cast<uint32_t>(p.snap.skid_quads.size());
      fd.skid_quads = p.snap.skid_quads.empty() ? nullptr : p.snap.skid_quads.data();
      fd.skid_layout_hash = p.snap.skid_layout_hash;
    }
    if (!p.snap.driving_line_vertices.empty()) {
      fd.driving_line_vertex_count = static_cast<uint32_t>(p.snap.driving_line_vertices.size());
      fd.driving_line_vertices = p.snap.driving_line_vertices.data();
    }
    ShiftDrivingHudState hud_local{};
    ShiftCircuitHudExt circuit_hud_local = p.snap.circuit_hud_ext;
    if (p.draw_native_hud) {
      hud_local = p.snap.hud;
      hud_local.blips = p.snap.hud_blips;
      hud_local.leaderboard =
          (p.snap.hud_leaderboard_count > 0u) ? p.snap.hud_leaderboard : nullptr;
      hud_local.leaderboard_count = p.snap.hud_leaderboard_count;
      fd.hud = &hud_local;
      fd.circuit_hud_ext = &circuit_hud_local;
    }

    ShiftRenderTargetDesc td{};
    td.cmd = vk_cmd;
    td.color_image = reinterpret_cast<ShiftVkObject>(p.target.image);
    td.color_view = reinterpret_cast<ShiftVkObject>(p.target.view);
    td.color_format = uint32_t(VK_FORMAT_A2B10G10R10_UNORM_PACK32);
    td.color_final_layout = uint32_t(VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    td.width = p.target.width;
    td.height = p.target.height;

    if (cobalt::native_renderer::ui4_bridge::Ui4PassiveBridge::Instance().IsCaptureEnabled() &&
        api_.submit_ui4_stream) {
      ShiftUi4FixedFuncCommandStream ui4_stream{};
      std::vector<uint8_t> ui4_bytes;
      if (ui4_stream_latch_.SelectForFrame(p.ui4_frame_seq, p.ui4_lockstep_exact, ui4_stream,
                                           ui4_bytes)) {
        char ui4_err[256]{};
        if (api_.submit_ui4_stream(ctx_, &ui4_stream, ui4_err, sizeof(ui4_err)) != 0) {
          REXLOG_WARN("ForzaTech FM3 submit_ui4_stream failed: {}", ui4_err);
        }
      }
    }

    ShiftRenderFrameOutput info{};
    char err[256]{};
    if (api_.record_frame(ctx_, &fd, &td, &info, err, sizeof(err)) != 0) {
      REXLOG_WARN("ForzaTech FM3 record_frame failed: {}", err);
    } else {
      if (info.adapted_luminance > 0.0f) {
        last_adapted_lum_.store(info.adapted_luminance, std::memory_order_relaxed);
      }
      last_depth_view_.store(info.depth_view, std::memory_order_release);
      last_motion_view_.store(info.motion_view, std::memory_order_release);
      last_depth_w_.store(info.depth_width, std::memory_order_release);
      last_depth_h_.store(info.depth_height, std::memory_order_release);
      if (p.separate_hud_overlay && api_.record_hud_overlay && p.hud_target.image &&
          p.hud_target.view) {
        fd.hud = &hud_local;
        ShiftRenderTargetDesc hud_td{};
        hud_td.cmd = vk_cmd;
        hud_td.color_image = reinterpret_cast<ShiftVkObject>(p.hud_target.image);
        hud_td.color_view = reinterpret_cast<ShiftVkObject>(p.hud_target.view);
        hud_td.color_format = uint32_t(VK_FORMAT_R8G8B8A8_UNORM);
        hud_td.color_final_layout = uint32_t(VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
        hud_td.width = p.hud_target.width;
        hud_td.height = p.hud_target.height;
        char hud_err[256]{};
        if (api_.record_hud_overlay(ctx_, &fd, &hud_td, hud_err, sizeof(hud_err)) != 0) {
          REXLOG_WARN("ForzaTech FM3 record_hud_overlay failed: {}", hud_err);
        }
      }
    }
  }

  bool OnPrepareSwap(const rex::system::NativePreSwapRequest& req,
                     rex::system::NativePreSwapResult& out) {
    const uint32_t cap_st = dual_cap_state_.load(std::memory_order_acquire);
    const bool parity_force = ShouldForceLockstepForParity(req.frame_sequence);
    const bool renderer_native = (REXCVAR_GET(cobalt_native_renderer) == "native");
    if (!renderer_native && cap_st == 0u && !parity_force) return false;
    if (!init_started_.load(std::memory_order_acquire)) StartInitAsync();
    if (!g_renderer_ready.load(std::memory_order_acquire)) return false;

    // Native WMV9 FMV playback path (via shift_fmv_open_vfs).
    if (g_native_fmv_active.load(std::memory_order_acquire) && api_.fmv_update &&
        api_.fmv_record_frame) {
      const auto fmv_now = std::chrono::steady_clock::now();
      double fmv_dt = 1.0 / 60.0;
      if (has_fmv_clock_) {
        fmv_dt = std::clamp(std::chrono::duration<double>(fmv_now - last_fmv_tp_).count(), 0.001,
                            0.1);
      }
      last_fmv_tp_ = fmv_now;
      has_fmv_clock_ = true;
      uint8_t finished = 0u;
      {
        std::lock_guard<std::mutex> cl(ctx_mutex_);
        if (ctx_) {
          (void)api_.fmv_update(ctx_, fmv_dt, 1u, &finished);
        }
      }
      if (finished != 0u) {
        g_native_fmv_finished.store(true, std::memory_order_release);
        CloseNativeFmv();
      } else if (EnsureTargets(req.width, req.height)) {
        const size_t slot = size_t(target_cursor_++ % kTargetCount);
        RecordPayload& payload = payloads_[slot];
        payload = {};
        payload.self = this;
        payload.target = targets_[slot];
        payload.is_fmv = true;
        out = {};
        out.active = true;
        out.record_callback = &RecordCallbackThunk;
        out.record_user = &payload;
        out.color_image = reinterpret_cast<uint64_t>(targets_[slot].image);
        out.color_view = reinterpret_cast<uint64_t>(targets_[slot].view);
        out.render_width = req.width;
        out.render_height = req.height;
        out.display_width = req.width;
        out.display_height = req.height;
        return true;
      }
    }

    uint32_t compare_mode = REXCVAR_GET(cobalt_native_renderer_compare);
    if (cap_st == 1u) {
      if (dual_cap_warmup_left_ > 1u) {
        --dual_cap_warmup_left_;
        return false;
      }
      if (dual_cap_warmup_left_ == 1u) {
        --dual_cap_warmup_left_;
        compare_mode = 3u;
      } else {
        compare_mode = 3u;
        dual_cap_target_seq_.store(req.frame_sequence, std::memory_order_release);
        dual_cap_state_.store(2u, std::memory_order_release);
      }
    } else if (cap_st >= 2u || parity_force) {
      compare_mode = 3u;
    }

    SceneSnapshot snap{};
    bool found = false;
    {
      std::lock_guard<std::mutex> rl(ring_mutex_);
      const uint64_t latest = latest_ring_seq_.load(std::memory_order_acquire);
      if (latest > 0u) {
        const size_t exact = size_t(req.frame_sequence % kRingSize);
        if (ring_[exact].seq == req.frame_sequence && ring_[exact].valid_3d) {
          snap = ring_[exact];
          found = true;
        } else {
          const size_t newest = size_t(latest % kRingSize);
          if (ring_[newest].valid_3d) {
            snap = ring_[newest];
            found = true;
          }
        }
      }
    }
    if (!found || !snap.valid_3d) {
      cobalt::native_renderer::ui4_bridge::Ui4PassiveBridge::Instance().SetNativeExecutorReady(
          false);
      return false;
    }

    uint32_t display_w = req.width;
    uint32_t display_h = req.height;
    uint32_t render_w = req.width;
    uint32_t render_h = req.height;
    bool pre_scaled = false;
    if (compare_mode == 0u && cap_st == 0u) {
      const uint32_t cfg_w = REXCVAR_GET(cobalt_native_target_width);
      const uint32_t cfg_h = REXCVAR_GET(cobalt_native_target_height);
      if (cfg_w >= 320u && cfg_h >= 180u) {
        display_w = cfg_w;
        display_h = cfg_h;
      }
      const uint32_t pct = std::clamp(REXCVAR_GET(cobalt_native_render_scale_pct), 25u, 200u);
      render_w = std::max(320u, ((display_w * pct) / 100u) & ~1u);
      render_h = std::max(180u, ((display_h * pct) / 100u) & ~1u);
      pre_scaled = (render_w != display_w || render_h != display_h);
    }
    if (!EnsureTargets(render_w, render_h)) return false;
    if (display_w > 0u && display_h > 0u) {
      g_native_active_aspect.store(float(display_w) / float(display_h), std::memory_order_relaxed);
    }

    const size_t slot = size_t(target_cursor_++ % kTargetCount);
    RecordPayload& payload = payloads_[slot];
    payload.self = this;
    payload.is_fmv = false;
    payload.target = targets_[slot];
    payload.hud_target = {};
    payload.snap = snap;
    payload.want_motion = req.want_motion_vectors;
    const double dx = snap.eye_d[0] - prev_eye_d_[0];
    const double dy = snap.eye_d[1] - prev_eye_d_[1];
    const double dz = snap.eye_d[2] - prev_eye_d_[2];
    const double d2 = dx * dx + dy * dy + dz * dz;
    payload.camera_cut = !has_prev_eye_ || d2 > 100.0 || snap.camera_mode != prev_camera_mode_ ||
                         snap.is_showroom != prev_showroom_;
    payload.exposure_reset =
        !has_prev_eye_ || d2 > 10000.0 || snap.is_showroom != prev_showroom_;
    prev_eye_d_[0] = snap.eye_d[0];
    prev_eye_d_[1] = snap.eye_d[1];
    prev_eye_d_[2] = snap.eye_d[2];
    prev_camera_mode_ = snap.camera_mode;
    prev_showroom_ = snap.is_showroom;
    has_prev_eye_ = true;

    const bool host_ui_open = rex::kernel::xam::xeXamIsUIActive();
    bool holding_stage4_exit = false;
    {
      std::lock_guard<std::mutex> sl(stage4_mutex_);
      holding_stage4_exit = stage4_policy_.ConsumeExitHoldForSwap(req.has_hud);
    }
    bool ui4_stream_active = false;
    {
      auto& ui4_bridge = cobalt::native_renderer::ui4_bridge::Ui4PassiveBridge::Instance();
      ui4_bridge.SetNativeExecutorReady(api_.submit_ui4_stream != nullptr);
      if (ui4_bridge.IsCaptureEnabled() && api_.submit_ui4_stream != nullptr) {
        ui4_stream_active = ui4_stream_latch_.HasAnyNonEmpty();
      }
    }
    payload.hud_only_diff = (compare_mode == 4u || compare_mode == 5u);
    payload.ui4_frame_seq = req.frame_sequence;
    payload.ui4_lockstep_exact = (compare_mode != 0u || cap_st != 0u);
    payload.draw_native_hud =
        !ui4_stream_active &&
        ShouldDrawNativeHud(compare_mode, cap_st != 0u,
                            REXCVAR_GET(cobalt_native_renderer_bypass_stage),
                            g_full_bypass_active.load(std::memory_order_acquire),
                            holding_stage4_exit, snap.pure_driving_stage4, req.has_hud,
                            snap.hud.enabled != 0u);
    payload.separate_hud_overlay = false;
    if (compare_mode == 0u && !host_ui_open && payload.draw_native_hud &&
        api_.record_hud_overlay && req.want_motion_vectors) {
      if (EnsureTarget(hud_targets_[slot], render_w, render_h, VK_FORMAT_R8G8B8A8_UNORM)) {
        payload.separate_hud_overlay = true;
        payload.hud_target = hud_targets_[slot];
      }
    }
    payload.jitter_x = req.jitter_x;
    payload.jitter_y = req.jitter_y;

    out = {};
    out.active = true;
    out.record_callback = &RecordCallbackThunk;
    out.record_user = &payload;
    out.color_image = reinterpret_cast<uint64_t>(targets_[slot].image);
    out.color_view = reinterpret_cast<uint64_t>(targets_[slot].view);
    out.native_hud_view =
        payload.separate_hud_overlay ? reinterpret_cast<uint64_t>(hud_targets_[slot].view) : 0u;
    out.render_width = render_w;
    out.render_height = render_h;
    out.display_width = display_w;
    out.display_height = display_h;
    out.pre_scaled_render = pre_scaled;
    out.suppress_swap_post_aa = req.want_motion_vectors;
    out.adapted_luminance = last_adapted_lum_.load(std::memory_order_relaxed);
    out.near_plane = snap.near_plane;
    out.far_plane = snap.far_plane;
    out.fov_y = snap.fov_y;
    out.jitter_x = req.jitter_x;
    out.jitter_y = req.jitter_y;
    out.cut = payload.camera_cut;
    out.compare_mode = compare_mode;
    out.compare_split = float(REXCVAR_GET(cobalt_native_renderer_compare_split));
    out.skip_hud_composite = fm3_c8_promotion::ComputeFm3SkipHudComposite(
        host_ui_open, payload.draw_native_hud, payload.separate_hud_overlay, compare_mode);
    if (compare_mode == 0u && req.want_motion_vectors &&
        last_depth_w_.load(std::memory_order_acquire) == render_w &&
        last_depth_h_.load(std::memory_order_acquire) == render_h) {
      out.depth_view = last_depth_view_.load(std::memory_order_acquire);
      out.motion_view = last_motion_view_.load(std::memory_order_acquire);
    }

    if (dual_cap_state_.load(std::memory_order_acquire) == 2u) {
      std::lock_guard<std::mutex> dlk(dual_cap_mutex_);
      dual_cap_meta_ = {};
      dual_cap_meta_.frame_seq = req.frame_sequence;
      dual_cap_meta_.track_id = snap.track_id;
      dual_cap_meta_.game_mode = snap.game_mode;
      dual_cap_meta_.camera_mode = snap.camera_mode;
      dual_cap_meta_.width = render_w;
      dual_cap_meta_.height = render_h;
      dual_cap_meta_.time_of_day_sec = snap.time_of_day_sec;
      dual_cap_meta_.is_paused = snap.is_paused;
      dual_cap_meta_.is_showroom = snap.is_showroom;
      dual_cap_meta_.valid = true;
      std::memcpy(dual_cap_meta_.eye_world, snap.eye_d, sizeof(dual_cap_meta_.eye_world));
      if (snap.car_count > 0u) {
        dual_cap_meta_.car_id = uint32_t(snap.cars[0].car_id);
        std::memcpy(dual_cap_meta_.car_world, snap.cars[0].position,
                    sizeof(dual_cap_meta_.car_world));
        std::snprintf(dual_cap_meta_.car_media_name, sizeof(dual_cap_meta_.car_media_name), "%s",
                      snap.cars[0].media_name);
      }
      std::snprintf(dual_cap_meta_.world_name, sizeof(dual_cap_meta_.world_name), "%s",
                    snap.world_spec.c_str());
      std::snprintf(dual_cap_meta_.prior_renderer, sizeof(dual_cap_meta_.prior_renderer), "%s",
                    dual_cap_prior_renderer_.c_str());
    }

    if (IsParityBundleConfigured() || IsParityTraceEnabled()) {
      std::lock_guard<std::mutex> plk(parity_snap_mutex_);
      last_parity_snap_ = snap;
      last_parity_compare_mode_ = compare_mode;
      last_parity_render_w_ = render_w;
      last_parity_render_h_ = render_h;
      last_parity_seq_ = req.frame_sequence;
      has_last_parity_snap_ = true;
    }
    return true;
  }

  void OnFinishSwap(uint64_t seq) {
    if (dual_cap_state_.load(std::memory_order_acquire) == 2u &&
        seq >= dual_cap_target_seq_.load(std::memory_order_acquire)) {
      dual_cap_state_.store(3u, std::memory_order_release);
      dual_cap_cv_.notify_all();
    }
    if ((IsParityBundleConfigured() || IsParityTraceEnabled()) &&
        !shutting_down_.load(std::memory_order_acquire)) {
      std::filesystem::path bundle_dir;
      std::string bundle_label;
      const bool want_bundle =
          IsParityBundleConfigured() && ConsumePendingBundleDir(seq, bundle_dir, bundle_label);
      const bool want_trace = IsParityTraceEnabled();
      if (want_bundle || want_trace) {
        SceneSnapshot snap_copy{};
        uint32_t cmp_mode = 0u, rw = 0u, rh = 0u;
        bool has_snap = false;
        {
          std::lock_guard<std::mutex> plk(parity_snap_mutex_);
          if (has_last_parity_snap_ && (last_parity_seq_ == seq || want_bundle)) {
            snap_copy = last_parity_snap_;
            cmp_mode = last_parity_compare_mode_;
            rw = last_parity_render_w_;
            rh = last_parity_render_h_;
            has_snap = true;
          }
        }
        if (has_snap && snap_copy.valid_3d) {
          GuestParityBundleInput gin{};
          gin.frame_seq = seq;
          gin.track_id = snap_copy.track_id;
          gin.game_mode = snap_copy.game_mode;
          gin.camera_mode = snap_copy.camera_mode;
          gin.frame_flags = snap_copy.frame_flags;
          gin.compare_mode = cmp_mode;
          gin.render_w = rw;
          gin.render_h = rh;
          gin.valid_3d = snap_copy.valid_3d;
          gin.is_paused = snap_copy.is_paused;
          gin.is_rewinding = snap_copy.is_rewinding;
          gin.is_showroom = snap_copy.is_showroom;
          gin.race_started = snap_copy.race_started;
          gin.pure_driving_stage4 = snap_copy.pure_driving_stage4;
          gin.time_of_day_sec = snap_copy.time_of_day_sec;
          gin.real_time_sec = snap_copy.real_time_sec;
          gin.near_plane = snap_copy.near_plane;
          gin.far_plane = snap_copy.far_plane;
          gin.fov_y = snap_copy.fov_y;
          gin.proj00 = snap_copy.proj00;
          gin.proj11 = snap_copy.proj11;
          std::memcpy(gin.view_proj_d, snap_copy.view_proj_d, sizeof(gin.view_proj_d));
          std::memcpy(gin.eye_d, snap_copy.eye_d, sizeof(gin.eye_d));
          gin.car_count = snap_copy.car_count;
          gin.cars = snap_copy.cars;
          gin.auth_lighting = snap_copy.auth_lighting;
          std::memcpy(gin.auth_c222_sky_scale, snap_copy.auth_c222_sky_scale,
                      sizeof(gin.auth_c222_sky_scale));
          std::memcpy(gin.auth_c223_road_spec, snap_copy.auth_c223_road_spec,
                      sizeof(gin.auth_c223_road_spec));
          std::memcpy(gin.auth_c247_dark_color, snap_copy.auth_c247_dark_color,
                      sizeof(gin.auth_c247_dark_color));
          std::memcpy(gin.auth_track_lightmap_params, snap_copy.auth_track_lightmap_params,
                      sizeof(gin.auth_track_lightmap_params));
          gin.auth_has_extended = snap_copy.auth_has_extended;
          gin.smashable_body_count = static_cast<uint32_t>(snap_copy.smashable_bodies.size());
          gin.animated_object_count = static_cast<uint32_t>(snap_copy.animated_objects.size());
          gin.animated_objects =
              snap_copy.animated_objects.empty() ? nullptr : snap_copy.animated_objects.data();
          gin.anim_bone_count = static_cast<uint32_t>(snap_copy.anim_bones.size());
          gin.crowd_spectator_count = static_cast<uint32_t>(snap_copy.crowd_spectators.size());
          gin.crowd_layout_hash = snap_copy.crowd_layout_hash;
          gin.skid_quad_count = static_cast<uint32_t>(snap_copy.skid_quads.size());
          gin.skid_layout_hash = snap_copy.skid_layout_hash;
          gin.particle_emitter_count = static_cast<uint32_t>(snap_copy.particle_emitters.size());
          gin.particle_emitters =
              snap_copy.particle_emitters.empty() ? nullptr : snap_copy.particle_emitters.data();
          gin.particle_count = static_cast<uint32_t>(snap_copy.particles.size());
          gin.particles = snap_copy.particles.empty() ? nullptr : snap_copy.particles.data();
          gin.particle_layout_hash = snap_copy.particle_layout_hash;
          gin.driving_line_vertex_count =
              static_cast<uint32_t>(snap_copy.driving_line_vertices.size());
          gin.hidden_world_oid_count = static_cast<uint32_t>(snap_copy.hidden_world_oids.size());
          gin.hidden_world_oids_hash = snap_copy.hidden_world_oids_hash;
          gin.hidden_world_oids =
              snap_copy.hidden_world_oids.empty() ? nullptr : snap_copy.hidden_world_oids.data();
          gin.pvs_total_instances = snap_copy.pvs_total_instances;
          gin.pvs_visible_instances = snap_copy.pvs_visible_instances;
          gin.pvs_disturbed_coll_objs = snap_copy.pvs_disturbed_coll_objs;
          std::memcpy(gin.pvs_active_zones, snap_copy.pvs_active_zones.data(),
                      sizeof(gin.pvs_active_zones));
          gin.hud = snap_copy.hud;
          gin.circuit_hud_ext = snap_copy.circuit_hud_ext;
          gin.hud_blip_count = std::min<uint32_t>(
              snap_copy.hud.blip_count, static_cast<uint32_t>(std::size(snap_copy.hud_blips)));
          gin.hud_blips = snap_copy.hud_blips;
          gin.world_spec = snap_copy.world_spec;
          if (want_bundle) {
            bool native_ok = false;
            std::string native_err;
            {
              std::lock_guard<std::mutex> cl(ctx_mutex_);
              if (ctx_ && api_.dump_frame_manifest) {
                char err[256]{};
                const int32_t rc = api_.dump_frame_manifest(
                    ctx_, bundle_dir.string().c_str(),
                    SHIFT_PARITY_DUMP_MANIFEST | SHIFT_PARITY_DUMP_DEPTH, err, sizeof(err));
                native_ok = (rc == 0);
                if (!native_ok) native_err = err;
              } else {
                native_err = "shift_render_dump_frame_manifest unavailable";
              }
            }
            WriteGuestParityBundleFiles(bundle_dir, bundle_label, gin, native_ok, native_err);
          }
          if (want_trace) {
            ShiftParityManifestSummary sum{};
            bool got_sum = false;
            {
              std::lock_guard<std::mutex> cl(ctx_mutex_);
              if (ctx_ && api_.get_parity_summary) {
                got_sum = (api_.get_parity_summary(ctx_, &sum) == 0);
              }
            }
            if (got_sum) {
              AppendTemporalTraceRow(gin, sum);
            }
          }
        }
      }
    }
  }

  std::mutex lifecycle_mutex_;
  rex::system::IGraphicsSystem* graphics_system_ = nullptr;
  MountConfig mount_{};
  rex::system::NativeVulkanDeviceInfo vk_info_{};
  std::atomic<bool> have_device_{false};
  std::atomic<bool> shutting_down_{false};
  std::atomic<bool> session_recording_enabled_{false};

  RenderApi api_{};
  std::atomic<bool> init_started_{false};
  std::thread init_thread_;
  std::mutex ctx_mutex_;
  ShiftRenderContext* ctx_ = nullptr;
  std::string loaded_world_spec_;

  void GetF3TelemetrySnapshot(NativeF3TelemetrySnapshot& out) {
    out = {};
    out.dll_loaded = (api_.handle != nullptr);
    out.renderer_ready = g_renderer_ready.load(std::memory_order_acquire);
    out.bypass_active = g_bypass_active.load(std::memory_order_acquire);
    out.full_bypass = g_full_bypass_active.load(std::memory_order_acquire);
    out.fmv_active = g_native_fmv_active.load(std::memory_order_acquire);
    out.pipeline_cache_warm = pipeline_cache_warm_.load(std::memory_order_relaxed);
    out.prime_spawn_ready = prime_spawn_ready_.load(std::memory_order_relaxed);
    out.bypass_stage = REXCVAR_GET(cobalt_native_renderer_bypass_stage);
    out.quality_preset = REXCVAR_GET(cobalt_native_renderer_quality);
    {
      std::lock_guard<std::mutex> plk(parity_snap_mutex_);
      if (has_last_parity_snap_) {
        out.frame_flags = last_parity_snap_.frame_flags;
        std::snprintf(out.world_spec, sizeof(out.world_spec), "%s",
                      last_parity_snap_.world_spec.c_str());
      }
    }
    std::lock_guard<std::mutex> cl(ctx_mutex_);
    if (ctx_ && api_.get_parity_summary) {
      ShiftParityManifestSummary sum{};
      if (api_.get_parity_summary(ctx_, &sum) == 0) {
        out.draws_drawn = sum.draws_drawn;
        out.visible_crowd_spectators = sum.crowd_spectators;
      }
    }
  }

  void DrawDebugOverlaySection() {
    NativeF3TelemetrySnapshot st{};
    GetF3TelemetrySnapshot(st);
    const std::string backend = REXCVAR_GET(cobalt_native_renderer);
    static constexpr const char* kQualityNames[] = {"Low",   "Medium",      "High",
                                                    "Ultra", "Retail Pure", "Custom"};
    const char* qname = (st.quality_preset < 6u) ? kQualityNames[st.quality_preset] : "Custom";
    ImGui::Text("Backend: %s | Bypass: Stage %u (%s) | Quality: %s", backend.c_str(),
                st.bypass_stage,
                st.full_bypass ? "Stage 4 Full" : (st.bypass_active ? "Active" : "Standby"),
                qname);
    ImGui::Text("World: %s | AuthFlags: 0x%02X | Draws: %u | Crowds: %u",
                st.world_spec[0] ? st.world_spec : "(none)", st.frame_flags, st.draws_drawn,
                st.visible_crowd_spectators);
    ImGui::Text("WarmCache: %s | PrimeSpawn: %s | NativeFMV: %s",
                st.pipeline_cache_warm ? "WARM" : "COLD", st.prime_spawn_ready ? "READY" : "IDLE",
                st.fmv_active ? "PLAYING" : "IDLE");

    if (graphics_system_) {
      if (auto* pres = graphics_system_->presenter()) {
        const auto ps = pres->GetPresentStatsFromUIThread();
        const auto now = std::chrono::steady_clock::now();
        if (has_f3_fps_sample_) {
          const double dt = std::chrono::duration<double>(now - f3_fps_tp_).count();
          if (dt >= 0.25) {
            f3_real_fps_ = double(ps.real_presents - f3_last_real_presents_) / dt;
            f3_gen_fps_ = double(ps.generated_presents - f3_last_gen_presents_) / dt;
            f3_last_real_presents_ = ps.real_presents;
            f3_last_gen_presents_ = ps.generated_presents;
            f3_fps_tp_ = now;
          }
        } else {
          f3_last_real_presents_ = ps.real_presents;
          f3_last_gen_presents_ = ps.generated_presents;
          f3_fps_tp_ = now;
          has_f3_fps_sample_ = true;
        }
        const std::string up =
            ps.upscaler.empty() ? rex::cvar::GetFlagByName("present_effect") : ps.upscaler;
        const std::string fg = ps.frame_generation_name.empty() ? "Off" : ps.frame_generation_name;
        ImGui::Text("FPS: %.1f rendered + %.1f generated (%.1f total) | %ux%u -> %ux%u",
                    f3_real_fps_, f3_gen_fps_, f3_real_fps_ + f3_gen_fps_, ps.render_width,
                    ps.render_height, ps.output_width, ps.output_height);
        ImGui::Text("Upscaler: %s | FrameGen: %s%s", up.c_str(), fg.c_str(),
                    ps.frame_generation_waiting.empty()
                        ? ""
                        : (" (" + ps.frame_generation_waiting + ")").c_str());
      }
    }
  }

  ShiftNativeGraphicsDesc applied_gfx_desc_{};
  bool has_applied_gfx_desc_ = false;
  fm3_c8_promotion::GraphicsPresetDebouncer gfx_debouncer_{};
  uint32_t gfx_poll_counter_ = 0u;
  std::atomic<bool> pipeline_cache_warm_{false};
  std::atomic<bool> prime_spawn_ready_{false};
  std::chrono::steady_clock::time_point last_fmv_tp_{};
  bool has_fmv_clock_ = false;
  std::chrono::steady_clock::time_point f3_fps_tp_{};
  uint64_t f3_last_real_presents_ = 0u;
  uint64_t f3_last_gen_presents_ = 0u;
  double f3_real_fps_ = 0.0;
  double f3_gen_fps_ = 0.0;
  bool has_f3_fps_sample_ = false;

  std::mutex ring_mutex_;
  SceneSnapshot ring_[kRingSize]{};
  std::atomic<uint64_t> latest_ring_seq_{0};

  VkColorTarget targets_[kTargetCount]{};
  VkColorTarget hud_targets_[kTargetCount]{};
  RecordPayload payloads_[kTargetCount]{};
  uint64_t target_cursor_ = 0;

  std::chrono::steady_clock::time_point start_time_{};
  std::chrono::steady_clock::time_point last_time_{};
  bool has_clock_ = false;
  std::mutex stage4_mutex_;
  fm3_hud_c6::Stage4ExitHoldPolicy stage4_policy_{};
  uint64_t readback_track_gen_ = UINT64_MAX;
  uint32_t frames_since_track_load_ = 0u;
  bool readback_exemptions_enabled_ = true;
  std::atomic<float> last_adapted_lum_{0.0f};
  std::atomic<uint64_t> last_depth_view_{0u};
  std::atomic<uint64_t> last_motion_view_{0u};
  std::atomic<uint32_t> last_depth_w_{0u};
  std::atomic<uint32_t> last_depth_h_{0u};

  double prev_eye_d_[3]{};
  uint32_t prev_camera_mode_ = 0u;
  bool prev_showroom_ = false;
  bool has_prev_eye_ = false;

  std::atomic<uint32_t> dual_cap_state_{0u};
  uint32_t dual_cap_warmup_left_ = 0u;
  std::atomic<uint64_t> dual_cap_target_seq_{0u};
  std::mutex dual_cap_mutex_;
  std::condition_variable dual_cap_cv_;
  DualCaptureMeta dual_cap_meta_{};
  std::string dual_cap_prior_renderer_;

  std::mutex parity_snap_mutex_;
  SceneSnapshot last_parity_snap_{};
  uint32_t last_parity_compare_mode_ = 0u;
  uint32_t last_parity_render_w_ = 0u;
  uint32_t last_parity_render_h_ = 0u;
  uint64_t last_parity_seq_ = 0u;
  bool has_last_parity_snap_ = false;

  std::unordered_map<uint64_t, fm3_car_c4::Fm3CarDamageSnapshot> last_damage_by_id_;
  std::unordered_map<uint64_t, fm3_car_c4::Fm3GuestTextureDesc> last_livery_by_id_;
  std::unordered_map<uint64_t, uint64_t> last_livery_hash_by_id_;
  uint64_t last_gauge_stable_id_ = 0u;
  uint64_t last_gauge_hash_ = 0u;
  std::vector<uint8_t> livery_scratch_;
  std::vector<uint8_t> gauge_scratch_;

  cobalt::native_renderer::forzatech_bridge::Ui4StreamLatchRing<ShiftUi4FixedFuncCommandStream>
      ui4_stream_latch_;

  PFN_vkCreateImage vk_create_image_ = nullptr;
  PFN_vkDestroyImage vk_destroy_image_ = nullptr;
  PFN_vkGetImageMemoryRequirements vk_get_mem_reqs_ = nullptr;
  PFN_vkAllocateMemory vk_alloc_mem_ = nullptr;
  PFN_vkFreeMemory vk_free_mem_ = nullptr;
  PFN_vkBindImageMemory vk_bind_mem_ = nullptr;
  PFN_vkCreateImageView vk_create_view_ = nullptr;
  PFN_vkDestroyImageView vk_destroy_view_ = nullptr;
  PFN_vkDeviceWaitIdle vk_device_wait_idle_ = nullptr;
  PFN_vkGetPhysicalDeviceMemoryProperties vk_get_phys_mem_props_ = nullptr;
};

BridgeState g_bridge;

#endif  // COBALT_SHIFT_HAS_FORZATECH_RENDER

// FM3 verified XDK D3D9 device shadow register offsets:
// - device + 10940 (0x2ABC): record_flags (bit 7 = recording cmdbuf, bit 0 = occlusion query)
// - device + 10580 (0x2954): RB_MODECONTROL shadow
// - device + 10548 (0x2934): RB_DEPTHCONTROL shadow
// - device + 10372 (0x2884): RB_COLOR_INFO[0] shadow
// - device + 10460 (0x28DC): RB_COLORMASK shadow
bool ShouldSkipDeviceDrawState(uint32_t device, const uint8_t* base) {
  if (!device || !base) return false;
  // Never bypass while recording a parent command buffer (0x80) or occlusion query (0x01).
  if ((base[device + 10940u] & 0x81u) != 0u) return false;
  if (g_full_bypass_active.load(std::memory_order_acquire)) return true;
  auto load32 = [&](uint32_t ofs) -> uint32_t {
    uint32_t v = 0;
    std::memcpy(&v, base + device + ofs, sizeof(v));
    return rex::byte_swap(v);
  };
  const uint32_t edram_mode = load32(10580u) & 7u;
  const uint32_t depth_ctrl = load32(10548u);
  const bool stencil_enable = (depth_ctrl & 1u) != 0u;
  const bool allow_mode = (edram_mode == 4u) || (edram_mode == 5u && stencil_enable);
  if (!allow_mode) return true;
  const uint32_t fmt = (load32(10372u) >> 16) & 0xFu;
  if (fmt == 10u) return false;
  if (fmt == 0u || fmt == 1u) {
    // Preserve FM3's 8_8_8_8 HUD pass & UI4 custom renderer RTTs.
    const uint32_t rt0_mask = load32(10460u) & 0xFu;
    const bool stencil_or_zwrite = (depth_ctrl & 0x5u) != 0u;
    if (rt0_mask != 0u || stencil_or_zwrite) return false;
  }
  return true;
}

bool ShouldSkipRunCommandBuffer(uint32_t device, uint32_t cmdbuf, const uint8_t* base) {
  if (!ShouldBypassGuest3dDisplayLists() || !device || !cmdbuf || !base) return false;
  uint32_t cb_flags_be = 0;
  std::memcpy(&cb_flags_be, base + cmdbuf, sizeof(cb_flags_be));
  if ((rex::byte_swap(cb_flags_be) & 0xFu) == 10u) return false;
  if (!ShouldSkipDeviceDrawState(device, base)) return false;
  g_bypassed_cmdbufs.fetch_add(1u, std::memory_order_relaxed);
  return true;
}

}  // namespace

void Install(rex::system::IGraphicsSystem* graphics_system, const MountConfig& mount) {
#if defined(COBALT_SHIFT_HAS_FORZATECH_RENDER) && COBALT_SHIFT_HAS_FORZATECH_RENDER
  g_bridge.Install(graphics_system, mount);
#else
  (void)graphics_system;
  (void)mount;
#endif
}

void Uninstall(rex::system::IGraphicsSystem* graphics_system) {
#if defined(COBALT_SHIFT_HAS_FORZATECH_RENDER) && COBALT_SHIFT_HAS_FORZATECH_RENDER
  g_bridge.Uninstall(graphics_system);
#else
  (void)graphics_system;
#endif
}

void ObserveVdSwap(uint64_t source_frame_seq) {
#if defined(COBALT_SHIFT_HAS_FORZATECH_RENDER) && COBALT_SHIFT_HAS_FORZATECH_RENDER
  g_bridge.ObserveVdSwap(source_frame_seq);
#else
  (void)source_frame_seq;
#endif
}

// Captures FM3's built-in atomic CoherentPoseRing (*(0x82C78D50)) at sub_828035F8
// entry, immediately after all cars' physics, SyncToPresentation, and camera
// handoff finish for the current sim tick.
void ObserveSimStepComplete(uint32_t pose_ring_addr, const uint8_t* base) {
  if (!pose_ring_addr || !base || pose_ring_addr < 0x10000u || pose_ring_addr >= 0xE0000000u) {
    return;
  }
  const uint32_t view_count = LoadBeU32Raw(base, pose_ring_addr + 1360u);
  const uint32_t car_count = LoadBeU32Raw(base, pose_ring_addr + 1364u);
  if (view_count > 2u || car_count > CoherentSimPoseSnapshot::kMaxCars) return;

  CoherentSimPoseSnapshot snap{};
  snap.sim_step_seq = g_coherent_sim_step_seq.fetch_add(1u, std::memory_order_relaxed) + 1u;
  snap.steady_ns = uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(
                                std::chrono::steady_clock::now().time_since_epoch())
                                .count());
  snap.world_addr = g_obs_race_session_addr.load(std::memory_order_acquire);

  if (view_count > 0u) {
    const uint32_t v0 = pose_ring_addr + 16u;
    const uint8_t v_valid = base[v0 + 114u + rex::memory::detail::PhysicalHostOffset(v0 + 114u)];
    if (v_valid != 0u) {
      bool finite = true;
      for (int i = 0; i < 16; ++i) {
        snap.v_guest[i] = LoadBeF32Raw(base, v0 + 16u + uint32_t(i * 4));
        if (!std::isfinite(snap.v_guest[i])) finite = false;
      }
      const float fov_deg = LoadBeF32Raw(base, v0 + 80u);
      const float aspect = LoadBeF32Raw(base, v0 + 84u);
      const float zn = LoadBeF32Raw(base, v0 + 88u);
      const float zf = LoadBeF32Raw(base, v0 + 92u);
      if (finite && std::isfinite(fov_deg) && fov_deg >= 5.0f && fov_deg <= 170.0f) {
        snap.fov_rad = fov_deg * (3.14159265358979323846f / 180.0f);
        if (std::isfinite(aspect) && aspect > 0.25f && aspect < 10.0f) snap.aspect = aspect;
        if (std::isfinite(zn) && zn > 0.01f && zn < 10.0f) snap.near_plane = zn;
        if (std::isfinite(zf) && zf > 50.0f && zf < 100000.0f) snap.far_plane = zf;
        snap.camera_valid = 1u;
      }
    }
  }

  for (uint32_t i = 0u; i < car_count; ++i) {
    const uint32_t m_addr = pose_ring_addr + 272u + i * 64u;
    float m[16]{};
    bool ok = true;
    for (int k = 0; k < 16; ++k) {
      m[k] = LoadBeF32Raw(base, m_addr + uint32_t(k * 4));
      if (!std::isfinite(m[k])) ok = false;
    }
    if (!ok) continue;
    auto& dst = snap.cars[snap.car_count++];
    dst = {};
    dst.race_slot = LoadBeU32Raw(base, pose_ring_addr + 1296u + i * 4u);
    dst.exact_chassis_transform = 1u;
    dst.rx[0] = m[0];
    dst.rx[1] = m[1];
    dst.rx[2] = m[2];
    dst.ry[0] = m[4];
    dst.ry[1] = m[5];
    dst.ry[2] = m[6];
    dst.rz[0] = m[8];
    dst.rz[1] = m[9];
    dst.rz[2] = m[10];
    dst.position[0] = double(m[12]);
    dst.position[1] = double(m[13]);
    dst.position[2] = double(m[14]);
  }
  if (snap.camera_valid != 0u || snap.car_count > 0u) {
    snap.valid = 1u;
    g_coherent_pose_ring.Publish(snap);
  }
}

void RequestParityBundle(std::string_view name) {
  RequestNamedParityBundle(std::string(name));
}

void ObserveCameraHandoff(uint32_t director_addr, const uint8_t* base) {
  if (!director_addr || !base) return;
  float v[16]{};
  for (int i = 0; i < 16; ++i) v[i] = LoadBeF32Raw(base, director_addr + 0xD0u + uint32_t(i * 4));
  const float fov_rad = LoadBeF32Raw(base, director_addr + 0x110u);
  const uint32_t cam_mode = LoadBeU32Raw(base, director_addr + 0x08u);
  std::lock_guard lock(g_obs_cam.mtx);
  std::memcpy(g_obs_cam.view_mat, v, sizeof(v));
  if (std::isfinite(fov_rad) && fov_rad > 0.05f && fov_rad < 3.05f) g_obs_cam.fov_rad = fov_rad;
  g_obs_cam.camera_mode = cam_mode;
  // Verified FM3 sub_821E9B50: cam_mode==2 is Cockpit (carattribs.xml CockpitNearPlane=0.10m).
  g_obs_cam.near_plane = (cam_mode == 2u) ? 0.10f : 0.25f;
  g_obs_cam.far_plane = 20000.0f;
  g_obs_cam.frame_stamp = g_vdswap_seq.load(std::memory_order_acquire);
  g_obs_cam.from_race_director = true;
  g_obs_cam.valid = true;
}

void ObservePresentationCamera(uint32_t pres_cam_addr, const uint8_t* base) {
  if (!pres_cam_addr || !base) return;
  const uint64_t seq = g_vdswap_seq.load(std::memory_order_acquire);
  float v[16]{};
  for (int i = 0; i < 16; ++i) v[i] = LoadBeF32Raw(base, pres_cam_addr + 0x10u + uint32_t(i * 4));
  const float near_p = LoadBeF32Raw(base, pres_cam_addr + 0xD0u);
  const float far_p = LoadBeF32Raw(base, pres_cam_addr + 0xD4u);
  const float aspect = LoadBeF32Raw(base, pres_cam_addr + 0x100u);
  const float fov_deg = LoadBeF32Raw(base, pres_cam_addr + 0x104u);
  if (!std::isfinite(fov_deg) || fov_deg < 5.0f || fov_deg > 170.0f) return;
  // Reject square cubemap / env-map / reflection cameras (aspect ~ 1.0, fov = 90 deg)
  // so they never overwrite the main 16:9 / 4:3 showcase/menu camera.
  if (!std::isfinite(aspect) || aspect < 1.25f || aspect > 4.0f) return;
  std::lock_guard lock(g_obs_cam.mtx);
  // Let race director win during the same frame; otherwise capture showroom/menu/replay camera!
  if (g_obs_cam.from_race_director && g_obs_cam.frame_stamp == seq) {
    if (std::isfinite(near_p) && near_p > 0.01f && near_p < 5.0f) {
      g_obs_cam.near_plane =
          (g_obs_cam.camera_mode == 2u) ? std::min(near_p, 0.10f) : near_p;
    }
    if (std::isfinite(far_p) && far_p > 100.0f && far_p < 100000.0f) g_obs_cam.far_plane = far_p;
    g_obs_cam.aspect = aspect;
    return;
  }
  std::memcpy(g_obs_cam.view_mat, v, sizeof(v));
  g_obs_cam.fov_rad = fov_deg * (3.14159265358979323846f / 180.0f);
  if (std::isfinite(near_p) && near_p > 0.01f && near_p < 5.0f) g_obs_cam.near_plane = near_p;
  if (std::isfinite(far_p) && far_p > 100.0f && far_p < 100000.0f) g_obs_cam.far_plane = far_p;
  g_obs_cam.aspect = aspect;
  g_obs_cam.frame_stamp = seq;
  g_obs_cam.from_race_director = false;
  g_obs_cam.valid = true;
}

void ObserveTrackLoad(std::string_view track_name, std::string_view ribbon_name) {
  if (track_name.empty()) return;
  std::lock_guard lock(g_obs_mutex);
  g_observed_track = std::string(track_name);
  g_observed_ribbon = ribbon_name.empty() ? "ribbon_00" : std::string(ribbon_name);
  g_observed_track_is_showroom = IsShowroomTrackName(track_name);
  ++g_observed_track_gen;
  g_observed_track_gen_atomic.store(g_observed_track_gen, std::memory_order_release);
#if defined(COBALT_SHIFT_HAS_FORZATECH_RENDER) && COBALT_SHIFT_HAS_FORZATECH_RENDER
  g_auth_lighting_store.InvalidateForTrackSwitch(g_observed_track_gen);
  g_world_oids_store.Reset();
#endif
}

void ObserveMainViewAuthLighting(uint32_t track_addr, uint32_t draw_ctx_addr, uint32_t blk_addr,
                                 const uint8_t* base) {
#if defined(COBALT_SHIFT_HAS_FORZATECH_RENDER) && COBALT_SHIFT_HAS_FORZATECH_RENDER
  if (!blk_addr || !base) return;
  auto* ks = rex::system::kernel_state();
  auto* mem = ks ? ks->memory() : nullptr;
  if (!mem) return;
  ScopedReadablePageCache page_cache_scope(g_tl_page_cache, mem, mem->access_epoch(),
                                           mem->access_epochs());
  if (!GuestReadable(mem, blk_addr, Fm3LightingBlockLayout::kBlkMinSize)) return;
  const uint8_t* blk_ptr = base + blk_addr + rex::memory::detail::PhysicalHostOffset(blk_addr);
  const uint8_t* lm_ptr = nullptr;
  const uint32_t lm_addr =
      track_addr + Fm3LightingBlockLayout::kTrackLightingOfs + Fm3LightingBlockLayout::kTrackLightmapParamsOfs;
  if (track_addr >= 0x00010000u && track_addr < 0xE0000000u && GuestReadable(mem, lm_addr, 16u)) {
    lm_ptr = base + lm_addr + rex::memory::detail::PhysicalHostOffset(lm_addr);
  }
  Fm3ObservedAuthLighting obs{};
  if (!ExtractFm3AuthLightingFromBlock(blk_ptr, Fm3LightingBlockLayout::kBlkMinSize, lm_ptr, obs)) {
    return;
  }
  auto rd_u32_sh = [&](uint32_t addr, uint32_t& val) -> bool {
    if (!GuestReadable(mem, addr, 4u)) return false;
    val = LoadBeU32Raw(base, addr);
    return true;
  };
  auto rd_f32_sh = [&](uint32_t addr, float& val) -> bool {
    if (!GuestReadable(mem, addr, 4u)) return false;
    const uint32_t u = LoadBeU32Raw(base, addr);
    std::memcpy(&val, &u, sizeof(val));
    return true;
  };
  obs.has_sh_l1 = ExtractFm3TrackShL1(track_addr, nullptr, rd_u32_sh, rd_f32_sh, obs.sh_l1_r,
                                      obs.sh_l1_g, obs.sh_l1_b);
  if (obs.has_sh_l1) {
    std::memcpy(obs.state.sh_l1_r, obs.sh_l1_r, sizeof(obs.state.sh_l1_r));
    std::memcpy(obs.state.sh_l1_g, obs.sh_l1_g, sizeof(obs.state.sh_l1_g));
    std::memcpy(obs.state.sh_l1_b, obs.sh_l1_b, sizeof(obs.state.sh_l1_b));
    obs.state.has_sh_l1 = 1u;
  }
  obs.track_addr = track_addr;
  obs.ctx_addr = draw_ctx_addr;
  obs.track_gen = g_observed_track_gen_atomic.load(std::memory_order_acquire);
  obs.vdswap_seq = g_vdswap_seq.load(std::memory_order_relaxed);
  g_auth_lighting_store.Publish(obs);
#else
  (void)track_addr;
  (void)draw_ctx_addr;
  (void)blk_addr;
  (void)base;
#endif
}

void ObserveMainViewTrackWorldOids(uint32_t track_addr, const uint8_t* base) {
#if defined(COBALT_SHIFT_HAS_FORZATECH_RENDER) && COBALT_SHIFT_HAS_FORZATECH_RENDER
  if (!track_addr || !base) return;
  const uint64_t seq = g_vdswap_seq.load(std::memory_order_relaxed);
  const uint64_t tgen = g_observed_track_gen_atomic.load(std::memory_order_acquire);
  if (g_world_oids_last_seq.load(std::memory_order_relaxed) == seq &&
      g_world_oids_last_gen.load(std::memory_order_relaxed) == tgen) {
    return;
  }
  auto* ks = rex::system::kernel_state();
  auto* mem = ks ? ks->memory() : nullptr;
  if (!mem) return;
  ScopedReadablePageCache page_cache_scope(g_tl_page_cache, mem, mem->access_epoch(),
                                           mem->access_epochs());
  auto rd_u32 = [&](uint32_t addr, uint32_t& val) -> bool {
    if (!GuestReadable(mem, addr, 4u)) return false;
    val = LoadBeU32Raw(base, addr);
    return true;
  };
  auto rd_u16 = [&](uint32_t addr, uint16_t& val) -> bool {
    if (!GuestReadable(mem, addr, 2u)) return false;
    uint16_t raw = 0u;
    std::memcpy(&raw, base + addr + rex::memory::detail::PhysicalHostOffset(addr), 2u);
    val = rex::byte_swap(raw);
    return true;
  };
  auto rd_u8 = [&](uint32_t addr, uint8_t& val) -> bool {
    if (!GuestReadable(mem, addr, 1u)) return false;
    val = base[addr + rex::memory::detail::PhysicalHostOffset(addr)];
    return true;
  };

  fm3_world_oids::Fm3TrackPvsSnapshot snap{};
  if (!fm3_world_oids::ExtractFm3TrackPvsState(track_addr, rd_u32, rd_u16, rd_u8, snap)) {
    return;
  }
  {
    std::lock_guard lock(g_obs_mutex);
    snap.track_gen = g_observed_track_gen;
    snap.ribbon_name = g_observed_ribbon;
  }
  snap.frame_seq = seq;
  g_world_oids_store.Publish(std::move(snap));
  g_world_oids_last_seq.store(seq, std::memory_order_relaxed);
  g_world_oids_last_gen.store(tgen, std::memory_order_relaxed);
#else
  (void)track_addr;
  (void)base;
#endif
}

void ObserveMainViewPresentation(uint32_t view_addr, const uint8_t* base) {
#if defined(COBALT_SHIFT_HAS_FORZATECH_RENDER) && COBALT_SHIFT_HAS_FORZATECH_RENDER
  if (!view_addr || !base) return;
  auto* ks = rex::system::kernel_state();
  auto* mem = ks ? ks->memory() : nullptr;
  if (!mem) return;
  const uint32_t pres_field = view_addr + fm3_vfx_c5::kViewPresPtr;
  if (!GuestReadable(mem, pres_field, 4u)) return;
  const uint32_t pres_addr = LoadBeU32Raw(base, pres_field);
  if (!fm3_vfx_c5::IsPlausibleGuestPtr(pres_addr)) return;
  const uint64_t seq = g_vdswap_seq.load(std::memory_order_relaxed);
  const uint64_t tgen = g_observed_track_gen_atomic.load(std::memory_order_acquire);
  g_pres_ptr_store.PublishMainView(pres_addr, view_addr, tgen, seq);
#else
  (void)view_addr;
  (void)base;
#endif
}

bool CheckMainViewTrackRenderPass(uint32_t view_addr, uint32_t render_flags, const uint8_t* base) {
#if defined(COBALT_SHIFT_HAS_FORZATECH_RENDER) && COBALT_SHIFT_HAS_FORZATECH_RENDER
  if (!view_addr || !base) return false;
  auto* ks = rex::system::kernel_state();
  auto* mem = ks ? ks->memory() : nullptr;
  if (!mem) return false;
  const uint32_t pass_addr = view_addr + Fm3LightingBlockLayout::kViewPassTypeOfs;
  if (!GuestReadable(mem, pass_addr, 4u)) return false;
  uint32_t pass_be = 0u;
  std::memcpy(&pass_be, base + pass_addr + rex::memory::detail::PhysicalHostOffset(pass_addr), 4u);
  const uint32_t view_pass_type = rex::byte_swap(pass_be);
  return IsMainViewAuthLightingPass(view_pass_type, render_flags);
#else
  (void)view_addr;
  (void)render_flags;
  (void)base;
  return false;
#endif
}

struct ScopedMainTrackRender {
  uint32_t prev = 0u;
  explicit ScopedMainTrackRender(uint32_t track_addr) {
#if defined(COBALT_SHIFT_HAS_FORZATECH_RENDER) && COBALT_SHIFT_HAS_FORZATECH_RENDER
    prev = g_tl_main_track_render_track;
    g_tl_main_track_render_track = track_addr;
#else
    (void)track_addr;
#endif
  }
  ~ScopedMainTrackRender() {
#if defined(COBALT_SHIFT_HAS_FORZATECH_RENDER) && COBALT_SHIFT_HAS_FORZATECH_RENDER
    g_tl_main_track_render_track = prev;
#endif
  }
};

uint32_t ActiveMainTrackRenderTrack() {
#if defined(COBALT_SHIFT_HAS_FORZATECH_RENDER) && COBALT_SHIFT_HAS_FORZATECH_RENDER
  return g_tl_main_track_render_track;
#else
  return 0u;
#endif
}

void ObserveCarDraw(uint32_t pres_addr, const uint8_t* base) {
  if (!pres_addr || !base) return;
  float m[16]{};
  for (int i = 0; i < 16; ++i) {
    m[i] = LoadBeF32Raw(base, pres_addr + 80u + uint32_t(i * 4));
    if (!std::isfinite(m[i])) return;
  }
  const float r0 = m[0] * m[0] + m[1] * m[1] + m[2] * m[2];
  const float r1 = m[4] * m[4] + m[5] * m[5] + m[6] * m[6];
  if (r0 < 0.25f || r0 > 4.0f || r1 < 0.25f || r1 > 4.0f) return;
  const uint32_t mat0 = pres_addr + 2416u;
  const uint8_t has1 = base[mat0 + 32u + rex::memory::detail::PhysicalHostOffset(mat0 + 32u)];
  float pr = 0.0f, pg = 0.0f, pb = 0.0f;
  bool has_p = false;
  uint8_t pfin = 0u;
  if (has1 != 0u) {
    pr = LoadBeF32Raw(base, mat0 + 48u);
    pg = LoadBeF32Raw(base, mat0 + 52u);
    pb = LoadBeF32Raw(base, mat0 + 56u);
    if (std::isfinite(pr) && std::isfinite(pg) && std::isfinite(pb) &&
        pr >= 0.0f && pr <= 1.5f && pg >= 0.0f && pg <= 1.5f && pb >= 0.0f && pb <= 1.5f) {
      has_p = true;
      const uint32_t mtype = LoadBeU32Raw(base, mat0 + 28u);
      const uint8_t has_met = base[mat0 + 104u + rex::memory::detail::PhysicalHostOffset(mat0 + 104u)];
      const float met_v = has_met ? LoadBeF32Raw(base, mat0 + 108u) : 0.0f;
      pfin = (mtype == 1u || (has_met && std::isfinite(met_v) && met_v > 0.35f)) ? 1u : 0u;
    }
  }
  std::lock_guard lock(g_obs_showroom_car.mtx);
  g_obs_showroom_car.pres_addr = pres_addr;
  std::memcpy(g_obs_showroom_car.mat, m, sizeof(m));
  if (has_p) {
    g_obs_showroom_car.paint_rgb[0] = std::clamp(pr, 0.0f, 1.0f);
    g_obs_showroom_car.paint_rgb[1] = std::clamp(pg, 0.0f, 1.0f);
    g_obs_showroom_car.paint_rgb[2] = std::clamp(pb, 0.0f, 1.0f);
    g_obs_showroom_car.paint_finish = pfin;
    g_obs_showroom_car.has_paint = true;
  }
  g_obs_showroom_car.frame_stamp = g_vdswap_seq.load(std::memory_order_acquire);
  g_obs_showroom_car.valid = true;
}
void ObserveRaceSession(uint32_t session_addr) {
  if (!session_addr) return;
  g_obs_race_session_addr.store(session_addr, std::memory_order_release);
  g_obs_race_session_frame.store(g_vdswap_seq.load(std::memory_order_relaxed),
                                 std::memory_order_release);
}
void ObserveGameMode(uint32_t /*game_mode*/) {}

bool ShouldBypassGuest3dDisplayLists() {
  if (!g_bypass_active.load(std::memory_order_acquire)) return false;
  const uint32_t cmp = REXCVAR_GET(cobalt_native_renderer_compare);
  if (cmp == 1u || cmp == 2u || cmp == 3u || cmp == 5u) return false;
  return REXCVAR_GET(cobalt_native_renderer_bypass_stage) >= 2u;
}

bool ShouldBypassGuestDirect3dDraws() {
  if (!g_bypass_active.load(std::memory_order_acquire)) return false;
  const uint32_t cmp = REXCVAR_GET(cobalt_native_renderer_compare);
  if (cmp == 1u || cmp == 2u || cmp == 3u || cmp == 5u) return false;
  return REXCVAR_GET(cobalt_native_renderer_bypass_stage) >= 3u;
}

bool ShouldSkipDirect3dDraw(uint32_t device, const uint8_t* base) {
  if (!ShouldBypassGuestDirect3dDraws()) return false;
  return ShouldSkipDeviceDrawState(device, base);
}

void SetViewportAspectScale(float scale) { g_aspect_scale.store(scale, std::memory_order_relaxed); }
void SetNarrowView(bool narrow) { g_narrow_view.store(narrow, std::memory_order_relaxed); }
void SetGameViewActive(bool active) { g_game_view_active.store(active, std::memory_order_relaxed); }
void SetMapViewActive(bool active) { g_map_view_active.store(active, std::memory_order_relaxed); }
void SetPauseMenuOpen(bool open) { g_pause_menu_open.store(open, std::memory_order_relaxed); }

void ObserveMovieOpened(std::string_view guest_path, bool skip_requested) {
#if defined(COBALT_SHIFT_HAS_FORZATECH_RENDER) && COBALT_SHIFT_HAS_FORZATECH_RENDER
  (void)g_bridge.OpenNativeFmv(guest_path, skip_requested);
#else
  (void)guest_path;
  (void)skip_requested;
#endif
}
bool IsNativeFmvActive() { return g_native_fmv_active.load(std::memory_order_acquire); }
bool ConsumeNativeFmvFinished() { return g_native_fmv_finished.exchange(false, std::memory_order_acq_rel); }
void CloseNativeFmv() {
#if defined(COBALT_SHIFT_HAS_FORZATECH_RENDER) && COBALT_SHIFT_HAS_FORZATECH_RENDER
  g_bridge.StopNativeFmv();
#else
  g_native_fmv_active.store(false, std::memory_order_release);
#endif
}

void GetF3TelemetrySnapshot(NativeF3TelemetrySnapshot& out) {
#if defined(COBALT_SHIFT_HAS_FORZATECH_RENDER) && COBALT_SHIFT_HAS_FORZATECH_RENDER
  g_bridge.ReadF3TelemetrySnapshot(out);
#else
  out = {};
#endif
}

bool IsDllLoaded() {
#if defined(COBALT_SHIFT_HAS_FORZATECH_RENDER) && COBALT_SHIFT_HAS_FORZATECH_RENDER
  return g_bridge.IsDllLoaded();
#else
  return false;
#endif
}

bool IsNativeActive() { return g_bypass_active.load(std::memory_order_acquire); }
bool IsNativeFullBypassActive() { return g_full_bypass_active.load(std::memory_order_acquire); }

void NotifySaveDecrypted() {}
void PrewarmPlayerCar(int32_t car_id, const char* media_name, uint64_t stable_id) {
#if defined(COBALT_SHIFT_HAS_FORZATECH_RENDER) && COBALT_SHIFT_HAS_FORZATECH_RENDER
  g_bridge.PrewarmPlayerCar(car_id, media_name, stable_id);
#else
  (void)car_id;
  (void)media_name;
  (void)stable_id;
#endif
}

bool ShouldHoldLoadingScreenForPriming() { return false; }
void RegisterLoadingScreenDeadline(uint32_t /*renderer_guest_addr*/) {}

void TriggerCollisionVfx(const double pos[3], const float normal[3], const float vel[3],
                         float rel_speed_mps, bool should_spark, bool glass_shatter) {
#if defined(COBALT_SHIFT_HAS_FORZATECH_RENDER) && COBALT_SHIFT_HAS_FORZATECH_RENDER
  g_bridge.TriggerCollisionVfx(pos, normal, vel, rel_speed_mps, should_spark, glass_shatter);
#else
  (void)pos; (void)normal; (void)vel; (void)rel_speed_mps; (void)should_spark; (void)glass_shatter;
#endif
}

void TriggerCollisionVfxEx(const double pos[3], const float normal[3], const float vel[3],
                           float rel_speed_mps, int32_t surface_index, bool is_scrape,
                           bool glass_shatter) {
#if defined(COBALT_SHIFT_HAS_FORZATECH_RENDER) && COBALT_SHIFT_HAS_FORZATECH_RENDER
  g_bridge.TriggerCollisionVfxEx(pos, normal, vel, rel_speed_mps, surface_index, is_scrape,
                                 glass_shatter);
#else
  (void)pos; (void)normal; (void)vel; (void)rel_speed_mps; (void)surface_index;
  (void)is_scrape; (void)glass_shatter;
#endif
}

bool SetCarLiveryBlocks(uint64_t stable_id, const uint8_t* data, size_t data_bytes, uint32_t width,
                        uint32_t height, uint32_t format) {
#if defined(COBALT_SHIFT_HAS_FORZATECH_RENDER) && COBALT_SHIFT_HAS_FORZATECH_RENDER
  return g_bridge.SetCarLiveryBlocks(stable_id, data, data_bytes, width, height, format);
#else
  (void)stable_id; (void)data; (void)data_bytes; (void)width; (void)height; (void)format;
  return false;
#endif
}

bool SetCarDigitalGaugeRgba(uint64_t stable_id, const uint8_t* rgba, uint32_t width,
                            uint32_t height) {
#if defined(COBALT_SHIFT_HAS_FORZATECH_RENDER) && COBALT_SHIFT_HAS_FORZATECH_RENDER
  return g_bridge.SetCarDigitalGaugeRgba(stable_id, rgba, width, height);
#else
  (void)stable_id; (void)rgba; (void)width; (void)height;
  return false;
#endif
}

bool SetCarDigitalGaugeBlocks(uint64_t stable_id, const uint8_t* data, size_t data_bytes,
                              uint32_t width, uint32_t height, uint32_t format) {
#if defined(COBALT_SHIFT_HAS_FORZATECH_RENDER) && COBALT_SHIFT_HAS_FORZATECH_RENDER
  return g_bridge.SetCarDigitalGaugeBlocks(stable_id, data, data_bytes, width, height, format);
#else
  (void)stable_id; (void)data; (void)data_bytes; (void)width; (void)height; (void)format;
  return false;
#endif
}

void ClearCarDigitalGauge(uint64_t stable_id) {
#if defined(COBALT_SHIFT_HAS_FORZATECH_RENDER) && COBALT_SHIFT_HAS_FORZATECH_RENDER
  g_bridge.ClearCarDigitalGauge(stable_id);
#else
  (void)stable_id;
#endif
}

void SetCarDamageEx(uint64_t stable_id, float body_dirt, float tyre_dirt, float overall_damage,
                    uint32_t detached_mask, uint32_t glass_broken_mask,
                    const float glass_damage[5]) {
#if defined(COBALT_SHIFT_HAS_FORZATECH_RENDER) && COBALT_SHIFT_HAS_FORZATECH_RENDER
  g_bridge.SetCarDamageEx(stable_id, body_dirt, tyre_dirt, overall_damage, detached_mask,
                          glass_broken_mask, glass_damage);
#else
  (void)stable_id; (void)body_dirt; (void)tyre_dirt; (void)overall_damage;
  (void)detached_mask; (void)glass_broken_mask; (void)glass_damage;
#endif
}

void ResetAutoExposure() {
#if defined(COBALT_SHIFT_HAS_FORZATECH_RENDER) && COBALT_SHIFT_HAS_FORZATECH_RENDER
  g_bridge.ResetAutoExposure();
#endif
}

void PublishGuestRaceStats(const GuestRaceStatsSnapshot& stats) {
  std::lock_guard lock(g_race_stats_mutex);
  g_race_stats_snapshot = stats;
}

void PublishGuestProfileSettings(const GuestProfileHudSettings& settings) {
  std::lock_guard lock(g_race_stats_mutex);
  g_profile_hud_settings = settings;
}

bool BeginDualCapture(std::string* reason_out) {
#if defined(COBALT_SHIFT_HAS_FORZATECH_RENDER) && COBALT_SHIFT_HAS_FORZATECH_RENDER
  return g_bridge.BeginDualCapture(reason_out);
#else
  if (reason_out) *reason_out = "native_renderer_disabled";
  return false;
#endif
}

bool WaitForDualCaptureReady(DualCaptureMeta& out_meta, uint32_t timeout_ms) {
#if defined(COBALT_SHIFT_HAS_FORZATECH_RENDER) && COBALT_SHIFT_HAS_FORZATECH_RENDER
  return g_bridge.WaitForDualCaptureReady(out_meta, timeout_ms);
#else
  (void)out_meta;
  (void)timeout_ms;
  return false;
#endif
}

void EndDualCapture() {
#if defined(COBALT_SHIFT_HAS_FORZATECH_RENDER) && COBALT_SHIFT_HAS_FORZATECH_RENDER
  g_bridge.EndDualCapture();
#endif
}

bool IsDualCaptureActive() {
#if defined(COBALT_SHIFT_HAS_FORZATECH_RENDER) && COBALT_SHIFT_HAS_FORZATECH_RENDER
  return g_bridge.IsDualCaptureActive();
#else
  return false;
#endif
}

void GetNativeRenderUiSnapshot(NativeRenderUiSnapshot& out) {
#if defined(COBALT_SHIFT_HAS_FORZATECH_RENDER) && COBALT_SHIFT_HAS_FORZATECH_RENDER
  g_bridge.GetUiSnapshot(out);
#else
  out = {};
#endif
}

void NotifyDebugOverlayVisible(bool /*visible*/) {}

void SetSessionRecordingEnabled(bool enabled) {
#if defined(COBALT_SHIFT_HAS_FORZATECH_RENDER) && COBALT_SHIFT_HAS_FORZATECH_RENDER
  g_bridge.SetSessionRecordingEnabled(enabled);
#else
  (void)enabled;
#endif
}

uint32_t DrainSessionMissingEvents(std::vector<SessionMissingEvent>& out_events,
                                   uint32_t max_events) {
#if defined(COBALT_SHIFT_HAS_FORZATECH_RENDER) && COBALT_SHIFT_HAS_FORZATECH_RENDER
  return g_bridge.DrainSessionMissingEvents(out_events, max_events);
#else
  out_events.clear();
  (void)max_events;
  return 0u;
#endif
}

bool DumpCurrentFrameManifest(const std::filesystem::path& out_dir, bool include_depth,
                              std::string* err_out) {
#if defined(COBALT_SHIFT_HAS_FORZATECH_RENDER) && COBALT_SHIFT_HAS_FORZATECH_RENDER
  return g_bridge.DumpCurrentFrameManifest(out_dir, include_depth, err_out);
#else
  (void)out_dir;
  (void)include_depth;
  if (err_out) *err_out = "native_renderer_disabled";
  return false;
#endif
}

void GetBookmarkContextSnapshot(BookmarkContextSnapshot& out) {
#if defined(COBALT_SHIFT_HAS_FORZATECH_RENDER) && COBALT_SHIFT_HAS_FORZATECH_RENDER
  g_bridge.GetBookmarkContextSnapshot(out);
#else
  out = {};
#endif
}

}  // namespace cobalt::native_renderer::forzatech_bridge

// FM3 sim-step completion hook (sub_828035F8, called only from sub_821F51C8 and
// sub_8226E050 right after all cars' physics + SyncToPresentation + camera handoff):
// snapshots atomic CoherentPoseRing (*(0x82C78D50)) before pushing onto the render ring.
extern "C" REX_FUNC(__imp__sub_828035F8);
extern "C" REX_FUNC(sub_828035F8) {
  if (ctx.r3.u32 && base) {
    cobalt::native_renderer::forzatech_bridge::ObserveSimStepComplete(ctx.r3.u32, base);
  }
  __imp__sub_828035F8(ctx, base);
}

// FM3 CTrackPresentation::Render (sub_82AF4AA8, virtual-only):
// tracks main-camera world passes (*(view+444)==3 && (render_flags & 0x33)!=0) so
// sub_827BA1A8 snapshots only live main-view lighting/fog (never mirror/cubemap/zero-fog).
extern "C" REX_FUNC(__imp__sub_82AF4AA8);
extern "C" REX_FUNC(sub_82AF4AA8) {
  const uint32_t track_addr = ctx.r3.u32;
  const uint32_t render_flags = ctx.r7.u32;
  const uint32_t view_addr = ctx.r9.u32;
  const bool main_pass = cobalt::native_renderer::forzatech_bridge::CheckMainViewTrackRenderPass(
      view_addr, render_flags, base);
  if (main_pass && track_addr && base) {
    cobalt::native_renderer::forzatech_bridge::ObserveMainViewTrackWorldOids(track_addr, base);
    cobalt::native_renderer::forzatech_bridge::ObserveMainViewPresentation(view_addr, base);
  }
  cobalt::native_renderer::forzatech_bridge::ScopedMainTrackRender scope(main_pass ? track_addr : 0u);
  __imp__sub_82AF4AA8(ctx, base);
}

// FM3 main-view shader constant uploader (sub_827BA1A8, r3=track+5552, r4=blk):
// atomically snapshots live c221..c251 bank into ShiftAuthLightingState (AUTH_LIGHTING).
extern "C" REX_FUNC(__imp__sub_827BA1A8);
extern "C" REX_FUNC(sub_827BA1A8) {
  const uint32_t active_track =
      cobalt::native_renderer::forzatech_bridge::ActiveMainTrackRenderTrack();
  if (active_track && ctx.r4.u32 && base) {
    cobalt::native_renderer::forzatech_bridge::ObserveMainViewAuthLighting(
        active_track, ctx.r3.u32, ctx.r4.u32, base);
  }
  __imp__sub_827BA1A8(ctx, base);
}

// Race camera handoff (sub_821E9B50): view = r3, director = *(u32*)(view + 4).
extern "C" REX_FUNC(__imp__sub_821E9B50);
extern "C" REX_FUNC(sub_821E9B50) {
  const uint32_t view = ctx.r3.u32;
  __imp__sub_821E9B50(ctx, base);
  if (view && base) {
    uint32_t dir_be = 0;
    std::memcpy(&dir_be, base + view + 4u, 4u);
    const uint32_t director = rex::byte_swap(dir_be);
    if (director >= 0x00010000u && director < 0xE0000000u) {
      cobalt::native_renderer::forzatech_bridge::ObserveCameraHandoff(director, base);
    }
  }
}

// Universal CPresentationCamera::SetViewMatrix (sub_8221E788, virtual-only):
// captures showroom, garage, menu showcase, replay, and race cameras!
extern "C" REX_FUNC(__imp__sub_8221E788);
extern "C" REX_FUNC(sub_8221E788) {
  const uint32_t pres_cam = ctx.r3.u32;
  __imp__sub_8221E788(ctx, base);
  if (pres_cam && base) {
    cobalt::native_renderer::forzatech_bridge::ObservePresentationCamera(pres_cam, base);
  }
}

// CCarPresentation@Presentation_Unified::SetTransform (sub_821E0988):
// captures exact showroom/menu car 4x4 world matrix and CCarMaterial[0] paint!
extern "C" REX_FUNC(__imp__sub_821E0988);
extern "C" REX_FUNC(sub_821E0988) {
  const uint32_t pres = ctx.r3.u32;
  __imp__sub_821E0988(ctx, base);
  if (pres && base) {
    cobalt::native_renderer::forzatech_bridge::ObserveCarDraw(pres, base);
  }
}

// Stage 2 PM4 bypass: FM3 D3DDevice_RunCommandBuffer (sub_824BA640).
extern "C" REX_FUNC(__imp__sub_824BA640);
extern "C" REX_FUNC(sub_824BA640) {
  if (cobalt::native_renderer::forzatech_bridge::ShouldSkipRunCommandBuffer(ctx.r3.u32, ctx.r4.u32,
                                                                            base)) {
    return;
  }
  __imp__sub_824BA640(ctx, base);
}

// Stage 3 direct D3D draw elision: verified FM3 XDK D3D9 pure void draw emitters
// (DrawVertices / DrawIndexedVertices / Draw*UP). Do NOT hook sub_82A0EB40
// (BeginVertices) or sub_82A0F020 (BeginIndexedVertices): those allocate ringbuffer
// write pointers at device+13444/13448 and return them to the caller.
#define COBALT_BYPASS_DIRECT_DRAW(ADDR)                                                     \
  extern "C" REX_FUNC(__imp__sub_##ADDR);                                                   \
  extern "C" REX_FUNC(sub_##ADDR) {                                                         \
    if (cobalt::native_renderer::forzatech_bridge::ShouldSkipDirect3dDraw(ctx.r3.u32, base)) { \
      return;                                                                               \
    }                                                                                       \
    __imp__sub_##ADDR(ctx, base);                                                           \
  }
COBALT_BYPASS_DIRECT_DRAW(82A0F5D8)
COBALT_BYPASS_DIRECT_DRAW(82A0F9C8)
COBALT_BYPASS_DIRECT_DRAW(82A0FE18)
#undef COBALT_BYPASS_DIRECT_DRAW
