#include "host.h"
#include "checked_file.h"

#include "../common/settings.h"
#include "../common/experimental_ab.h"
#include "../common/hotkeys.h"
#include "../common/log_rotate.h"
#include "../common/path_encoding.h"

#include <atomic>
#include <cctype>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <memory>
#include <share.h>

namespace bg3 {

// The folder of this DLL: wide as Windows has it, and as every path of the layer uses it (common/path_encoding.h).
struct ModuleDir {
  std::wstring wide;
  paths::Path usable;
};
static const ModuleDir& module_dir() {
  static const ModuleDir dir = [] {
    HMODULE mod = nullptr;
    GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                       reinterpret_cast<LPCSTR>(&module_dir), &mod);
    ModuleDir d;
    d.wide = paths::module_file(mod);
    d.wide.resize((std::min)(d.wide.size(), d.wide.find_last_of(L"\\/")));
    d.usable = paths::usable(d.wide, 64);   // room for "\\data\\assetdb\\hair_grooms\\<file>" and the like
    return d;
  }();
  return dir;
}

const std::string& bin_dir() { return module_dir().usable.path; }

const std::string& root_dir() {
  static const std::string dir = [] {
    const std::string& b = bin_dir();
    return b.substr(0, b.find_last_of("\\/"));
  }();
  return dir;
}

const std::string& run_tag() {
  static const std::string tag = [] {
    char buf[64] = {};
    DWORD n = GetEnvironmentVariableA("BG3RTX_RUN_TAG", buf, sizeof buf);
    std::string t;
    if (n && n < sizeof buf)
      for (const char* c = buf; *c && t.size() < 24; ++c)
        if (isalnum(static_cast<unsigned char>(*c)) || *c == '_' || *c == '-') t += *c;
    return t;
  }();
  return tag;
}

std::string tagged(const std::string& base, const std::string& ext) {
  return run_tag().empty() ? base + ext : base + "." + run_tag() + ext;
}

std::string capture_stamp() { return run_tag().empty() ? now_stamp() : now_stamp() + "-" + run_tag(); }

std::string now_stamp() {
  std::time_t t = std::time(nullptr);
  std::tm tm{};
  localtime_s(&tm, &t);
  char buf[32];
  std::strftime(buf, sizeof buf, "%Y%m%d-%H%M%S", &tm);
  return buf;
}

uint64_t file_mtime(const std::string& path) {
  WIN32_FILE_ATTRIBUTE_DATA fad;
  if (!GetFileAttributesExA(path.c_str(), GetFileExInfoStandard, &fad)) return 0;
  return (uint64_t(fad.ftLastWriteTime.dwHighDateTime) << 32) | fad.ftLastWriteTime.dwLowDateTime;
}

void make_dirs(const std::string& path) {
  for (size_t i = 3; i <= path.size(); ++i)
    if (i == path.size() || path[i] == '\\' || path[i] == '/')
      CreateDirectoryA(path.substr(0, i).c_str(), nullptr);
}

bool write_file(const std::string& path, const void* data, size_t size) {
  FILE* f = nullptr;
  if (fopen_s(&f, path.c_str(), "wb") != 0 || !f) return false;
  return write_and_close(f, data, size);
}

uint64_t hash64(const void* data, size_t size) {
  uint64_t h = 1469598103934665603ull;
  auto p = static_cast<const uint8_t*>(data);
  for (size_t i = 0; i < size; ++i) h = (h ^ p[i]) * 1099511628211ull;
  return h;
}

// ---- log ----

static std::mutex g_log_mu;

