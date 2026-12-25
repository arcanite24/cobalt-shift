#include "native_renderer/forzatech_bridge/forzatech_bridge.h"

#include "diagnostics.h"
#include "fm3_render_test.h"
#include "guest_native/guest_native.h"
#include "native_audio/forzatech_audio_bridge.h"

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
#include <imgui.h>

namespace rex::kernel::xam {
bool xeXamIsUIActive();
}

#if defined(COBALT_SHIFT_HAS_FORZATECH_RENDER) && COBALT_SHIFT_HAS_FORZATECH_RENDER
#include <shift/forzatech_render_api.h>
#include <vulkan/vulkan.h>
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
    cobalt_native_renderer, "xenos", "Graphics",
    "3D world/car renderer backend: 'xenos' (default Xenos PM4 executor) or 'native' "
    "(Shift Engine native Vulkan 1.3 ForzaTech renderer on the borrowed VkDevice)")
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
    cobalt_native_renderer_bypass_stage, 3, "Graphics",
    "Native ForzaTech guest PM4 bypass stage (1=GPU skip only, 2=+RunCommandBuffer skip, "
    "3=+direct D3D draw elision with Xenos HUD [default], "
    "4=+native Stage 4 HUD zero-Xenos driving bypass)")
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
    cobalt_native_fmv, false, "Graphics",
    "Decode fullscreen movies natively via Shift Engine without guest hand-back")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(
    cobalt_native_negate_world_z, false, "Graphics",
    "Negate world Z coordinates (false = raw FM3 CircuitTrackBackend coordinates)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_DOUBLE(
    cobalt_native_car_y_offset, -0.25, "Graphics",
    "Vertical chassis height offset (meters) applied to FM3 CPhysicsBody car positions")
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
  if (!mem || addr < 0x10000u || size == 0u || addr > UINT32_MAX - size) return false;
  auto* heap = mem->LookupHeap(addr);
  return heap &&
         heap->QueryRangeAccess(addr, addr + size - 1u) != rex::memory::PageAccess::kNoAccess;
}

uint32_t ReadBeU32(rex::memory::Memory* mem, uint32_t addr) {
  const uint8_t* p = mem->TranslateVirtual<const uint8_t*>(addr);
  if (!p) return 0u;
  uint32_t v = 0;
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
  auto resolve_real_pres = [&]() -> uint32_t {
    const uint32_t iface = ReadGuestPtr(mem, car_addr + 11156u, 16u);
    if (!iface) return 0u;
    const uint32_t vt = ReadBeU32(mem, iface);
    if (vt == 0x8200310Cu || vt == 0x82100D9Cu || vt == 0x82100E00u) {
      for (uint32_t sub : {4u, 8u, 12u, 16u}) {
        const uint32_t inner = ReadGuestPtr(mem, iface + sub, 512u);
        if (inner && inner != iface) {
          const uint32_t ivt = ReadBeU32(mem, inner);
          if (ivt >= 0x82000000u && ivt < 0x84000000u && ivt != 0x8200310Cu &&
              ivt != 0x82100D9Cu && ivt != 0x82100E00u) {
            return inner;
          }
        }
      }
    }
    return iface;
  };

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
  decltype(&shift_render_set_car_livery_rgba) set_car_livery_rgba = nullptr;
  decltype(&shift_render_set_car_livery_blocks) set_car_livery_blocks = nullptr;
  decltype(&shift_render_compose_car_livery) compose_car_livery = nullptr;
  decltype(&shift_render_clear_car_livery) clear_car_livery = nullptr;
  decltype(&shift_render_set_car_damage) set_car_damage = nullptr;
  decltype(&shift_render_trigger_collision_vfx) trigger_collision_vfx = nullptr;
  decltype(&shift_render_record_frame) record_frame = nullptr;
  decltype(&shift_render_set_quality) set_quality = nullptr;
  decltype(&shift_render_set_graphics) set_graphics = nullptr;
  decltype(&shift_render_trim_caches) trim_caches = nullptr;
  decltype(&shift_render_get_debug_stats) get_debug_stats = nullptr;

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
      if (!std::filesystem::exists(path, ec)) continue;
#if defined(_WIN32)
      handle = LoadLibraryW(path.c_str());
#else
      handle = dlopen(path.c_str(), RTLD_NOW | RTLD_LOCAL);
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
    reset_auto_exposure = reinterpret_cast<decltype(reset_auto_exposure)>(sym("shift_render_reset_auto_exposure"));
    set_car_livery_rgba = reinterpret_cast<decltype(set_car_livery_rgba)>(sym("shift_render_set_car_livery_rgba"));
    set_car_livery_blocks = reinterpret_cast<decltype(set_car_livery_blocks)>(sym("shift_render_set_car_livery_blocks"));
    compose_car_livery = reinterpret_cast<decltype(compose_car_livery)>(sym("shift_render_compose_car_livery"));
    clear_car_livery = reinterpret_cast<decltype(clear_car_livery)>(sym("shift_render_clear_car_livery"));
    set_car_damage = reinterpret_cast<decltype(set_car_damage)>(sym("shift_render_set_car_damage"));
    trigger_collision_vfx = reinterpret_cast<decltype(trigger_collision_vfx)>(sym("shift_render_trigger_collision_vfx"));
    record_frame = reinterpret_cast<decltype(record_frame)>(sym("shift_render_record_frame"));
    set_quality = reinterpret_cast<decltype(set_quality)>(sym("shift_render_set_quality"));
    set_graphics = reinterpret_cast<decltype(set_graphics)>(sym("shift_render_set_graphics"));
    trim_caches = reinterpret_cast<decltype(trim_caches)>(sym("shift_render_trim_caches"));
    get_debug_stats = reinterpret_cast<decltype(get_debug_stats)>(sym("shift_render_get_debug_stats"));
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
  uint32_t width = 0;
  uint32_t height = 0;
};

