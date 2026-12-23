// When layer/hotreload.cpp loads, reloads or unloads bg3rtx_core.dll (called at a present, about four times a second).
// A core that failed to load is tried again when its file changes, or after a delay that doubles from 1 s to 60 s:
// before, every poll copied the DLL, waited for the queue and failed again.
#pragma once
#include <algorithm>
#include <cstdint>

namespace bg3::core_reload {

enum class Action { None, Load, Unload };   // Load: unload the running core first, if any

struct State {
  uint64_t loaded = 0, seen = 0, failed = 0;   // file times: of the running core, of the last poll, of the last failure
  uint64_t seen_tick = 0, retry_tick = 0;
  uint32_t failures = 0;                       // in a row, of the `failed` file

  void load_ok(uint64_t mtime) { loaded = mtime; failed = 0; failures = 0; }
  void load_failed(uint64_t mtime, uint64_t now) {
    failures = mtime == failed ? failures + 1 : 1;
    failed = mtime;
    retry_tick = now + (std::min)(uint64_t(60000), uint64_t(1000) << (std::min)(failures - 1, 6u));
  }
  void unloaded() { loaded = 0; }

  Action poll(uint64_t now, uint64_t mtime, bool want, bool running, bool faulted) {
    if (mtime != seen) {   // still being written: wait until it settles
      seen = mtime;
      seen_tick = now;
      return Action::None;
    }
    if (!want) return running ? Action::Unload : Action::None;
    if (!mtime || now - seen_tick < 400) return Action::None;
    const bool changed = mtime != loaded;
    if (running || faulted) return changed && (running || mtime != failed || now >= retry_tick) ? Action::Load : Action::None;
    return mtime != failed || now >= retry_tick ? Action::Load : Action::None;
  }
};

}  // namespace bg3::core_reload