void log(const char* fmt, ...) {
  char msg[2048];
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(msg, sizeof msg, fmt, ap);
  va_end(ap);

  SYSTEMTIME st;
  GetLocalTime(&st);
  char line[2100];
  snprintf(line, sizeof line, "%02d:%02d:%02d.%03d  %s\n", st.wHour, st.wMinute, st.wSecond, st.wMilliseconds, msg);

  std::lock_guard<std::mutex> lock(g_log_mu);
  // Size cap (common/log_rotate.h): the previous session's file, then each full one, becomes
  // bg3rtx.prev.log; at most two files.
  static logrot::Writer w = [] {
    logrot::Writer v;
    v.path = tagged(root_dir() + "\\bg3rtx", ".log");
    v.open = [](const char* p) {   // readable while running
      const ModuleDir& d = module_dir();
      // Without a usable path the log still opens beside the DLL's real folder: it is where the player looks.
      FILE* f = d.usable.lossless ? _fsopen(p, "w", _SH_DENYNO)
                                  : _wfsopen((d.wide.substr(0, d.wide.find_last_of(L"\\/")) + L"\\" +
                                              paths::wide(tagged("bg3rtx", ".log"))).c_str(), L"w", _SH_DENYNO);
      if (f && !d.usable.error.empty()) fprintf(f, "%s\n", d.usable.error.c_str());
      return f;
    };
    return v;
  }();
  w.write(paths::log_text(line).c_str());   // UTF-8, also for a line with an ANSI path
  OutputDebugStringA(line);
}

// ---- config: layered ini files (key=value lines, '#' comments) ----
// The layers, in order (common/settings.h):
//   1. bg3rtx.ini         developer / shipped defaults
//   2. bg3rtx_user.ini    written by the launcher; %BG3RTX_USER_INI% replaces the
//                         path, BG3RTX_USER_INI=none skips it (test runs)
//   3. %BG3RTX_INI%       per-run overrides (scripts/auto-run.ps1)
// A layer with preset=<id> expands that preset first; its own keys override it.
// Every layer is re-read when its mtime changes.

static std::mutex g_cfg_mu;
static std::mutex g_cfg_poll_mu;
static std::unordered_map<std::string, std::string> g_cfg;
// Cached at reload: validating developer fallback literals must not take a
// second lock or format strings for every release settings lookup.
static std::atomic<bool> g_cfg_literal_checks{false};
static std::atomic<bool> g_cfg_hot_ready{false};

struct CfgFile {
  std::string path;
  uint64_t mtime = ~0ull;   // matches no real mtime: read on the first poll
  settings::Map keys;
};
static CfgFile g_cfg_files[3];

static std::string read_text(const std::string& path) {
  std::string text;
  FILE* f = _fsopen(path.c_str(), "rb", _SH_DENYNO);
  if (!f) return text;
  char buf[4096];
  size_t n;
  while ((n = fread(buf, 1, sizeof buf, f)) > 0) text.append(buf, n);
  fclose(f);
  return text;
}

static std::string base_name(const std::string& path) {
  size_t s = path.find_last_of("\\/");
  return s == std::string::npos ? path : path.substr(s + 1);
}

static void cfg_log_effective(const settings::Map& raw, bool derived) {
  std::string files;
  for (CfgFile& f : g_cfg_files) {
    if (f.path.empty() || !f.mtime || f.mtime == ~0ull) continue;
    auto p = f.keys.find("preset");
    files += (files.empty() ? "" : " + ") + base_name(f.path) + " (" + std::to_string(f.keys.size()) + " keys" +
             (p != f.keys.end() ? ", preset=" + p->second : std::string()) + ")";
  }
  log("[cfg] settings read: %s -> %zu keys", files.c_str(), raw.size());

  // The user-facing settings as they took effect (docs/USER_SETTINGS.md).
  std::vector<int> values = settings::knob_values(raw);
  int preset = settings::matching_preset(values);
  std::string knobs;
  for (int i = 0; i < settings::kKnobCount; ++i) {
    const settings::Knob& k = settings::kKnobs[i];
    std::string v = values[i] < 0                        ? std::string("custom")
                    : k.kind == settings::Kind::Choice ? std::string(k.choices[values[i]].id)
                                                         : std::to_string(values[i]);
    knobs += std::string(i ? " " : "") + k.id + "=" + v;
  }
  log("[cfg] knobs: %s (%s)", knobs.c_str(),
      preset >= 0 ? (std::string("preset ") + settings::kPresetId[preset]).c_str() : "custom");
  std::string keys;
  std::lock_guard<std::mutex> lock(g_cfg_mu);
  for (const settings::Knob& k : settings::kKnobs)
    for (const std::string& key : settings::knob_keys(k)) {
      auto it = g_cfg.find(key);
      keys += " " + key + "=" + (it == g_cfg.end() ? std::string("(default)") : it->second);
    }
  auto rb = g_cfg.find("rt_rebuild_frames");
  if (rb != g_cfg.end()) keys += " rt_rebuild_frames=" + rb->second;
  log("[cfg] keys:%s%s", keys.c_str(), derived ? " (rt_build from auto)" : "");
}

