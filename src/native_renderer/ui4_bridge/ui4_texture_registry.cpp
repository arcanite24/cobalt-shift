#include "native_renderer/ui4_bridge/ui4_texture_registry.h"

#include <utility>

namespace cobalt::native_renderer::ui4_bridge {

void Ui4TextureRegistry::RegisterXds(uint64_t guest_key, std::string vfs_path, bool is_srgb,
                                     uint16_t width, uint16_t height) {
  if (guest_key == 0) return;
  std::lock_guard<std::mutex> lock(mutex_);
  RegisteredUi4Texture entry{};
  entry.guest_key = guest_key;
  entry.kind = SHIFT_UI4_TEX_XDS_VFS;
  entry.is_srgb = is_srgb;
  entry.width = width;
  entry.height = height;
  entry.vfs_path = std::move(vfs_path);
  entries_[guest_key] = std::move(entry);
}

void Ui4TextureRegistry::RegisterRtt(uint64_t guest_key, ShiftUi4TextureKind kind,
                                     std::string debug_label, bool is_srgb,
                                     uint16_t width, uint16_t height) {
  if (guest_key == 0 || kind == SHIFT_UI4_TEX_NONE) return;
  std::lock_guard<std::mutex> lock(mutex_);
  RegisteredUi4Texture entry{};
  entry.guest_key = guest_key;
  entry.kind = kind;
  entry.is_srgb = is_srgb;
  entry.width = width;
  entry.height = height;
  entry.vfs_path = std::move(debug_label);
  entries_[guest_key] = std::move(entry);
}

void Ui4TextureRegistry::Unregister(uint64_t guest_key) {
  std::lock_guard<std::mutex> lock(mutex_);
  entries_.erase(guest_key);
}

void Ui4TextureRegistry::Clear() {
  std::lock_guard<std::mutex> lock(mutex_);
  entries_.clear();
  unresolved_lookups_.store(0, std::memory_order_relaxed);
}

bool Ui4TextureRegistry::Resolve(uint64_t guest_key, RegisteredUi4Texture& out) const {
  if (guest_key == 0) {
    out = RegisteredUi4Texture{};
    return false;
  }
  std::lock_guard<std::mutex> lock(mutex_);
  auto it = entries_.find(guest_key);
  if (it == entries_.end()) {
    unresolved_lookups_.fetch_add(1, std::memory_order_relaxed);
    out = RegisteredUi4Texture{};
    out.guest_key = guest_key;
    return false;
  }
  out = it->second;
  return true;
}

size_t Ui4TextureRegistry::size() const {
  std::lock_guard<std::mutex> lock(mutex_);
  return entries_.size();
}

}  // namespace cobalt::native_renderer::ui4_bridge
