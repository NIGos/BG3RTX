// core/sun_trust.cpp against a fake host: what sunt_begin writes into the slot the shaders read.
//  - the counters flag (bit 3) follows the statistics switches: it forces the roof test on every traced pixel;
//  - the roof volumes are queried again in the first frame after they were lost (level unknown, no camera set);
// and common/gi_mv_source.h, which frame's motion-vector copy the GI may read.
#include "../common/gi_mv_source.h"
#include "../core/sun_trust.h"

#include <cstdio>
#include <cstring>
#include <map>
#include <string>
#include <vector>

const Bg3HostApi* host = nullptr;

namespace {
int g_fail = 0;
#define CHECK(c) do { if (!(c)) { std::printf("%s:%d: %s\n", __FILE__, __LINE__, #c); ++g_fail; } } while (0)

std::map<std::string, int> g_cfg;
std::vector<uint8_t> g_mem;
int32_t g_level = 3;
unsigned g_queries = 0;
uint64_t g_rec = 0;

void fake_log(const char*, ...) {}
int cfg_int(const char* k, int d) { auto it = g_cfg.find(k); return it == g_cfg.end() ? d : it->second; }
float cfg_float(const char*, float d) { return d; }
void defer_destroy(Bg3DeferKind, uint64_t) {}
bool alloc_image(uint32_t, uint32_t, VkFormat, VkImageUsageFlags, Bg3Image* o) {
  o->image = VkImage(1), o->view = VkImageView(2), o->memory = VkDeviceMemory(3);
  return true;
}
bool alloc_host_buffer(VkDeviceSize n, VkBufferUsageFlags, VkBuffer* b, VkDeviceMemory* m, void** p) {
  g_mem.assign(size_t(n), 0);
  *b = VkBuffer(4), *m = VkDeviceMemory(5), *p = g_mem.data();
  return true;
}
uint64_t recording_index(VkCommandBuffer) { return g_rec; }
void retain(uint64_t) {}
Bg3RecordingState state(uint64_t) { return {BG3_RECORDING_SUBMITTED | BG3_RECORDING_COMPLETE, 0}; }
bool available() { return true; }
int32_t current_level(const char** n, const char** s) {
  if (n) *n = "TEST";
  if (s) *s = "lights";
  return g_level;
}
uint32_t roof_volumes(const float*, float, Bg3DbVolume* out, uint32_t) {
  ++g_queries;
  out[0] = Bg3DbVolume{};
  out[0].rot[3] = 1.0f;
  return 1;
}
VKAPI_ATTR void VKAPI_CALL barrier(VkCommandBuffer, VkPipelineStageFlags, VkPipelineStageFlags, VkDependencyFlags, uint32_t,
                                   const VkMemoryBarrier*, uint32_t, const VkBufferMemoryBarrier*, uint32_t,
                                   const VkImageMemoryBarrier*) {}
VkDeviceSize g_offset = 0;   // the slot staged by the latest sunt_begin
VKAPI_ATTR void VKAPI_CALL copy(VkCommandBuffer, VkBuffer, VkImage, VkImageLayout, uint32_t, const VkBufferImageCopy* r) {
  g_offset = r->bufferOffset;
}

struct Header { uint32_t volumes, flags; };
// One frame: record, read the staged header, then write the camera the shader would write into that slot.
Header frame(bool have_cam = true) {
  ++g_rec;
  SunTrustFrame f{};
  CHECK(sunt_begin(VkCommandBuffer(1), &f, have_cam));
  Header h;
  std::memcpy(&h, g_mem.data() + g_offset, sizeof h);
  const float cam[3] = {1, 2, 3};
  std::memcpy(g_mem.data() + g_offset + 36, cam, sizeof cam);
  return h;
}
}  // namespace

int main() {
  VkDeviceFuncs vk{};
  vk.CmdPipelineBarrier = barrier;
  vk.CmdCopyBufferToImage = copy;
  Bg3AssetDbApi db{};
  db.version = BG3RTX_ASSETDB_API_VERSION;
  db.struct_size = sizeof db;
  db.available = available, db.current_level = current_level, db.roof_volumes = roof_volumes;
  Bg3HostApi h{};
  h.abi_version = BG3RTX_ABI_VERSION;
  h.log = fake_log, h.vk = &vk, h.cfg_int = cfg_int, h.cfg_float = cfg_float, h.defer_destroy = defer_destroy;
  h.alloc_image = alloc_image, h.alloc_host_buffer = alloc_host_buffer, h.assetdb = &db;
  h.recording_index = recording_index, h.retain_recording = retain, h.release_recording = retain, h.recording_state = state;
  host = &h;

  g_cfg = {{"dev", 0}, {"detailed_logging", 0}};   // the release profile
  Header now{};
  for (int i = 0; i < 9; ++i) now = frame();       // the ring's first slot comes back with a camera
  CHECK(now.volumes == 1 && (now.flags & 3u) == 3u);

  // Counters only while their lines can print.
  CHECK((now.flags & 8u) == 0u);
  for (const char* k : {"detailed_logging", "dev", "rt_stats", "rt_stats_period_frames"}) {
    g_cfg[k] = 1;
    CHECK((frame().flags & 8u) != 0u);
    g_cfg[k] = 0;
    CHECK((frame().flags & 8u) == 0u);
  }

  // Lost for one frame, back at the same place: never active with an empty list. Every phase of the 30-frame refresh.
  for (int i = 0; i < 31; ++i) {
    g_level = -1;
    now = frame();
    CHECK(now.volumes == 0 && (now.flags & 3u) == 0u);
    g_level = 3;
    now = frame();
    CHECK(now.volumes == 1 && (now.flags & 3u) == 3u);
    now = frame(false);
    CHECK((now.flags & 3u) == 0u);
    CHECK(frame().volumes == 1);
    g_cfg["rt_sun_roofs"] = 0;
    CHECK(frame().volumes == 0);
    g_cfg["rt_sun_roofs"] = 1;
    CHECK(frame().volumes == 1);
  }
  // Steady state still queries once in 30 frames only.
  const unsigned before = g_queries;
  for (int i = 0; i < 60; ++i) frame();
  CHECK(g_queries - before == 2);
  sunt_release();

  using namespace bg3::gi_mv;
  CHECK(pick(0, 1, 8, 4, 8, 4) == Source::kNone);
  CHECK(pick(10, 10, 8, 4, 8, 4) == Source::kThisFrame);
  CHECK(pick(9, 10, 8, 4, 8, 4) == Source::kLastFrame);    // the lighting is recorded before this frame's velocity pass
  CHECK(pick(8, 10, 8, 4, 8, 4) == Source::kStale);
  CHECK(pick(10, 10, 8, 4, 16, 8) == Source::kSize);
  CHECK(usable(Source::kThisFrame) && usable(Source::kLastFrame));
  CHECK(!usable(Source::kNone) && !usable(Source::kStale) && !usable(Source::kSize));

  std::printf(g_fail ? "sun_trust_test: %d FAILED\n" : "sun_trust_test: ok\n", g_fail);
  return g_fail != 0;
}