// A/B hotkeys (ab_hotkey=1): configurable master RT and DLSS 5 shortcuts;
// Ctrl+Shift+F10 flips the last saved Experimental GUI choice, if eligible.
// The master override leaves DLSS and frame generation untouched.
static std::atomic<bool> g_ab_off{false};
static std::atomic<int> g_nr_bypass{-1}; // -1: use the file value; 0/1: live override
static bool g_nr_startup=false;
static hotkeys::Key g_shortcuts[hotkeys::kCount]={hotkeys::parse(hotkeys::defaults[0]),hotkeys::parse(hotkeys::defaults[1]),
                                                  hotkeys::parse(hotkeys::defaults[2])};
// RTX Hair live switch (rt_hair, common/hair_live.h): the hotkey's override of the file value (-1: the file's), and
// whether the effective value is 0. While it is, every key the RTX Hair On choice writes reads 0 (cards only).
static std::atomic<int> g_hair_override{-1};
static std::atomic<bool> g_hair_off{false};
// g_cfg_mu held: rt_hair as the files set it.
static bool hair_file_on() { return settings::map_int(g_cfg, "rt_hair", 1) != 0; }
static bool hair_gated(const char* key) {
  static const std::vector<std::string> keys = [] {
    std::vector<std::string> r;
    if (const settings::Knob* k = settings::find_knob("exp_hair_groom_primary"))
      for (const settings::Choice& c : k->choices)
        if (c.id && std::strcmp(c.id, "on") == 0)
          for (const settings::KV& kv : c.kv)
            if (kv.key) r.push_back(kv.key);
    return r;
  }();
  for (const std::string& k : keys)
    if (k == key) return true;
  return false;
}
// rt is a startup capability, not a live dispatch gate. Water has a separate forward-pass
// route; geometry also gates its native shader/Fresnel replacement. Groom gates primary
// strand swaps even when their startup capability remains enabled.
static const char* const kAbOffKeys[] = {"rt", "gi", "rt_reflections", "rt_shadows",
                                         "rt_local_shadows", "rt_emissive", "sharc",
                                         "rt_water_geometry", "rt_water_reflections", "rt_hair_groom"};

static bool ab_overridden(const char* key) {
  if (!g_ab_off.load(std::memory_order_relaxed)) return false;
  for (const char* k : kAbOffKeys)
    if (std::strcmp(k, key) == 0) return true;
  return false;
}

// GetAsyncKeyState reads the keyboard of the whole desktop: a shortcut counts only while a window of the game has the
// focus. The layer's own import is never patched by background.cpp, so the answer is the real one.
static bool game_has_focus() {
  DWORD pid = 0;
  GetWindowThreadProcessId(GetForegroundWindow(), &pid);
  return pid == GetCurrentProcessId();
}

