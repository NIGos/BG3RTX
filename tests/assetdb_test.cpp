// Offline test of the layer's asset database loader (layer/assetdb.cpp) against a built
// database: python -m tools.assets build --out data/assetdb, then bin/assetdb_test.exe.
// Skips (exit 0) when the database is missing. Host functions the loader uses are
// stubbed here; the light-list copy and the level vote run on a fake device (host memory), the join check does not.
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "../layer/assetdb.h"
#include "../layer/sebridge.h"

namespace bg3 {
void log(const char* fmt, ...) {
  va_list ap;
  va_start(ap, fmt);
  vprintf(fmt, ap);
  va_end(ap);
  printf("\n");
}
const std::string& root_dir() {
  static const std::string r = BG3RTX_SOURCE_DIR;
  return r;
}
std::string now_stamp() { return "test"; }
void make_dirs(const std::string&) {}
bool write_file(const std::string&, const void*, size_t) { return true; }
int g_level_vote = 0;
int cfg_int(const char* key, int fallback) { return strcmp(key, "assetdb_level_vote") ? fallback : g_level_vote; }
float cfg_float(const char*, float fallback) { return fallback; }
// The fake device: a VkBuffer handle is the address of its bytes, a copy runs when it is recorded.
struct FakeGpu {
  std::vector<uint8_t> cam = std::vector<uint8_t>(256), scale = std::vector<uint8_t>(16), lights = std::vector<uint8_t>(300 * 80),
                       proj = std::vector<uint8_t>(60 * 128), heads = std::vector<uint8_t>(16),
                       index = std::vector<uint8_t>(64 * 4), readback;
  std::vector<VkMemoryPropertyFlags> types;
  uint32_t allocated_type = UINT32_MAX, flushes = 0, invalidates = 0;
  uint64_t frame = 0;
} g_gpu;
bool query_binding(VkCommandBuffer, VkPipelineBindPoint, uint32_t set, uint32_t b, uint32_t, Bg3Binding* o) {
  std::vector<uint8_t>* v = set == 0 && b == 2 ? &g_gpu.cam : set != 1 ? nullptr : b == 13 ? &g_gpu.scale : b == 23 ? &g_gpu.heads
                          : b == 24 ? &g_gpu.index : b == 25 ? &g_gpu.lights : b == 29 ? &g_gpu.proj : nullptr;
  if (!v) return false;
  o->buffer = VkBuffer(v->data());
  o->offset = 0;
  o->range = v->size();
  return true;
}
DeviceData* device_of(const void*) {
  static DeviceData* dd = [] {
    static DeviceData d;
    d.device = VkDevice(uintptr_t(1));
    d.vk.CreateBuffer = [](VkDevice, const VkBufferCreateInfo* ci, const VkAllocationCallbacks*, VkBuffer* b) {
      g_gpu.readback.assign(size_t(ci->size), 0);
      *b = VkBuffer(g_gpu.readback.data());
      return VK_SUCCESS;
    };
    d.vk.DestroyBuffer = [](VkDevice, VkBuffer, const VkAllocationCallbacks*) {};
    d.vk.FreeMemory = [](VkDevice, VkDeviceMemory, const VkAllocationCallbacks*) {};
    d.vk.GetBufferMemoryRequirements = [](VkDevice, VkBuffer, VkMemoryRequirements* m) {
      *m = {g_gpu.readback.size(), 16, (1u << g_gpu.types.size()) - 1u};
    };
    d.vk.AllocateMemory = [](VkDevice, const VkMemoryAllocateInfo* ai, const VkAllocationCallbacks*, VkDeviceMemory* m) {
      g_gpu.allocated_type = ai->memoryTypeIndex;
      *m = VkDeviceMemory(uintptr_t(2));
      return VK_SUCCESS;
    };
    d.vk.BindBufferMemory = [](VkDevice, VkBuffer, VkDeviceMemory, VkDeviceSize) { return VK_SUCCESS; };
    d.vk.MapMemory = [](VkDevice, VkDeviceMemory, VkDeviceSize, VkDeviceSize, VkMemoryMapFlags, void** p) {
      *p = g_gpu.readback.data();
      return VK_SUCCESS;
    };
    d.vk.CmdPipelineBarrier = [](VkCommandBuffer, VkPipelineStageFlags, VkPipelineStageFlags, VkDependencyFlags, uint32_t,
                                 const VkMemoryBarrier*, uint32_t, const VkBufferMemoryBarrier*, uint32_t,
                                 const VkImageMemoryBarrier*) {};
    d.gdpa = [](VkDevice, const char* n) -> PFN_vkVoidFunction {
      PFN_vkCmdCopyBuffer copy = [](VkCommandBuffer, VkBuffer a, VkBuffer b, uint32_t, const VkBufferCopy* c) {
        memcpy(reinterpret_cast<uint8_t*>(b) + c->dstOffset, reinterpret_cast<uint8_t*>(a) + c->srcOffset, size_t(c->size));
      };
      PFN_vkFlushMappedMemoryRanges flush = [](VkDevice, uint32_t, const VkMappedMemoryRange*) { return ++g_gpu.flushes, VK_SUCCESS; };
      PFN_vkInvalidateMappedMemoryRanges inv = [](VkDevice, uint32_t, const VkMappedMemoryRange*) {
        return ++g_gpu.invalidates, VK_SUCCESS;
      };
      return !strcmp(n, "vkCmdCopyBuffer") ? PFN_vkVoidFunction(copy)
             : !strcmp(n, "vkFlushMappedMemoryRanges") ? PFN_vkVoidFunction(flush) : PFN_vkVoidFunction(inv);
    };
    return &d;
  }();
  return dd;
}
uint32_t find_memory_type(DeviceData*, uint32_t bits, VkMemoryPropertyFlags want) {
  for (uint32_t i = 0; i < g_gpu.types.size(); ++i)
    if ((bits & (1u << i)) && (g_gpu.types[i] & want) == want) return i;
  return UINT32_MAX;
}
uint64_t frame_index() { return g_gpu.frame; }
Tracker& tracker() {
  static Tracker t;
  return t;
}
void defer_destroy(Bg3DeferKind, uint64_t) {}
uint64_t geo_gbuffer_depth_image() { return 0; }   // no G-buffer: no level-load boundary in this test
}  // namespace bg3

