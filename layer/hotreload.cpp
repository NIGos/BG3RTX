// Hot-reloadable core: bin/bg3rtx_core.dll is copied to bin/hot/ and loaded
// from there, so the build can overwrite the original while the game runs.
// When the original changes and has settled, the old copy is unloaded and the
// new one loaded at the next present. A fault inside the core disables it
// instead of taking the game down.
#include "host.h"
#include "assetdb.h"
#include "rt_pipeline.h"
#include "../common/core_reload.h"

#include <cstdarg>
#include <cstdio>

namespace bg3 {

static std::shared_mutex g_core_mu;
static HMODULE g_mod = nullptr;
static const Bg3CoreApi* g_core = nullptr;
static Bg3HostApi g_host{};
static core_reload::State g_reload;   // written by core_init and core_poll
static ULONGLONG g_last_check = 0;
static uint32_t g_generation = 0;
static std::atomic<bool> g_faulted{false};

static std::string core_path() { return bin_dir() + "\\bg3rtx_core.dll"; }

static void host_log(const char* fmt, ...) {
  char msg[2048];
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(msg, sizeof msg, fmt, ap);
  va_end(ap);
  log("[core] %s", msg);
}

static uint64_t host_frame_index() { return frame_index(); }

// ABI 24 (D-EM policy in the core): the bound buffer's bytes from the game's host mapping.
static bool host_read_bound(VkCommandBuffer cmd, VkPipelineBindPoint bp, uint32_t set, uint32_t binding,
                            uint64_t offset, void* dst, size_t n) {
  Bg3Binding b;
  if (!query_binding(cmd, bp, set, binding, 0, &b) || !b.buffer) return false;
  if (b.range != VK_WHOLE_SIZE && offset + n > b.range) return false;
  return read_mapped(b.buffer, b.offset + offset, dst, n);
}

// SEH wrappers: no C++ objects with destructors may live in these frames.
static bool seh_load(PFN_bg3rtx_core_load fn, const Bg3HostApi* host, const Bg3CoreApi** out) {
  __try {
    *out = fn(host);
    return true;
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    return false;
  }
}
static bool seh_unload(const Bg3CoreApi* c) {
  __try {
    if (c->unload) c->unload();
    return true;
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    return false;
  }
}
static bool seh_frame(const Bg3CoreApi* c, uint64_t frame) {
  __try {
    c->on_frame(frame);
    return true;
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    return false;
  }
}
static bool seh_pass(const Bg3CoreApi* c, VkCommandBuffer cmd, const Bg3PassInfo* p) {
  __try {
    c->on_pass_end(cmd, p);
    return true;
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    return false;
  }
}

static bool seh_pass_begin(const Bg3CoreApi* c, VkCommandBuffer cmd, const Bg3PassInfo* p) {
  __try {
    c->on_pass_begin(cmd, p);
    return true;
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    return false;
  }
}
static bool seh_dispatch(const Bg3CoreApi* c, VkCommandBuffer cmd, const Bg3DispatchInfo* d) {
  __try {
    c->on_dispatch(cmd, d);
    return true;
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    return false;
  }
}

static bool seh_dispatch_pre(const Bg3CoreApi* c, VkCommandBuffer cmd, const Bg3DispatchInfo* d) {
  __try {
    c->on_dispatch_pre(cmd, d);
    return true;
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    return false;
  }
}

static bool seh_cmd_end(const Bg3CoreApi* c, VkCommandBuffer cmd) {
  __try {
    c->on_cmd_end(cmd);
    return true;
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    return false;
  }
}

static void unload_locked() {
  if (!g_core) return;
  if (g_faulted) {
    // The fault may have left a lock of the core held (__except runs no destructor): unload() could wait for it
    // for ever, and its threads may still run. Keep the module and its objects until the game exits.
    log("[hot] the faulted core stays in memory; its GPU objects are not freed until the game exits");
    g_core = nullptr;
    g_mod = nullptr;
    return;
  }
  if (!seh_unload(g_core)) log("[hot] core faulted inside unload(); its GPU objects may leak");
  g_core = nullptr;
  FreeLibrary(g_mod);
  g_mod = nullptr;
}

static bool load_file(const std::string& src) {
  std::string dir = bin_dir() + "\\hot";
  make_dirs(dir);
  char name[64];
  snprintf(name, sizeof name, "\\bg3rtx_core.%lu.%u.dll", GetCurrentProcessId(), ++g_generation);
  std::string dst = dir + name;
  if (!CopyFileA(src.c_str(), dst.c_str(), FALSE)) {
    log("[hot] copy to %s failed (%lu)", dst.c_str(), GetLastError());
    return false;
  }
  HMODULE mod = LoadLibraryA(dst.c_str());
  if (!mod) {
    log("[hot] LoadLibrary(%s) failed (%lu)", dst.c_str(), GetLastError());
    DeleteFileA(dst.c_str());
    return false;
  }
  auto entry = reinterpret_cast<PFN_bg3rtx_core_load>(GetProcAddress(mod, BG3RTX_CORE_ENTRY));
  const Bg3CoreApi* api = nullptr;
  if (!entry || !seh_load(entry, &g_host, &api) || !api || api->abi_version != BG3RTX_ABI_VERSION) {
    log("[hot] core rejected: entry %s, abi %u (want %u)", entry ? "ok" : "missing", api ? api->abi_version : 0,
        BG3RTX_ABI_VERSION);
    FreeLibrary(mod);
    DeleteFileA(dst.c_str());
    return false;
  }
  g_mod = mod;
  g_core = api;
  g_faulted = false;
  log("[hot] core generation %u loaded", g_generation);
  return true;
}

static void load_locked() {
  const std::string src = core_path();
  const uint64_t mt = file_mtime(src);
  if (!mt) log("[hot] %s not found; running without a core", src.c_str());
  else if (load_file(src)) g_reload.load_ok(mt);
  else g_reload.load_failed(mt, GetTickCount64());
}

static void clean_hot_dir() {
  WIN32_FIND_DATAA fd;
  std::string dir = bin_dir() + "\\hot\\";
  HANDLE h = FindFirstFileA((dir + "*.*").c_str(), &fd);
  if (h == INVALID_HANDLE_VALUE) return;
  do {
    if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
    // bg3rtx_core.<pid>.<generation>.dll: another game running from this bin (a
    // second test run) may have copied its core but not loaded it yet; leave it.
    unsigned long pid = 0;
    if (sscanf_s(fd.cFileName, "bg3rtx_core.%lu.", &pid) == 1 && pid != GetCurrentProcessId()) {
      HANDLE p = OpenProcess(SYNCHRONIZE, FALSE, pid);
      bool alive = p && WaitForSingleObject(p, 0) == WAIT_TIMEOUT;
      if (p) CloseHandle(p);
      if (alive) continue;
    }
    DeleteFileA((dir + fd.cFileName).c_str());  // fails if in use
  } while (FindNextFileA(h, &fd));
  FindClose(h);
}

void core_init(DeviceData* dd) {
  g_host.abi_version = BG3RTX_ABI_VERSION;
  g_host.log = &host_log;
  g_host.instance = dd->inst ? dd->inst->instance : VK_NULL_HANDLE;
  g_host.physical_device = dd->physical;
  g_host.device = dd->device;
  g_host.graphics_family = dd->graphics_family;
  g_host.graphics_queue = dd->graphics_queue;
  g_host.vk = &dd->vk;
  g_host.get_shader = &shader_get;
  g_host.cfg_int = &cfg_int;
  g_host.cfg_float = &cfg_float;
  g_host.persist = &persist;
  g_host.defer_destroy = &defer_destroy;
  g_host.frame_index = &host_frame_index;
  g_host.completed_frame = &life_gpu_done;
  g_host.recording_index = &cmd_recording;
  g_host.retain_recording = &core_retain_recording;
  g_host.release_recording = &core_release_recording;
  g_host.recording_state = &core_recording_state;
  g_host.rt_pipeline = rt_pipeline::info();   // ABI 29 (device_created ran before core_init)
  g_host.root_dir = root_dir().c_str();
  g_host.query_binding = &query_binding;
  g_host.alloc_image = &alloc_image;
  g_host.pan_capture = &pan_capture;
  g_host.restore_bindings = &restore_bindings;
  g_host.dlss_motion_vectors = &ngx_motion_vectors;
  g_host.rt_scene = &rt_scene;
  g_host.rt_alpha = &rt_alpha_set;
  g_host.alloc_host_buffer = &alloc_host_buffer;
  g_host.query_set = &query_set;
  g_host.set_spec_hit_distance = &ngx_set_spec_hit_distance;
  g_host.set_rr_motion_vectors = &ngx_set_rr_motion_vectors;
  g_host.assetdb = assetdb_api();
  g_host.rr_active = &ngx_rr_active;
  g_host.rt_emissive = &em_scene;
  g_host.rt_scene_set = &rt_scene_set;
  g_host.rt_scene_handout = &rt_scene_handout;   // ABI 30
  g_host.rt_omm_scene_reference=&rt_omm_scene_reference;
  g_host.rt_sun_scene = nullptr; // Retired current-sun callback; ABI slot remains reserved.
  g_host.rt_hit_material_use=&rt_hit_material_use;
  g_host.read_bound = &host_read_bound;
#if BG3RTX_DIAGNOSTICS
  g_host.replay_pack = &replay_pack;
#else
  g_host.replay_pack = nullptr;
#endif

  clean_hot_dir();
  std::unique_lock<std::shared_mutex> lock(g_core_mu);
  if (cfg_int("core", 1)) load_locked();
}

void core_shutdown() {
  std::unique_lock<std::shared_mutex> lock(g_core_mu);
  unload_locked();
}

void core_poll(VkQueue present_queue) {
  ULONGLONG now = GetTickCount64();
  if (now - g_last_check < 250) return;
  g_last_check = now;

  const core_reload::Action action =
      g_reload.poll(now, file_mtime(core_path()), cfg_int("core", 1) != 0, g_core != nullptr, g_faulted);
  if (action == core_reload::Action::None) return;

  ULONGLONG t0 = GetTickCount64();
  DeviceData* dd = main_device();
  // Only this queue is ours to wait on here; deferred destruction covers command
  // buffers the game recorded but has not submitted yet. Without a core there is nothing to wait for.
  if (g_core) dd->vk.QueueWaitIdle(present_queue);
  std::unique_lock<std::shared_mutex> lock(g_core_mu);
  unload_locked();
  if (action == core_reload::Action::Load) load_locked();
  else g_reload.unloaded();
  log("[hot] reload took %llu ms", static_cast<unsigned long long>(GetTickCount64() - t0));
}

static void fault(const char* where) {
  if (g_faulted.exchange(true)) return;
  log("[hot] core faulted in %s; disabled until the next build", where);
}

void core_on_frame(uint64_t frame) {
  std::shared_lock<std::shared_mutex> lock(g_core_mu);
  if (!g_core || g_faulted || !g_core->on_frame) return;
  if (!seh_frame(g_core, frame)) fault("on_frame");
}

void core_on_pass_end(VkCommandBuffer cmd, const Bg3PassInfo* pass) {
  std::shared_lock<std::shared_mutex> lock(g_core_mu);
  if (!g_core || g_faulted || !g_core->on_pass_end) return;
  fault_checkpoint(cmd, kCkPassEndPre, uint32_t(pass->first_fs_hash));
  if (!seh_pass(g_core, cmd, pass)) fault("on_pass_end");
  fault_checkpoint(cmd, kCkPassEndPost, uint32_t(pass->first_fs_hash));
}

void core_on_pass_begin(VkCommandBuffer cmd, const Bg3PassInfo* pass) {
  std::shared_lock<std::shared_mutex> lock(g_core_mu);
  if (!g_core || g_faulted || !g_core->on_pass_begin) return;
  fault_checkpoint(cmd, kCkPassBeginPre, uint32_t(pass->first_fs_hash));
  if (!seh_pass_begin(g_core, cmd, pass)) fault("on_pass_begin");
  fault_checkpoint(cmd, kCkPassBeginPost, uint32_t(pass->first_fs_hash));
}

void core_on_dispatch(VkCommandBuffer cmd, const Bg3DispatchInfo* info) {
  std::shared_lock<std::shared_mutex> lock(g_core_mu);
  if (!g_core || g_faulted || !g_core->on_dispatch) return;
  fault_checkpoint(cmd, kCkDispPre, uint32_t(info->cs_hash));
  if (!seh_dispatch(g_core, cmd, info)) fault("on_dispatch");
  fault_checkpoint(cmd, kCkDispPost, uint32_t(info->cs_hash));
}

void core_on_dispatch_pre(VkCommandBuffer cmd, const Bg3DispatchInfo* info) {
  std::shared_lock<std::shared_mutex> lock(g_core_mu);
  if (!g_core || g_faulted || !g_core->on_dispatch_pre) return;
  fault_checkpoint(cmd, kCkDispPrePre, uint32_t(info->cs_hash));
  if (!seh_dispatch_pre(g_core, cmd, info)) fault("on_dispatch_pre");
  fault_checkpoint(cmd, kCkDispPrePost, uint32_t(info->cs_hash));
}

void core_on_cmd_end(VkCommandBuffer cmd) {
  std::shared_lock<std::shared_mutex> lock(g_core_mu);
  if (!g_core || g_faulted || !g_core->on_cmd_end) return;
  fault_checkpoint(cmd, kCkCmdEndPre, 0);
  if (!seh_cmd_end(g_core, cmd)) fault("on_cmd_end");
  fault_checkpoint(cmd, kCkCmdEndPost, 0);
}

// ---- D-EM policy in the core (ABI 24, docs/TRACK_D_RT.md 13.21) ----
static bool seh_em_record(const Bg3CoreApi* c, const Bg3EmRecordIn* in, Bg3EmRecordOut* out, bool* ok) {
  __try {
    *ok = c->em_record(in, out);
    return true;
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    return false;
  }
}
static bool seh_em_calib_update(const Bg3CoreApi* c, Bg3EmCalib* cal, uint32_t first, double ratio, uint32_t flags,
                                uint64_t frames, double bright, bool* changed) {
  __try {
    *changed = c->em_calib_update(cal, first, ratio, flags, frames, bright);
    return true;
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    return false;
  }
}
static bool seh_em_calib_apply(const Bg3CoreApi* c, uint32_t* rec, const Bg3EmCalib* cal) {
  __try {
    c->em_calib_apply(rec, cal);
    return true;
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    return false;
  }
}

std::shared_lock<std::shared_mutex> core_shared_lock() { return std::shared_lock<std::shared_mutex>(g_core_mu); }

bool em_core_record(const Bg3EmRecordIn* in, Bg3EmRecordOut* out) {
  if (!g_core || g_faulted || !g_core->em_record) return false;
  bool ok = false;
  if (!seh_em_record(g_core, in, out, &ok)) return fault("em_record"), false;
  return ok;
}

bool em_core_calib_update(Bg3EmCalib* cal, bool first, double ratio, uint32_t flags, uint64_t frames, double bright) {
  if (!g_core || g_faulted || !g_core->em_calib_update) return false;
  bool changed = false;
  if (!seh_em_calib_update(g_core, cal, first ? 1u : 0u, ratio, flags, frames, bright, &changed))
    return fault("em_calib_update"), false;
  return changed;
}

bool em_core_calib_apply(uint32_t* rec, const Bg3EmCalib* cal) {
  if (!g_core || g_faulted || !g_core->em_calib_apply) return false;
  if (!seh_em_calib_apply(g_core, rec, cal)) return fault("em_calib_apply"), false;
  return true;
}

bool alloc_host_buffer(VkDeviceSize size, VkBufferUsageFlags usage, VkBuffer* buffer, VkDeviceMemory* memory,
                       void** mapped) {
  DeviceData* dd = main_device();
  *buffer = VK_NULL_HANDLE;
  *memory = VK_NULL_HANDLE;
  *mapped = nullptr;
  VkBufferCreateInfo bci{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
  bci.size = size;
  bci.usage = usage;
  if (dd->vk.CreateBuffer(dd->device, &bci, nullptr, buffer) != VK_SUCCESS) return false;
  VkMemoryRequirements req;
  dd->vk.GetBufferMemoryRequirements(dd->device, *buffer, &req);
  VkMemoryAllocateInfo mai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
  mai.allocationSize = req.size;
  mai.memoryTypeIndex =
      find_memory_type(dd, req.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
  if (mai.memoryTypeIndex == UINT32_MAX || dd->vk.AllocateMemory(dd->device, &mai, nullptr, memory) != VK_SUCCESS ||
      dd->vk.BindBufferMemory(dd->device, *buffer, *memory, 0) != VK_SUCCESS ||
      dd->vk.MapMemory(dd->device, *memory, 0, VK_WHOLE_SIZE, 0, mapped) != VK_SUCCESS) {
    dd->vk.DestroyBuffer(dd->device, *buffer, nullptr);
    if (*memory) dd->vk.FreeMemory(dd->device, *memory, nullptr);
    *buffer = VK_NULL_HANDLE;
    *memory = VK_NULL_HANDLE;
    return false;
  }
  return true;
}

bool alloc_image(uint32_t w, uint32_t h, VkFormat format, VkImageUsageFlags usage, Bg3Image* out) {
  DeviceData* dd = main_device();
  *out = Bg3Image{};
  VkImageCreateInfo ci{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
  ci.imageType = VK_IMAGE_TYPE_2D;
  ci.format = format;
  ci.extent = {w, h, 1};
  ci.mipLevels = 1;
  ci.arrayLayers = 1;
  ci.samples = VK_SAMPLE_COUNT_1_BIT;
  ci.tiling = VK_IMAGE_TILING_OPTIMAL;
  ci.usage = usage;
  ci.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
  if (dd->vk.CreateImage(dd->device, &ci, nullptr, &out->image) != VK_SUCCESS) return false;
  VkMemoryRequirements req;
  dd->vk.GetImageMemoryRequirements(dd->device, out->image, &req);
  VkMemoryAllocateInfo mai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
  mai.allocationSize = req.size;
  mai.memoryTypeIndex = find_memory_type(dd, req.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
  if (mai.memoryTypeIndex == UINT32_MAX || dd->vk.AllocateMemory(dd->device, &mai, nullptr, &out->memory) != VK_SUCCESS ||
      dd->vk.BindImageMemory(dd->device, out->image, out->memory, 0) != VK_SUCCESS) {
    dd->vk.DestroyImage(dd->device, out->image, nullptr);
    if (out->memory) dd->vk.FreeMemory(dd->device, out->memory, nullptr);
    *out = Bg3Image{};
    return false;
  }
  VkImageViewCreateInfo vci{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
  vci.image = out->image;
  vci.viewType = VK_IMAGE_VIEW_TYPE_2D;
  vci.format = format;
  vci.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
  if (dd->vk.CreateImageView(dd->device, &vci, nullptr, &out->view) != VK_SUCCESS) {
    dd->vk.DestroyImage(dd->device, out->image, nullptr);
    dd->vk.FreeMemory(dd->device, out->memory, nullptr);
    *out = Bg3Image{};
    return false;
  }
  return true;
}

// ---- deferred destruction ----

struct Deferred {
  Bg3DeferKind kind;
  uint64_t handle;
  uint64_t frame;
};
static std::mutex g_def_mu;
static std::vector<Deferred> g_deferred;

void defer_destroy(Bg3DeferKind kind, uint64_t handle) {
  if (!handle) return;
  std::lock_guard<std::mutex> lock(g_def_mu);
  g_deferred.push_back({kind, handle, frame_index()});
}

void defer_tick(bool flush_all) {
  life_defer_tick(flush_all);
  DeviceData* dd = main_device();
  if (!dd) return;
  std::vector<Deferred> due;
  {
    std::lock_guard<std::mutex> lock(g_def_mu);
    uint64_t now = frame_index();
    // Retire only once the GPU has finished every frame that could still use the
    // object: frame counting alone is not enough, since the CPU can run many
    // presents ahead of the GPU (loading, headless), and a freed acceleration
    // structure still read by a trace is a GPU page fault (device lost). Covered
    // by the present fence of frame + 2 (the RT passes use the previous frame's
    // TLAS). Frame age never proves GPU completion.
    const uint64_t gpu_done = life_gpu_done();
    // One pass (the BVH split can retire thousands of objects at a level change).
    size_t w = 0;
    for (size_t i = 0; i < g_deferred.size(); ++i) {
      const uint64_t f = g_deferred[i].frame;
      if (flush_all || (now >= f + 4 && f + 2 <= gpu_done)) due.push_back(g_deferred[i]);
      else g_deferred[w++] = g_deferred[i];
    }
    g_deferred.resize(w);
  }
  if (flush_all && !due.empty()) dd->vk.DeviceWaitIdle(dd->device);
  VkDevice d = dd->device;
  auto& vk = dd->vk;
  for (auto& x : due) {
    switch (x.kind) {
      case BG3_DEFER_PIPELINE: vk.DestroyPipeline(d, reinterpret_cast<VkPipeline>(x.handle), nullptr); break;
      case BG3_DEFER_PIPELINE_LAYOUT: vk.DestroyPipelineLayout(d, reinterpret_cast<VkPipelineLayout>(x.handle), nullptr); break;
      case BG3_DEFER_DESCRIPTOR_SET_LAYOUT: vk.DestroyDescriptorSetLayout(d, reinterpret_cast<VkDescriptorSetLayout>(x.handle), nullptr); break;
      case BG3_DEFER_DESCRIPTOR_POOL: vk.DestroyDescriptorPool(d, reinterpret_cast<VkDescriptorPool>(x.handle), nullptr); break;
      case BG3_DEFER_SHADER_MODULE: vk.DestroyShaderModule(d, reinterpret_cast<VkShaderModule>(x.handle), nullptr); break;
      case BG3_DEFER_IMAGE: vk.DestroyImage(d, reinterpret_cast<VkImage>(x.handle), nullptr); break;
      case BG3_DEFER_IMAGE_VIEW: vk.DestroyImageView(d, reinterpret_cast<VkImageView>(x.handle), nullptr); break;
      case BG3_DEFER_BUFFER: vk.DestroyBuffer(d, reinterpret_cast<VkBuffer>(x.handle), nullptr); break;
      case BG3_DEFER_MEMORY: vk.FreeMemory(d, reinterpret_cast<VkDeviceMemory>(x.handle), nullptr); break;
      case BG3_DEFER_SAMPLER: vk.DestroySampler(d, reinterpret_cast<VkSampler>(x.handle), nullptr); break;
      case BG3_DEFER_COMMAND_POOL: vk.DestroyCommandPool(d, reinterpret_cast<VkCommandPool>(x.handle), nullptr); break;
      case BG3_DEFER_FENCE: vk.DestroyFence(d, reinterpret_cast<VkFence>(x.handle), nullptr); break;
      case BG3_DEFER_SEMAPHORE: vk.DestroySemaphore(d, reinterpret_cast<VkSemaphore>(x.handle), nullptr); break;
      case BG3_DEFER_QUERY_POOL: vk.DestroyQueryPool(d, reinterpret_cast<VkQueryPool>(x.handle), nullptr); break;
      case BG3_DEFER_ACCELERATION_STRUCTURE:
        if (vk.DestroyAccelerationStructureKHR)
          vk.DestroyAccelerationStructureKHR(d, reinterpret_cast<VkAccelerationStructureKHR>(x.handle), nullptr);
        break;
    }
  }
}

}  // namespace bg3