static bool ab_poll_hotkey() {
  // Different Vulkan queues may present concurrently. Consume each key edge and
  // update its timing state as one operation, independently of the config lock.
  static std::mutex poll_mu;
  std::lock_guard<std::mutex> poll_lock(poll_mu);
  bool changed=false;
  static bool was_master_down = false, was_target_down = false, was_nr_down = false;
  // The toggle's cost: the longest gap between presents in the 3 s after it (a shader fetched
  // or compiled on the render thread, a pipeline created) is logged once.
  static LARGE_INTEGER freq{}, last{}, since{};
  static double longest_ms = 0;
  static unsigned presents = 0;
  LARGE_INTEGER now;
  QueryPerformanceCounter(&now);
  if (!freq.QuadPart) QueryPerformanceFrequency(&freq);
  if (since.QuadPart) {
    longest_ms = (std::max)(longest_ms, double(now.QuadPart - last.QuadPart) * 1000.0 / double(freq.QuadPart));
    ++presents;
    const double ms = double(now.QuadPart - since.QuadPart) * 1000.0 / double(freq.QuadPart);
    if (ms >= 3000.0) {
      log("[ab] toggle cost: longest gap between presents %.1f ms in the %u presents of the %.0f ms after it", longest_ms,
          presents, ms);
      since.QuadPart = 0;
    }
  }
  last = now;
  // Latency: from the toggle to the present of the first frame recorded entirely after it (this poll runs at
  // a present, so frame F+1 may have started recording before it; F+2 cannot). A shader fetched or compiled
  // for the new state on the render thread delays that present, so it is included.
  static uint64_t toggle_frame = 0;
  static LARGE_INTEGER toggle_t{};
  static bool latency_pending = false;
  if (latency_pending && frame_index() >= toggle_frame + 2) {
    latency_pending = false;
    log("[ab] toggle latency: %.1f ms from the toggle (frame %llu) to the present of frame %llu, the first recorded "
        "entirely after the A/B change (global ray tracing %s)", double(now.QuadPart - toggle_t.QuadPart) * 1000.0 / double(freq.QuadPart),
        (unsigned long long)toggle_frame, (unsigned long long)frame_index(), g_ab_off.load() ? "OFF" : "ON");
  }
  const bool focused = game_has_focus();
  const bool modifiers = focused && (GetAsyncKeyState(VK_CONTROL) & 0x8000) && (GetAsyncKeyState(VK_SHIFT) & 0x8000);
  hotkeys::Key bindings[hotkeys::kCount]; bool nr_started, hair_file;
  { std::lock_guard<std::mutex> lock(g_cfg_mu); for(int i=0;i<hotkeys::kCount;++i)bindings[i]=g_shortcuts[i]; nr_started=g_nr_startup; hair_file=hair_file_on(); }
  const unsigned mods=((GetAsyncKeyState(VK_CONTROL)&0x8000)?1:0)|((GetAsyncKeyState(VK_SHIFT)&0x8000)?2:0)|((GetAsyncKeyState(VK_MENU)&0x8000)?4:0);
  auto down=[&](hotkeys::Key k){return focused && k.valid && k.key && mods==k.mods && (GetAsyncKeyState(k.key)&0x8000);};
  const bool master_down = down(bindings[0]);
  const bool nr_down=down(bindings[1]);
  if(nr_down && !was_nr_down && nr_started && cfg_int("ab_hotkey",1)) {
    const bool bypass=cfg_int("dlss5_nr_bypass",0)==0;
    g_nr_bypass.store(bypass?1:0);
    changed=true;
    log("[dlss5] hotkey: NR %s",bypass?"off":"on");
  }
  was_nr_down=nr_down;
  // hotkey_rtx_hair: flips the live key rt_hair in memory (a later change of rt_hair in the files wins again).
  static bool was_hair_down = false;
  const bool hair_down = down(bindings[2]);
  if(hair_down && !was_hair_down && cfg_int("ab_hotkey",1)) {
    const int o=g_hair_override.load();
    const bool on=!(o>=0?o!=0:hair_file);
    g_hair_override.store(on?1:0);
    g_hair_off.store(!on);
    changed=true;
    log("[hair] hotkey %s: RTX Hair %s (rt_hair=%d live; strands, strand lighting and capture %s)",
        hotkeys::format(bindings[2]).c_str(), on?"ON":"OFF", on?1:0, on?"follow the RTX Hair setting":"off, cards only");
  }
  was_hair_down=hair_down;
  const bool target_down = modifiers && (GetAsyncKeyState(VK_F10) & 0x8000);
  // ab_off (ini, default 0): the same toggle from the settings, for the queue (it cannot press the hotkey): a
  // change of the key toggles A/B to its value.
  static int ab_cfg = -1;
  const int ab_now = cfg_int("ab_off", 0) != 0 ? 1 : 0;
  const bool cfg_edge = ab_cfg >= 0 && ab_now != ab_cfg && (ab_now != 0) != g_ab_off.load();
  ab_cfg = ab_now;
  const auto action = experimental_ab::hotkey_action(master_down && !was_master_down,
                                                     target_down && !was_target_down, cfg_int("ab_hotkey", 1) != 0);
  was_master_down = master_down;
  was_target_down = target_down;
  if (action != experimental_ab::HotkeyAction::None || cfg_edge) {
    if (!cfg_edge && action == experimental_ab::HotkeyAction::Experimental) {
      std::string indicator;
      {
        std::lock_guard<std::mutex> lock(g_cfg_mu);
        if (!experimental_ab::flip(g_cfg, indicator)) return changed;
      }
      // There is no in-game text/notification renderer. Keep the requested line in the log.
      log("%s", indicator.c_str());
    } else {
      bool off = !g_ab_off.load();
      g_ab_off.store(off);
      log("[ab] %s: ray tracing %s (the game's own image %s)", cfg_edge ? "ab_off" : hotkeys::format(bindings[0]).c_str(), off ? "OFF" : "ON",
          off ? "shown" : "replaced again");
      log("A/B: ab_off=%d",off ? 1 : 0);
    }
    changed=true;
    since = now;
    longest_ms = 0;
    presents = 0;
    toggle_frame = frame_index();
    toggle_t = now;
    latency_pending = true;
  }
  return changed;
}

