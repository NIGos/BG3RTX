// Always-on, cheap bookkeeping of the objects the frame graph refers to:
// shader modules (by SPIR-V hash), pipelines, images, views, framebuffers,
// render passes and descriptor set contents.
#include "host.h"
#include "hit_material.h"
#include "perf_submit.h"
#include "../common/submit_batch.h"
#include "omm_content.h"
#include "omm_sampler.h"
#include "native_light_validation.h"
#include "../common/descriptor_epoch.h"
#include "resource_retirement.h"

#include <algorithm>
#include <cstring>
#include <deque>

namespace bg3 {

using HookMap = std::unordered_map<std::string, PFN_vkVoidFunction>;

// Immutable draw receipts may outlive a frame, but never a buffer lifetime,
// binding or CPU mapping. This epoch is deliberately global and monotonic:
// destruction/recreation at the same handle cannot resurrect a prior receipt.
static std::atomic<uint64_t> g_buffer_resource_epoch{1};
uint64_t buffer_resource_epoch() noexcept { return g_buffer_resource_epoch.load(std::memory_order_acquire); }
void buffer_resource_changed() noexcept { g_buffer_resource_epoch.fetch_add(1,std::memory_order_release); }

Tracker& tracker() {
  static Tracker t;
  return t;
}

// ---------------------------------------------------------------------------
// Lifetime of game objects our GPU work references (host.h, life_*)
//
// BG3 recreates its render targets at level-load transitions without waiting
// for the frame in flight: it destroys images that the previous frame's still
// pending command buffer reads (through push descriptors, which the validation
// layer does not track). Our work recorded into that command buffer (RR before
// post, the RR guides, the GI/RT passes) reads the same images through our own
// descriptor sets and views, so it would read freed memory on the GPU. The
// destroy hooks therefore wait for the fence of the present that followed the
// object's last submission before letting the destroy through.
// ---------------------------------------------------------------------------
static void life_discard_pending();

namespace {
struct LifeRef {
  uint64_t frame;   // frame_index() at submit: covered by the fence of present frame + 1
  uint64_t seq;     // submit sequence number (device-idle waits)
  VkQueue queue;
};
struct FrameFence {
  uint64_t frame;   // present number
  VkFence fence;
  VkQueue queue;
  int waiters;
};
std::mutex g_life_mu;
std::unordered_map<uint64_t, LifeRef> g_life;   // handle -> its last submission
std::deque<FrameFence> g_fences;                // presents not yet seen complete, in order
std::vector<VkFence> g_free_fences;
uint64_t g_life_done = 0;                       // presents <= this completed on the GPU
std::unordered_map<VkQueue, uint64_t> g_queue_done;
VkQueue g_present_queue = VK_NULL_HANDLE;       // the queue g_life_done is about
std::atomic<uint64_t> g_submit_seq{0};
std::atomic<uint64_t> g_idle_seq{0};
// Statistics (logged with every wait and every ~10 s while waits happen).
uint64_t g_life_waits = 0, g_life_noop = 0, g_life_unfenced = 0, g_life_timeouts = 0;
double g_life_wait_ms = 0.0, g_life_wait_max = 0.0;
uint64_t g_life_logged = 0;
std::atomic<uint64_t> g_life_submit_ticks{0}, g_life_noted{0};   // bookkeeping cost at submit
}  // namespace

void life_note(CmdState* s, uint64_t h) {
  if (!s || !h) return;
  if (!s->refs.empty() && s->refs.back() == h) return;
  s->refs.push_back(h);
}

void life_note(VkCommandBuffer cmd, uint64_t h) { life_note(cmd_state(cmd), h); }

void life_on_submit(VkQueue queue, const std::vector<VkCommandBuffer>& cmds) {
  const uint64_t seq = ++g_submit_seq;
  const uint64_t frame = frame_index();
  const bool sample_stats=logging::stats_enabled(cfg_int);
  LARGE_INTEGER t0{},t1{};
  if (sample_stats) QueryPerformanceCounter(&t0);
  struct Tick {
    bool enabled;
    LARGE_INTEGER& t0;
    LARGE_INTEGER& t1;
    ~Tick() {
      if (!enabled) return;
      QueryPerformanceCounter(&t1);
      g_life_submit_ticks += uint64_t(t1.QuadPart - t0.QuadPart);
    }
  } tick{sample_stats,t0,t1};
  std::lock_guard<std::mutex> lock(g_life_mu);
  static VkQueue seen[4] = {};
  bool any = false;
  for (VkCommandBuffer c : cmds) {
    CmdState* s = cmd_state(c);
    if (!s) continue;
    any |= !s->refs.empty();
    if (sample_stats) g_life_noted += s->refs.size();
    for (uint64_t h : s->refs) g_life[h] = LifeRef{frame, seq, queue};
  }
  if (any) {
    bool known = false;
    for (VkQueue q : seen) known |= q == queue;
    for (VkQueue& q : seen)
      if (!known && !q) {
        q = queue;
        log("[life] work of ours is submitted on queue %p", (void*)queue);
        break;
      }
  }
}

// Highest present number whose fence has signalled: all work submitted to the
// present queue up to that present has finished on the GPU.
uint64_t life_gpu_done() {
  std::lock_guard<std::mutex> lock(g_life_mu);
  return g_life_done;
}

// Query completion on the submitting queue, never another queue's present.
bool life_recording_complete(VkQueue queue, uint64_t frame, uint64_t seq) {
  std::lock_guard lock(g_life_mu);
  auto it = g_queue_done.find(queue);
  return resource_retirement::complete(seq, g_idle_seq.load(), frame,
      it == g_queue_done.end() ? 0 : it->second, it != g_queue_done.end());
}

// `h` is in use by work of ours submitted in frame `frame` (e.g. a scene slot's
// alpha set handed out to the RT passes, recorded in another command buffer than
// the one that noted the views): a destroy waits for the present fence after it.
void life_extend(uint64_t h, uint64_t frame) {
  if (!h) return;
  std::lock_guard<std::mutex> lock(g_life_mu);
  if (!g_present_queue) return;   // no present fence yet: nothing to wait on anyway
  LifeRef& r = g_life[h];
  if (r.frame >= frame && r.queue == g_present_queue) return;
  r.frame = (std::max)(r.frame, frame);
  r.seq = g_submit_seq.load() + 1;   // a later device-idle wait still covers it
  r.queue = g_present_queue;
}

// Status of our latest present fence (a 0-timeout wait), for the fault poll thread
// (devfault.cpp): VK_ERROR_DEVICE_LOST once the device is lost, even if the game
// never calls Vulkan again. VK_SUCCESS when there is nothing to poll.
bool g_life_stopped = false;
VkResult life_poll_fence(DeviceData* dd) {
  std::lock_guard<std::mutex> lock(g_life_mu);
  if (g_life_stopped || !dd) return VK_ERROR_INITIALIZATION_FAILED;   // the device is gone: stop polling
  if (g_fences.empty()) return VK_SUCCESS;
  return dd->vk.WaitForFences(dd->device, 1, &g_fences.back().fence, VK_TRUE, 0);
}
size_t life_pending_fences() {
  std::lock_guard<std::mutex> lock(g_life_mu);
  return g_fences.size();
}

uint64_t life_idle_begin() { return g_submit_seq.load(); }
void life_idle_end(uint64_t seq_before) {
  uint64_t cur = g_idle_seq.load();
  while (cur < seq_before && !g_idle_seq.compare_exchange_weak(cur, seq_before)) {
  }
}

void life_on_present(DeviceData* dd, VkQueue queue) {
  const uint64_t frame = frame_index();
  std::unique_lock<std::mutex> lock(g_life_mu);
  bool lost = false;   // reported after the lock (devfault.cpp reads life_gpu_done)
  // Retire completed presents (in order; one with a waiter stays until it leaves).
  while (!g_fences.empty()) {
    FrameFence& f = g_fences.front();
    const VkResult fr = dd->vk.WaitForFences(dd->device, 1, &f.fence, VK_TRUE, 0);   // a status poll
    lost = lost || fr == VK_ERROR_DEVICE_LOST;
    if (fr != VK_SUCCESS) break;
    auto& done = g_queue_done[f.queue];
    done = (std::max)(done, f.frame);
    g_life_done = done;
    g_present_queue = f.queue;
    if (f.waiters) break;
    if (dd->vk.ResetFences(dd->device, 1, &f.fence) == VK_SUCCESS) g_free_fences.push_back(f.fence);
    else dd->vk.DestroyFence(dd->device, f.fence, nullptr);
    g_fences.pop_front();
  }
  static VkQueue logged_q = VK_NULL_HANDLE;
  if (logged_q != queue) {
    logged_q = queue;
    log("[life] presents on queue %p: its fences cover the work submitted to that queue", (void*)queue);
  }
  // This present's fence: all work submitted to `queue` before it.
  VkFence fence = VK_NULL_HANDLE;
  if (!g_free_fences.empty()) {
    fence = g_free_fences.back();
    g_free_fences.pop_back();
  } else {
    VkFenceCreateInfo fci{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
    if (dd->vk.CreateFence(dd->device, &fci, nullptr, &fence) != VK_SUCCESS) fence = VK_NULL_HANDLE;
  }
  if (fence) {
    const VkResult submitted = dd->vk.QueueSubmit(queue, 0, nullptr, fence);
    lost = lost || submitted == VK_ERROR_DEVICE_LOST;
    if (submitted == VK_SUCCESS) g_fences.push_back({frame, fence, queue, 0});
    else g_free_fences.push_back(fence);   // never submitted: still unsignaled
  }
  // Drop entries whose last submission is known complete.
  if ((frame & 255) == 0) {
    const uint64_t idle = g_idle_seq.load();
    for (auto it = g_life.begin(); it != g_life.end();)
      it = (resource_retirement::complete(it->second.seq, idle, it->second.frame, g_queue_done[it->second.queue], true)) ? g_life.erase(it) : std::next(it);
  }
  if (logging::stats_enabled(cfg_int)) {
    static ULONGLONG last = 0, last_cost = 0;
    static uint64_t last_waits = 0, last_unfenced = 0, cost_frame = 0;
    ULONGLONG now = GetTickCount64();
    if (!last_cost) last_cost = now, cost_frame = frame;
    if (now - last_cost >= 60000 && frame > cost_frame) {
      LARGE_INTEGER fq;
      QueryPerformanceFrequency(&fq);
      const double frames = double(frame - cost_frame);
      log_stats("[life] bookkeeping: %.1f references noted and %.3f ms CPU at submit per frame (over %.0f frames); %zu objects "
          "tracked, %zu present fences pending",
          double(g_life_noted.exchange(0)) / frames, double(g_life_submit_ticks.exchange(0)) * 1000.0 / double(fq.QuadPart) / frames,
          frames, g_life.size(), g_fences.size());
      last_cost = now;
      cost_frame = frame;
    }
    if ((g_life_waits != last_waits || g_life_unfenced != last_unfenced) && now - last > 10000) {
      last = now;
      last_waits = g_life_waits;
      last_unfenced = g_life_unfenced;
      log_stats("[life] so far: %llu destroys waited for in-flight work (%.3f ms total, max %.3f ms, %llu timeouts), %llu "
          "found it already complete, %llu with no fence yet (submitted this frame); %zu objects tracked",
          (unsigned long long)g_life_waits, g_life_wait_ms, g_life_wait_max, (unsigned long long)g_life_timeouts,
          (unsigned long long)g_life_noop, (unsigned long long)g_life_unfenced, g_life.size());
    }
  }
  lock.unlock();
  if (lost) fault_on_result(dd, VK_ERROR_DEVICE_LOST, "the present fence poll/submission");
}

void life_device_destroyed(DeviceData* dd) {
  std::lock_guard<std::mutex> lock(g_life_mu);
  g_life_stopped = true;
  if (!g_fences.empty()) dd->vk.DeviceWaitIdle(dd->device);
  for (const FrameFence& f : g_fences) dd->vk.DestroyFence(dd->device, f.fence, nullptr);
  for (VkFence f : g_free_fences) dd->vk.DestroyFence(dd->device, f, nullptr);
  g_fences.clear();
  g_free_fences.clear();
  g_life.clear();
  g_queue_done.clear();
  g_present_queue = VK_NULL_HANDLE;
  g_life_done = 0;
  life_discard_pending();
}

bool life_before_destroy(uint64_t h, const char* what, bool wait) {
  if (!h) return true;
  DeviceData* dd = main_device();
  if (!dd) return true;
  const bool sample_stats=logging::stats_enabled(cfg_int);
  FrameFence* f = nullptr;
  LifeRef r{};
  {
    std::lock_guard<std::mutex> lock(g_life_mu);
    auto it = g_life.find(h);
    if (it == g_life.end()) return true;
    r = it->second;
    const bool idle = r.seq <= g_idle_seq.load(), done = r.frame < g_queue_done[r.queue];
    if (cfg_int("life_log", 0) && g_life_logged++ < 256)
      log("[life] destroy %s %p: last submitted in frame %llu (seq %llu, queue %p), now frame %llu, presents done %llu, "
          "idle seq %llu: %s",
          what, (void*)h, (unsigned long long)r.frame, (unsigned long long)r.seq, (void*)r.queue,
          (unsigned long long)frame_index(), (unsigned long long)g_life_done, (unsigned long long)g_idle_seq.load(),
          idle ? "complete (device idle since)" : done ? "complete (fence)" : "checking");
    if (idle || done) {
      g_life.erase(it);
      return true;
    }
    for (FrameFence& x : g_fences)
      if (x.frame >= r.frame + 1 && x.queue == r.queue) {
        f = &x;
        break;
      }
    if (!f) {
      // Submitted in this frame (no present since) or on a queue that never
      // presents: there is no fence of ours to wait on.
      if (sample_stats) ++g_life_unfenced;
      if (g_life_logged++ < 64)
        log("[life] the game destroys %s %p last used by our work in frame %llu (now %llu, queue %p): no fence covers "
            "it yet, destruction deferred",
            what, (void*)h, (unsigned long long)r.frame, (unsigned long long)frame_index(), (void*)r.queue);
      return false;
    }
    ++f->waiters;
  }
  LARGE_INTEGER t0{},t1{},fq{};
  if (sample_stats) QueryPerformanceCounter(&t0);
  VkResult st = dd->vk.WaitForFences(dd->device, 1, &f->fence, VK_TRUE, 0);   // a status poll
  VkResult res = st;
  if (wait && st == VK_TIMEOUT) res = dd->vk.WaitForFences(dd->device, 1, &f->fence, VK_TRUE, 2000000000ull);
  double ms=0.0;
  if (sample_stats) {
    QueryPerformanceCounter(&t1);
    QueryPerformanceFrequency(&fq);
    ms=double(t1.QuadPart-t0.QuadPart)*1000.0/double(fq.QuadPart);
  }
  std::unique_lock<std::mutex> lock(g_life_mu);
  const uint64_t fframe = f->frame;
  --f->waiters;
  if (res == VK_SUCCESS) {
    auto& done = g_queue_done[f->queue];
    done = (std::max)(done, fframe);
    if (f->queue == g_present_queue) g_life_done = done;
  }
  if (st == VK_SUCCESS) {
    if (sample_stats) ++g_life_noop;
    g_life.erase(h);
    return true;
  }
  if (!wait && res == VK_TIMEOUT) return false;
  if (sample_stats) {
    ++g_life_waits;
    if (res==VK_TIMEOUT) ++g_life_timeouts;
    g_life_wait_ms+=ms;
    g_life_wait_max=(std::max)(g_life_wait_max,ms);
  }
  if (g_life_logged++ < 64)
    log("[life] the game destroys %s %p that our work of frame %llu may still use (now frame %llu): waited %.3f ms for "
        "present %llu's fence (%s), timed %u",
        what, (void*)h, (unsigned long long)r.frame, (unsigned long long)frame_index(), ms, (unsigned long long)fframe,
        res == VK_SUCCESS ? "complete" : res == VK_TIMEOUT ? "TIMEOUT, destruction deferred" : "error",unsigned(sample_stats));
  lock.unlock();   // fault reporting reads life_gpu_done under g_life_mu
  fault_on_result(dd, res, "resource lifetime fence wait");
  if (res == VK_SUCCESS || res == VK_ERROR_DEVICE_LOST) {
    std::lock_guard<std::mutex> done_lock(g_life_mu);
    g_life.erase(h);
    return true;
  }
  return false;
}

static bool is_image_type(VkDescriptorType t) {
  return t == VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER || t == VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE ||
         t == VK_DESCRIPTOR_TYPE_STORAGE_IMAGE || t == VK_DESCRIPTOR_TYPE_INPUT_ATTACHMENT;
}
static bool is_buffer_type(VkDescriptorType t) {
  return t == VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER || t == VK_DESCRIPTOR_TYPE_STORAGE_BUFFER ||
         t == VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC || t == VK_DESCRIPTOR_TYPE_STORAGE_BUFFER_DYNAMIC;
}

static void decode_write(const VkWriteDescriptorSet& w, std::vector<DescEntry>& out) {
  for (uint32_t i = 0; i < w.descriptorCount; ++i) {
    DescEntry e{w.dstBinding, w.dstArrayElement + i, w.descriptorType, VK_NULL_HANDLE, VK_NULL_HANDLE, 0, 0,
                VK_IMAGE_LAYOUT_UNDEFINED};
    if (is_image_type(w.descriptorType) && w.pImageInfo) {
      e.view = w.pImageInfo[i].imageView;
      e.layout = w.pImageInfo[i].imageLayout;
      if(w.descriptorType==VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER && omm::sampler_tracking_active()){
        e.sampler=w.pImageInfo[i].sampler;e.sampler_id=omm::sampler_identity(e.sampler);
      }
    }
    else if(w.descriptorType==VK_DESCRIPTOR_TYPE_SAMPLER && w.pImageInfo && omm::sampler_tracking_active()){
      e.sampler=w.pImageInfo[i].sampler;e.sampler_id=omm::sampler_identity(e.sampler);
    }
    else if (is_buffer_type(w.descriptorType) && w.pBufferInfo) {
      e.buffer = w.pBufferInfo[i].buffer;
      e.offset = w.pBufferInfo[i].offset;
      e.range = w.pBufferInfo[i].range;
    } else continue;
    out.push_back(e);
  }
}

// Caller holds tracker().mu exclusively.
static void merge(VkDescriptorSet set, std::span<const DescEntry> src) {
  auto& dst = tracker().sets[set];
  for (const auto& e : src) {
    auto saved=e;
    if(e.type==VK_DESCRIPTOR_TYPE_SAMPLER || e.type==VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER)
      omm::immutable_sampler(set,e.binding,e.element,saved.sampler,saved.sampler_id);
    auto [it, inserted] = dst.insert_or_assign(desc_key(e.binding, e.element), saved);
    if (inserted && is_dynamic_type(e.type)) ++tracker().dynamic_counts[set];
  }
}

void track_set_write(const VkWriteDescriptorSet& w) {
  std::vector<DescEntry> entries;
  decode_write(w, entries);
  if (entries.empty()) return;
  std::unique_lock<std::shared_mutex> lock(tracker().mu);
  merge(w.dstSet, entries);
}

static std::vector<DescEntry> decode_template_locked(VkDescriptorUpdateTemplate tpl, const void* data) {
  std::vector<DescEntry> out;
  auto it = tracker().templates.find(tpl);
  if (it == tracker().templates.end()) return out;
  auto base = static_cast<const uint8_t*>(data);
  for (const auto& t : it->second) {
    for (uint32_t i = 0; i < t.descriptorCount; ++i) {
      const uint8_t* p = base + t.offset + i * t.stride;
      DescEntry e{t.dstBinding, t.dstArrayElement + i, t.descriptorType, VK_NULL_HANDLE, VK_NULL_HANDLE, 0, 0,
                  VK_IMAGE_LAYOUT_UNDEFINED};
      if (is_image_type(t.descriptorType)) {
        auto ii = reinterpret_cast<const VkDescriptorImageInfo*>(p);
        e.view = ii->imageView;
        e.layout = ii->imageLayout;
        if(t.descriptorType==VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER && omm::sampler_tracking_active()){
          e.sampler=ii->sampler;e.sampler_id=omm::sampler_identity(e.sampler);
        }
      }
      else if(t.descriptorType==VK_DESCRIPTOR_TYPE_SAMPLER && omm::sampler_tracking_active()){
        e.sampler=reinterpret_cast<const VkDescriptorImageInfo*>(p)->sampler;e.sampler_id=omm::sampler_identity(e.sampler);
      }
      else if (is_buffer_type(t.descriptorType)) {
        auto b = reinterpret_cast<const VkDescriptorBufferInfo*>(p);
        e.buffer = b->buffer;
        e.offset = b->offset;
        e.range = b->range;
      } else continue;
      out.push_back(e);
    }
  }
  return out;
}

void track_set_template(VkDescriptorSet set, VkDescriptorUpdateTemplate tpl, const void* data) {
  std::unique_lock<std::shared_mutex> lock(tracker().mu);
  auto entries = decode_template_locked(tpl, data);
  for(const auto& e:entries)omm::sampler_template_write(set,e.binding,e.element,e.type);
  if (!entries.empty()) merge(set, entries);
}

std::vector<DescEntry> decode_push(const VkWriteDescriptorSet* writes, uint32_t count) {
  std::vector<DescEntry> out;
  for (uint32_t i = 0; i < count; ++i) decode_write(writes[i], out);
  return out;
}

std::vector<DescEntry> decode_push_template(VkDescriptorUpdateTemplate tpl, const void* data) {
  std::shared_lock<std::shared_mutex> lock(tracker().mu);
  return decode_template_locked(tpl, data);
}

uint32_t set_dynamic_count_locked(VkDescriptorSet set) {
  auto l = tracker().set_layouts.find(set);
  if (l != tracker().set_layouts.end()) {
    auto d = tracker().layout_dynamic.find(l->second);
    if (d != tracker().layout_dynamic.end()) {
      uint32_t n = 0;
      for (auto& [b, c] : d->second) n += c;
      return n;
    }
  }
  auto it = tracker().dynamic_counts.find(set);
  return it == tracker().dynamic_counts.end() ? 0 : it->second;
}

uint32_t set_dynamic_index_locked(VkDescriptorSet set, uint32_t binding, uint32_t element) {
  auto l = tracker().set_layouts.find(set);
  if (l == tracker().set_layouts.end()) return UINT32_MAX;
  auto d = tracker().layout_dynamic.find(l->second);
  if (d == tracker().layout_dynamic.end()) return UINT32_MAX;
  uint32_t index = 0;
  for (auto& [b, c] : d->second) {
    if (b == binding) return element < c ? index + element : UINT32_MAX;
    if (b > binding) break;
    index += c;
  }
  return UINT32_MAX;
}

// ---- hooks ----

static VKAPI_ATTR VkResult VKAPI_CALL CreateDescriptorSetLayout(VkDevice device, const VkDescriptorSetLayoutCreateInfo* ci,
                                                                const VkAllocationCallbacks* alloc,
                                                                VkDescriptorSetLayout* out) {
  VkResult r = device_of(device)->vk.CreateDescriptorSetLayout(device, ci, alloc, out);
  if (r == VK_SUCCESS) {
    omm::sampler_layout_created(device_of(device),*out,*ci);
    std::vector<std::pair<uint32_t, uint32_t>> dyn;
    for (uint32_t i = 0; i < ci->bindingCount; ++i)
      if (is_dynamic_type(ci->pBindings[i].descriptorType))
        dyn.emplace_back(ci->pBindings[i].binding, ci->pBindings[i].descriptorCount);
    std::sort(dyn.begin(), dyn.end());
    std::unique_lock<std::shared_mutex> lock(tracker().mu);
    tracker().layout_dynamic[*out] = std::move(dyn);
  }
  return r;
}

static VKAPI_ATTR VkResult VKAPI_CALL AllocateDescriptorSets(VkDevice device, const VkDescriptorSetAllocateInfo* ai,
                                                             VkDescriptorSet* out) {
  VkResult r = device_of(device)->vk.AllocateDescriptorSets(device, ai, out);
  if (r == VK_SUCCESS) {
    std::unique_lock<std::shared_mutex> lock(tracker().mu);
    for (uint32_t i = 0; i < ai->descriptorSetCount; ++i){
      descriptor_set_allocated(tracker(), out[i], ai->pSetLayouts[i], ai->descriptorPool);
      omm::sampler_set_allocated(device_of(device),out[i],ai->pSetLayouts[i],ai->descriptorPool,ai->pNext==nullptr);
    }
  }
  return r;
}

static VKAPI_ATTR void VKAPI_CALL DestroyDescriptorSetLayout(VkDevice device,VkDescriptorSetLayout layout,const VkAllocationCallbacks* alloc){
  omm::sampler_layout_destroyed(device_of(device),layout);device_of(device)->vk.DestroyDescriptorSetLayout(device,layout,alloc);
}
// The tracker forgets freed sets and every set of a reset or destroyed pool (common/descriptor_epoch.h). Layouts stay
// in layout_dynamic after vkDestroyDescriptorSetLayout: sets allocated from a destroyed layout may still be bound
// (the spec allows it), and a reused handle value is overwritten by its CreateDescriptorSetLayout.
static VKAPI_ATTR VkResult VKAPI_CALL FreeDescriptorSets(VkDevice device,VkDescriptorPool pool,uint32_t count,const VkDescriptorSet* sets){
  auto* dd=device_of(device);const auto r=dd->vk.FreeDescriptorSets(device,pool,count,sets);
  if(r==VK_SUCCESS){
    omm::sampler_sets_freed(dd,count,sets);
    std::unique_lock<std::shared_mutex> lock(tracker().mu);
    descriptor_sets_freed(tracker(),pool,sets,size_t(count));
  }
  return r;
}
static VKAPI_ATTR VkResult VKAPI_CALL ResetDescriptorPool(VkDevice device,VkDescriptorPool pool,VkDescriptorPoolResetFlags flags){
  auto* dd=device_of(device);const auto r=dd->vk.ResetDescriptorPool(device,pool,flags);
  if(r==VK_SUCCESS){
    omm::sampler_pool_reset(dd,pool);
    std::unique_lock<std::shared_mutex> lock(tracker().mu);
    descriptor_pool_reset(tracker(),pool);
  }
  return r;
}
static VKAPI_ATTR void VKAPI_CALL DestroyDescriptorPool(VkDevice device,VkDescriptorPool pool,const VkAllocationCallbacks* alloc){
  auto* dd=device_of(device);omm::sampler_pool_reset(dd,pool);
  // Our records go before the driver's destroy (as DestroyBuffer/DestroyImage): the pool handle may be reused at once by
  // a CreateDescriptorPool + AllocateDescriptorSets on another thread, whose new sets an erase after the destroy would
  // forget (claude/fix-tracker-pool).
  if(pool){
    std::unique_lock<std::shared_mutex> lock(tracker().mu);
    descriptor_pool_reset(tracker(),pool);
  }
  dd->vk.DestroyDescriptorPool(device,pool,alloc);
}
static VKAPI_ATTR VkResult VKAPI_CALL CreateSampler(VkDevice device,const VkSamplerCreateInfo* info,const VkAllocationCallbacks* alloc,VkSampler* sampler){
  auto* dd=device_of(device);const auto r=dd->vk.CreateSampler(device,info,alloc,sampler);if(r==VK_SUCCESS)omm::sampler_created(dd,*sampler,*info);return r;
}
static VKAPI_ATTR void VKAPI_CALL DestroySampler(VkDevice device,VkSampler sampler,const VkAllocationCallbacks* alloc){
  auto* dd=device_of(device);omm::sampler_destroyed(dd,sampler);dd->vk.DestroySampler(device,sampler,alloc);
}

static VKAPI_ATTR VkResult VKAPI_CALL CreateShaderModule(VkDevice device, const VkShaderModuleCreateInfo* ci,
                                                         const VkAllocationCallbacks* alloc, VkShaderModule* out) {
  diag(DIAG_SHADER_MODULES);
  // Track D: vertex shaders get transform feedback decorations on Position
  // (geo_capture=1). Hashes and dumps stay those of the game's own SPIR-V.
  std::vector<uint32_t> patched;
  VkShaderModuleCreateInfo pci;
  const bool geo = geo_patch_shader(ci, patched);
  // Startup-only diagnostic: constant native controls, never writes game UBOs.
  native_light_validation::Result native;
#if BG3RTX_DIAGNOSTICS
  static const bool native_requested=cfg_int("ls_native_direct_validate",0)!=0;
  static const int native_debug=cfg_int("ls_debug",0);
  if(native_requested && (native_debug==4 || native_debug==5) && !geo && ci->codeSize%4==0)
    native=native_light_validation::patch(ci->pCode,ci->codeSize/4);
#endif
  const bool direct=native.status==native_light_validation::Status::Applied;
  if(direct)patched=std::move(native.words);
  if (geo || direct) {
    pci = *ci;
    pci.pCode = patched.data();
    pci.codeSize = patched.size() * 4;
  }
  VkResult r = device_of(device)->vk.CreateShaderModule(device, (geo || direct) ? &pci : ci, alloc, out);
  bool used_patched = (geo || direct) && r == VK_SUCCESS;
  if (r != VK_SUCCESS && (geo || direct)) {
    log("[shader-control] diagnostic/XFB module rejected (%d); using the original", r);
    r = device_of(device)->vk.CreateShaderModule(device, ci, alloc, out);
  } else if (r == VK_SUCCESS) {
    geo_note_module(*out, geo);
  }
  if (r == VK_SUCCESS) {
    uint64_t h = hash64(ci->pCode, ci->codeSize);
    shader_dump(h, ci->pCode, ci->codeSize);
    water_note_module(*out, h, ci->pCode, ci->codeSize);   // M5.3: the audited water FS variants
    hair_primary_note_module(*out, h);                       // rt_hair_groom_primary: the static hair FS
    if(direct && used_patched) {
      const uint64_t actual=hash64(pci.pCode,pci.codeSize);
      shader_dump(actual,pci.pCode,pci.codeSize);
      log("[ls-native-direct] module %016llx -> %016llx controls AO=enabled directAO=0 sunMask=enabled loads %u components %u sun_fetches %u",
          (unsigned long long)h,(unsigned long long)actual,native.loads,native.components,native.sun_fetches);
    } else if(native.status==native_light_validation::Status::Unsupported)
      log("[ls-native-direct] REFUSED unsupported native module %016llx",(unsigned long long)h);
    if (aftermath_enabled()) {
      // The driver sees the patched module when the capture patched it.
      char what[48];
      snprintf(what, sizeof what, "game %016llx%s", (unsigned long long)h, used_patched ? (direct?" (native-control)":" (XFB-patched)") : "");
      const std::string dumped = root_dir() + "\\captures\\shaders\\" + [&] {
        char b[24];
        snprintf(b, sizeof b, "%016llx.spv", (unsigned long long)h);
        return std::string(b);
      }();
      if (used_patched) aftermath_note_spirv(what, pci.pCode, pci.codeSize, nullptr);
      else aftermath_note_spirv(what, ci->pCode, ci->codeSize, cfg_int("dump_shaders", 0) ? dumped.c_str() : nullptr);
    }
    std::unique_lock<std::shared_mutex> lock(tracker().mu);
    tracker().modules[*out] = h;
    tracker().module_validation[*out] = direct && used_patched ? 1u : 0u;
  }
  return r;
}

static VKAPI_ATTR void VKAPI_CALL DestroyShaderModule(VkDevice device, VkShaderModule m, const VkAllocationCallbacks* a) {
  // Every record goes before the driver's destroy: see DestroyImage.
  geo_forget_module(m);
  hair_primary_forget_module(m);
  {
    std::unique_lock<std::shared_mutex> lock(tracker().mu);
    tracker().modules.erase(m);
    tracker().module_validation.erase(m);
  }
  device_of(device)->vk.DestroyShaderModule(device, m, a);
}

// Stage hash from the module, or from SPIR-V chained inline (maintenance5 /
// VK_EXT_graphics_pipeline_library style).
static uint64_t stage_hash_locked(const VkPipelineShaderStageCreateInfo& st) {
  if (st.module) {
    auto it = tracker().modules.find(st.module);
    return it == tracker().modules.end() ? 0 : it->second;
  }
  for (auto p = static_cast<const VkBaseInStructure*>(st.pNext); p; p = p->pNext)
    if (p->sType == VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO) {
      auto smci = reinterpret_cast<const VkShaderModuleCreateInfo*>(p);
      uint64_t h = hash64(smci->pCode, smci->codeSize);
      shader_dump(h, smci->pCode, smci->codeSize);
      return h;
    }
  return 0;
}

static void assign_stage(PipelineRec& rec, VkShaderStageFlagBits stage, uint64_t h) {
  if (!h) return;
  if (stage == VK_SHADER_STAGE_VERTEX_BIT) rec.vs = h;
  else if (stage == VK_SHADER_STAGE_FRAGMENT_BIT) rec.fs = h;
  else if (stage == VK_SHADER_STAGE_COMPUTE_BIT) rec.cs = h;
  else rec.other = h;
}

static VKAPI_ATTR VkResult VKAPI_CALL CreateGraphicsPipelines(VkDevice device, VkPipelineCache cache, uint32_t count,
                                                              const VkGraphicsPipelineCreateInfo* cis,
                                                              const VkAllocationCallbacks* alloc, VkPipeline* out) {
  LARGE_INTEGER t0, t1, f;
  QueryPerformanceCounter(&t0);
  VkResult r = device_of(device)->vk.CreateGraphicsPipelines(device, cache, count, cis, alloc, out);
  QueryPerformanceCounter(&t1);
  QueryPerformanceFrequency(&f);
  diag(DIAG_PIPELINES, count);
  diag(DIAG_PIPELINE_US, uint64_t((t1.QuadPart - t0.QuadPart) * 1000000 / f.QuadPart));
  geo_note_pipelines(count, cis, out);
  if (r >= 0) water_note_pipelines(device, cache, count, cis, out);   // M5.3 (rt_water_compose at creation)
  if (r >= 0) hair_primary_note_pipelines(device, cache, count, cis, out);
  std::unique_lock<std::shared_mutex> lock(tracker().mu);
  for (uint32_t i = 0; i < count; ++i) {
    if (!out[i]) continue;
    PipelineRec rec{tracker().next_pipeline_id++, VK_PIPELINE_BIND_POINT_GRAPHICS, 0, 0, 0, 0, cis[i].renderPass,
                    cis[i].subpass};
    for (uint32_t s = 0; s < cis[i].stageCount; ++s)
      assign_stage(rec, cis[i].pStages[s].stage, stage_hash_locked(cis[i].pStages[s]));
    for (auto p = static_cast<const VkBaseInStructure*>(cis[i].pNext); p; p = p->pNext)
      if (p->sType == VK_STRUCTURE_TYPE_PIPELINE_LIBRARY_CREATE_INFO_KHR) {
        auto lib = reinterpret_cast<const VkPipelineLibraryCreateInfoKHR*>(p);
        for (uint32_t l = 0; l < lib->libraryCount; ++l) {
          auto it = tracker().pipelines.find(lib->pLibraries[l]);
          if (it == tracker().pipelines.end()) continue;
          if (!rec.vs) rec.vs = it->second.vs;
          if (!rec.fs) rec.fs = it->second.fs;
          if (!rec.render_pass) rec.render_pass = it->second.render_pass;
        }
      }
    tracker().pipelines[out[i]] = rec;
  }
  return r;
}

static VKAPI_ATTR VkResult VKAPI_CALL CreateComputePipelines(VkDevice device, VkPipelineCache cache, uint32_t count,
                                                             const VkComputePipelineCreateInfo* cis,
                                                             const VkAllocationCallbacks* alloc, VkPipeline* out) {
  LARGE_INTEGER t0, t1, f;
  QueryPerformanceCounter(&t0);
  VkResult r = device_of(device)->vk.CreateComputePipelines(device, cache, count, cis, alloc, out);
  QueryPerformanceCounter(&t1);
  QueryPerformanceFrequency(&f);
  diag(DIAG_PIPELINES, count);
  diag(DIAG_PIPELINE_US, uint64_t((t1.QuadPart - t0.QuadPart) * 1000000 / f.QuadPart));
  std::unique_lock<std::shared_mutex> lock(tracker().mu);
  for (uint32_t i = 0; i < count; ++i) {
    if (!out[i]) continue;
    PipelineRec rec{tracker().next_pipeline_id++, VK_PIPELINE_BIND_POINT_COMPUTE, 0, 0, 0, 0, VK_NULL_HANDLE, 0};
    rec.cs = stage_hash_locked(cis[i].stage);
    if(auto v=tracker().module_validation.find(cis[i].stage.module);v!=tracker().module_validation.end())rec.native_validation=v->second;
    tracker().pipelines[out[i]] = rec;
  }
  return r;
}

static VKAPI_ATTR void VKAPI_CALL DestroyPipeline(VkDevice device, VkPipeline p, const VkAllocationCallbacks* a) {
  // Every record goes before the driver's destroy: see DestroyImage.
  geo_forget_pipeline(p);
  water_forget_pipeline(p);
  hair_primary_forget_pipeline(p);
  {
    std::unique_lock<std::shared_mutex> lock(tracker().mu);
    tracker().pipelines.erase(p);
  }
  device_of(device)->vk.DestroyPipeline(device, p, a);
}

static VKAPI_ATTR VkResult VKAPI_CALL CreateImage(VkDevice device, const VkImageCreateInfo* ci,
                                                  const VkAllocationCallbacks* alloc, VkImage* out) {
  // Render targets get TRANSFER_SRC so the tracer can read them back. Decided
  // once per process: the flag must not change while images exist.
  static const bool force_src = cfg_int("force_transfer_src", 1) != 0;
  VkImageCreateInfo patched = *ci;
  if (force_src && (ci->usage & (VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT |
                                 VK_IMAGE_USAGE_STORAGE_BIT)))
    patched.usage |= VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
  // rt_hair_capture (layer/hair_capture.cpp): the CHAR_Hair masks (BC3, sampled) are read back by a transfer copy of
  // mip 0. At creation a hair mask cannot be told from any other BC3 texture (no descriptor or draw yet), so since 5m
  // every sampled BC3 image of an RT session gets the usage whether or not the key is on: the memory requirements
  // (size, alignment, memory types) are identical with and without it on the RTX 5090 (docs/RTX_HAIR_PRIMARY.md 5m),
  // and the capture itself (rt_hair_capture) is then live. Decided once per process like force_transfer_src.
  static const bool hair_capture_src = cfg_int("rt", 1) != 0;
  if (hair_capture_src && (ci->usage & VK_IMAGE_USAGE_SAMPLED_BIT) &&
      (ci->format == VK_FORMAT_BC3_UNORM_BLOCK || ci->format == VK_FORMAT_BC3_SRGB_BLOCK))
    patched.usage |= VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
  // BG3's AO/SSR target (RGB10A2 render target) gets STORAGE so the GI can
  // fold its visibility into the game's own ambient occlusion.
  static const bool force_storage = cfg_int("force_storage_rgb10a2", 1) != 0;
  if (force_storage && ci->format == VK_FORMAT_A2B10G10R10_UNORM_PACK32 && (ci->usage & VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT))
    patched.usage |= VK_IMAGE_USAGE_STORAGE_BIT;
  // Same for R8 render targets: the sun shadow mask, refined by contact shadows.
  static const bool force_storage_r8 = cfg_int("force_storage_r8", 1) != 0;
  if (force_storage_r8 && ci->format == VK_FORMAT_R8_UNORM && (ci->usage & VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT))
    patched.usage |= VK_IMAGE_USAGE_STORAGE_BIT;
  VkResult r = device_of(device)->vk.CreateImage(device, &patched, alloc, out);
  if (r == VK_SUCCESS) {
    ImageRec rec{tracker().next_image_id++, patched, false};
    omm::content_image_created(device_of(device),*out,patched);
    rec.ci.pNext = nullptr;
    rec.ci.pQueueFamilyIndices = nullptr;
    std::unique_lock<std::shared_mutex> lock(tracker().mu);
    tracker().images[*out] = rec;
  }
  return r;
}

namespace {
enum class PendingKind { Image, View, Buffer, Memory };
struct PendingDestroy {
  PendingKind kind;
  VkDevice device;
  uint64_t handle;
  VkAllocationCallbacks alloc{};
  bool custom_alloc;
};
std::mutex g_pending_mu;
std::deque<PendingDestroy> g_pending_destroy;
size_t g_pending_active = 0, g_pending_objects = 0;
thread_local bool g_destroy_poll = false;
void pending_destroy(PendingKind kind, VkDevice device, uint64_t handle, const VkAllocationCallbacks* alloc) {
  std::lock_guard<std::mutex> lock(g_pending_mu);
  g_pending_destroy.push_back({kind, device, handle, alloc ? *alloc : VkAllocationCallbacks{}, alloc != nullptr});
  if (kind != PendingKind::Memory) ++g_pending_objects;
  const size_t n = g_pending_destroy.size();
  static size_t logged_size = 0;
  if (n > logged_size && (n == 1 || (n & (n - 1)) == 0)) {
    logged_size = n;
    log("[life] %zu object destructions deferred until GPU completion", n);
  }
}
bool pending_objects() {
  std::lock_guard<std::mutex> lock(g_pending_mu);
  return !resource_retirement::can_free_memory(g_pending_active, g_pending_objects != 0);
}
}  // namespace

static void life_discard_pending() {
  std::lock_guard<std::mutex> lock(g_pending_mu);
  // Vulkan destroys remaining child objects with their device. Never carry
  // their handles or callback user data into a new device lifetime.
  g_pending_destroy.clear();
  g_pending_active = g_pending_objects = 0;
}

static VKAPI_ATTR void VKAPI_CALL DestroyImage(VkDevice device, VkImage img, const VkAllocationCallbacks* a) {
  if (!life_before_destroy((uint64_t)img, "image", !g_destroy_poll) || !sl_note_image_destroyed(img, !g_destroy_poll)) {
    pending_destroy(PendingKind::Image, device, uint64_t(img), a);
    return;
  }
  omm::content_image_destroyed(device_of(device),img);
  ngx_on_destroy_image(img);  // our views of it go first
  rrpost_forget_image(img);
  // Our records go before the driver's destroy: the handle may be reused at once by a CreateImage on another
  // thread, whose new record an erase after the destroy would remove (as DestroyBuffer).
  ngx_forget_image(img);
  {
    std::unique_lock<std::shared_mutex> lock(tracker().mu);
    tracker().images.erase(img);
  }
  device_of(device)->vk.DestroyImage(device, img, a);
}

static VKAPI_ATTR VkResult VKAPI_CALL CreateImageView(VkDevice device, const VkImageViewCreateInfo* ci,
                                                      const VkAllocationCallbacks* alloc, VkImageView* out) {
  VkResult r = device_of(device)->vk.CreateImageView(device, ci, alloc, out);
  if (r == VK_SUCCESS) {
    omm::content_view_created(device_of(device),*out,*ci);
    std::unique_lock<std::shared_mutex> lock(tracker().mu);
    auto& t=tracker();const auto image=t.images.find(ci->image);
    const auto creation=trace_view::capture(*ci,trace_view::allocate_id(t.next_view_id),image==t.images.end()?0:image->second.id);
    t.views[*out] = ViewRec{ci->image, ci->format, ci->subresourceRange,creation};
  }
  return r;
}

static VKAPI_ATTR void VKAPI_CALL DestroyImageView(VkDevice device, VkImageView v, const VkAllocationCallbacks* a) {
  if (!life_before_destroy((uint64_t)v, "image view", !g_destroy_poll) || !sl_note_view_destroyed(v, !g_destroy_poll)) {
    pending_destroy(PendingKind::View, device, uint64_t(v), a);
    return;
  }
  omm::content_view_destroyed(device_of(device),v);
  {
    std::unique_lock<std::shared_mutex> lock(tracker().mu);   // before the destroy: see DestroyImage
    tracker().views.erase(v);
  }
  device_of(device)->vk.DestroyImageView(device, v, a);
}

static VKAPI_ATTR VkResult VKAPI_CALL CreateFramebuffer(VkDevice device, const VkFramebufferCreateInfo* ci,
                                                        const VkAllocationCallbacks* alloc, VkFramebuffer* out) {
  VkResult r = device_of(device)->vk.CreateFramebuffer(device, ci, alloc, out);
  if (r == VK_SUCCESS) {
    std::vector<VkImageView> views;
    if (!(ci->flags & VK_FRAMEBUFFER_CREATE_IMAGELESS_BIT) && ci->pAttachments)
      views.assign(ci->pAttachments, ci->pAttachments + ci->attachmentCount);
    std::unique_lock<std::shared_mutex> lock(tracker().mu);
    tracker().framebuffers[*out] = std::move(views);
  }
  return r;
}

static VKAPI_ATTR void VKAPI_CALL DestroyFramebuffer(VkDevice device, VkFramebuffer fb, const VkAllocationCallbacks* a) {
  {
    std::unique_lock<std::shared_mutex> lock(tracker().mu);   // before the destroy: see DestroyImage
    tracker().framebuffers.erase(fb);
  }
  device_of(device)->vk.DestroyFramebuffer(device, fb, a);
}

static VKAPI_ATTR VkResult VKAPI_CALL CreateRenderPass(VkDevice device, const VkRenderPassCreateInfo* ci,
                                                       const VkAllocationCallbacks* alloc, VkRenderPass* out) {
  VkResult r = device_of(device)->vk.CreateRenderPass(device, ci, alloc, out);
  if (r == VK_SUCCESS) {
    RenderPassRec rec;
    for (uint32_t i = 0; i < ci->attachmentCount; ++i) {
      rec.formats.push_back(ci->pAttachments[i].format);
      rec.final_layouts.push_back(ci->pAttachments[i].finalLayout);
      rec.load_ops.push_back(ci->pAttachments[i].loadOp);
    }
    for (uint32_t s = 0; s < ci->subpassCount; ++s) {
      RenderPassRec::Subpass sp;
      for (uint32_t c = 0; c < ci->pSubpasses[s].colorAttachmentCount; ++c)
        sp.color.push_back(ci->pSubpasses[s].pColorAttachments[c].attachment);
      if (ci->pSubpasses[s].pDepthStencilAttachment) sp.depth = ci->pSubpasses[s].pDepthStencilAttachment->attachment;
      rec.subpasses.push_back(sp);
    }
    std::unique_lock<std::shared_mutex> lock(tracker().mu);
    tracker().render_passes[*out] = std::move(rec);
  }
  return r;
}

static VKAPI_ATTR VkResult VKAPI_CALL CreateRenderPass2(VkDevice device, const VkRenderPassCreateInfo2* ci,
                                                        const VkAllocationCallbacks* alloc, VkRenderPass* out) {
  VkResult r = device_of(device)->vk.CreateRenderPass2(device, ci, alloc, out);
  if (r == VK_SUCCESS) {
    RenderPassRec rec;
    for (uint32_t i = 0; i < ci->attachmentCount; ++i) {
      rec.formats.push_back(ci->pAttachments[i].format);
      rec.final_layouts.push_back(ci->pAttachments[i].finalLayout);
      rec.load_ops.push_back(ci->pAttachments[i].loadOp);
    }
    for (uint32_t s = 0; s < ci->subpassCount; ++s) {
      RenderPassRec::Subpass sp;
      for (uint32_t c = 0; c < ci->pSubpasses[s].colorAttachmentCount; ++c)
        sp.color.push_back(ci->pSubpasses[s].pColorAttachments[c].attachment);
      if (ci->pSubpasses[s].pDepthStencilAttachment) sp.depth = ci->pSubpasses[s].pDepthStencilAttachment->attachment;
      rec.subpasses.push_back(sp);
    }
    std::unique_lock<std::shared_mutex> lock(tracker().mu);
    tracker().render_passes[*out] = std::move(rec);
  }
  return r;
}

static VKAPI_ATTR void VKAPI_CALL DestroyRenderPass(VkDevice device, VkRenderPass rp, const VkAllocationCallbacks* a) {
  {
    std::unique_lock<std::shared_mutex> lock(tracker().mu);   // before the destroy: see DestroyImage
    tracker().render_passes.erase(rp);
  }
  device_of(device)->vk.DestroyRenderPass(device, rp, a);
}

static VKAPI_ATTR void VKAPI_CALL UpdateDescriptorSets(VkDevice device, uint32_t wc, const VkWriteDescriptorSet* w,
                                                       uint32_t cc, const VkCopyDescriptorSet* c) {
  t_game_descriptor_update = true;   // replay.cpp's record skips the game's writes
  device_of(device)->vk.UpdateDescriptorSets(device, wc, w, cc, c);
  t_game_descriptor_update = false;
  diag(DIAG_DESC_WRITES, wc + cc);
  SubmitCpuTimer timer(DIAG_DESCRIPTOR_US);
  const bool batch = cfg_int("perf_submit_batch",0) != 0;
  // Decode before taking tracker.mu: sampler identity has its own registry lock.
  // Retain write order, then copy order, exactly as Vulkan does. OMM callbacks
  // remain outside tracker.mu (they may query the tracker themselves).
  std::unique_lock<std::shared_mutex> batchLock;
  struct Decoded {std::vector<DescEntry> entries;std::vector<size_t> ends;};
  static thread_local submit_batch::Scratch<Decoded> retained;
  submit_batch::Scratch<Decoded>::Lease scratch(retained,batch);
  auto& entries=scratch.get().entries;entries.clear();
  auto& ends=scratch.get().ends;ends.clear();
  if (batch && wc) {
    for (uint32_t i=0;i<wc;++i) { decode_write(w[i],entries); ends.push_back(entries.size()); }
    batchLock = std::unique_lock<std::shared_mutex>(tracker().mu);
    size_t begin=0;
    for (uint32_t i=0;i<wc;++i) {
      if (ends[i]>begin) merge(w[i].dstSet,std::span<const DescEntry>(entries).subspan(begin,ends[i]-begin));
      begin=ends[i];
    }
    batchLock.unlock();
  } else for (uint32_t i = 0; i < wc; ++i) track_set_write(w[i]);
  omm::sampler_descriptor_ranges(device_of(device),wc,w,cc,c);
  if (cc) {
    std::unique_lock<std::shared_mutex> lock(tracker().mu);
    for (uint32_t i = 0; i < cc; ++i) {
      auto src = tracker().sets.find(c[i].srcSet);
      if (src == tracker().sets.end()) continue;
      std::vector<DescEntry> moved;
      for (uint32_t k = 0; k < c[i].descriptorCount; ++k) {
        auto e = src->second.find(desc_key(c[i].srcBinding, c[i].srcArrayElement + k));
        if (e == src->second.end()) continue;
        DescEntry d = e->second;
        d.binding = c[i].dstBinding;
        d.element = c[i].dstArrayElement + k;
        moved.push_back(d);
      }
      merge(c[i].dstSet, moved);
    }
  }
}

static VKAPI_ATTR VkResult VKAPI_CALL CreateDescriptorUpdateTemplate(VkDevice device,
                                                                     const VkDescriptorUpdateTemplateCreateInfo* ci,
                                                                     const VkAllocationCallbacks* alloc,
                                                                     VkDescriptorUpdateTemplate* out) {
  VkResult r = device_of(device)->vk.CreateDescriptorUpdateTemplate(device, ci, alloc, out);
  if (r == VK_SUCCESS) {
    std::unique_lock<std::shared_mutex> lock(tracker().mu);
    tracker().templates[*out].assign(ci->pDescriptorUpdateEntries,
                                     ci->pDescriptorUpdateEntries + ci->descriptorUpdateEntryCount);
  }
  return r;
}

static VKAPI_ATTR void VKAPI_CALL DestroyDescriptorUpdateTemplate(VkDevice device, VkDescriptorUpdateTemplate t,
                                                                  const VkAllocationCallbacks* a) {
  {
    std::unique_lock<std::shared_mutex> lock(tracker().mu);   // before the destroy: see DestroyImage
    tracker().templates.erase(t);
  }
  device_of(device)->vk.DestroyDescriptorUpdateTemplate(device, t, a);
}

static VKAPI_ATTR void VKAPI_CALL UpdateDescriptorSetWithTemplate(VkDevice device, VkDescriptorSet set,
                                                                  VkDescriptorUpdateTemplate tpl, const void* data) {
  device_of(device)->vk.UpdateDescriptorSetWithTemplate(device, set, tpl, data);
  diag(DIAG_DESC_WRITES);
  track_set_template(set, tpl, data);
}

// Swapchain images are not created through vkCreateImage; register them here.
static std::mutex g_sc_mu;
struct SwapchainRec {
  VkSwapchainCreateInfoKHR ci{};
  std::vector<VkImage> images;   // recorded by GetSwapchainImagesKHR, not by CreateImage
};
static std::unordered_map<VkSwapchainKHR, SwapchainRec> g_swapchains;

static VKAPI_ATTR VkResult VKAPI_CALL CreateSwapchainKHR(VkDevice device, const VkSwapchainCreateInfoKHR* ci,
                                                         const VkAllocationCallbacks* alloc, VkSwapchainKHR* out) {
  // force_present_mode: -1 leaves the game's choice. 0 (IMMEDIATE) decouples
  // test runs from the display, which matters when it is asleep.
  VkSwapchainCreateInfoKHR patched = *ci;
  headless_on_swapchain();
  int force = cfg_int("force_present_mode", -1);
  if (force >= 0) patched.presentMode = VkPresentModeKHR(force);
  ci = &patched;
  VkResult r;
  if (!sl_create_swapchain(device, ci, alloc, out, &r)) r = device_of(device)->vk.CreateSwapchainKHR(device, ci, alloc, out);
  if (r == VK_SUCCESS) {
    log("[layer] swapchain %ux%u format %d colorspace %d images>=%u present mode %d usage 0x%x", ci->imageExtent.width,
        ci->imageExtent.height, ci->imageFormat, ci->imageColorSpace, ci->minImageCount, ci->presentMode,
        ci->imageUsage);
    std::lock_guard<std::mutex> lock(g_sc_mu);
    g_swapchains[*out] = {*ci, {}};
  }
  return r;
}

static VKAPI_ATTR VkResult VKAPI_CALL GetSwapchainImagesKHR(VkDevice device, VkSwapchainKHR sc, uint32_t* count,
                                                            VkImage* images) {
  VkResult r;
  if (!sl_get_swapchain_images(device, sc, count, images, &r))
    r = device_of(device)->vk.GetSwapchainImagesKHR(device, sc, count, images);
  if (images && (r == VK_SUCCESS || r == VK_INCOMPLETE)) {
    VkSwapchainCreateInfoKHR sci{};
    {
      std::lock_guard<std::mutex> lock(g_sc_mu);
      auto it = g_swapchains.find(sc);
      if (it != g_swapchains.end()) sci = it->second.ci;
    }
    std::vector<VkImage> made;
    std::unique_lock<std::shared_mutex> lock(tracker().mu);
    for (uint32_t i = 0; i < *count; ++i) {
      auto known = tracker().images.find(images[i]);
      if (known != tracker().images.end()) {
        // Interposed swapchain images may already have passed CreateImage.
        // They still are presentation images, not ordinary offscreen targets.
        known->second.swapchain = true;
        continue;
      }
      ImageRec rec{tracker().next_image_id++, {}, true};
      rec.ci.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
      rec.ci.imageType = VK_IMAGE_TYPE_2D;
      rec.ci.format = sci.imageFormat;
      rec.ci.extent = {sci.imageExtent.width, sci.imageExtent.height, 1};
      rec.ci.mipLevels = 1;
      rec.ci.arrayLayers = sci.imageArrayLayers;
      rec.ci.samples = VK_SAMPLE_COUNT_1_BIT;
      rec.ci.usage = sci.imageUsage;
      tracker().images[images[i]] = rec;
      made.push_back(images[i]);
    }
    lock.unlock();
    std::lock_guard<std::mutex> sc_lock(g_sc_mu);
    auto it = g_swapchains.find(sc);
    if (it != g_swapchains.end()) it->second.images.insert(it->second.images.end(), made.begin(), made.end());
  }
  return r;
}

static VKAPI_ATTR void VKAPI_CALL DestroySwapchainKHR(VkDevice device, VkSwapchainKHR sc, const VkAllocationCallbacks* a) {
  // The records go before the destroy (see DestroyImage), the images' too: a swapchain created after a resize may get
  // the same VkImage handles and would keep the old size and format.
  std::vector<VkImage> images;
  {
    std::lock_guard<std::mutex> lock(g_sc_mu);
    auto it = g_swapchains.find(sc);
    if (it != g_swapchains.end()) {
      images = std::move(it->second.images);
      g_swapchains.erase(it);
    }
  }
  {
    std::unique_lock<std::shared_mutex> lock(tracker().mu);
    for (VkImage img : images) tracker().images.erase(img);
  }
  if (!sl_destroy_swapchain(device, sc, a)) device_of(device)->vk.DestroySwapchainKHR(device, sc, a);
}

// ---- host-visible memory, so uniform buffers can be read on the CPU ----

static VKAPI_ATTR VkResult VKAPI_CALL AllocateMemory(VkDevice device,const VkMemoryAllocateInfo* info,const VkAllocationCallbacks* alloc,VkDeviceMemory* memory){
  auto* dd=device_of(device);const auto result=dd->vk.AllocateMemory(device,info,alloc,memory);
  if(result==VK_SUCCESS)omm::content_memory_allocated(dd,*memory,*info);return result;
}
static VKAPI_ATTR VkResult VKAPI_CALL BindImageMemory(VkDevice device,VkImage image,VkDeviceMemory memory,VkDeviceSize offset){
  auto* dd=device_of(device);const auto result=dd->vk.BindImageMemory(device,image,memory,offset);
  if(result==VK_SUCCESS)omm::content_image_bound(dd,image,memory,true);return result;
}
static VKAPI_ATTR VkResult VKAPI_CALL BindImageMemory2(VkDevice device,uint32_t count,const VkBindImageMemoryInfo* info){
  auto* dd=device_of(device);auto fn=reinterpret_cast<PFN_vkBindImageMemory2>(dd->gdpa(device,"vkBindImageMemory2"));
  if(!fn)fn=reinterpret_cast<PFN_vkBindImageMemory2>(dd->gdpa(device,"vkBindImageMemory2KHR"));
  if(!fn)return VK_ERROR_EXTENSION_NOT_PRESENT;const auto result=fn(device,count,info);
  if(result==VK_SUCCESS)for(uint32_t i=0;i<count;++i)omm::content_image_bound(dd,info[i].image,info[i].memory,info[i].pNext==nullptr);return result;
}

static VKAPI_ATTR VkResult VKAPI_CALL BindBufferMemory(VkDevice device, VkBuffer b, VkDeviceMemory m, VkDeviceSize o) {
  VkResult r = device_of(device)->vk.BindBufferMemory(device, b, m, o);
  if (r == VK_SUCCESS) {
    std::unique_lock<std::shared_mutex> lock(tracker().mu);
    tracker().buffer_mem[b] = {m, o};
    buffer_resource_changed();
  }
  return r;
}

static VKAPI_ATTR VkResult VKAPI_CALL BindBufferMemory2(VkDevice device, uint32_t n, const VkBindBufferMemoryInfo* infos) {
  VkResult r = device_of(device)->vk.BindBufferMemory2(device, n, infos);
  if (r == VK_SUCCESS) {
    std::unique_lock<std::shared_mutex> lock(tracker().mu);
    for (uint32_t i = 0; i < n; ++i) tracker().buffer_mem[infos[i].buffer] = {infos[i].memory, infos[i].memoryOffset};
    if(n)buffer_resource_changed();
  }
  return r;
}

static VKAPI_ATTR void VKAPI_CALL DestroyBuffer(VkDevice device, VkBuffer b, const VkAllocationCallbacks* a) {
  if (!life_before_destroy((uint64_t)b, "buffer", !g_destroy_poll)) {
    pending_destroy(PendingKind::Buffer, device, uint64_t(b), a);
    return;
  }
  buffer_resource_changed();
  // Our caches keyed by the buffer go first: the handle may be reused at once.
  bvh_forget_buffer(b);
  geo_forget_buffer(b);
  {
    // Before the destroy too: a CreateBuffer + BindBufferMemory of the reused handle on another thread would
    // otherwise lose its buffer_mem record to this erase (camera, ring and constant reads of that buffer fail).
    std::unique_lock<std::shared_mutex> lock(tracker().mu);
    tracker().buffer_mem.erase(b);
  }
  device_of(device)->vk.DestroyBuffer(device, b, a);
}

static VKAPI_ATTR VkResult VKAPI_CALL MapMemory(VkDevice device, VkDeviceMemory m, VkDeviceSize o, VkDeviceSize size,
                                                VkMemoryMapFlags f, void** data) {
  VkResult r = device_of(device)->vk.MapMemory(device, m, o, size, f, data);
  if (r == VK_SUCCESS && data && *data) {
    {
    std::unique_lock<std::shared_mutex> lock(tracker().mu);
    tracker().mapped[m] = static_cast<uint8_t*>(*data) - o;
    tracker().mapped_ranges[m] = {o, size == VK_WHOLE_SIZE ? UINT64_MAX : o + size};
    buffer_resource_changed();
    }
  }
  return r;
}

static VKAPI_ATTR void VKAPI_CALL UnmapMemory(VkDevice device, VkDeviceMemory m) {
  {
    std::unique_lock<std::shared_mutex> lock(tracker().mu);
    tracker().mapped.erase(m);
    tracker().mapped_ranges.erase(m);
    buffer_resource_changed();
  }
  device_of(device)->vk.UnmapMemory(device, m);
}

static VKAPI_ATTR void VKAPI_CALL FreeMemory(VkDevice device, VkDeviceMemory m, const VkAllocationCallbacks* a) {
  // A game allocation may back any retained image or buffer. Keep it until all
  // pending object destroys have completed, rather than freeing its storage early.
  if (pending_objects()) {
    pending_destroy(PendingKind::Memory, device, uint64_t(m), a);
    return;
  }
  omm::content_memory_freed(device_of(device),m);
  {
    std::unique_lock<std::shared_mutex> lock(tracker().mu);
    tracker().mapped.erase(m);
    tracker().mapped_ranges.erase(m);
    buffer_resource_changed();
  }
  device_of(device)->vk.FreeMemory(device, m, a);
}

void life_defer_tick(bool flush_all) {
  std::vector<PendingDestroy> pending;
  {
    std::lock_guard<std::mutex> lock(g_pending_mu);
    const size_t count = resource_retirement::batch_size(g_pending_destroy.size());
    pending.reserve(count);
    for (size_t i = 0; i < count; ++i) {
      pending.push_back(g_pending_destroy.front());
      g_pending_destroy.pop_front();
      if (pending.back().kind != PendingKind::Memory) {
        ++g_pending_active;
        --g_pending_objects;
      }
    }
  }
  // Poll at most 128 entries once per tick. A timeout retains ownership; no retry
  // loop and no additional blocking wait is introduced in the present path.
  const bool old_poll = g_destroy_poll;
  g_destroy_poll = true;
  for (const auto& x : pending) {
    if (x.kind == PendingKind::Memory) continue;
    const auto* alloc = x.custom_alloc ? &x.alloc : nullptr;
    switch (x.kind) {
      case PendingKind::Image: DestroyImage(x.device, VkImage(x.handle), alloc); break;
      case PendingKind::View: DestroyImageView(x.device, VkImageView(x.handle), alloc); break;
      case PendingKind::Buffer: DestroyBuffer(x.device, VkBuffer(x.handle), alloc); break;
      default: break;
    }
    std::lock_guard<std::mutex> lock(g_pending_mu);
    --g_pending_active;
  }
  for (const auto& x : pending) {
    if (x.kind != PendingKind::Memory) continue;
    const auto* alloc = x.custom_alloc ? &x.alloc : nullptr;
    if (pending_objects()) pending_destroy(x.kind, x.device, x.handle, alloc);
    else FreeMemory(x.device, VkDeviceMemory(x.handle), alloc);
  }
  g_destroy_poll = old_poll;
  if (flush_all && pending_objects())
    log("[life] incomplete object destruction retained until device teardown");
}

void register_tracker_hooks(HookMap& m) {
  auto add = [&](const char* name, PFN_vkVoidFunction fn) {
    m[std::string("vk") + name] = fn;
    m[std::string("vk") + name + "KHR"] = fn;
  };
#define HOOK(n) add(#n, reinterpret_cast<PFN_vkVoidFunction>(&n))
  HOOK(CreateShaderModule);
  HOOK(DestroyShaderModule);
  HOOK(CreateGraphicsPipelines);
  HOOK(CreateComputePipelines);
  HOOK(DestroyPipeline);
  HOOK(CreateImage);
  HOOK(DestroyImage);
  HOOK(CreateImageView);
  HOOK(DestroyImageView);
  HOOK(CreateFramebuffer);
  HOOK(DestroyFramebuffer);
  HOOK(CreateRenderPass);
  HOOK(CreateRenderPass2);
  HOOK(DestroyRenderPass);
  HOOK(UpdateDescriptorSets);
  HOOK(CreateDescriptorSetLayout);
  HOOK(DestroyDescriptorSetLayout);
  HOOK(CreateSampler);
  HOOK(DestroySampler);
  HOOK(AllocateDescriptorSets);
  HOOK(FreeDescriptorSets);
  HOOK(ResetDescriptorPool);
  HOOK(DestroyDescriptorPool);
  HOOK(CreateDescriptorUpdateTemplate);
  HOOK(DestroyDescriptorUpdateTemplate);
  HOOK(UpdateDescriptorSetWithTemplate);
  m["vkCreateSwapchainKHR"] = reinterpret_cast<PFN_vkVoidFunction>(&CreateSwapchainKHR);
  m["vkGetSwapchainImagesKHR"] = reinterpret_cast<PFN_vkVoidFunction>(&GetSwapchainImagesKHR);
  m["vkDestroySwapchainKHR"] = reinterpret_cast<PFN_vkVoidFunction>(&DestroySwapchainKHR);
  HOOK(BindBufferMemory);
  HOOK(AllocateMemory);
  HOOK(BindImageMemory);
  HOOK(BindImageMemory2);
  HOOK(BindBufferMemory2);
  HOOK(DestroyBuffer);
  HOOK(MapMemory);
  HOOK(UnmapMemory);
  HOOK(FreeMemory);
#undef HOOK
}

}  // namespace bg3
