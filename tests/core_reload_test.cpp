// common/core_reload.h: a failed core load backs off; a changed file, the core key and a fault behave as before.
#include "../common/core_reload.h"
#include <cstdio>
using namespace bg3::core_reload;
#define CHECK(c) do { if (!(c)) { std::printf("FAIL line %d: %s\n", __LINE__, #c); return 1; } } while (0)

int main() {
  State s;
  // Startup: the load of file 10 fails (core_init). An hour of polls every 250 ms tries again about once a minute.
  s.load_failed(10, 0);
  bool running = false;
  int tries = 0;
  uint64_t first = 0;
  for (uint64_t now = 250; now <= 3600000; now += 250)
    if (s.poll(now, 10, true, running, false) == Action::Load) {
      if (!tries++) first = now;
      s.load_failed(10, now);
    }
  CHECK(first == 1000 && tries >= 60 && tries <= 70);   // before: 14400
  // A new file is loaded as soon as it has settled, whatever the delay.
  uint64_t now = 3600250;
  CHECK(s.poll(now, 11, true, running, false) == Action::None);
  CHECK(s.poll(now + 250, 11, true, running, false) == Action::None);
  CHECK(s.poll(now += 500, 11, true, running, false) == Action::Load);
  s.load_ok(11); running = true;
  CHECK(s.failures == 0 && s.poll(now + 250, 11, true, running, false) == Action::None);
  // core=0 unloads, core=1 loads the same file again.
  CHECK(s.poll(now += 250, 11, false, running, false) == Action::Unload);
  s.unloaded(); running = false;
  CHECK(s.poll(now += 250, 11, false, running, false) == Action::None);
  CHECK(s.poll(now += 250, 11, true, running, false) == Action::Load);
  s.load_ok(11); running = true;
  // A faulted core waits for the next build.
  for (int i = 0; i < 100; ++i) CHECK(s.poll(now += 250, 11, true, running, true) == Action::None);
  CHECK(s.poll(now += 250, 12, true, running, true) == Action::None);
  CHECK(s.poll(now += 500, 12, true, running, true) == Action::Load);
  s.load_failed(12, now); running = false;   // that build fails: backs off too, although the fault flag is still set
  CHECK(s.poll(now += 250, 12, true, running, true) == Action::None);
  CHECK(s.poll(now += 1000, 12, true, running, true) == Action::Load);
  // A missing file: nothing to load, the running core stays.
  s.load_ok(12);
  CHECK(s.poll(now += 250, 0, true, true, false) == Action::None);
  CHECK(s.poll(now += 500, 0, true, true, false) == Action::None);
  CHECK(s.poll(now += 250, 0, true, false, false) == Action::None);
  std::puts("core reload: passed");
  return 0;
}