static bool cfg_read_files();
static void cfg_hot_refresh();

void cfg_poll() {
  // Serialize mutation and publication as one operation. Event-only refresh
  // must not leave a mixed cache when different queues present concurrently.
  std::lock_guard<std::mutex> poll_lock(g_cfg_poll_mu);
  const bool hotkey_changed=ab_poll_hotkey();
  const bool files_changed=cfg_read_files();
  if (hotkey_changed || files_changed || !g_cfg_hot_ready.load(std::memory_order_acquire)) cfg_hot_refresh();
}

static bool cfg_read_files() {
  static const std::string user_env = paths::env_path("BG3RTX_USER_INI", 1, log);
  static const std::string run_env = paths::env_path("BG3RTX_INI", 1, log);
  std::string user = user_env;
  if (user.empty()) user = root_dir() + "\\bg3rtx_user.ini";
  else if (settings::lower(user) == "none" || user == "0") user.clear();
  const std::string paths[3] = {root_dir() + "\\bg3rtx.ini", user, run_env};

  bool changed = false;
  for (int i = 0; i < 3; ++i) {
    CfgFile& f = g_cfg_files[i];
    uint64_t mt = paths[i].empty() ? 0 : file_mtime(paths[i]);
    if (paths[i] == f.path && mt == f.mtime) continue;
    settings::Map keys = mt ? settings::parse_ini(read_text(paths[i])) : settings::Map();
    if (keys.empty() && mt) {
      // Caught mid-write (an editor or script truncates before writing): keep
      // this layer's previous keys and read it again on the next poll.
      f.mtime = ~0ull;
      continue;
    }
    f.path = paths[i];
    f.mtime = mt;
    f.keys.swap(keys);
    changed = true;
  }
  if (!changed) return false;

  // Layer 0: the defaults of common/settings.h, so a key no file sets has its table value
  // (and rt_build=auto resolves) exactly as if bg3rtx.ini had it.
  settings::Map raw = settings::code_defaults();
  std::vector<std::string> notes;
  for (CfgFile& f : g_cfg_files) {
    std::string n = settings::apply_layer(raw, f.keys);
    if (!n.empty()) notes.push_back(base_name(f.path) + ": " + n);
  }
  settings::Map next = raw;
  bool derived = settings::resolve_derived(next);
  static const settings::Map startup = next;
  settings::retain_startup_tilesets(next,startup);
  // Player diagnostics changes apply only on the next game start. Developer
  // statistics keys remain live so a queue session can toggle its windows.
  next["detailed_logging"] = startup.at("detailed_logging");
  settings::enforce_release_policy(next); // Apply quiet-mode pins to the actual startup-latched state.
  {
    std::lock_guard<std::mutex> lock(g_cfg_mu);
    g_nr_startup = settings::map_int(startup,"dlss5_nr",0)!=0;
    auto rt=settings::lookup(next,"hotkey_rt_toggle"), nr=settings::lookup(next,"hotkey_dlss5"), hair=settings::lookup(next,"hotkey_rtx_hair");
    auto error=hotkeys::validate(rt,nr,hair);
    if(!error.empty()){log("[cfg] keyboard shortcuts disabled: %s",error.c_str());rt=nr=hair="None";}
    g_shortcuts[0]=hotkeys::parse(rt);g_shortcuts[1]=hotkeys::parse(nr);g_shortcuts[2]=hotkeys::parse(hair);
    // rt_hair: a change of it, or of the RTX Hair setting, in the files ends the hotkey's override (as dlss5_nr_bypass
    // does), so saving RTX Hair in the launcher always applies what was saved.
    const int hair_now=settings::map_int(next,"rt_hair",1);
    std::string hair_sig=std::to_string(hair_now);
    if(const settings::Knob* k=settings::find_knob("exp_hair_groom_primary"))
      for(const settings::Choice& c:k->choices)if(c.id&&std::strcmp(c.id,"on")==0)
        for(const settings::KV& kv:c.kv)if(kv.key)hair_sig+=" "+settings::lookup(next,kv.key);
    static std::string last_hair_sig=hair_sig;
    if(hair_sig!=last_hair_sig&&g_hair_override.exchange(-1)>=0)log("[hair] settings changed: the RTX Hair hotkey override ends (rt_hair=%d)",hair_now);
    else if(hair_sig.substr(0,1)!=last_hair_sig.substr(0,1))log("[hair] rt_hair=%d from the settings: RTX Hair %s",hair_now,hair_now?"ON":"OFF");
    last_hair_sig=hair_sig;
    {const int o=g_hair_override.load();g_hair_off.store(o>=0?o==0:hair_now==0);}
    static int last_bypass=settings::map_int(next,"dlss5_nr_bypass",0);
    const int bypass=settings::map_int(next,"dlss5_nr_bypass",0);
    if(bypass!=last_bypass)g_nr_bypass.store(-1);
    last_bypass=bypass;
    g_cfg_literal_checks.store(settings::dev_mode(settings::lookup(next,"dev")),std::memory_order_relaxed);
    g_cfg.swap(next);
  }
  for (const std::string& n : notes) log("[cfg] WARNING %s", n.c_str());
  cfg_log_effective(raw, derived);
  static const bool logged_detailed = [] {
    log("[cfg] detailed logging: %d", int(logging::stats_enabled(cfg_int)));
    return true;
  }();
  (void)logged_detailed;
  return true;
}

