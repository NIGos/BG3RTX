// When slSetVulkanInfo may run (layer/streamline.cpp sl_device_ready). No Vulkan.
//
// NGX, initialised inside slSetVulkanInfo, resolves its device functions through
// vulkan-1's vkGetDeviceProcAddr. The loader fills the device's dispatch table only
// after the whole layer chain's vkCreateDevice has returned. A layer above ours
// (ReShade) calls vkGetDeviceQueue inside its own vkCreateDevice, so "the first
// vkGetDeviceQueue" can arrive before that: NGX then gets null for every device
// function and Streamline crashes on vkGetBufferDeviceAddress (2026-11-05).
// The game's NGX Init is the first point that is surely after vkCreateDevice
// returned to the game, and still before the game uses NGX.
#pragma once

namespace bg3::sl_init {

enum class Trigger {
  DeviceQueue,   // the first vkGetDeviceQueue/2 on the device
  GameNgxInit,   // the game calls NVSDK_NGX_VULKAN_Init* (stubbed while NGX is shared)
  Swapchain,     // the first vkCreateSwapchainKHR
};

// at: sl_init_at (0 = early, before the game's NGX; 1 = at the first swapchain).
// after_create: sl_init_after_create (move the early point from the first
// vkGetDeviceQueue to the game's NGX Init).
inline bool init_now(int at, bool after_create, Trigger t) {
  if (t == Trigger::Swapchain) return true;   // always after vkCreateDevice returned
  if (at != 0) return false;
  return after_create ? t == Trigger::GameNgxInit : t == Trigger::DeviceQueue;
}

// Who initialises NGX when the game's Init is shared (fg_game_ngx=2). sl.common
// calls NVSDK_NGX_VULKAN_Init only for a supported plugin that needs NGX, and of
// the features loaded here only DLSS-G does (SDK 2.14.16 commonEntry.cpp,
// updateCommonEmbeddedJSONConfig: adapter, driver and OS). On any other machine
// answering the game "success" would leave NGX uninitialised: no DLSS, no RR.
enum class NgxOwner { Undecided, Streamline, Game };
enum class DlssgSupport { Ok, HwsDisabled, No };   // slIsFeatureSupported(DLSS-G)

// Hardware scheduling off is no part of sl.common's test, so NGX exists then. But
// slIsFeatureSupported reports it before the driver, OS and failed-NGX cases;
// those unload the plugin, so it must still be loaded.
inline NgxOwner ngx_owner(bool set_vulkan_info_ok, DlssgSupport support, bool dlssg_loaded) {
  const bool streamline = set_vulkan_info_ok &&
      (support == DlssgSupport::Ok || (support == DlssgSupport::HwsDisabled && dlssg_loaded));
  return streamline ? NgxOwner::Streamline : NgxOwner::Game;
}

// The game's Init runs for real when Streamline will not provide NGX. Undecided
// with a Streamline device: its init is still to come (sl_init_at=1).
inline bool forward_game_init(NgxOwner owner, bool streamline_device) {
  return owner == NgxOwner::Game || (owner == NgxOwner::Undecided && !streamline_device);
}

// What to load at instance creation. ReflexOnly (reflex_without_fg=1) loads the
// Reflex and PCL plugins without DLSS-G: neither needs NGX, so the game's NGX is
// not touched at all.
enum class Load { None, Full, ReflexOnly };
inline Load load_plan(int fg, bool force, bool reflex_without_fg, int reflex) {
  if (fg >= 2 || force) return Load::Full;
  return reflex_without_fg && reflex > 0 ? Load::ReflexOnly : Load::None;
}

}  // namespace bg3::sl_init