struct SceneSnapshot {
  static constexpr uint32_t kMaxCars = 16u;
  uint64_t seq = 0;
  bool valid_3d = false;
  bool pure_driving_stage4 = false;
  bool is_paused = false;
  bool is_showroom = false;
  bool is_rewinding = false;
  bool race_started = true;
  uint32_t track_id = 0;
  uint32_t game_mode = 0;
  uint32_t camera_mode = 0;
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
  ShiftDrivingHudState hud{};
  ShiftMinimapBlip hud_blips[kMaxCars]{};
  std::string world_spec;
  uint64_t track_gen = 0;
};

struct RecordPayload {
  class BridgeState* self = nullptr;
  VkColorTarget target{};
  SceneSnapshot snap{};
  bool want_motion = false;
  bool camera_cut = false;
  bool draw_native_hud = false;
  bool hud_only_diff = false;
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
  }

  void Uninstall(rex::system::IGraphicsSystem* gs) {
    std::lock_guard<std::mutex> lock(lifecycle_mutex_);
    rex::kernel::xboxkrnl::SetGuestFileOpenObserver(nullptr);
    SetBypassState(false, false);
    if (gs) gs->SetNativeSceneBridge(nullptr);
    OnDeviceShutdown();
    graphics_system_ = nullptr;
  }

  void ObserveVdSwap(uint64_t seq) {
    g_vdswap_seq.store(seq, std::memory_order_release);
    const bool want_native = (REXCVAR_GET(cobalt_native_renderer) == "native");
    const uint32_t compare_mode =
        want_native ? REXCVAR_GET(cobalt_native_renderer_compare) : 0u;
    SceneSnapshot snap{};
    snap.seq = seq;
    CaptureGuestScene(snap);

    {
      const size_t slot = size_t(seq % kRingSize);
      std::lock_guard<std::mutex> rl(ring_mutex_);
      ring_[slot] = snap;
      latest_ring_seq_.store(seq, std::memory_order_release);
    }

    if (!want_native) {
      SetBypassState(false, false);
      return;
    }
    const bool ready = g_renderer_ready.load(std::memory_order_acquire);
    const bool want_present = snap.valid_3d && ready;
    const bool can_bypass =
        (compare_mode == 0u || compare_mode == 4u) && want_present;
    const bool stage4_eligible =
        can_bypass && (compare_mode == 0u) &&
        REXCVAR_GET(cobalt_native_renderer_bypass_stage) >= 4u &&
        snap.pure_driving_stage4;
    if (stage4_eligible) {
      if (stage4_stable_frames_ < 15u) ++stage4_stable_frames_;
    } else {
      stage4_stable_frames_ = 0u;
    }
    SetBypassState(can_bypass, stage4_eligible && stage4_stable_frames_ >= 15u);
  }

  void TriggerCollisionVfx(const double pos[3], const float normal[3], const float vel[3],
                           float rel_speed_mps, bool should_spark, bool glass_shatter) {
    std::lock_guard<std::mutex> cl(ctx_mutex_);
    if (ctx_ && api_.trigger_collision_vfx) {
      api_.trigger_collision_vfx(ctx_, pos, normal, vel, rel_speed_mps, should_spark ? 1u : 0u,
                                 glass_shatter ? 1u : 0u);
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

      static std::atomic<bool> logged_car_probe{false};
      for (uint32_t car_addr : car_addrs) {
        if (out.car_count >= SceneSnapshot::kMaxCars) break;
        const uint32_t dyn = ReadGuestPtr(mem, car_addr + 11152u, 3440u + 4u * 1040u);
        if (!dyn || dyn <= 2400u || !GuestReadable(mem, dyn - 2400u, 2400u + 3440u + 4u * 1040u)) {
          continue;
        }
        const bool is_player =
            (player_car_addr != 0u) ? (car_addr == player_car_addr) : (out.car_count == 0u);

        ShiftCarState& cs = out.cars[out.car_count];
        cs = {};
        cs.stable_id = car_addr;
        cs.is_player = is_player ? 1u : 0u;
        cs.is_cockpit_view = (is_player && out.camera_mode == 0u) ? 1u : 0u;
        cs.fade_alpha = 1.0f;
        cs.paint_rgb[0] = 0.80f;
        cs.paint_rgb[1] = 0.10f;
        cs.paint_rgb[2] = 0.10f;
        uint32_t paint_ofs = 0u;
        uint32_t paint_argb = 0u;
        const bool got_paint = ReadFm3CarPaint(mem, car_addr, cs, paint_ofs, paint_argb);

        // Scan CCar for MSVC std::string car media name (e.g. "FOR_Fiesta_09", "AUD_R8_08")
        // in [car + 11160 .. car + 12500] and log exact offset on first capture!
        std::string found_media;
        uint32_t found_media_ofs = 0u;
        const uint8_t* car_bytes = mem->TranslateVirtual<const uint8_t*>(car_addr);
        if (car_bytes) {
          for (uint32_t ofs = 11160u; ofs + 32u <= 12500u; ofs += 4u) {
            // MSVC Xbox 360 std::string: [0..15] inline buf or ptr, [16..19] len, [20..23] cap (big-endian)
            uint32_t slen = 0u, scap = 0u;
            std::memcpy(&slen, car_bytes + ofs + 16u, 4u);
            std::memcpy(&scap, car_bytes + ofs + 20u, 4u);
            slen = rex::byte_swap(slen);
            scap = rex::byte_swap(scap);
            if (slen < 5u || slen > 36u || scap < 15u || scap > 128u || slen > scap) continue;
            const char* sptr = nullptr;
            if (scap < 16u) {
              sptr = reinterpret_cast<const char*>(car_bytes + ofs);
            } else {
              uint32_t heap_p = 0u;
              std::memcpy(&heap_p, car_bytes + ofs, 4u);
              heap_p = rex::byte_swap(heap_p);
              if (GuestReadable(mem, heap_p, slen + 1u)) {
                sptr = mem->TranslateVirtual<const char*>(heap_p);
              }
            }
            if (!sptr) continue;
            bool ok = (sptr[0] >= 'A' && sptr[0] <= 'Z' && sptr[1] >= 'A' && sptr[1] <= 'Z');
            bool has_us = false;
            for (uint32_t k = 0; ok && k < slen; ++k) {
              const unsigned char ch = static_cast<unsigned char>(sptr[k]);
              if (ch == '_') has_us = true;
              else if (!std::isalnum(ch)) ok = false;
            }
            if (ok && has_us && sptr[slen] == '\0') {
              found_media.assign(sptr, slen);
              found_media_ofs = ofs;
              break;
            }
          }
        }
        if (!found_media.empty()) {
          std::snprintf(cs.media_name, sizeof(cs.media_name), "%s", found_media.c_str());
        } else if (!obs_car.empty()) {
          std::snprintf(cs.media_name, sizeof(cs.media_name), "%s", obs_car.c_str());
        }

        const float px = ReadBeF32(mem, dyn - 2384u);
        const float py = ReadBeF32(mem, dyn - 2380u);
        const float pz = ReadBeF32(mem, dyn - 2376u);
        if (!std::isfinite(px) || !std::isfinite(py) || !std::isfinite(pz)) {
          continue;
        }
        static std::atomic<uint32_t> logged_paints{0u};
        if (got_paint && logged_paints.fetch_add(1u, std::memory_order_relaxed) < 8u) {
          REXLOG_INFO("ForzaTech FM3 car paint: media='{}' player={} ofs={:X} argb={:08X} fin={}",
                      cs.media_name, is_player, paint_ofs, paint_argb, cs.paint_finish);
        }

        float rx[3] = {ReadBeF32(mem, dyn - 2368u), ReadBeF32(mem, dyn - 2364u),
                       ReadBeF32(mem, dyn - 2360u) * zsf};
        float ry[3] = {ReadBeF32(mem, dyn - 2352u), ReadBeF32(mem, dyn - 2348u),
                       ReadBeF32(mem, dyn - 2344u) * zsf};
        float rz[3] = {ReadBeF32(mem, dyn - 2336u), ReadBeF32(mem, dyn - 2332u),
                       ReadBeF32(mem, dyn - 2328u) * zsf};
        if (neg_z) {
          // Flipping world Z mirrors handedness: negate local Z basis so det(R)=+1.
          rz[0] = -rz[0];
          rz[1] = -rz[1];
          rz[2] = -rz[2];
        }
        BasisRowsToQuat(rx, ry, rz, cs.orientation_quat);

        // Compute exact per-car CG-to-wheel-hub height & longitudinal offset from FM3's 4 wheel hubs
        // (wa + 176 = physical wheel hub world XYZ), matching FH1's exact wheel-hub origin contract.
        const double raw_pos[3] = {double(px), double(py), double(pz) * zs};
        double cg_h_sum = 0.0, cg_f_sum = 0.0;
        uint32_t cg_n = 0u;
        for (int gw = 0; gw < 4; ++gw) {
          const uint32_t wa = dyn + 3440u + uint32_t(gw) * 1040u;
          const double wx = double(ReadBeF32(mem, wa + 176u));
          const double wy = double(ReadBeF32(mem, wa + 180u));
          const double wz = double(ReadBeF32(mem, wa + 184u)) * zs;
          if (!std::isfinite(wx) || !std::isfinite(wy) || !std::isfinite(wz)) continue;
          const double dx = raw_pos[0] - wx, dy = raw_pos[1] - wy, dz = raw_pos[2] - wz;
          const double d2 = dx * dx + dy * dy + dz * dz;
          const double h_up = dx * double(ry[0]) + dy * double(ry[1]) + dz * double(ry[2]);
          const double h_fwd = dx * double(rz[0]) + dy * double(rz[1]) + dz * double(rz[2]);
          if (d2 > 0.25 && d2 < 12.25 && h_up > -0.25 && h_up < 1.15) {
            cg_h_sum += h_up;
            cg_f_sum += h_fwd;
            ++cg_n;
          }
        }
        const double car_y_ofs = REXCVAR_GET(cobalt_native_car_y_offset);
        const double cg_height = (cg_n >= 2u) ? (cg_h_sum / double(cg_n)) : -car_y_ofs;
        const double cg_fwd = (cg_n == 4u) ? std::clamp(cg_f_sum / 4.0, -0.35, 0.35) : 0.0;
        cs.position[0] = raw_pos[0] - double(ry[0]) * cg_height - double(rz[0]) * cg_fwd;
        cs.position[1] = raw_pos[1] - double(ry[1]) * cg_height - double(rz[1]) * cg_fwd;
        cs.position[2] = raw_pos[2] - double(ry[2]) * cg_height - double(rz[2]) * cg_fwd;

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
        cs.steer_wheel_rad = std::isfinite(steer_in) ? steer_in * 1.57f : 0.0f;
        cs.has_lamp_vectors = 1u;
        cs.dynamic_lights_amount[0] = (std::isfinite(brake_in) && brake_in > 0.08f) ? 1.0f : 0.0f;

        // 4 wheels at dyn + 3440 + w*1040 (FL=0, FR=1, RL=2, RR=3 -> Shift order FL,FR,RR,RL).
        // Front steer comes cleanly from steer_in; rear wheels stay straight (0 rad).
        constexpr int kGuestWheelForShift[4] = {0, 1, 3, 2};
        const float front_steer = std::isfinite(steer_in) ? std::clamp(steer_in * 0.52f, -0.65f, 0.65f) : 0.0f;
        for (int sw = 0; sw < 4; ++sw) {
          const uint32_t wa = dyn + 3440u + uint32_t(kGuestWheelForShift[sw]) * 1040u;
          auto& dst_w = cs.wheels[sw];
          const float om = ReadBeF32(mem, wa + 12u);
          const float rad = ReadBeF32(mem, wa + 832u);
          dst_w.steer_rad = (sw == 0 || sw == 1) ? front_steer : 0.0f;
          dst_w.omega_rad_s = (std::isfinite(om) && std::fabs(om) < 500.0f) ? om : 0.0f;
          dst_w.radius = (std::isfinite(rad) && rad > 0.15f && rad < 0.75f) ? rad : 0.33f;
          dst_w.right_side = (sw == 1 || sw == 2) ? 1u : 0u;
          dst_w.contact = 1u;
        }

        ++out.car_count;

        if (is_player) {
          const double edx = out.eye_d[0] - cs.position[0];
          const double edy = out.eye_d[1] - cs.position[1];
          const double edz = out.eye_d[2] - cs.position[2];
          const double eye_car_d2 = edx * edx + edy * edy + edz * edz;
          if (eye_car_d2 < 1.85 * 1.85) {
            cs.is_cockpit_view = 1u;
            // Build live rearview mirror view-projection looking backward from inside the cabin.
            const float me[3] = {float(cs.position[0] + double(ry[0]) * 1.15),
                                 float(cs.position[1] + double(ry[1]) * 1.15),
                                 float(cs.position[2] + double(ry[2]) * 1.15)};
            out.mirror_eye[0] = me[0];
            out.mirror_eye[1] = me[1];
            out.mirror_eye[2] = me[2];
            const float mf[3] = {-rz[0], -rz[1], -rz[2]};
            const float mr[3] = {rx[0], rx[1], rx[2]};
            const float mu[3] = {ry[0], ry[1], ry[2]};
            const float f_y = 1.0f / std::tan(0.30f);
            const float f_x = f_y / 3.5f;
            const float zn = 0.25f, zf = 400.0f;
            const float qz = zn / (zf - zn);
            const float dot_r = -(mr[0] * me[0] + mr[1] * me[1] + mr[2] * me[2]);
            const float dot_u = -(mu[0] * me[0] + mu[1] * me[1] + mu[2] * me[2]);
            const float dot_f = -(mf[0] * me[0] + mf[1] * me[1] + mf[2] * me[2]);
            float mv[16] = {
                mr[0], mu[0], mf[0], 0.0f,
                mr[1], mu[1], mf[1], 0.0f,
                mr[2], mu[2], mf[2], 0.0f,
                dot_r, dot_u, dot_f, 1.0f,
            };
            float mp[16] = {};
            mp[0] = f_x;
            mp[5] = -f_y;
            mp[10] = -qz;
            mp[11] = 1.0f;
            mp[14] = zf * qz;
            for (int col = 0; col < 4; ++col) {
              for (int row = 0; row < 4; ++row) {
                float s = 0.0f;
                for (int k = 0; k < 4; ++k) s += mp[k * 4 + row] * mv[col * 4 + k];
                out.mirror_vp[col * 4 + row] = s;
              }
            }
            out.rearview_mirror_enabled = true;
          }
          cobalt::fm3_render_test::ObserveVehiclePose(px, py, pz);

          // Populate Stage 4 HUD state.
          out.hud.enabled = (!out.is_showroom && !out.is_paused && (game_mode == 0u || game_mode == 2u)) ? 1u : 0u;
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
            if (g_race_stats_snapshot.valid) {
              out.hud.place = int32_t(g_race_stats_snapshot.place);
              out.hud.total_cars = int32_t(g_race_stats_snapshot.total_cars);
              out.hud.lap = int32_t(g_race_stats_snapshot.lap);
              out.hud.total_laps = int32_t(g_race_stats_snapshot.total_laps);
              out.hud.race_time_s = g_race_stats_snapshot.race_time_s;
              out.hud.progress_01 = g_race_stats_snapshot.progress_01;
              out.race_time_s = float(g_race_stats_snapshot.race_time_s);
            }
          }
          // Live FM3 scoring manager at 0x82C21100: [mgr+20..24) = std::vector<CCarScore*>,
          // CCarScore + 48 = double race_time_s, + 56/-152 = current_lap_s.
          if (out.hud.total_cars <= 0) {
            out.hud.total_cars = int32_t(car_addrs.size());
            out.hud.place = int32_t(car_addrs.size());
            out.hud.lap = 0;
            out.hud.total_laps = 3;
            const uint32_t smgr = ReadGuestPtr(mem, 0x82C21100u, 320u);
            if (smgr) {
              const uint32_t sb = ReadGuestPtr(mem, smgr + 20u, 4u);
              const uint32_t se = ReadBeU32(mem, smgr + 24u);
              if (sb && se > sb && (se - sb) <= 4u * 32u && GuestReadable(mem, sb, se - sb)) {
                const uint32_t n_sc = (se - sb) / 4u;
                out.hud.total_cars = int32_t(n_sc);
                const uint32_t sc0 = ReadGuestPtr(mem, sb + (n_sc - 1u) * 4u, 256u);
                if (sc0) {
                  uint64_t rt_bits = (uint64_t(ReadBeU32(mem, sc0 + 48u)) << 32) | ReadBeU32(mem, sc0 + 52u);
                  double rt = std::bit_cast<double>(rt_bits);
                  if (std::isfinite(rt) && rt >= 0.0 && rt < 36000.0) {
                    out.hud.race_time_s = rt;
                    out.race_time_s = float(rt);
                  }
                  static std::atomic<bool> logged_score{false};
                  if (rt > 0.2 && !logged_score.exchange(true, std::memory_order_relaxed)) {
                    REXLOG_INFO("ForzaTech FM3 score probe: mgr={:08X} n={} sc0={:08X} rt={:.3f} u32[8..44]={:X},{:X},{:X},{:X},{:X},{:X},{:X},{:X},{:X},{:X}",
                                smgr, n_sc, sc0, rt,
                                ReadBeU32(mem, sc0 + 8u), ReadBeU32(mem, sc0 + 12u),
                                ReadBeU32(mem, sc0 + 16u), ReadBeU32(mem, sc0 + 20u),
                                ReadBeU32(mem, sc0 + 24u), ReadBeU32(mem, sc0 + 28u),
                                ReadBeU32(mem, sc0 + 32u), ReadBeU32(mem, sc0 + 36u),
                                ReadBeU32(mem, sc0 + 40u), ReadBeU32(mem, sc0 + 44u));
                  }
                }
              }
            }
          }

          // Populate Native Audio bridge telemetry.
          audio_in.valid_driving = !out.is_showroom && (game_mode == 0u || game_mode == 2u);
          audio_in.pure_driving = audio_in.valid_driving && !out.is_paused;
          audio_in.is_paused = out.is_paused;
          audio_in.in_race = (game_mode == 0u || game_mode == 2u);
          audio_in.is_cockpit = cs.is_cockpit_view != 0u;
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
          audio_in.rpm = real_rpm;
          audio_in.idle_rpm = idle_rpm;
          audio_in.redline_rpm = red_rpm;
          audio_in.throttle = cs.throttle;
          audio_in.speed_mps = cs.speed_mps;
          audio_in.gear = cs.gear;
          audio_in.dt_sec = out.dt_sec;
        }
      }
      // Populate opponent minimap blips from race cars[1..car_count-1].
      uint32_t bc = 0u;
      for (uint32_t i = 1u; i < out.car_count && bc < SceneSnapshot::kMaxCars; ++i) {
        auto& b = out.hud_blips[bc++];
        b = {};
        b.world_x = out.cars[i].position[0];
        b.world_y = float(out.cars[i].position[1]);
        b.world_z = out.cars[i].position[2];
        b.kind = 1u;
      }
      out.hud.blip_count = bc;
    }

    // Outdoor UITrack showroom showcase: use live CCarPresentation@Presentation_Unified::SetTransform
    // pose & CCarMaterial[0] paint when observed, falling back to CarPositioning (0,0,0).
    if (out.is_showroom && out.car_count == 0u && !obs_car.empty()) {
      ShiftCarState& cs = out.cars[0];
      cs = {};
      cs.stable_id = 0x5549545241434Bull;
      cs.is_player = 1u;
      cs.fade_alpha = 1.0f;
      std::snprintf(cs.media_name, sizeof(cs.media_name), "%s", obs_car.c_str());
      cs.position[0] = 0.0;
      cs.position[1] = 0.31;
      cs.position[2] = 0.0;
      cs.orientation_quat[3] = 1.0f;
      bool got_showroom_xform = false;
      {
        std::lock_guard lock(g_obs_showroom_car.mtx);
        if (g_obs_showroom_car.valid && (out.seq <= g_obs_showroom_car.frame_stamp + 600u)) {
          const float* m = g_obs_showroom_car.mat;
          // CCarPresentation@Presentation_Unified::SetTransform stores a left-handed matrix
          // (det = -1 with negated forward axis rz); negating rz restores det = +1 facing camera.
          const float rx[3] = {m[0], m[1], m[2] * zsf};
          const float ry[3] = {m[4], m[5], m[6] * zsf};
          float rz[3] = {m[8], m[9], m[10] * zsf};
          const float det = rx[0] * (ry[1] * rz[2] - ry[2] * rz[1]) -
                            rx[1] * (ry[0] * rz[2] - ry[2] * rz[0]) +
                            rx[2] * (ry[0] * rz[1] - ry[1] * rz[0]);
          if (det < 0.0f) {
            rz[0] = -rz[0];
            rz[1] = -rz[1];
            rz[2] = -rz[2];
          }
          BasisRowsToQuat(rx, ry, rz, cs.orientation_quat);
          constexpr double kShowroomGroundLift = 0.15;
          cs.position[0] = double(m[12]) + double(ry[0]) * kShowroomGroundLift;
          cs.position[1] = double(m[13]) + double(ry[1]) * kShowroomGroundLift;
          cs.position[2] = double(m[14]) * zs + double(ry[2]) * kShowroomGroundLift;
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
      for (int sw = 0; sw < 4; ++sw) {
        cs.wheels[sw].radius = 0.31f;
        cs.wheels[sw].right_side = (sw == 1 || sw == 2) ? 1u : 0u;
        cs.wheels[sw].contact = 1u;
      }
      out.car_count = 1u;
      static std::atomic<bool> logged_showroom_eye{false};
      if (got_showroom_xform && !logged_showroom_eye.exchange(true, std::memory_order_relaxed)) {
        const float* m = g_obs_showroom_car.mat;
        REXLOG_INFO("ForzaTech FM3 UITrack showroom car='{}' pos=({:.2f},{:.2f},{:.2f}) rx=({:.3f},{:.3f},{:.3f}) ry=({:.3f},{:.3f},{:.3f}) rz=({:.3f},{:.3f},{:.3f}) eye=({:.2f},{:.2f},{:.2f}) fov={:.3f}",
                    cs.media_name, cs.position[0], cs.position[1], cs.position[2],
                    m[0], m[1], m[2], m[4], m[5], m[6], m[8], m[9], m[10],
                    out.eye_d[0], out.eye_d[1], out.eye_d[2], out.fov_y);
      }
    }

    if (audio_in.valid_driving) {
      cobalt::native_audio::forzatech_audio_bridge::UpdateFromGuestScene(audio_in);
    } else {
      cobalt::native_audio::forzatech_audio_bridge::NotifyNotDriving();
    }

    out.valid_3d = true;
    out.pure_driving_stage4 = !out.is_showroom && !out.is_paused && (game_mode == 0u) && (out.car_count > 0u);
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
    }
    if (gipa) {
      vk_get_phys_mem_props_ = reinterpret_cast<PFN_vkGetPhysicalDeviceMemoryProperties>(
          gipa(reinterpret_cast<VkInstance>(info.instance), "vkGetPhysicalDeviceMemoryProperties"));
    }
    if (REXCVAR_GET(cobalt_native_renderer) == "native") {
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
          SHIFT_VK_FEAT_SAMPLER_ANISOTROPY | SHIFT_VK_FEAT_BC_COMPRESSION | SHIFT_VK_FEAT_DEPTH_CLAMP;
      vk_desc.msaa = REXCVAR_GET(cobalt_native_renderer_msaa);
      vk_desc.shadow_size = REXCVAR_GET(cobalt_native_renderer_shadow_size);
      vk_desc.shadow_cascades = REXCVAR_GET(cobalt_native_renderer_shadow_cascades);
      vk_desc.anisotropy = float(REXCVAR_GET(cobalt_native_anisotropy));
      vk_desc.rt_mode = uint8_t(REXCVAR_GET(cobalt_native_renderer_rt));
      vk_desc.quality_preset = uint8_t(REXCVAR_GET(cobalt_native_renderer_quality));
      vk_desc.reverse_z = 1u;

      ShiftRenderContext* created = nullptr;
      char err[512]{};
      if (api_.create(&vk_desc, &created, err, sizeof(err)) != 0 || !created) {
        REXLOG_ERROR("ForzaTech native renderer create failed: {}", err);
        return;
      }

      std::string game_root_u8 = mount_.game_root.string();
      std::string tu_u8 = mount_.tu_path.string();
      std::string dlc_u8 = mount_.dlc_dir.string();
      std::vector<std::string> mod_u8;
      const char* mod_ptrs[SHIFT_RENDER_MAX_EXTRA_ROOTS]{};
      for (size_t i = 0; i < mount_.mod_roots.size() && i < SHIFT_RENDER_MAX_EXTRA_ROOTS; ++i) {
        mod_u8.push_back(mount_.mod_roots[i].string());
        mod_ptrs[i] = mod_u8.back().c_str();
      }
      std::string init_world;
      {
        std::lock_guard lock(g_obs_mutex);
        init_world = g_observed_track + "/" + g_observed_ribbon;
      }
      ShiftContentMountDesc md{};
      md.game_root = game_root_u8.c_str();
      md.tu_path = tu_u8.empty() ? nullptr : tu_u8.c_str();
      md.dlc_dir = dlc_u8.empty() ? nullptr : dlc_u8.c_str();
      md.mod_root_count = uint32_t(mod_u8.size());
      for (size_t i = 0; i < mod_u8.size(); ++i) md.mod_roots[i] = mod_ptrs[i];
      md.world_name = init_world.c_str();
      md.game_id = "fm3";
      if (api_.mount_content(created, &md, err, sizeof(err)) != 0) {
        REXLOG_ERROR("ForzaTech FM3 mount_content failed: {}", err);
        api_.destroy(created);
        return;
      }
      if (api_.prewarm_ex) {
        (void)api_.prewarm_ex(created, 1280u, 720u, uint32_t(VK_FORMAT_A2B10G10R10_UNORM_PACK32), 0u,
                              err, sizeof(err));
      }
      {
        std::lock_guard<std::mutex> cl(ctx_mutex_);
        ctx_ = created;
        loaded_world_spec_ = init_world;
      }
      g_renderer_ready.store(true, std::memory_order_release);
      REXLOG_INFO("ForzaTech FM3 native renderer ready (world={})", init_world);
    });
  }

  void OnDeviceShutdown() {
    g_renderer_ready.store(false, std::memory_order_release);
    if (init_thread_.joinable()) init_thread_.join();
    {
      std::lock_guard<std::mutex> cl(ctx_mutex_);
      if (ctx_ && api_.destroy) {
        api_.destroy(ctx_);
        ctx_ = nullptr;
      }
    }
    DestroyTargets();
    api_.Unload();
    init_started_.store(false);
  }

  bool EnsureTargets(uint32_t width, uint32_t height) {
    if (width == 0u || height == 0u) return false;
    if (targets_[0].image != VK_NULL_HANDLE && targets_[0].width == width &&
        targets_[0].height == height) {
      return true;
    }
    DestroyTargets();
    if (!vk_create_image_ || !vk_alloc_mem_ || !vk_bind_mem_ || !vk_create_view_ ||
        !vk_get_mem_reqs_ || !vk_get_phys_mem_props_) {
      return false;
    }
    auto dev = reinterpret_cast<VkDevice>(vk_info_.device);
    VkPhysicalDeviceMemoryProperties mem_props{};
    vk_get_phys_mem_props_(reinterpret_cast<VkPhysicalDevice>(vk_info_.physical_device), &mem_props);

    for (auto& t : targets_) {
      VkImageCreateInfo ci{};
      ci.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
      ci.imageType = VK_IMAGE_TYPE_2D;
      ci.format = VK_FORMAT_A2B10G10R10_UNORM_PACK32;
      ci.extent = {width, height, 1};
      ci.mipLevels = 1;
      ci.arrayLayers = 1;
      ci.samples = VK_SAMPLE_COUNT_1_BIT;
      ci.tiling = VK_IMAGE_TILING_OPTIMAL;
      ci.usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT |
                 VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
      ci.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
      ci.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
      if (vk_create_image_(dev, &ci, nullptr, &t.image) != VK_SUCCESS) {
        DestroyTargets();
        return false;
      }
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
        DestroyTargets();
        return false;
      }
      VkMemoryAllocateInfo ai{};
      ai.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
      ai.allocationSize = req.size;
      ai.memoryTypeIndex = mem_type;
      if (vk_alloc_mem_(dev, &ai, nullptr, &t.memory) != VK_SUCCESS ||
          vk_bind_mem_(dev, t.image, t.memory, 0) != VK_SUCCESS) {
        DestroyTargets();
        return false;
      }
      VkImageViewCreateInfo vi{};
      vi.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
      vi.image = t.image;
      vi.viewType = VK_IMAGE_VIEW_TYPE_2D;
      vi.format = VK_FORMAT_A2B10G10R10_UNORM_PACK32;
      vi.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
      if (vk_create_view_(dev, &vi, nullptr, &t.view) != VK_SUCCESS) {
        DestroyTargets();
        return false;
      }
      t.width = width;
      t.height = height;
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
  }

  static void RecordCallbackThunk(void* vk_cmd, void* user) {
    auto* p = static_cast<RecordPayload*>(user);
    if (p && p->self) p->self->ExecuteRecord(vk_cmd, *p);
  }

  void ExecuteRecord(void* vk_cmd, const RecordPayload& p) {
    std::lock_guard<std::mutex> cl(ctx_mutex_);
    if (!ctx_ || !api_.record_frame) return;

    // Hot-swap FM3 circuit track/ribbon when guest loads a new track!
    if (!p.snap.world_spec.empty() && p.snap.world_spec != loaded_world_spec_ && api_.set_world) {
      char werr[256]{};
      if (api_.set_world(ctx_, p.snap.world_spec.c_str(), p.snap.eye_d[0], p.snap.eye_d[2], werr,
                         sizeof(werr)) == 0) {
        loaded_world_spec_ = p.snap.world_spec;
        REXLOG_INFO("ForzaTech FM3 switched world to {}", loaded_world_spec_);
      } else {
        REXLOG_WARN("ForzaTech FM3 set_world({}) failed: {}", p.snap.world_spec, werr);
        loaded_world_spec_ = p.snap.world_spec;  // Avoid retrying every frame.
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
    fd.real_time_sec = p.snap.real_time_sec;
    fd.dt_sec = p.snap.dt_sec;
    fd.is_paused = p.snap.is_paused ? 1u : 0u;
    fd.is_showroom = p.snap.is_showroom ? 1u : 0u;
    fd.want_motion_vectors = p.want_motion ? 1u : 0u;
    fd.track_id = p.snap.track_id;
    fd.game_mode = p.snap.game_mode;
    fd.camera_mode = p.snap.camera_mode;
    fd.is_rewinding = p.snap.is_rewinding ? 1u : 0u;
    fd.race_started = p.snap.race_started ? 1u : 0u;
    uint8_t pfx = 0u;
    if (!REXCVAR_GET(cobalt_native_motion_blur) || p.snap.is_paused || p.snap.is_showroom) {
      pfx |= SHIFT_POST_FX_DISABLE_MOTION_BLUR;
    }
    if (!REXCVAR_GET(cobalt_native_bloom)) pfx |= SHIFT_POST_FX_DISABLE_BLOOM;
    if (!REXCVAR_GET(cobalt_native_dof)) pfx |= SHIFT_POST_FX_DISABLE_DOF;
    if (p.want_motion) pfx |= SHIFT_POST_FX_TEMPORAL_UPSCALER;
    if (p.camera_cut) pfx |= SHIFT_POST_FX_CAMERA_CUT;
    fd.post_fx_flags = pfx;
    fd.hud_only_diff_mode = p.hud_only_diff ? 1u : 0u;
    fd.race_time_s = p.snap.race_time_s;
    if (p.snap.rearview_mirror_enabled) {
      std::memcpy(fd.mirror_vp, p.snap.mirror_vp, sizeof(fd.mirror_vp));
      std::memcpy(fd.mirror_eye, p.snap.mirror_eye, sizeof(fd.mirror_eye));
    }
    fd.car_count = p.snap.car_count;
    fd.cars = p.snap.cars;
    ShiftDrivingHudState hud_local{};
    if (p.draw_native_hud) {
      hud_local = p.snap.hud;
      hud_local.blips = p.snap.hud_blips;
      fd.hud = &hud_local;
    }

    ShiftRenderTargetDesc td{};
    td.cmd = vk_cmd;
    td.color_image = reinterpret_cast<ShiftVkObject>(p.target.image);
    td.color_view = reinterpret_cast<ShiftVkObject>(p.target.view);
    td.color_format = uint32_t(VK_FORMAT_A2B10G10R10_UNORM_PACK32);
    td.color_final_layout = uint32_t(VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    td.width = p.target.width;
    td.height = p.target.height;

    ShiftRenderFrameOutput info{};
    char err[256]{};
    if (api_.record_frame(ctx_, &fd, &td, &info, err, sizeof(err)) != 0) {
      REXLOG_WARN("ForzaTech FM3 record_frame failed: {}", err);
    } else if (info.adapted_luminance > 0.0f) {
      last_adapted_lum_.store(info.adapted_luminance, std::memory_order_relaxed);
    }
  }

  bool OnPrepareSwap(const rex::system::NativePreSwapRequest& req,
                     rex::system::NativePreSwapResult& out) {
    if (REXCVAR_GET(cobalt_native_renderer) != "native") return false;
    if (!init_started_.load(std::memory_order_acquire)) StartInitAsync();
    if (!g_renderer_ready.load(std::memory_order_acquire)) return false;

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
    if (!found || !snap.valid_3d) return false;

    const uint32_t compare_mode = REXCVAR_GET(cobalt_native_renderer_compare);
    const uint32_t render_w = req.width;
    const uint32_t render_h = req.height;
    if (!EnsureTargets(render_w, render_h)) return false;
    if (render_w > 0u && render_h > 0u) {
      g_native_active_aspect.store(float(render_w) / float(render_h), std::memory_order_relaxed);
    }

    const size_t slot = size_t(target_cursor_++ % kTargetCount);
    RecordPayload& payload = payloads_[slot];
    payload.self = this;
    payload.target = targets_[slot];
    payload.snap = snap;
    payload.want_motion = req.want_motion_vectors;
    payload.camera_cut = false;
    payload.hud_only_diff = (compare_mode == 4u || compare_mode == 5u);
    payload.draw_native_hud = payload.hud_only_diff ||
                              (g_full_bypass_active.load(std::memory_order_acquire) && compare_mode == 0u);
    payload.jitter_x = req.jitter_x;
    payload.jitter_y = req.jitter_y;

    out = {};
    out.active = true;
    out.record_callback = &RecordCallbackThunk;
    out.record_user = &payload;
    out.color_image = reinterpret_cast<uint64_t>(targets_[slot].image);
    out.color_view = reinterpret_cast<uint64_t>(targets_[slot].view);
    out.render_width = render_w;
    out.render_height = render_h;
    out.display_width = render_w;
    out.display_height = render_h;
    out.adapted_luminance = last_adapted_lum_.load(std::memory_order_relaxed);
    out.near_plane = snap.near_plane;
    out.far_plane = snap.far_plane;
    out.fov_y = snap.fov_y;
    out.compare_mode = compare_mode;
    out.compare_split = float(REXCVAR_GET(cobalt_native_renderer_compare_split));
    out.skip_hud_composite = payload.draw_native_hud && (compare_mode == 0u);
    return true;
  }

  void OnFinishSwap(uint64_t /*frame_sequence*/) {}

  std::mutex lifecycle_mutex_;
  rex::system::IGraphicsSystem* graphics_system_ = nullptr;
  MountConfig mount_{};
  rex::system::NativeVulkanDeviceInfo vk_info_{};

  RenderApi api_{};
  std::atomic<bool> init_started_{false};
  std::thread init_thread_;
  std::mutex ctx_mutex_;
  ShiftRenderContext* ctx_ = nullptr;
  std::string loaded_world_spec_;

  std::mutex ring_mutex_;
  SceneSnapshot ring_[kRingSize]{};
  std::atomic<uint64_t> latest_ring_seq_{0};

  VkColorTarget targets_[kTargetCount]{};
  RecordPayload payloads_[kTargetCount]{};
  uint64_t target_cursor_ = 0;

  std::chrono::steady_clock::time_point start_time_{};
  std::chrono::steady_clock::time_point last_time_{};
  bool has_clock_ = false;
  uint32_t stage4_stable_frames_ = 0;
  std::atomic<float> last_adapted_lum_{0.0f};

  PFN_vkCreateImage vk_create_image_ = nullptr;
  PFN_vkDestroyImage vk_destroy_image_ = nullptr;
  PFN_vkGetImageMemoryRequirements vk_get_mem_reqs_ = nullptr;
  PFN_vkAllocateMemory vk_alloc_mem_ = nullptr;
  PFN_vkFreeMemory vk_free_mem_ = nullptr;
  PFN_vkBindImageMemory vk_bind_mem_ = nullptr;
  PFN_vkCreateImageView vk_create_view_ = nullptr;
  PFN_vkDestroyImageView vk_destroy_view_ = nullptr;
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
  g_obs_cam.near_plane = (cam_mode == 0u) ? 0.08f : 0.25f;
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
    if (std::isfinite(near_p) && near_p > 0.01f && near_p < 5.0f) g_obs_cam.near_plane = near_p;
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

void ObserveMovieOpened(std::string_view /*guest_path*/, bool /*skip_requested*/) {}
bool IsNativeFmvActive() { return g_native_fmv_active.load(std::memory_order_acquire); }
bool ConsumeNativeFmvFinished() { return g_native_fmv_finished.exchange(false, std::memory_order_acq_rel); }
void CloseNativeFmv() { g_native_fmv_active.store(false, std::memory_order_release); }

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

void PublishGuestRaceStats(const GuestRaceStatsSnapshot& stats) {
  std::lock_guard lock(g_race_stats_mutex);
  g_race_stats_snapshot = stats;
}

void PublishGuestProfileSettings(const GuestProfileHudSettings& settings) {
  std::lock_guard lock(g_race_stats_mutex);
  g_profile_hud_settings = settings;
}

bool BeginDualCapture(std::string* reason_out) {
  if (reason_out) *reason_out = "not_implemented";
  return false;
}
bool WaitForDualCaptureReady(DualCaptureMeta& /*out_meta*/, uint32_t /*timeout_ms*/) { return false; }
void EndDualCapture() {}
bool IsDualCaptureActive() { return false; }

void GetNativeRenderUiSnapshot(NativeRenderUiSnapshot& out) {
#if defined(COBALT_SHIFT_HAS_FORZATECH_RENDER) && COBALT_SHIFT_HAS_FORZATECH_RENDER
  g_bridge.GetUiSnapshot(out);
#else
  out = {};
#endif
}

void NotifyDebugOverlayVisible(bool /*visible*/) {}

}  // namespace cobalt::native_renderer::forzatech_bridge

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