// The defaults of common/settings.h (settings::code_default) by key, parsed once.
struct CfgDefault {
  const char* text;
  int i;          // std::atoi(text): what cfg_int returns
  float f;        // float(std::atof(text)): what cfg_float returns
  bool numeric;   // text is a number (not "auto")
};

static const std::unordered_map<std::string, CfgDefault>& cfg_defaults() {
  static const std::unordered_map<std::string, CfgDefault> m = [] {
    std::unordered_map<std::string, CfgDefault> r;
    for (auto& kv : settings::code_defaults()) {
      const char* t = settings::code_default(kv.first);   // static storage, unlike kv.second
      char* end = nullptr;
      std::strtod(t, &end);
      r[kv.first] = {t, std::atoi(t), float(std::atof(t)), end != t && *end == 0};
    }
    return r;
  }();
  return m;
}

// A call site's fallback literal that disagrees with settings.h is stale: it is never used
// for a key the table has, so it only misleads the reader. Logged once per key and literal.
static void cfg_check_literal(const char* key, const CfgDefault& d, const std::string& lit) {
  static std::mutex mu;
  static std::unordered_map<std::string, std::vector<std::string>> logged;
  {
    std::lock_guard<std::mutex> lock(mu);
    auto& seen = logged[key];
    if (std::find(seen.begin(), seen.end(), lit) != seen.end()) return;
    seen.push_back(lit);
  }
  log("[cfg] code default for %s (%s) differs from settings.h (%s)", key, lit.c_str(), d.text);
}