static int g_fail = 0;
#define CHECK(c)                                                    \
  do {                                                              \
    if (!(c)) {                                                     \
      printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c);           \
      ++g_fail;                                                     \
    }                                                               \
  } while (0)

int main(int argc, char** argv) {
  setvbuf(stdout, nullptr, _IONBF, 0);   // a crash keeps the lines before it
  if (argc == 3 && (std::string(argv[1]) == "--expect-invalid" || std::string(argv[1]) == "--expect-valid")) {
    SetEnvironmentVariableA("BG3RTX_ASSETDB", argv[2]);
    return bg3::assetdb_api()->available() == (std::string(argv[1]) == "--expect-valid") ? 0 : 1;
  }
  if (argc == 2 && std::string(argv[1]) == "--malformed") {
    // Minimal valid file and overflow/truncation mutations. Each process gets a fresh lazy loader.
    std::vector<unsigned char> valid(97, 0);
    memcpy(valid.data(), "BG3RTXDB", 8);
    auto put = [](std::vector<unsigned char>& b, size_t at, uint64_t v, size_t n) {
      memcpy(b.data() + at, &v, n);
    };
    put(valid, 8, 1, 4); put(valid, 12, 64, 4); put(valid, 16, 1, 4);
    put(valid, 24, 64, 8); put(valid, 32, valid.size(), 8);
    memcpy(valid.data() + 64, "STRS", 4); put(valid, 72, 96, 8); put(valid, 80, 1, 8);
    char temp[MAX_PATH], file[MAX_PATH];
    CHECK(GetTempPathA(MAX_PATH, temp));
    CHECK(GetTempFileNameA(temp, "adb", 0, file));
    for (unsigned test = 0; test < 8; ++test) {
      auto bytes = valid;
      switch (test) {
        case 0: put(bytes, 24, UINT64_MAX - 15, 8); break; // TOC sum wraps
        case 1: put(bytes, 24, 98, 8); break; // offset past EOF
        case 2: put(bytes, 72, UINT64_MAX, 8); put(bytes, 80, 2, 8); break;
        case 3: put(bytes, 72, 98, 8); break;
        case 4: memcpy(bytes.data() + 64, "LVLS", 4);
                put(bytes, 72, UINT64_MAX - 3, 8); put(bytes, 80, 80, 8);
                put(bytes, 88, 1, 4); put(bytes, 92, 80, 4); break;
        case 5: put(bytes, 80, 0, 8); break; // empty strings
        case 6: bytes.back() = 'x'; break; // missing terminator
      }
      FILE* f = fopen(file, "wb");
      CHECK(f);
      if (!f) break;
      CHECK(fwrite(bytes.data(), 1, bytes.size(), f) == bytes.size());
      CHECK(fclose(f) == 0);
      std::string cmd = "\"" + std::string(argv[0]) + "\" " + (test == 7 ? "--expect-valid" : "--expect-invalid") + " \"" + file + "\"";
      STARTUPINFOA si{}; si.cb = sizeof si;
      PROCESS_INFORMATION pi{};
      const bool started = CreateProcessA(nullptr, cmd.data(), nullptr, nullptr, FALSE,
                                          CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi) != FALSE;
      CHECK(started);
      if (started) {
        CHECK(WaitForSingleObject(pi.hProcess, 30000) == WAIT_OBJECT_0);
        DWORD code = 1; CHECK(GetExitCodeProcess(pi.hProcess, &code)); CHECK(code == 0);
        CloseHandle(pi.hThread); CloseHandle(pi.hProcess);
      }
    }
    DeleteFileA(file);
    printf("assetdb: 7 malformed and 1 valid fixture, %d failures\n", g_fail);
    return g_fail ? 1 : 0;
  }
  // Through the layer's own lookup: a worktree without data/assetdb uses the main checkout's.
  std::string path = bg3::assetdb_file();
  printf("database: %s\n", path.c_str());
  if (FILE* f = fopen(path.c_str(), "rb")) {
    fclose(f);
  } else {
    printf("SKIP: %s not built\n", path.c_str());
    return 77;   // SKIP_RETURN_CODE: shown as skipped, not passed
  }
  const Bg3AssetDbApi* a = bg3::assetdb_api();
  CHECK(a->version == BG3RTX_ASSETDB_API_VERSION && a->struct_size == sizeof(Bg3AssetDbApi));
  CHECK(a->available());
  const char *name = nullptr, *src = nullptr;
  CHECK(a->current_level(&name, &src) == -1);  // no save on this command line
  CHECK(!bg3::assetdb_select_level("NoSuchLevel", "test"));
  CHECK(bg3::assetdb_select_level("BGH_SteelWatchFoundry_B", "test"));  // a sub-level selects its world
  CHECK(a->current_level(&name, &src) >= 0 && std::string(name) == "CTY_Main_A");

  // Foundry camera (TRACK_D 1): 16 placed lights within 25 m (tools/assets build, CTY_LowerCity_A)
  const float cam[3] = {-320.9f, 19.9f, -132.5f};
  uint32_t idx[256];
  uint32_t n = a->lights_near(cam, 25.0f, idx, 256);
  CHECK(n == 16);
  float prev = 0;
  for (uint32_t i = 0; i < n && i < 256; ++i) {
    const Bg3DbLight* l = a->light(idx[i]);
    float d = std::sqrt((l->pos[0] - cam[0]) * (l->pos[0] - cam[0]) + (l->pos[1] - cam[1]) * (l->pos[1] - cam[1]) +
                        (l->pos[2] - cam[2]) * (l->pos[2] - cam[2]));
    CHECK(d <= 25.0f && d >= prev);
    prev = d;
  }
  // Box query = brute force over the level
  const float bmin[3] = {cam[0] - 10, cam[1] - 10, cam[2] - 10}, bmax[3] = {cam[0] + 10, cam[1] + 10, cam[2] + 10};
  std::vector<uint32_t> box(4096);
  uint32_t nb = a->lights_in_box(bmin, bmax, box.data(), 4096);
  uint32_t brute = 0;
  {  // every light of the level (lights_near with a huge radius), tested directly
    std::vector<uint32_t> all(1 << 16);
    uint32_t na = a->lights_near(cam, 1e6f, all.data(), uint32_t(all.size()));
    CHECK(na > 1000);
    for (uint32_t k = 0; k < na && k < all.size(); ++k) {
      const Bg3DbLight* l = a->light(all[k]);
      float q = 0;
      for (int c = 0; c < 3; ++c) {
        float v = std::fmax(bmin[c] - l->pos[c], std::fmax(0.0f, l->pos[c] - bmax[c]));
        q += v * v;
      }
      if (q <= l->range * l->range) ++brute;
    }
  }
  CHECK(nb == brute && nb > 0);
  printf("lights near the foundry camera: %u within 25 m, %u reach the 20 m box\n", n, nb);

  // Rooms: the foundry ground floor is a covered floor (F0 below F1) inside the foundry atmosphere
  Bg3RoomInfo r{};
  const float floor0[3] = {-315.0f, 6.0f, -140.0f};
  uint32_t fl = a->room_at(floor0, &r);
  CHECK(fl & BG3_ROOM_COVERED_FLOOR);
  CHECK(r.atmosphere != UINT32_MAX && a->preset(r.atmosphere));
  printf("room_at foundry floor: flags %u floor %d building '%s' lighting %u atmosphere %u\n", fl, r.floor, r.building,
         r.lighting, r.atmosphere);

  // Roof volumes (v3, the RT sun's trust test): sorted by distance, and the foundry floor
  // point lies inside one of the oriented boxes (they contain their triggers).
  {
    std::vector<Bg3DbVolume> v(256);
    uint32_t nv = a->roof_volumes(floor0, 120.0f, v.data(), 256);
    CHECK(nv > 0);
    bool inside = false;
    uint32_t kinds = 0;
    for (uint32_t i = 0; i < nv && i < 256; ++i) {
      const Bg3DbVolume& b = v[i];
      kinds |= b.kind;
      float rel[3] = {floor0[0] - b.center[0], floor0[1] - b.center[1], floor0[2] - b.center[2]};
      const float x = -b.rot[0], y = -b.rot[1], z = -b.rot[2], w = b.rot[3];   // world -> local (conjugate)
      float tx = 2 * (y * rel[2] - z * rel[1]), ty = 2 * (z * rel[0] - x * rel[2]), tz = 2 * (x * rel[1] - y * rel[0]);
      float l[3] = {rel[0] + w * tx + (y * tz - z * ty), rel[1] + w * ty + (z * tx - x * tz),
                    rel[2] + w * tz + (x * ty - y * tx)};
      if (std::fabs(l[0]) <= b.half[0] && std::fabs(l[1]) <= b.half[1] && std::fabs(l[2]) <= b.half[2]) inside = true;
    }
    CHECK(inside);
    printf("roof volumes within 120 m of the foundry floor: %u (kinds 0x%x), the floor point inside one: %d\n", nv,
           kinds, int(inside));
  }

  // Materials: the deferred FS of Base_VT (AUDIT_ENGINE_DATA 2.1)
  Bg3MaterialInfo m{};
  CHECK(a->material(0x14678345c10aefbcull, &m));
  CHECK(std::string(m.template_name) == "Base/Base_VT");
  CHECK(m.stage == 4 && m.pass == 0 && m.instanced == 1 && m.cls == BG3_MAT_CLASS_OPAQUE);
  CHECK(m.slot[BG3_MAT_VT_ALBEDO].kind == BG3_MAT_KIND_VT_CACHE && m.slot[BG3_MAT_VT_ALBEDO].binding == 5);
  CHECK(m.slot[BG3_MAT_VT_NORMAL].binding == 4 && m.slot[BG3_MAT_VT_PHYSICAL].binding == 6);
  CHECK(m.slot[BG3_MAT_VT_TABLE].set == 1 && m.slot[BG3_MAT_VT_TABLE].binding == 3);
  CHECK(m.slot[BG3_MAT_REFLECTANCE].kind == BG3_MAT_KIND_SCALAR && m.slot[BG3_MAT_REFLECTANCE].offset == 0);
  CHECK(!a->material(0x1234, &m));
  const char* eng = a->engine_shader(0xf469db7865d7c524ull);
  CHECK(eng && std::string(eng) == "ClusteredLighting/ClusteredLighting_0");

  // Probes near the camera carry SH for at least one lighting
  uint32_t pr[64];
  uint32_t np = a->probes_near(cam, 60.0f, pr, 64);
  CHECK(np > 0);
  if (np) {
    const Bg3DbProbe* p = a->probe(pr[0]);
    CHECK(p && p->capture_count > 0 && a->probe_capture(p->first_capture));
  }

  // ---- Script Extender bridge (API v2, layer/sebridge.cpp) ----
  {
    bg3::SeSnapshot s;
    CHECK(!bg3::se_parse_lights("BG3RTX_SE 1\nseq 1 ms 0 level X host 0 0 0\nL 1 1 0 0 0 0 1 1 1 1 1 0 1 1 0 0 0 0 a\n", s));
    CHECK(bg3::se_parse_lights("BG3RTX_SE 1\nseq 7 ms 0 level X host 1 2 3 avg_us 5\nL 9 2 1 1 2 3 4 1 1 1 10 0 9 191 4 0 0 0 Lamp\nEND\n", s));
    CHECK(s.seq == 7 && s.lights.size() == 1 && s.lights[0].owner == 2 && s.lights[0].type == 1 &&
          s.lights[0].flags == 9 && s.lights[0].channel == 191 && std::string(s.lights[0].name) == "Lamp" &&
          s.host[2] == 3.0f && s.avg_us == 5.0f);
    bg3::SeSnapshot w;
    CHECK(bg3::se_parse_world("BG3RTX_SE_WORLD 1\nlevel L region R\nT A ATM_X 1234 5678\nEND\n", w));
    CHECK(w.triggers.size() == 1 && w.triggers[0].kind == 'A' && std::string(w.triggers[0].current) == "1234" &&
          std::string(w.region) == "R");

    // Without an export: the database's placed lights alone.
    Bg3RtLight rl[256];
    Bg3SeInfo info;
    CHECK(!a->se_info(&info) && !info.active);
    uint32_t n_db = a->runtime_lights(cam, 40.0f, rl, 256);
    uint32_t idx[256];
    CHECK(n_db == a->lights_near(cam, 40.0f, idx, 256) && n_db > 0);
    CHECK(n_db && (rl[0].flags & BG3_RTL_FROM_DB) && rl[0].owner == BG3_RTL_OWNER_PLACED && rl[0].db_index == idx[0]);

    // With a complete export (written after process start, so it is fresh): a
    // placed light at a database light's position, an item lamp, the character light.
    const Bg3DbLight* D = a->light(idx[0]);
    char dir[MAX_PATH];
    GetTempPathA(MAX_PATH, dir);
    std::string se_dir = std::string(dir) + "bg3rtx_se_test";
    CreateDirectoryA(se_dir.c_str(), nullptr);
    char text[2048];
    snprintf(text, sizeof text,
             "BG3RTX_SE 1\nseq 3 ms 0 level CTY_Main_A host %.3f %.3f %.3f avg_us 1 max_us 2 all 3 classified 3 pending 0 out 3\n"
             "L 11 1 0 %.4f %.4f %.4f %.3f 1 1 1 1000 0 1 191 0 0 0 0 %s\n"
             "L 12 2 0 %.4f %.4f %.4f 6 1 1 1 30000 0 9 191 4 0 0 0 LightSources_GEN_Glasshouse_Lamp_A\n"
             "L 13 4 1 %.4f %.4f %.4f 24 1 1 1 4000 0 257 129 0 0 0 0 Light_Player_Darkvision_Spot_Drow\nEND\n",
             cam[0], cam[1], cam[2], D->pos[0], D->pos[1], D->pos[2], D->range, a->string(D->name), cam[0] + 1,
             cam[1], cam[2], cam[0], cam[1] + 2, cam[2]);
    FILE* f = fopen((se_dir + "\\lights.txt").c_str(), "wb");
    fwrite(text, 1, strlen(text), f);
    fclose(f);
    SetEnvironmentVariableA("BG3RTX_SE_DIR", se_dir.c_str());
    bg3::se_stop();   // restart the reader on the test folder
    bg3::se_latest();
    for (int i = 0; i < 50 && !a->se_info(&info); ++i) Sleep(50);
    CHECK(info.active && info.seq == 3 && info.lights_out == 3);
    uint32_t n_se = a->runtime_lights(cam, 40.0f, rl, 256);
    CHECK(n_se == 3);   // database lights in the bridge's range that it did not report are not loaded
    int placed = -1, item = -1, chr = -1;
    for (uint32_t i = 0; i < n_se && i < 256; ++i) {
      if (rl[i].owner == BG3_RTL_OWNER_PLACED) placed = int(i);
      if (rl[i].owner == BG3_RTL_OWNER_ITEM) item = int(i);
      if (rl[i].owner == BG3_RTL_OWNER_CHARACTER) chr = int(i);
    }
    CHECK(placed >= 0 && (rl[placed].flags & BG3_RTL_FROM_SE) && (rl[placed].flags & BG3_RTL_FROM_DB) &&
          rl[placed].db_index == idx[0]);
    CHECK(item >= 0 && std::fabs(rl[item].source_radius - 0.10f) < 1e-6f && (rl[item].flags & BG3_RTL_FLICKER));
    CHECK(chr >= 0 && (rl[chr].flags & BG3_RTL_PLAYER_LIGHT) && rl[chr].type == 1);
    // Legacy/partial exports still supply their explicit records, but cannot
    // remove the database lights that they did not report.
    std::string legacy(text);
    legacy.replace(legacy.find("seq 3"), 5, "seq 4");
    const auto completeness = legacy.find(" classified 3 pending 0");
    CHECK(completeness != std::string::npos);
    legacy.erase(completeness, strlen(" classified 3 pending 0"));
    f = fopen((se_dir + "\\lights.txt").c_str(), "wb");
    fwrite(legacy.data(), 1, legacy.size(), f);
    fclose(f);
    for (int i = 0; i < 50 && (!a->se_info(&info) || info.seq != 4); ++i) Sleep(50);
    CHECK(info.active && info.seq == 4 && info.lights_out == 3);
    const uint32_t n_legacy = a->runtime_lights(cam, 40.0f, rl, 256);
    CHECK(n_legacy == n_db + 2); // One matched DB placement, two additional explicit lights.
    uint32_t explicit_count = 0;
    for (uint32_t i = 0; i < n_legacy; ++i) explicit_count += (rl[i].flags & BG3_RTL_FROM_SE) != 0;
    CHECK(explicit_count == 3);
    // The bridge's level (hunt2_lifecycle 2): a sub-level names its world; a level the database lacks clears the
    // current one instead of keeping it.
    auto export_level = [&](uint32_t seq, const char* level) {
      std::string t(text);
      t.replace(t.find("seq 3"), 5, "seq " + std::to_string(seq));
      t.replace(t.find("level CTY_Main_A"), strlen("level CTY_Main_A"), std::string("level ") + level);
      FILE* g = fopen((se_dir + "\\lights.txt").c_str(), "wb");
      fwrite(t.data(), 1, t.size(), g);
      fclose(g);
      for (int i = 0; i < 50 && (!a->se_info(&info) || info.seq != seq); ++i) Sleep(50);
      CHECK(info.active && info.seq == seq);
      a->runtime_lights(cam, 40.0f, rl, 256);   // merges the snapshot: level_from_se
    };
    bg3::assetdb_select_level("WLD_Main_A", "test");
    export_level(5, "BGH_SteelWatchFoundry_B");
    const char* se_level = nullptr;
    CHECK(a->current_level(&se_level, nullptr) >= 0 && std::string(se_level) == "CTY_Main_A");
    export_level(6, "NoSuchLevel_Z");
    CHECK(a->current_level(nullptr, nullptr) == -1);
    bg3::assetdb_select_level("CTY_Main_A", "test");
    const char *atm = nullptr, *lit = nullptr;
    a->se_environment(cam, &atm, &lit);
    printf("se: %u runtime lights; environment at the camera: atmosphere '%s', lighting '%s'\n", n_se, atm, lit);
    bg3::se_stop();
    DeleteFileA((se_dir + "\\lights.txt").c_str());
    RemoveDirectoryA(se_dir.c_str());
  }
  // ---- Level vote (assetdb_level_vote, layer/assetdb.cpp assetdb_vote) ----
  // Fixtures recorded from the database at the cameras of the live scenes (captures/queue/logs, the "camera (...)"
  // lines): S8 Water Queen's House and the S7 inn in CTY_Main_A (where SCL_Main_A has 39 lights of its own within
  // 30 m), and the Dialogue1 camp in WLD_Main_A. The runtime array holds each light camera-relative in float32
  // (layer/assetdb.cpp read_copy adds the camera back): the voters take that round trip, plus 24 lights the
  // database cannot know (VFX, character lights) at offsets of 0.3-2.6 m from the listed ones.
  {
    struct Scene { const char* name; float cam[3]; const char* level; const char* other; };
    const Scene scenes[] = {{"S8 Water Queen's House", {-217.835f, 15.327f, -197.319f}, "CTY_Main_A", "SCL_Main_A"},
                            {"S7 inn", {-129.047f, 28.950f, -82.928f}, "CTY_Main_A", "SCL_Main_A"},
                            {"Dialogue1 camp", {-300.1f, 15.2f, 597.7f}, "WLD_Main_A", "CTY_Main_A"}};
    const float tol = 0.05f;   // assetdb_join_tol
    auto level_index = [&](const char* level) {
      CHECK(bg3::assetdb_select_level(level, "test"));
      return a->current_level(nullptr, nullptr);
    };
    auto voters_of = [&](const char* level, const float cam[3], float radius, bool noise) {
      level_index(level);
      std::vector<uint32_t> ids(4096);
      const uint32_t nl = a->lights_near(cam, radius, ids.data(), uint32_t(ids.size()));
      std::vector<std::array<float, 3>> v;
      for (uint32_t i = 0; i < nl && i < ids.size(); ++i) {
        const Bg3DbLight* l = a->light(ids[i]);
        std::array<float, 3> w;
        for (int c = 0; c < 3; ++c) {
          const volatile float rel = l->pos[c] - cam[c];   // the game's camera-relative float32
          w[c] = rel + cam[c];
        }
        v.push_back(w);
      }
      const size_t real = v.size();
      for (uint32_t k = 0; noise && real && k < 24; ++k) {
        std::array<float, 3> w = v[k % real];
        w[k % 3] += 0.3f + 0.1f * float(k);
        v.push_back(w);
      }
      return v;
    };
    for (const Scene& s : scenes) {
      const int want = level_index(s.level), other = level_index(s.other);
      const auto v = voters_of(s.level, s.cam, 60.0f, true);
      bg3::assetdb_clear_level("test");
      CHECK(a->current_level(nullptr, nullptr) == -1);
      const bg3::LevelVote none = bg3::assetdb_vote(v.data(), v.size(), -1, tol);
      CHECK(none.change && none.best == want && none.levels == 1);
      // From a wrong current level (a stale hint): the right one wins once it has 3 votes.
      const bg3::LevelVote wrong = bg3::assetdb_vote(v.data(), v.size(), other, tol);
      CHECK(wrong.best == want && wrong.cur_votes == 0 && wrong.change == (wrong.best_votes >= 3));
      // Already current: no change.
      CHECK(!bg3::assetdb_vote(v.data(), v.size(), want, tol).change);
      // The noise alone (no database light within tol) votes for nothing.
      const std::vector<std::array<float, 3>> noise(v.begin() + (v.size() - 24), v.end());
      CHECK(v.size() > 24 && bg3::assetdb_vote(noise.data(), noise.size(), -1, tol).best == -1);
      printf("level vote %s: %zu voters (%zu database lights within 60 m), %s with %u votes, %u level(s) voted for; "
             "from %s: %u votes, change %d\n",
             s.name, v.size(), v.size() - 24, s.level, none.best_votes, none.levels, s.other, wrong.best_votes,
             int(wrong.change));
    }
    // The inn's other level (SCL_Main_A shares the place, not the positions): its own lights vote for it alone.
    {
      const int scl = level_index("SCL_Main_A");
      const auto v = voters_of("SCL_Main_A", scenes[1].cam, 30.0f, false);
      const bg3::LevelVote r = bg3::assetdb_vote(v.data(), v.size(), level_index("CTY_Main_A"), tol);
      CHECK(v.size() >= 3 && r.best == scl && r.levels == 1 && r.change);
    }
    // An empty vote changes nothing.
    CHECK(!bg3::assetdb_vote(nullptr, 0, -1, tol).change);
    // ---- Level clear (hunt2_lifecycle 2): a stale level never stays current after the scene changed ----
    {
      const int cty = level_index("CTY_Main_A"), wld = level_index("WLD_Main_A");
      const auto camp = voters_of("WLD_Main_A", scenes[2].cam, 60.0f, true);
      const std::vector<std::array<float, 3>> noise(camp.end() - 24, camp.end());
      // Level A (CTY_Main_A, the inn) then the camp's lights (level B): switched, not cleared.
      const bg3::LevelVote ab = bg3::assetdb_vote(camp.data(), camp.size(), cty, tol);
      CHECK(ab.change && ab.best == wld && !ab.clear);
      // Level A then only lights the database does not know (>= 3 voters, none for A, nothing better): cleared.
      const bg3::LevelVote nn = bg3::assetdb_vote(noise.data(), noise.size(), cty, tol);
      CHECK(nn.clear && !nn.change && nn.best == -1);
      // Level A then 1-2 lights of level B only: no switch (< 3 votes), but matches for B alone and none for A
      // clear A, and the next vote finds B. The same 2 voters without a match are too little evidence in play.
      const std::vector<std::array<float, 3>> two(camp.begin(), camp.begin() + 2);
      const bg3::LevelVote tw = bg3::assetdb_vote(two.data(), two.size(), cty, tol);
      CHECK(!tw.change && tw.clear && tw.best == wld);
      CHECK(bg3::assetdb_vote(two.data(), two.size(), -1, tol).change);
      CHECK(!bg3::assetdb_vote(noise.data(), 2, cty, tol).clear);
      CHECK(bg3::assetdb_vote(noise.data(), 2, cty, tol, true).clear);
      // Stale unlisted slots do not speak against a level: 24 voters that match nothing, 2 of them listed.
      CHECK(!bg3::assetdb_vote(noise.data(), noise.size(), cty, tol, false, 2).clear);
      CHECK(bg3::assetdb_vote(noise.data(), noise.size(), cty, tol, false, 3).clear);
      // ... but they still support one: S8's 2 listed voters and its projectors, Dialogue1's 1 match of 24 (the live logs).
      std::vector<std::array<float, 3>> d1(noise.begin(), noise.end() - 1);
      d1.push_back(camp[0]);
      const bg3::LevelVote one = bg3::assetdb_vote(d1.data(), d1.size(), -1, tol, false, 2);
      CHECK(one.change && one.best == wld && one.best_votes == 1);
      // No lights at all: in play nothing is concluded (no false clear); right after a level load no evidence for the
      // old level is no keep (no false keep).
      CHECK(!bg3::assetdb_vote(nullptr, 0, cty, tol).clear);
      CHECK(bg3::assetdb_vote(nullptr, 0, cty, tol, true).clear);
      // The current level's own lights: never cleared, after a load neither.
      CHECK(!bg3::assetdb_vote(camp.data(), camp.size(), wld, tol, true).clear);
      // No level: nothing to clear.
      CHECK(!bg3::assetdb_vote(noise.data(), noise.size(), -1, tol, true).clear);
      // The layer applies it: the public clear forgets the level.
      level_index("CTY_Main_A");
      bg3::assetdb_clear_level("test: stale level");
      CHECK(a->current_level(nullptr, nullptr) == -1);
      printf("level clear: inn -> camp switched (%u votes), unknown lights cleared, no lights kept in play and cleared "
             "after a load\n", ab.best_votes);
    }
    bg3::assetdb_clear_level("test");
  }
  // ---- Vote schedule after a level load (layer/assetdb.cpp kLoadSettleTries, assetdb_next_vote) ----
  // Release smoke 2026-11-24: loads at presents 1004 and 1096, the vote at 1126 cleared the menu level, the next ones
  // ran at 1366 and 1846 (interval 240), so the level stayed unknown ~25 s. Now: every 30 presents for 10 tries.
  {
    uint32_t tries = 10;
    uint64_t frame = 1126, votes = 0;
    while (tries > 0) {
      const uint64_t next = bg3::assetdb_next_vote(frame, frame + 240, false, tries, 30);
      CHECK(next == frame + 30);
      frame = next;
      ++votes;
    }
    CHECK(votes == 10 && frame == 1426);
    // Tries used up: back to the interval.
    CHECK(bg3::assetdb_next_vote(frame, frame + 240, false, tries, 30) == frame + 240 && tries == 0);
    // A known level ends the fast phase at once; with no load (0 tries) nothing changes.
    tries = 7;
    CHECK(bg3::assetdb_next_vote(2000, 2240, true, tries, 30) == 2240 && tries == 0);
    CHECK(bg3::assetdb_next_vote(2000, 2240, false, tries, 30) == 2240);
    // An interval shorter than the settle step is kept.
    tries = 3;
    CHECK(bg3::assetdb_next_vote(2000, 2010, false, tries, 30) == 2010 && tries == 2);
    printf("vote schedule: 10 tries every 30 presents after a load, then the interval\n");
  }
  // ---- The copy and the vote through assetdb_on_present / assetdb_dispatch_pre, on the fake device ----
  {
    using namespace bg3;
    const float cam[3] = {-217.835f, 15.327f, -197.319f};   // S8
    memcpy(g_gpu.cam.data() + 208, cam, 12);
    auto put_light = [&](uint32_t slot, const float p[3]) {
      const float f[8] = {p[0] - cam[0], p[1] - cam[1], p[2] - cam[2], 0.2f, 1, 1, 1, 0};
      memcpy(g_gpu.lights.data() + slot * 80, f, sizeof f);
    };
    auto list = [&](std::vector<uint32_t> slots, uint32_t projectors) {   // one froxel
      const uint32_t h[4] = {0, uint32_t(slots.size()), projectors, 0};
      memcpy(g_gpu.heads.data(), h, 16);
      for (uint32_t i = 0; i < projectors; ++i) slots.push_back(i);
      memcpy(g_gpu.index.data(), slots.data(), slots.size() * 4);
    };
    for (uint32_t i = 0; i < 60; ++i) {   // 60 valid projector slots far above the level: stale records
      const float m[12] = {1, 0, 0, float(i), 0, 1, 0, -5000, 0, 0, 1, 0};
      memcpy(g_gpu.proj.data() + i * 128 + 48, m, sizeof m);
    }
    const float junk[3] = {cam[0], cam[1] + 3000, cam[2]};
    for (uint32_t i = 0; i < 4; ++i) put_light(i, junk);
    // A CTY_Main_A light of the database, slot 4.
    CHECK(assetdb_select_level("CTY_Main_A", "test"));
    const int cty = a->current_level(nullptr, nullptr);
    std::vector<uint32_t> ids(8192);
    const uint32_t nl = a->lights_near(cam, 60.0f, ids.data(), uint32_t(ids.size()));
    CHECK(nl > 0);
    put_light(4, a->light(ids[0])->pos);
    const VkCommandBuffer cmd = VkCommandBuffer(uintptr_t(1));
    uint64_t f = 1000;
    auto vote = [&] {   // arm, record, read back 4 presents later
      g_level_vote = 0;
      assetdb_on_present(f);
      g_level_vote = 1;
      assetdb_on_present(++f);
      CHECK(g_assetdb_armed.load());
      g_gpu.frame = f;
      assetdb_dispatch_pre(cmd);
      CHECK(!g_assetdb_armed.load());
      assetdb_on_present(f += 4);
      return a->current_level(nullptr, nullptr);
    };
    constexpr VkMemoryPropertyFlags V = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT, C = VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
                                    H = VK_MEMORY_PROPERTY_HOST_CACHED_BIT;
    g_gpu.types = {V | C, V | C | H};
    // 2 listed unknown lights and 60 unlisted projectors: the correct level stays.
    list({0, 1}, 0);
    CHECK(vote() == cty);
    CHECK(g_gpu.allocated_type == 1 && g_gpu.flushes == 0 && g_gpu.invalidates == 0);
    // 3 listed unknown lights: cleared. Listed projectors count too.
    list({0, 1, 2}, 0);
    CHECK(vote() == -1);
    CHECK(assetdb_select_level("CTY_Main_A", "test"));
    list({0}, 2);
    CHECK(vote() == -1);
    // One listed database light finds the level again.
    list({0, 1, 4}, 0);
    CHECK(vote() == cty);
    // The device goes with a copy pending: the copy is dropped with its buffer.
    g_level_vote = 0;
    assetdb_on_present(++f);
    CHECK(assetdb_select_level("CTY_Main_A", "test"));
    g_level_vote = 1;
    assetdb_on_present(++f);
    g_gpu.frame = f;
    assetdb_dispatch_pre(cmd);
    assetdb_device_destroyed();
    assetdb_on_present(f += 4);
    CHECK(a->current_level(nullptr, nullptr) == cty);
    // Memory choice of a new device: cached but not coherent is flushed and invalidated, else coherent.
    g_gpu.types = {V | C, V | H};
    CHECK(vote() == cty);
    CHECK(g_gpu.allocated_type == 1 && g_gpu.flushes == 1 && g_gpu.invalidates == 1);
    assetdb_device_destroyed();
    g_gpu.types = {0, V | C};
    CHECK(vote() == cty);
    CHECK(g_gpu.allocated_type == 1 && g_gpu.flushes == 1 && g_gpu.invalidates == 1);
    assetdb_device_destroyed();
    g_level_vote = 0;
    se_stop();   // assetdb_on_present starts the bridge reader
  }
  printf("%s (%d failures)\n", g_fail ? "FAILED" : "OK", g_fail);
  return g_fail ? 1 : 0;
}
