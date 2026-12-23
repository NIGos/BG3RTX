// gi_mv_copy (docs/TRACK_C_GI.md "Motion vectors"): may the GI and the reflections read the core's copy of the game's
// motion vectors? The copy is recorded at the end of the velocity pass, which the GPU runs before the lighting of the
// same frame. The CPU usually records the lighting first, so the newest copy known then is the previous frame's
// recording: the same image, overwritten by this frame's copy before the lighting reads it.
#pragma once
#include <cstdint>
namespace bg3::gi_mv {
constexpr uint64_t kVelocityFs = 0x788dfdf60d8ed4cdull;   // first fragment shader of the velocity pass (FRAME_MAP 6b)
enum class Source : uint32_t { kNone, kThisFrame, kLastFrame, kStale, kSize, kCount };
constexpr bool usable(Source s) { return s == Source::kThisFrame || s == Source::kLastFrame; }
// `copied`: the frame index the newest copy was recorded in (0: none yet).
constexpr Source pick(uint64_t copied, uint64_t now, uint32_t cw, uint32_t ch, uint32_t w, uint32_t h) {
  if (!copied) return Source::kNone;
  if (cw != w || ch != h) return Source::kSize;   // the resolution changed: wait for a copy of the new size
  if (copied == now) return Source::kThisFrame;
  return copied + 1 == now ? Source::kLastFrame : Source::kStale;   // stale: menus, loading, no velocity pass
}
}  // namespace bg3::gi_mv