// The merged value of `key`, else its settings.h default (before the first cfg_poll, or a
// key no layer has), else false (a key in no table: the caller's literal applies).
static bool cfg_raw(const char* key, std::string& out, const CfgDefault** def) {
  if (std::strcmp(key,"dlss5_nr_bypass")==0) {
    const int bypass=g_nr_bypass.load();
    if(bypass>=0){*def=nullptr;out=bypass?"1":"0";return true;}
  }
  if (ab_overridden(key)) {   // the A/B hotkey: every ray-traced effect off
    *def = nullptr;
    out = "0";
    return true;
  }
  if (std::strcmp(key, "rt_hair") == 0) {   // hotkey_rtx_hair's live override
    const int o = g_hair_override.load(std::memory_order_relaxed);
    if (o >= 0) { *def = nullptr; out = o ? "1" : "0"; return true; }
  }
  if (g_hair_off.load(std::memory_order_relaxed) && hair_gated(key)) {   // rt_hair 0: the RTX Hair bundle reads 0
    *def = nullptr;
    out = "0";
    return true;
  }
  const auto& defs = cfg_defaults();
  auto d = defs.find(key);
  *def = d == defs.end() ? nullptr : &d->second;
  {
    std::lock_guard<std::mutex> lock(g_cfg_mu);
    auto it = g_cfg.find(d == defs.end() ? std::string(key) : d->first);
    if (it != g_cfg.end()) {
      out = it->second;
      return true;
    }
  }
  if (!*def) return false;
  out = (*def)->text;
  return true;
}

int cfg_int(const char* key, int fallback) {
  std::string v;
  const CfgDefault* d = nullptr;
  bool have = cfg_raw(key, v, &d);
  if (g_cfg_literal_checks.load(std::memory_order_relaxed) && d && d->numeric && d->i != fallback)
    cfg_check_literal(key, *d, std::to_string(fallback));
  const int value = have ? std::atoi(v.c_str()) : fallback;
  return value;
}

float cfg_float(const char* key, float fallback) {
  std::string v;
  const CfgDefault* d = nullptr;
  bool have = cfg_raw(key, v, &d);
  if (g_cfg_literal_checks.load(std::memory_order_relaxed) && d && d->numeric && d->f != fallback) {
    char lit[32];
    snprintf(lit, sizeof lit, "%g", double(fallback));
    cfg_check_literal(key, *d, lit);
  }
  return have ? float(std::atof(v.c_str())) : fallback;
}

// The hot keys of host.h's CfgHot, in its order, with the fallback literal of their call sites.
struct CfgHotKey { const char* key; int fallback; };
static const CfgHotKey kCfgHot[] = {
  {"geo_indirect_mb", 8}, {"rt_strips", 1}, {"rt_alpha_capture", 1},
  {"rt_native_tileset", 0}, {"rt_stats", 0}, {"rt_em_overlap_check", 0}, {"rt_cascade_casters", 0},
  {"geo_capture", 0}, {"pan_capture", 0}, {"fg_input_copy", 0},
  {"pan_inputs", 0}, {"rt_event_flush", 1}, {"sl_log_barriers", 0}, {"rt_build", 1},
  {"rt_bvh_split", 1}, {"rt_omm", 0}, {"rt_hit_material", 0}, {"rt_native_hair", 0},
  {"rt_native_scalp", 0}, {"rt_mesh_audit_frames", 600}, {"rt_mesh_audits", 2}, {"rt_emissive", 0},
  {"rt_em_backdrop", 0}, {"rt_em_decal", 1}, {"rt_cascade_index", 1},
  {"rt_alpha_cut", 1}, {"rt_alpha_stochastic", 1}, {"rt_alpha_unknown", 1}, {"rt_alpha_test", 1},
  {"rt_water_geometry", 0}, {"rt_water_compose", 0}, {"rt_hit_material_instanced", 0},
  {"rt_water_shadows", 0}, {"rt_water_ls_shadows", 0}, {"rt_water_refraction", 0}, {"rt_hit_material_recycle", 1},
  {"rt_hit_material_capture_unlocked", 1}, {"rt_hit_material_lean_hooks", 1},
  {"perf_hitmat_lists", 0},
  {"perf_hook_state", 0},
  {"rt_hair_groom", 0},
  {"rt_hair_groom_primary", 0},
  {"cpu_opt1", 1},
  {"cpu_opt2", 1},
  {"cpu_opt3", 1},
  {"rt_hair_pool_trim", 1},
  {"rt_dyn_hold", 4},
  {"rt_cascade_alpha", 2},          // per cascade caster draw (geocapture)
  {"rt_cascade_alpha_dedupe", 1},
};
static_assert(sizeof kCfgHot / sizeof kCfgHot[0] == size_t(CfgHot::Count), "kCfgHot must list every CfgHot");
static std::atomic<int> g_cfg_hot[size_t(CfgHot::Count)];

static void cfg_hot_refresh() {
  for (size_t i = 0; i < size_t(CfgHot::Count); ++i)
    g_cfg_hot[i].store(cfg_int(kCfgHot[i].key, kCfgHot[i].fallback), std::memory_order_relaxed);
  g_stats_logging_cache.store(logging::stats_enabled(cfg_int) ? 1 : 0, std::memory_order_relaxed);
  g_cfg_hot_ready.store(true, std::memory_order_release);
}


int cfg_hot(CfgHot key) {
  const size_t i = size_t(key);
  if (!g_cfg_hot_ready.load(std::memory_order_acquire)) return cfg_int(kCfgHot[i].key, kCfgHot[i].fallback);
  return g_cfg_hot[i].load(std::memory_order_relaxed);
}

// ---- memory that outlives core reloads ----

static std::mutex g_persist_mu;
static std::unordered_map<std::string, std::unique_ptr<uint8_t[]>> g_persist;
static std::unordered_map<std::string, size_t> g_persist_size;

void* persist(const char* key, size_t size) {
  std::lock_guard<std::mutex> lock(g_persist_mu);
  auto it = g_persist.find(key);
  if (it != g_persist.end()) {
    if (g_persist_size[key] >= size) return it->second.get();
    log("[persist] '%s' grew from %zu to %zu bytes; contents reset", key, g_persist_size[key], size);
  }
  auto mem = std::make_unique<uint8_t[]>(size);
  memset(mem.get(), 0, size);
  void* p = mem.get();
  g_persist[key] = std::move(mem);
  g_persist_size[key] = size;
  return p;
}

}  // namespace bg3
