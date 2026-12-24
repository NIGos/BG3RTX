// Unit tests for common/settings.h: preset expansion, layering, read-back,
// the user-ini writer, GPU capability rules and the JSON schema export.
//   bin/settings_test.exe                  run all tests (exit code = failures)
//   bin/settings_test.exe --write-schema   regenerate data/settings_schema.json
#include "../common/settings.h"
#include "../common/stats_window.h"
#include "../common/experimental_ab.h"

#include <cstdio>
#include <fstream>
#include <sstream>

using namespace bg3::settings;

static int g_failed = 0, g_checks = 0;

#define CHECK(cond)                                                      \
  do {                                                                   \
    ++g_checks;                                                          \
    if (!(cond)) {                                                       \
      ++g_failed;                                                        \
      std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);        \
    }                                                                    \
  } while (0)

#define CHECK_EQ(a, b)                                                                                  \
  do {                                                                                                  \
    ++g_checks;                                                                                         \
    std::string _a = (a), _b = (b);                                                                     \
    if (_a != _b) {                                                                                     \
      ++g_failed;                                                                                       \
      std::printf("FAIL %s:%d: %s == %s ('%s' vs '%s')\n", __FILE__, __LINE__, #a, #b, _a.c_str(), _b.c_str()); \
    }                                                                                                   \
  } while (0)

static std::string read_file(const std::string& path) {
  std::ifstream f(path, std::ios::binary);
  std::stringstream s;
  s << f.rdbuf();
  return s.str();
}

static std::string get(const Map& m, const char* key) {
  auto it = m.find(key);
  return it == m.end() ? "<missing>" : it->second;
}

static void test_parse() {
  Map m = parse_ini("# comment\n a = 1 \nb=2 # trailing\r\nnoequals\n=empty key\nc=\n");
  CHECK_EQ(get(m, "a"), "1");
  CHECK_EQ(get(m, "b"), "2");
  CHECK_EQ(get(m, "c"), "");
  CHECK(m.size() == 3);
  auto quoted = parse_ini("# ignored=\"hash # value\"\npath=\"C:\\DLSS #1\\nvngx_dlssnr.dll\" # comment\r\nempty=\"\"\nplain=1 # comment\n");
  CHECK(quoted.size() == 3);
  CHECK_EQ(get(quoted, "path"), "C:\\DLSS #1\\nvngx_dlssnr.dll");
  CHECK_EQ(get(quoted, "empty"), "");
  CHECK_EQ(get(quoted, "plain"), "1");
}

static void test_preset_expansion() {
  for(int p=0;p<kPresetCount;++p) {
    Map m; for(auto& kv:expand_preset(p)) m[kv.first]=kv.second;
    if(p<kUltra) for(const char* key:{"gi_far","gi_hit_direct","gi_hit_sun","rf_hit_shade","rf_hit_gi","rt_hit_emission","rt_emissive"}) CHECK_EQ(get(m,key),"0");
  }
  Map high;
  for (auto& kv : expand_preset(kHigh)) high[kv.first] = kv.second;
  CHECK_EQ(get(high, "rr"), "1");
  CHECK_EQ(get(high, "rt_build"), "auto");
  CHECK_EQ(get(high, "rt_alpha"), "1");
  CHECK_EQ(get(high, "rt_shadows"), "1");
  CHECK_EQ(get(high, "gi_rt"), "1");
  CHECK_EQ(get(high, "gi_rr_rays"), "1");
  CHECK_EQ(get(high, "rt_local_shadows"), "1");
  CHECK_EQ(get(high, "ls_samples"), "0");
  CHECK_EQ(get(high, "rf_max_rough"), "0.6");
  CHECK_EQ(get(high, "fg"), "2");
  CHECK_EQ(get(high, "gi_strength"), "1.00");
  CHECK_EQ(get(high, "fps_cap"), "0");

  Map low;
  for (auto& kv : expand_preset(kLow)) low[kv.first] = kv.second;
  CHECK_EQ(get(low, "rr"), "0");
  CHECK_EQ(get(low, "rt_build"), "0");
  CHECK_EQ(get(low, "rt_alpha"), "0");
  CHECK_EQ(get(low, "rt_shadows"), "0");
  CHECK_EQ(get(low, "contact_shadows"), "1");
  CHECK_EQ(get(low, "gi_rt"), "0");
  CHECK_EQ(get(low, "gi_rays"), "2");
  CHECK_EQ(get(low, "gi_steps"), "12");
  CHECK_EQ(get(low, "rt_local_shadows"), "0");
  CHECK_EQ(get(low, "rt_reflections"), "0");

  Map med;
  for (auto& kv : expand_preset(kMedium)) med[kv.first] = kv.second;
  CHECK_EQ(get(med, "rt_alpha"), "0");
  CHECK_EQ(get(med, "ls_samples"), "1");
  CHECK_EQ(get(med, "rf_max_rough"), "0.4");

  Map ultra;
  for (auto& kv : expand_preset(kUltra)) ultra[kv.first] = kv.second;
  CHECK_EQ(get(ultra, "gi_rr_rays"), "2");
  CHECK_EQ(get(ultra, "ls_shadowed"), "3");   // shadow maps replaced where every caster is on screen
  CHECK_EQ(get(ultra, "rf_max_rough"), "0.8");
  CHECK_EQ(get(ultra, "fps_cap"), "58");
  CHECK_EQ(get(ultra, "fg"), "2");
  CHECK_EQ(get(ultra, "rt_rebuild_frames"), "600");

  CHECK(expand_preset(-1).empty());
  CHECK(preset_from_id(" ULTRA ") == kUltra);
  CHECK(preset_from_id("custom") == -1);
}

static void test_layering() {
  Map base = parse_ini("rr=1\nrf_max_rough=0.6\ngi_rr_rays=1\nrt_build=1\nfoo=base\nrt_shadows=1\n");
  Map user = parse_ini("preset=ultra\nrf_max_rough=0.7\nfoo=user\n");
  Map over = parse_ini("headless=1\nfg=0\n");
  Map m = merge_layers({&base, &user, &over});
  CHECK_EQ(get(m, "gi_rr_rays"), "2");      // from the user's preset
  CHECK_EQ(get(m, "rf_max_rough"), "0.7");  // user key beats the user's preset
  CHECK_EQ(get(m, "foo"), "user");          // user beats base
  CHECK_EQ(get(m, "fg"), "0");              // override file beats the preset
  CHECK_EQ(get(m, "headless"), "1");
  CHECK_EQ(get(m, "rt_build"), "1");        // auto, with consumers on
  CHECK_EQ(get(m, "preset"), "ultra");

  // A preset in a later layer overrides explicit keys of earlier layers.
  Map user2 = parse_ini("rr=1\nrf_max_rough=0.9\n");
  Map over2 = parse_ini("preset=low\n");
  Map m2 = merge_layers({&base, &user2, &over2});
  CHECK_EQ(get(m2, "rr"), "0");
  CHECK_EQ(get(m2, "rt_build"), "0");
  CHECK_EQ(get(m2, "rt_reflections"), "0");
  CHECK_EQ(get(m2, "rf_max_rough"), "0.9");   // Low's "Off" does not touch rf_max_rough

  // Unknown preset: ignored with a note; "custom" silently.
  std::vector<std::string> notes;
  Map bad = parse_ini("preset=insane\n");
  Map m3 = merge_layers({&base, &bad}, &notes);
  CHECK(notes.size() == 1);
  CHECK_EQ(get(m3, "rr"), "1");
  notes.clear();
  Map custom = parse_ini("preset=custom\n");
  merge_layers({&base, &custom}, &notes);
  CHECK(notes.empty());

  // Missing layers (nullptr / empty) change nothing.
  Map empty;
  Map m4 = merge_layers({&base, &empty, nullptr});
  CHECK_EQ(get(m4, "foo"), "base");
}

static void test_derived_rt_build() {
  Map m = parse_ini("rt_build=auto\nrt_shadows=0\ngi_rt=0\nrt_local_shadows=0\nrt_reflections=0\n");
  CHECK(resolve_derived(m));
  CHECK_EQ(get(m, "rt_build"), "0");
  m = parse_ini("rt_build=auto\nrt_reflections=1\n");
  resolve_derived(m);
  CHECK_EQ(get(m, "rt_build"), "1");
  m = parse_ini("rt_build=auto\nrt_debug=3\n");
  resolve_derived(m);
  CHECK_EQ(get(m, "rt_build"), "1");
  m = parse_ini("rt_build=1\n");
  CHECK(!resolve_derived(m));
  CHECK_EQ(get(m, "rt_build"), "1");
  // Medium with every RT effect switched off by the user: no scene build.
  Map base;
  Map user = parse_ini("preset=medium\nrt_shadows=0\ngi_rt=0\nrt_local_shadows=0\nrt_reflections=0\n");
  CHECK_EQ(get(merge_layers({&base, &user}), "rt_build"), "0");
}

static void test_read_back() {
  for (int p = 0; p < kPresetCount; ++p) {
    Map m;
    Map user = parse_ini(std::string("preset=") + kPresetId[p] + "\n");
    apply_layer(m, user);
    std::vector<int> v = knob_values(m);
    CHECK(v == preset_values(p));
    CHECK(matching_preset(v) == p);
  }
  // Hand-edited keys that match no choice read back as custom (-1).
  Map m = parse_ini("gi=1\ngi_rt=0\ngi_rays=3\n");
  CHECK(knob_value(*find_knob("gi"), m) == -1);
  // Slider read-back.
  m = parse_ini("gi_strength=0.85\nls_strength=0.85\nrf_strength=0.850\n");
  CHECK(knob_value(*find_knob("rt_intensity"), m) == 85);
  m = parse_ini("gi_strength=0.85\nls_strength=1\nrf_strength=1\n");
  CHECK(knob_value(*find_knob("rt_intensity"), m) == -1);
  m = parse_ini("fps_cap=0\n");
  CHECK(knob_value(*find_knob("fps_cap"), m) == 0);
  m = parse_ini("fps_cap=10\n");   // below the slider range
  CHECK(knob_value(*find_knob("fps_cap"), m) == -1);
}

// "High is today's bg3rtx.ini": the developer defaults must read back as High,
// so the High preset changes nothing for developers.
static void test_dev_ini_is_high() {
  std::string text = read_file(BG3RTX_SOURCE_DIR "/bg3rtx.ini");
  CHECK(!text.empty());
  Map base = parse_ini(text);
  CHECK(matching_preset(knob_values(base)) == kHigh);
  CHECK_EQ(get(base, "dev"), "1");
  CHECK_EQ(get(base, "dump_shaders"), "1");

  // The release profile appended: developer keys off, settings unchanged.
  Map rel = parse_ini(text + read_file(BG3RTX_SOURCE_DIR "/data/release.ini"));
  CHECK_EQ(get(rel, "dev"), "0");
  CHECK_EQ(get(rel, "dump_shaders"), "0");
  CHECK_EQ(get(rel, "rt_stats"), "0");
  CHECK(matching_preset(knob_values(rel)) == kHigh);

  // High over the developer ini changes no key except rt_build 1 -> auto (-> 1).
  Map user = parse_ini("preset=high\n");
  Map m = merge_layers({&base, &user});
  Map plain = merge_layers({&base});
  for (auto& kv : plain)
    if (!same_value(get(m, kv.first.c_str()), kv.second))
      CHECK_EQ(kv.first + "=" + get(m, kv.first.c_str()), kv.first + "=" + kv.second);
}

// common/settings.h is the one source of every default: kDefaults must hold exactly the keys
// and values of bg3rtx.ini, kReleaseDefaults those of data/release.ini
// (python scripts/gen_settings_defaults.py regenerates both after an ini edit).
static void check_table_equals_ini(const KV* table, size_t n, const char* file) {
  Map ini = parse_ini(read_file(std::string(BG3RTX_SOURCE_DIR "/") + file));
  CHECK(!ini.empty());
  Map tab;
  for (size_t i = 0; i < n; ++i) {
    if (tab.count(table[i].key)) CHECK_EQ(std::string(file) + ": duplicate " + table[i].key, "");
    tab[table[i].key] = table[i].value;
  }
  bool same = true;
  for (auto& kv : ini)
    if (get(tab, kv.first.c_str()) != kv.second) {
      same = false;
      CHECK_EQ(std::string(file) + " " + kv.first + "=" + get(tab, kv.first.c_str()),
               std::string(file) + " " + kv.first + "=" + kv.second);
    }
  for (auto& kv : tab)
    if (!ini.count(kv.first)) {
      same = false;
      CHECK_EQ(std::string("settings.h has ") + kv.first + ", " + file + " does not", "");
    }
  CHECK(ini.size() == tab.size());
  if (!same) std::printf("common/settings.h defaults are stale: run python scripts/gen_settings_defaults.py\n");
}

static void test_defaults_one_source() {
  check_table_equals_ini(kDefaults, sizeof kDefaults / sizeof kDefaults[0], "bg3rtx.ini");
  check_table_equals_ini(kReleaseDefaults, sizeof kReleaseDefaults / sizeof kReleaseDefaults[0], "data/release.ini");
  // Every release key is a key of bg3rtx.ini (the profile only switches developer keys off).
  for (const KV& kv : kReleaseDefaults) {
    bool found = false;
    for (const KV& d : kDefaults) found = found || std::string(d.key) == kv.key;
    CHECK(found);
  }

  // The fallback: kDefaults with the release profile on top.
  CHECK(code_default("gi_rays") && std::string(code_default("gi_rays")) == get(parse_ini(read_file(BG3RTX_SOURCE_DIR "/bg3rtx.ini")), "gi_rays"));
  CHECK_EQ(code_default("dump_shaders"), "0");
  CHECK_EQ(code_default("dev"), "0");
  CHECK(code_default("no_such_key") == nullptr);
  CHECK_EQ(lookup(Map{}, "rr"), code_default("rr"));

  // "High = the developer defaults": the High preset writes the table's value for every key
  // it sets, and the defaults alone (no ini at all) read back as High.
  for (auto& kv : expand_preset(kHigh)) {
    const char* d = code_default(kv.first);
    CHECK(d != nullptr);
    if (d && !same_value(d, kv.second)) CHECK_EQ(kv.first + "=" + d, kv.first + "=" + kv.second);
  }
  Map defaults = code_defaults();
  CHECK(matching_preset(knob_values(defaults)) == kHigh);
  Map resolved = merge_layers({&defaults});
  CHECK_EQ(get(resolved, "rt_build"), "1");   // auto with the RT effects on
  // A user preset over the defaults still expands and overrides them.
  Map user = parse_ini("preset=low\n");
  Map m = merge_layers({&defaults, &user});
  CHECK_EQ(get(m, "rt_build"), "0");
  CHECK_EQ(get(m, "gi_rays"), "2");
  CHECK(matching_preset(knob_values(m)) == kLow);
}

static void test_user_ini_writer() {
  std::vector<int> v = preset_values(kHigh);
  v[knob_index("reflections")] = 3;   // Rough
  v[knob_index("fps_cap")] = 90;
  std::string existing = "# old header\npreset=low\nrf_max_rough=0.4\nmy_tweak=5 # mine\nrt_tmax=200\n";
  std::string out = render_user_ini(existing, kHigh, v, {{"rt", "0"}});
  Map w = parse_ini(out);
  CHECK_EQ(get(w, "preset"), "high");
  CHECK_EQ(get(w, "rf_max_rough"), "0.8");
  CHECK_EQ(get(w, "rt_reflections"), "1");
  CHECK_EQ(get(w, "fps_cap"), "90");
  CHECK_EQ(get(w, "my_tweak"), "5");      // unmanaged keys kept
  CHECK_EQ(get(w, "rt_tmax"), "200");
  CHECK_EQ(get(w, "rt"), "0");            // forced hardware limit
  CHECK(w.find("gi_rt") == w.end());      // unchanged knobs are not written
  CHECK(out.find("old header") == std::string::npos);

  // Round trip: what the file selects is what was written.
  Map base;
  Map merged;
  apply_layer(merged, base);
  apply_layer(merged, w);
  CHECK(knob_values(merged) == v);

  // Unchanged preset: only the preset line.
  Map w2 = parse_ini(render_user_ini("", kMedium, preset_values(kMedium)));
  CHECK(w2.size() == 1);
  CHECK_EQ(get(w2, "preset"), "medium");
}

static void test_dependencies_and_caps() {
  std::vector<int> v = preset_values(kHigh);
  v[knob_index("rt_geometry")] = 0;
  CHECK(!unmet_need(*find_knob("reflections"), 2, v).empty());
  CHECK(unmet_need(*find_knob("reflections"), 0, v).empty());
  CHECK(unmet_need(*find_knob("rr"), 1, v).empty());

  Gpu g5090{0x10DE, 0x2B85, "NVIDIA GeForce RTX 5090", true, true};
  Gpu g4070{0x10DE, 0x2786, "NVIDIA GeForce RTX 4070", true, true};
  Gpu g3060{0x10DE, 0x2503, "NVIDIA GeForce RTX 3060", true, true};
  Gpu g4090l{0x10DE, 0x2717, "NVIDIA GeForce RTX 4090 Laptop GPU", true, true};
  Gpu g1660{0x10DE, 0x21C4, "NVIDIA GeForce GTX 1660 SUPER", false, true};
  Gpu amd{0x1002, 0x744C, "AMD Radeon RX 7900 XTX", true, true};
  Gpu a6000{0x10DE, 0x2230, "NVIDIA RTX A6000", true, true};
  CHECK(nv_series(g5090) == 50);
  CHECK(nv_series(g4070) == 40);
  CHECK(nv_series(g3060) == 30);
  CHECK(nv_series(a6000) == 30);   // by device id
  CHECK(nv_series(g1660) == 0);
  // The id decides, not the name: workstation names count differently from GeForce names.
  auto named = [](unsigned id, const char* name) { return Gpu{0x10DE, id, name, true, true}; };
  for (auto& [id, name] : {std::pair<unsigned, const char*>{0x1EB1, "Quadro RTX 4000"}, {0x1EB0, "Quadro RTX 5000"},
                           {0x1E30, "Quadro RTX 6000"}, {0x1E78, "Quadro RTX 8000"}, {0u, "Quadro RTX 5000"}}) {
    CHECK(nv_series(named(id, name)) == 20);
    CHECK(!(gpu_caps(named(id, name)) & kCapFg));
    for (int p = 0; p < kPresetCount; ++p) CHECK(preset_values_for(p, gpu_caps(named(id, name)))[knob_index("frame_generation")] == 0);
  }
  CHECK(nv_series(named(0x28B0, "NVIDIA RTX 2000 Ada Generation")) == 40);
  CHECK(nv_series(named(0x26B2, "NVIDIA RTX 5000 Ada Generation")) == 40);
  CHECK(nv_series(named(0x26B1, "NVIDIA RTX 6000 Ada Generation")) == 40);
  CHECK(nv_series(named(0x2BB1, "NVIDIA RTX PRO 6000 Blackwell Workstation Edition")) == 50);
  CHECK(nv_series(named(0x1E87, "NVIDIA GeForce RTX 2080")) == 20);
  CHECK(nv_series(named(0x2184, "NVIDIA GeForce GTX 1660")) == 0);   // ray queries in the driver, no RT cores, no DLSS
  CHECK(nv_series(named(0, "NVIDIA GeForce RTX 4080")) == 40);       // no id: the name
  CHECK(suggest_preset(g5090) == kUltra);
  CHECK(suggest_preset(g4070) == kMedium);
  CHECK(suggest_preset(g3060) == kLow);
  CHECK(suggest_preset(g4090l) == kMedium);
  CHECK(suggest_preset(g1660) == kLow);
  CHECK(suggest_preset(amd) == kLow);
  CHECK(gpu_caps(g5090) == (kCapRayQuery | kCapDlss | kCapFg | kCapMfg));
  CHECK(gpu_caps(g3060) == (kCapRayQuery | kCapDlss));
  CHECK(gpu_caps(amd) == kCapRayQuery);

  // Capability clamping: a 3060 gets no frame generation, AMD no RR either,
  // no ray query no RT geometry.
  std::vector<int> c = preset_values_for(kHigh, gpu_caps(g3060));
  CHECK(c[knob_index("frame_generation")] == 0);
  CHECK(c[knob_index("rr")] == 1);
  c = preset_values_for(kHigh, gpu_caps(amd));
  CHECK(c[knob_index("rr")] == 0);
  c = preset_values_for(kLow, gpu_caps(g1660));
  CHECK(c[knob_index("rt_geometry")] == 0);
  CHECK(c[knob_index("gi")] == 1);   // screen-space GI needs no RT

  // lower_unsupported: only what the GPU cannot run, and what needed it; custom and unmet-but-supported values stay.
  std::vector<int> file = preset_values(kUltra);
  file[knob_index("rt_intensity")] = 80;
  file[knob_index("gi")] = -1;
  std::vector<int> low = file;
  auto lowered = lower_unsupported(low, gpu_caps(g3060) | kCapOpacityMicromap | kCapShaderInt64 | kCapFragmentStores);
  CHECK(lowered == std::vector<int>{knob_index("frame_generation")});
  CHECK(low[knob_index("rt_intensity")] == 80 && low[knob_index("gi")] == -1);
  file = preset_values(kLow); file[knob_index("frame_generation")] = 3;
  lower_unsupported(file, gpu_caps(g4070));
  CHECK(file[knob_index("frame_generation")] == 1);   // 4x on an RTX 40: 2x, not Off
  // refused_choices: only the choice just turned up.
  std::vector<int> before = preset_values(kHigh), edited = before;
  edited[knob_index("frame_generation")] = 0;
  CHECK(refused_choices(edited, before, edited, kCapRayQuery).empty());
  CHECK(refused_choices(before, edited, before, kCapRayQuery).size() == 1);

  CHECK(key_change_needs_restart("fg", "0", "2"));
  CHECK(!key_change_needs_restart("fg", "2", "4"));
  CHECK(key_change_needs_restart("reflex_without_fg", "0", "1"));
  CHECK(key_change_needs_restart("rt_alpha", "0", "1"));
  CHECK(!key_change_needs_restart("rf_max_rough", "0.6", "0.8"));
  CHECK(key_change_needs_restart("sharc_device", "1", "0"));   // device features at creation
  CHECK(!key_change_needs_restart("sharc", "0", "1"));          // the cache itself is live
  CHECK(!key_change_needs_restart("sharc_log2", "22", "21"));   // reallocated by the core
}

static Map on_map(const Knob& k, int c) {
  KVList pairs;
  knob_kvs(k, c, pairs);
  Map m;
  for (auto& kv : pairs) m[kv.first] = kv.second;
  return m;
}

// Keys every GUI entry wrote before the 2026-11-01 rationalization (docs/archive/GUI_AUDIT_20261101.md):
// each must still be written by a knob or be listed in kAutomaticKeys (no orphan key).
static const char* const kOldKnobKeys[] = {
    "rt_cascade_casters", "ls_box", "ls_k", "ls_rest_samples", "rt_native_scalp",
    "rt_native_tileset", "rt_native_hair", "rt_hair_physical_origin", "rt_hit_material",
    "rt_hit_material_instanced", "rt_hit_material_recycle", "fg_letterbox", "rt_hit_material_wind_rgb",
    "gi_hit_direct", "gi_hit_sun", "gi_far", "gi_far_m", "rf_hit_shade", "rf_hit_gi", "rt_hit_emission",
    "rt_hit_reference", "rt_omm", "rt_water_geometry", "rt_water_reflections", "rt_water_compose",
    "rt_water_shadows", "rt_water_ls_shadows", "rt_water_refraction", "rt_water_game_shadow",
    "rt_vram_guard", "rt_vram_compact", "rt_capture_elastic"};

// The old knob ids, each with the one key its "On" wrote.
static const char* const kOldOn[][2] = {
    {"exp_roof_shadows", "rt_cascade_casters"}, {"exp_box_lights", "ls_box"},
    {"exp_hit_material", "rt_hit_material"}, {"exp_hit_material_instanced", "rt_hit_material_instanced"},
    {"exp_hit_material_wind_rgb", "rt_hit_material_wind_rgb"},
    {"exp_gi_hit_direct", "gi_hit_direct"}, {"exp_gi_hit_sun", "gi_hit_sun"}, {"exp_rf_hit_shade", "rf_hit_shade"},
    {"exp_rf_hit_gi", "rf_hit_gi"}, {"exp_water_geometry", "rt_water_geometry"},
    {"exp_water_reflections", "rt_water_reflections"}, {"exp_water_compose", "rt_water_compose"},
    {"exp_water_shadows", "rt_water_shadows"}, {"exp_water_ls_shadows", "rt_water_ls_shadows"},
    {"exp_water_game_shadow", "rt_water_game_shadow"}, {"exp_water_refraction", "rt_water_refraction"},
    {"exp_native_scalp", "rt_native_scalp"}, {"exp_native_hair", "rt_native_hair"},
    {"exp_native_tileset", "rt_native_tileset"}};

static void test_gui_levels() {
  // Count the merged user-facing experimental knobs and pin developer-only ordering.
  int user_exp = 0;
  std::vector<std::string> dev;
  for (const Knob& k : kKnobs) {
    if (k.experimental && !k.dev_only) ++user_exp;
    if (k.dev_only) dev.push_back(k.id);
    CHECK(knob_visible(k, true));
    CHECK(knob_visible(k, false) == !k.dev_only);
    // Developer-only choices are the last ones of a knob (the GUI stops at the first one).
    bool seen_dev = false;
    for (int c = 0; c < choice_count(k); ++c) {
      if (seen_dev) CHECK(k.choices[c].dev);
      seen_dev = seen_dev || k.choices[c].dev;
      CHECK(!(c == 0 && k.choices[c].dev));
      // Every mark is a key the choice writes; Off has none.
      for (const char* mk : k.choices[c].mark) {
        if (!mk) continue;
        CHECK(c > 0);
        bool found = false;
        for (const KV& kv : k.choices[c].kv) found = found || (kv.key && std::string(kv.key) == mk);
        CHECK(found);
      }
      for (const KeyNeed& n : k.required_on)
        if (n.key) CHECK(n.min_choice >= 1 && n.min_choice < choice_count(k));
    }
    // Every key a knob writes is a key of bg3rtx.ini.
    for (const std::string& key : knob_keys(k)) {
      if (!code_default(key)) CHECK_EQ(std::string(k.id) + " writes unknown key " + key, "");
    }
    // Knob pages of the launcher (tools/launcher/ui/app.js `sections`; Support owns diagnostic controls; plus Developer):
    // a knob in any other category would be in the schema but never shown.
    if (!k.dev_only) {
      const std::string c = k.category;
      CHECK(c == "Lighting" || c == "Surfaces" || c == "Performance" || c == "Advanced" || c == "DLSS 5" || c == "Support");   // the Memory page shows capacity only
    }
    // Off in every preset for experimental knobs.
    if (k.experimental)
      for (int p = 0; p < kPresetCount; ++p) CHECK(k.preset[p] == 0);
  }
  CHECK(user_exp == 1);   // Release has no experimental controls.
  CHECK(dev.size() == size_t(kKnobCount - 23));   // 22 release controls: RTX Hair joined (user, 0.9.5 release, 2026-11-08), then its distance detail and motion stability (2026-11-10)
  {  // SER (user decision 2026-11-08): on in every preset; choosing it in release raises the ray tracing pipeline trace.
    const int rt = knob_index("exp_gi_rt_pipeline"), ser = knob_index("exp_gi_rt_pipeline_reorder");
    for (int p = 0; p < kPresetCount; ++p) CHECK(preset_values(p)[rt] == 1 && preset_values(p)[ser] == 1);
    for (int c = 1; c <= 2; ++c) {
      auto v = preset_values(kLow); v[rt] = 0; v[ser] = 0;
      std::vector<int> raised;
      CHECK(raise_needs(v, ser, c, false, false, kCapRayQuery, false, &raised));
      CHECK(v[rt] == 1 && raised.size() == 1 && raised[0] == rt);   // the caller then sets v[ser] = c
    }
    CHECK_EQ(code_default("gi_rt_pipeline_reorder"), "1");
  }
  const auto* fibre_gi = find_knob("exp_hair_fibre_gi");
  CHECK(fibre_gi && fibre_gi->dev_only && fibre_gi->apply == Apply::Live);
  CHECK_EQ(code_default("rt_hair_fibre_gi"), "0");
  for (const char* id : {"exp_hit_reference"}) CHECK(find_knob(id)->experimental);
  CHECK(!find_knob("exp_ls_exact_k")->experimental);
  CHECK(dev_mode("1"));
  CHECK(!dev_mode("0"));
  CHECK(!dev_mode(code_default("dev")));   // the release profile hides them

  // Sun and qualified box shadows stay in the main list; only Ultra enables boxes.
  const Knob* roof = find_knob("roof_shadows");
  const Knob* box = find_knob("box_lights");
  CHECK(roof && box);
  if (roof && box) {
    CHECK(!roof->experimental && !box->experimental && !roof->advanced && !box->advanced);
    CHECK(knob_visible(*box, false));
    CHECK(!box->dev_only);
    CHECK(choice_count(*box) == 3);
    CHECK_EQ(box->choices[1].label, "On");
    CHECK_EQ(box->choices[2].label, "Shadowed");
    for (int c = 0; c < 3; ++c) CHECK_EQ(get(on_map(*box, c), "ls_box"), std::to_string(c == 1 ? 2 : c == 2 ? 1 : 0));
    CHECK(roof->preset[kUltra] == 2);
    for (int p = 0; p < kPresetCount; ++p) CHECK(box->preset[p] == (p == kUltra ? 1 : 0));
    for (int p = 0; p < kPresetCount; ++p) {
      Map preset;
      for (const auto& kv : expand_preset(p)) preset[kv.first] = kv.second;
      CHECK_EQ(get(preset, "ls_box"), p == kUltra ? "2" : "0");
      Map effective = code_defaults();
      apply_layer(effective, parse_ini(std::string("preset=") + kPresetId[p] + "\n"));
      CHECK_EQ(get(effective, "ls_box_honour_shadow"), "1");
    }
    CHECK(knob_index("roof_shadows") < knob_index("gi"));
    CHECK(knob_index("box_lights") > knob_index("exp_water"));
  }

  // Migration selects the highest legacy signal and saving completes that bundle.
  const auto& bounce = *find_knob("exp_hidden_surface");
  for (auto signal : {std::pair<const char*, int>{"rt_hit_material", 1}, {"rt_hit_emission", 1},
                      {"gi_hit_direct", 1}, {"gi_hit_sun", 1}, {"gi_far", 2},
                      {"rf_hit_shade", 3}, {"rf_hit_gi", 3}}) {
    Map old = code_defaults(); old[signal.first] = "1";
    CHECK(knob_value(bounce, old) == signal.second);
    auto values = knob_values(old);
    auto saved = parse_ini(render_user_ini("", -1, values));
    for (const auto& kv : on_map(bounce, signal.second)) CHECK_EQ(get(saved, kv.first.c_str()), kv.second);
  }
  CHECK_EQ(get(on_map(*box, box->preset[kUltra]), "ls_box"), "2");
  CHECK_EQ(get(on_map(*box, box->preset[kHigh]), "ls_box"), "0");
  CHECK_EQ(get(on_map(*roof, 1), "rt_cascade_casters"), "0");
  CHECK_EQ(get(on_map(*roof, 2), "rt_cascade_casters"), "1");
  for (const char* id : {"exp_hair_physical_origin"}) {
    CHECK(!knob_visible(*find_knob(id), false)); CHECK(knob_visible(*find_knob(id), true));
  }

  // Each level writes exactly these keys (a lower level resets the higher levels' keys).
  struct Level {
    const char* knob;
    std::vector<const char*> keys;
    std::vector<std::vector<const char*>> values;   // per choice
  };
  const Level levels[] = {
      {"exp_hidden_surface",
       {"rt_hit_material", "rt_hit_material_instanced", "rt_hit_material_wind_rgb", "gi_hit_direct", "gi_hit_sun",
        "rf_hit_shade", "rf_hit_gi", "rt_hit_emission", "rt_emissive", "gi_far", "gi_far_m"},
       {{"0", "0", "0", "0", "0", "0", "0", "0", "0", "0", "6"},
        {"1", "1", "1", "1", "1", "0", "0", "1", "1", "0", "6"},
        {"1", "1", "1", "1", "1", "0", "0", "1", "1", "1", "6"},
        {"1", "1", "1", "1", "1", "1", "1", "1", "1", "1", "6"}}},
      {"exp_water",
       {"rt_water_geometry", "rt_water_reflections", "rt_water_compose", "rt_water_shadows", "rt_water_ls_shadows",
        "rt_water_game_shadow", "rt_water_refraction"},
       {{"0", "0", "0", "0", "0", "0", "0"},
        {"1", "1", "1", "0", "0", "0", "0"},
        {"1", "1", "1", "1", "1", "1", "0"},
        {"1", "1", "1", "1", "1", "1", "1"}}},
      {"exp_native_coverage", {"rt_native_hair", "rt_native_scalp", "rt_native_tileset"},
       {{"0", "0", "0"}, {"1", "1", "0"}, {"1", "1", "1"}}},
  };
  for (const Level& l : levels) {
    const Knob* k = find_knob(l.knob);
    CHECK(k != nullptr);
    if (!k) continue;
    // Promoted (Advanced, in Ultra): RT water (M5), Hidden-surface shading "+ Bounce" and Emission "Hidden hits" (M4),
    // Far-field sun bounce 6 m (gf2 031330).
    const std::string id = l.knob;
    CHECK(k->experimental == (id != "exp_water" && id != "exp_hidden_surface" && id != "exp_hit_emission" && id != "exp_gi_far" && id != "exp_native_coverage") &&
          !k->dev_only);
    CHECK(choice_count(*k) == int(l.values.size()));
    for (int c = 0; c < choice_count(*k); ++c) {
      Map m = on_map(*k, c);
      size_t written = 0;
      for (size_t j = 0; j < l.keys.size(); ++j) {
        if (!l.values[c][j]) {
          CHECK(!m.count(l.keys[j]));
          continue;
        }
        ++written;
        CHECK_EQ(std::string(l.knob) + "[" + std::to_string(c) + "] " + l.keys[j] + "=" + get(m, l.keys[j]),
                 std::string(l.knob) + "[" + std::to_string(c) + "] " + l.keys[j] + "=" + l.values[c][j]);
      }
      CHECK(m.size() == written);
      CHECK(knob_value(*k, m) == c);   // each level reads back as itself
    }
    CHECK(knob_value(*k, code_defaults()) == 0);
  }
  CHECK(find_knob("local_shadows")->choices[3].dev);
  CHECK(find_knob("exp_hidden_surface")->apply == Apply::Restart);
  CHECK(find_knob("exp_water")->apply == Apply::Restart);
  const auto* water_fresnel = find_knob("water_surface_fresnel");
  CHECK(water_fresnel != nullptr);
  if (water_fresnel) {
    CHECK_EQ(water_fresnel->category, "Advanced");
    CHECK(water_fresnel->dev_only && water_fresnel->experimental);
    CHECK(!knob_visible(*water_fresnel, false));
    CHECK(knob_apply(*water_fresnel, 0) == Apply::Live);
    CHECK(knob_apply(*water_fresnel, 1) == Apply::Restart);
    CHECK(water_fresnel->choices[1].awaiting_qualification);
    CHECK_EQ(code_default("rt_water_surface_fresnel"), "0");
    for (int p = 0; p < kPresetCount; ++p) {
      CHECK(water_fresnel->preset[p] == 0);
      Map m; for (const auto& kv : expand_preset(p)) m[kv.first] = kv.second;
      CHECK_EQ(get(m, "rt_water_surface_fresnel"), "0");
    }
    CHECK(key_change_needs_restart("rt_water_surface_fresnel", "0", "1"));
    CHECK(!key_change_needs_restart("rt_water_surface_fresnel", "1", "0"));
    CHECK(!key_change_needs_restart("rt_water_surface_fresnel", "1", "1"));
  }

  CHECK(find_knob("exp_native_coverage")->apply == Apply::Restart);   // 88-byte capture layout is startup-only
  CHECK(find_knob("exp_hair_physical_origin")->advanced);

  // No orphan key: every key the old entries wrote is still written by a knob or is automatic.
  for (const char* key : kOldKnobKeys) {
    bool automatic = false;
    for (const char* k : kAutomaticKeys) automatic = automatic || std::string(k) == key;
    if (!is_knob_key(key) && !automatic) CHECK_EQ(std::string("orphan key ") + key, "");
    CHECK(code_default(key) != nullptr);
  }
  CHECK(find_knob("exp_fg_letterbox") == nullptr);
  for (const char* id : {"exp_vram_guard", "exp_vram_compact", "exp_capture_elastic"})
    CHECK(find_knob(id) == nullptr);
  CHECK_EQ(code_default("rt_vram_guard_budget_mb"), "0");
  // Automatic fixes: default 1, written by no knob, in no preset or release override (A/B keys only).
  for (const char* k : kAutomaticKeys) {
    CHECK(!is_knob_key(k));
    CHECK_EQ(code_default(k), "1");
    for (int p = 0; p < kPresetCount; ++p) { Map m; for (auto& kv : expand_preset(p)) m[kv.first] = kv.second; CHECK(m.count(k) == 0); }   // no preset writes it
    CHECK(!key_change_needs_restart(k, "1", "0"));
  }
  // A hand-set automatic key (A/B off) survives a save.
  CHECK_EQ(get(parse_ini(render_user_ini("fg_letterbox=0\n", kHigh, preset_values(kHigh))), "fg_letterbox"), "0");

  // Old knob ids resolve to the new knob, and their "On" key alone reads back as the alias level.
  for (const auto& o : kOldOn) {
    const Knob* k = find_knob(o[0]);
    CHECK(k != nullptr);
    if (!k) continue;
    int want = -2;
    for (const KnobAlias& a : kKnobAliases)
      if (std::string(a.old_id) == o[0]) want = a.on_choice;
    CHECK(want >= 1 && want < choice_count(*k));
    Map m = code_defaults();
    m[o[1]] = "1";
    if (knob_value(*k, m) != want)
      CHECK_EQ(std::string(o[0]) + " -> " + std::to_string(knob_value(*k, m)), std::string(o[0]) + " -> " + std::to_string(want));
  }
  for (const KnobAlias& a : kKnobAliases) CHECK(knob_index(a.knob) >= 0 && knob_index(a.old_id) == knob_index(a.knob));

  // Dependencies: shown (unmet_need, unmet_key_need) and enforced on save (enforce_needs).
  {
    const int hs = knob_index("exp_hidden_surface");
    const int nc = knob_index("exp_native_coverage"), ho = knob_index("exp_hair_physical_origin");
    auto v = preset_values(kHigh);
    v[hs] = 2;
    v[knob_index("reflections")] = 0;
    CHECK(unmet_need(kKnobs[hs], 2, v).empty());
    CHECK(!unmet_need(kKnobs[hs], 3, v).empty());
    v[knob_index("gi")] = 1;
    CHECK(!unmet_need(kKnobs[hs], 1, v).empty());
    v = preset_values(kHigh);
    v[ho] = 1;
    CHECK(!unmet_need(kKnobs[ho], 1, v).empty());
    v[nc] = 1;
    CHECK(unmet_need(kKnobs[ho], 1, v).empty());
    CHECK(!unmet_need(kKnobs[hs], 1, preset_values(kMedium)).empty());   // Medium: opaque geometry only
    // enforce_needs lowers the chain and nothing else.
    v = preset_values(kHigh);
    v[hs] = 3;
    v[knob_index("reflections")] = 0;
    auto changed = enforce_needs(v);
    CHECK(v[hs] == 2);
    CHECK(changed == std::vector<int>{hs});
    v[knob_index("rt_geometry")] = 1;
    enforce_needs(v);
    CHECK(v[hs] == 0);
    for (int p = 0; p < kPresetCount; ++p) {
      auto pv = preset_values(p);
      CHECK(enforce_needs(pv).empty());
    }
    // Raw prerequisites from a level on: GI fallback 0 matters from + Bounce only.
    Map src = code_defaults();
    src["gi_rt_fallback"] = "1";
    CHECK(!unmet_key_need(kKnobs[hs], 1, src).empty());
    CHECK(!unmet_key_need(kKnobs[hs], 2, src).empty());
    src["gi_rt_fallback"] = "0";
    CHECK(unmet_key_need(kKnobs[hs], 3, src).empty());
    src["rt_bvh_split"] = "0";
    CHECK(!unmet_key_need(kKnobs[hs], 1, src).empty());
    CHECK(unmet_key_need(kKnobs[hs], 0, src).empty());
  }

  // Restart notes: the first enable of hidden-surface shading (rt_hit_material, the instanced rows'
  // startup patch, the wind RGB family) and of each water level; everything above is live.
  CHECK(key_change_needs_restart("rt_hit_material", "0", "1"));
  CHECK(key_change_needs_restart("rt_hit_material_wind_rgb", "0", "1"));
  CHECK(key_change_needs_restart("rt_hit_material_wind_rgb", "1", "0"));
  CHECK(key_change_needs_restart("rt_hit_material_instanced", "0", "1"));
  CHECK(!key_change_needs_restart("rt_hit_material_instanced", "1", "0"));
  CHECK(!key_change_needs_restart("rt_hit_material_recycle", "0", "1"));
  for (const char* key : {"gi_hit_direct", "gi_hit_sun", "rf_hit_shade", "rf_hit_gi", "rt_hit_emission", "rt_emissive",
                          "gi_far", "gi_far_m", "ls_box", "fg_letterbox", "ls_k", "rt_hit_reference"})
    CHECK(!key_change_needs_restart(key, "0", "1"));
  for (const char* key : {"rt_water_compose", "rt_water_shadows", "rt_water_ls_shadows", "rt_water_game_shadow",
                          "rt_water_refraction"}) {
    CHECK(key_change_needs_restart(key, "0", "1"));
    CHECK(!key_change_needs_restart(key, "1", "0"));
  }
  CHECK(!key_change_needs_restart("rt_water_geometry", "0", "1"));
  for (const char* key : {"rt_native_tileset", "rt_omm"})
    CHECK(key_change_needs_restart(key, "0", "1"));
  CHECK(!key_change_needs_restart("rt_native_scalp", "0", "1"));
}

// The user's bg3rtx_user.ini of 2026-11-01 (copied read-only into tests/fixtures/settings): it loads as
// levels, and saving it keeps every key it had and adds only the keys of those levels.
static void test_user_ini_migration() {
  const std::string text = read_file(BG3RTX_SOURCE_DIR "/tests/fixtures/settings/user_ini_20261101.ini");
  CHECK(!text.empty());
  const Map base = parse_ini(read_file(BG3RTX_SOURCE_DIR "/bg3rtx.ini"));
  const Map user = parse_ini(text);
  Map raw;
  apply_layer(raw, base);
  apply_layer(raw, user);
  std::vector<int> v = knob_values(raw);
  for (int i = 0; i < kKnobCount; ++i)
    if (v[i] < 0) CHECK_EQ(std::string(kKnobs[i].id) + " reads back as custom", "");
  CHECK(preset_from_id(get(user, "preset")) == kUltra);
  CHECK(v[knob_index("box_lights")] == 1);
  CHECK(v[knob_index("exp_hidden_surface")] == 3);
  CHECK(v[knob_index("exp_water")] == 3);
  CHECK(v[knob_index("exp_native_coverage")] == 1);   // Ultra
  CHECK(v[knob_index("roof_shadows")] == 2);   // Ultra
  // The file is already enforceable: nothing it selects lacks a dependency in Ultra.
  auto enforced = v;
  CHECK(enforce_needs(enforced).empty());

  const std::string out = render_user_ini(text, kUltra, v);
  const Map w = parse_ini(out);
  // Effective values of the saved file (bg3rtx.ini, then its preset, then its keys): since RT water is on in
  // Ultra, the file no longer needs to write the water keys (they equal the preset's), so check effective values.
  const Map ew = merge_layers({&base, &w});
  // Every key of the old file keeps its value (except where a level adds keys it lacked).
  for (auto& kv : user)
    if (!same_value(get(ew, kv.first.c_str()), kv.second))
      CHECK_EQ(kv.first + "=" + get(ew, kv.first.c_str()), kv.first + "=" + kv.second);
  for (const char* key : {"rt_water_compose", "rt_water_shadows", "rt_water_refraction"})
    CHECK(!w.count(key));   // from the Ultra preset now
  // The levels' keys the file lacked.
  for (const char* key : {"rt_hit_material_wind_rgb", "rf_hit_gi", "rt_water_game_shadow"})
    CHECK_EQ(get(ew, key), "1");
  CHECK(get(ew, "rt_hit_material_recycle") == "1");   // automatic (default 1): no level writes it
  CHECK_EQ(get(ew, "rt_emissive"), "1");            // Emission at ray hits: Ultra's own level now (Hidden hits)
  CHECK(out.find("rt_emissive=1") == out.rfind("rt_emissive=1"));   // once, no longer under "Other keys"
  CHECK_EQ(get(w, "rt_xfb_mb"), "1024");            // unmanaged keys kept
  CHECK_EQ(get(w, "rt_cascade_mb"), "427");
  CHECK_EQ(get(w, "rt_debug"), "0");
  // Round trip: the saved file reads back as the same levels, now exactly.
  Map raw2;
  apply_layer(raw2, base);
  apply_layer(raw2, w);
  CHECK(knob_values(raw2) == v);
  CHECK_EQ(render_user_ini(out, kUltra, v), out);
  // No added key needs a restart any more: the wind RGB rows and the pond's game shadow are turned on by the
  // Ultra preset itself now (Hidden-surface shading "+ Bounce", RT water; raw holds the preset's 1).
  int restart = 0;
  for (const char* key : {"rt_hit_material_wind_rgb", "rf_hit_gi", "rt_water_game_shadow"})
    restart += key_change_needs_restart(key, lookup(raw, key), get(ew, key));
  CHECK(restart == 0);
  CHECK_EQ(lookup(raw, "rt_hit_material_wind_rgb"), "1");
  CHECK_EQ(lookup(raw, "rt_water_game_shadow"), "1");
}

static void test_rendering_experiments() {
  const auto kept=parse_ini(render_user_ini("rt=0\nrt_bvh_split=0\ncustom_key=7\n",kHigh,preset_values(kHigh)));
  CHECK_EQ(get(kept,"rt"),"0");CHECK_EQ(get(kept,"rt_bvh_split"),"0");CHECK_EQ(get(kept,"custom_key"),"7");
  CHECK(!unmet_key_need(*find_knob("exp_omm"),1,kept).empty());
  CHECK(unmet_key_need(*find_knob("exp_omm"),0,kept).empty());
  CHECK(unmet_key_need(*find_knob("exp_omm"),1,code_defaults()).empty());
  CHECK(schema_json().find("\"required_on\"")!=std::string::npos);
  // Every experimental knob: its keys are off in every preset and a saved non-Off value reads back.
  for(const Knob& k:kKnobs){
    if(!k.experimental)continue;
    for(int p=0;p<kPresetCount;++p){Map m;for(auto& kv:expand_preset(p))m[kv.first]=kv.second;
      for(const std::string& key:knob_keys(k))if(m.count(key)&&!same_value(m[key],code_default(key)))CHECK_EQ(std::string(k.id)+" preset "+key+"="+m[key],"");}
    for(int c=1;c<choice_count(k);++c){
      auto values=preset_values(kHigh);values[knob_index(k.id)]=c;
      auto parsed=parse_ini(render_user_ini("# preserved\ncustom_key=7\n",kHigh,values));
      CHECK_EQ(get(parsed,"custom_key"),"7");CHECK(knob_value(k,parsed)==c);
      if (std::string(k.id)=="fg_destroy_wait_exact" || std::string(k.id)=="fg_present_metering") {
        auto no_fg=preset_values(kLow); no_fg[knob_index("frame_generation")]=0;
        CHECK(!unmet_need(k,c,no_fg).empty()); // Low itself legitimately enables FG.
      } else if (std::string(k.id)=="exp_gi_rt_pipeline_reorder") {
        // Its prerequisite exp_gi_rt_pipeline is on in every preset since 2026-11-08 (qualified): Low satisfies it.
        auto no_rt=preset_values(kLow); no_rt[knob_index("exp_gi_rt_pipeline")]=0;
        CHECK(!unmet_need(k,c,no_rt).empty());
      } else CHECK(!unmet_need(k,c,preset_values(kLow)).empty());
    }
  }
  // ls_k (TRACK_D_LOCAL_LIGHTS 9.11), developer only: needs Local light shadows Full.
  {
    const auto* lk=find_knob("exp_ls_exact_k");CHECK(lk!=nullptr);
    if(lk){
      CHECK(choice_count(*lk)==3);CHECK_EQ(code_default("ls_k"),"0");CHECK_EQ(code_default("ls_rest_samples"),"1");
      for(int c=0;c<=2;++c){Map on=on_map(*lk,c);CHECK_EQ(get(on,"ls_k"),std::to_string(c));CHECK_EQ(get(on,"ls_rest_samples"),"1");CHECK(knob_value(*lk,on)==c);}
      auto v=preset_values(kHigh);v[knob_index("exp_ls_exact_k")]=1;CHECK(unmet_need(*lk,1,v).empty());
      v[knob_index("local_shadows")]=1;CHECK(!unmet_need(*lk,1,v).empty());
    }
  }
  CHECK(find_knob("exp_native_coverage")->apply==Apply::Restart);
  Gpu gpu{0x10de,0x2b85,"NVIDIA GeForce RTX 5090",true,true};
  CHECK(!choice_supported(*find_knob("exp_omm"),1,gpu_caps(gpu)));
  gpu.opacity_micromap=true;CHECK(choice_supported(*find_knob("exp_omm"),1,gpu_caps(gpu)));
  gpu.ray_query=false;CHECK(!(gpu_caps(gpu)&kCapOpacityMicromap));
  CHECK(schema_json().find("\"experimental\": true")!=std::string::npos);
  CHECK(schema_json().find("\"experimental\": false")!=std::string::npos);
  CHECK(schema_json().find("\"developer\": true")!=std::string::npos);
  CHECK(schema_json().find("opacity_micromap")!=std::string::npos);
}

static void test_schema_file() {
  std::string want = schema_json();
  std::string have = read_file(BG3RTX_SOURCE_DIR "/data/settings_schema.json");
  // Line endings may differ with git's autocrlf.
  std::string norm;
  for (char ch : have)
    if (ch != '\r') norm += ch;
  if (norm != want)
    std::printf("data/settings_schema.json is stale: run bin/settings_test.exe --write-schema\n");
  CHECK(norm == want);
}

// Stage 3 of the M5 water promotion (m5_promotion passed 11-01): RT water "Include refraction" in Ultra, Off elsewhere.
static void test_ultra_water() {
  const char* keys[] = {"rt_water_geometry", "rt_water_reflections", "rt_water_compose", "rt_water_shadows",
                        "rt_water_ls_shadows", "rt_water_game_shadow", "rt_water_refraction"};
  const Knob* w = find_knob("exp_water");
  CHECK(w != nullptr);
  if (!w) return;
  CHECK(!w->experimental && w->advanced && !w->dev_only);
  CHECK(w->preset[kUltra] == 3 && w->preset[kLow] == 0 && w->preset[kMedium] == 0 && w->preset[kHigh] == 0);
  for (int p = 0; p < kPresetCount; ++p) {
    Map m;
    for (auto& kv : expand_preset(p)) m[kv.first] = kv.second;
    for (const char* k : keys) {
      const std::string want = p == kUltra ? "1" : "0";
      CHECK_EQ(std::string(kPresetId[p]) + " " + k + "=" + get(m, k), std::string(kPresetId[p]) + " " + k + "=" + want);
    }
    // Ultra: every dependency met (knobs and the startup keys: rt, sharc_device).
    std::vector<int> v = preset_values(p);
    CHECK(enforce_needs(v).empty());
    if (p == kUltra) {
      Map eff = code_defaults();
      for (auto& kv : expand_preset(p)) eff[kv.first] = kv.second;
      CHECK(unmet_need(*w, 3, preset_values(p)).empty());
      CHECK(unmet_key_need(*w, 3, eff).empty());
      eff["sharc_device"] = "0";   // no 64-bit shader integers: the compose cannot be created
      CHECK(!unmet_key_need(*w, 1, eff).empty());
      CHECK(knob_value(*w, eff) == 3);
    }
  }
  // The compose keys need a restart to turn on and are live to turn off; geometry and reflections are live.
  for (const char* k : {"rt_water_compose", "rt_water_shadows", "rt_water_ls_shadows", "rt_water_game_shadow",
                        "rt_water_refraction"}) {
    CHECK(key_change_needs_restart(k, "0", "1"));
    CHECK(!key_change_needs_restart(k, "1", "0"));
  }
  CHECK(!key_change_needs_restart("rt_water_geometry", "0", "1") && !key_change_needs_restart("rt_water_reflections", "0", "1"));
  CHECK(key_change_needs_restart("sharc_device", "1", "0"));
  CHECK(w->apply == Apply::Restart);
  // Before the Experimental section in the GUI order (after every main entry, before the first experimental one).
  int iw = knob_index("exp_water"), first_exp = kKnobCount;
  for (int i = 0; i < kKnobCount; ++i)
    if (kKnobs[i].experimental) first_exp = (std::min)(first_exp, i);
  CHECK(iw < first_exp);
  const Knob& temporal = *find_knob("rr_post_temporal");
  CHECK(!temporal.experimental && !temporal.advanced && !temporal.dev_only);
  CHECK_EQ(temporal.category, "Surfaces");   // Blur and bloom belong with surface effects.
  CHECK(temporal.apply == Apply::Live);
  CHECK(!temporal.choices[1].experimental && !temporal.choices[1].awaiting_qualification);
  CHECK(temporal.choices[1].caps == kCapDlss);
  CHECK(!choice_supported(temporal, 1, 0));
  CHECK(choice_supported(temporal, 1, kCapDlss));
  CHECK_EQ(temporal.choices[1].need[0].knob, "rr");
  CHECK(temporal.choices[1].need[0].min_choice == 1);
  CHECK_EQ(temporal.required_on[0].key, "rr_post");
  CHECK_EQ(temporal.required_on[0].value, "1");
  for (int preset = 0; preset < kPresetCount; ++preset) {
    CHECK(temporal.preset[preset] == (preset == kUltra ? 1 : 0));
    Map expanded;
    for (const auto& kv : expand_preset(preset)) expanded[kv.first] = kv.second;
    CHECK_EQ(get(expanded, "rr_post_temporal"), preset == kUltra ? "1" : "0");
    CHECK_EQ(get(expanded, "rr_post"), "1");
  }

}

static void test_product_policy() {
  const auto& emission = *find_knob("exp_hit_emission");
  Map legacy = code_defaults();
  apply_layer(legacy, parse_ini("preset=ultra\ndev=0\nrt_hit_emission=2\nrt_emissive=1\nunknown_future_key=kept\n"));
  CHECK(knob_value(emission, legacy) == 2);
  CHECK(!choice_visible(*find_knob("local_shadows"), 3, false));
  CHECK(choice_visible(*find_knob("local_shadows"), 3, true));
  auto presented = presentation_values(legacy, false);
  CHECK(presented[knob_index(emission.id)] == 2);
  Map saved = parse_ini(render_user_ini("rt_hit_emission=2\nrt_emissive=1\nunknown_future_key=kept\n", kUltra, presented));
  CHECK(saved.count("rt_hit_emission") == 0);
  CHECK_EQ(get(saved, "unknown_future_key"), "kept");
  Map reloaded = code_defaults(); apply_layer(reloaded, saved);
  CHECK(knob_value(emission, reloaded) == 2);
  CHECK_EQ(choice_maturity(*find_knob("exp_hidden_surface"), 3), "developer");
  CHECK(!choice_available(*find_knob("exp_hidden_surface"), 3, false, false, ~0u));
  CHECK(!choice_available(*find_knob("exp_hidden_surface"), 3, false, true, ~0u));
  CHECK(choice_available(*find_knob("exp_hidden_surface"), 3, true, true, ~0u));
  CHECK_EQ(choice_maturity(*find_knob("exp_hidden_surface"), 2), "qualified");
  CHECK_EQ(choice_maturity(*find_knob("box_lights"), 1), "qualified");
  CHECK_EQ(find_knob("exp_water")->category, "Surfaces");
  CHECK_EQ(find_knob("reflex")->category, "Performance");
  CHECK_EQ(find_knob("exp_water")->cost.status, "Estimate");
  CHECK_EQ(find_knob("exp_omm")->cost.status, "Measured");
  const auto& omm = *find_knob("exp_omm");
  const auto& masks = *find_knob("exp_vt_alpha_masks");
  CHECK(!omm.experimental && omm.dev_only && omm.advanced && !knob_visible(omm, false));
  CHECK(!masks.experimental && masks.dev_only && !knob_visible(masks, false));
  CHECK_EQ(choice_maturity(omm, 1), "developer");
  CHECK(omm.apply == Apply::Restart);
  for (int p = 0; p < kPresetCount; ++p) {
    Map preset;
    for (const auto& kv : expand_preset(p)) preset[kv.first] = kv.second;
    for (const char* key : {"rt_omm", "rt_omm_dyn", "rt_vt_alpha_masks", "rt_alpha_fine_lod"})
      CHECK_EQ(get(preset, key), (p == kHigh || p == kUltra) ? "1" : "0");
    CHECK_EQ(get(preset, "rt_omm_reference"), "0");
    auto values = preset_values(p); CHECK(enforce_needs(values).empty());
  }
  Map disabled = on_map(omm, 0);
  for (const char* key : {"rt_omm", "rt_omm_dyn", "rt_alpha_fine_lod", "rt_omm_reference"})
    CHECK_EQ(get(disabled, key), "0");
  CHECK_EQ(find_knob("exp_water")->choices[3].label, "Include refraction");

  auto edited = preset_values(kMedium);
  edited[knob_index("rr")] = 0;
  edited[knob_index("reflex")] = 0;
  const auto original = edited;
  auto lowered = preview_dependencies(edited, code_defaults(), ~0u, false);
  CHECK(edited == original); // Preview has no side effects.
  CHECK(lowered.values[knob_index("local_shadows")] == 0);
  CHECK(lowered.values[knob_index("frame_generation")] == 0);
  auto enabled = preview_dependencies(edited, code_defaults(), ~0u, true);
  CHECK(enabled.blocked.empty());
  CHECK(enabled.values[knob_index("rr")] == 1);
  CHECK(enabled.values[knob_index("reflex")] == 1);
  CHECK(enabled.changed.size() == 2);
  CHECK(enabled.required_keys.empty());
  edited[knob_index("local_shadows")] = 2;
  CHECK(unmet_need(*find_knob("local_shadows"), 2, edited).empty()); // Full does not require RR.
  edited[knob_index("rr")] = -1;
  edited[knob_index("local_shadows")] = 1;
  CHECK(!preview_dependencies(edited, code_defaults(), ~0u, true).blocked.empty());
  CHECK(!preview_dependencies(original, code_defaults(), kCapRayQuery, true).blocked.empty());

  // Startup preview lists raw adjustments, but does not duplicate geometry's own keys.
  auto water = preset_values(kHigh);
  water[knob_index("exp_water")] = 3;
  Map startup = code_defaults(); startup["rt"] = "0"; startup["sharc_device"] = "0";
  auto preview = preview_dependencies(water, startup, ~0u, true);
  CHECK(preview.required_keys.size() == 2);
  CHECK_EQ(startup["rt"], "0");
  for (int p = 0; p < kPresetCount; ++p) {
    for (unsigned caps : {0u, unsigned(kCapRayQuery), unsigned(kCapRayQuery | kCapDlss), ~0u}) {
      auto values = preset_values_for(p, caps);
      for (int i = 0; i < kKnobCount; ++i) {
        CHECK(unmet_need(kKnobs[i], values[i], values).empty());
        CHECK(choice_supported(kKnobs[i], values[i], caps));
        if (kKnobs[i].kind == Kind::Choice)
          CHECK_EQ(choice_maturity(kKnobs[i], values[i]), kKnobs[i].dev_only ? "developer" : "qualified");
      }
    }
  }
  auto chain = preset_values(kLow);
  chain[knob_index("exp_hidden_surface")] = 2;
  Map raw = code_defaults(); raw["gi_rt_fallback"] = "1";
  auto transitive = preview_dependencies(chain, raw, ~0u, true);
  CHECK(transitive.blocked.empty());
  CHECK(transitive.values[knob_index("exp_hidden_surface")] == 2);
  CHECK(transitive.values[knob_index("rt_geometry")] == 2);
  CHECK(transitive.values[knob_index("gi")] == 2);
  CHECK(transitive.changed.size() == 2);
  CHECK(transitive.required_keys.size() == 1);
  CHECK_EQ(transitive.required_keys[0].first, "gi_rt_fallback");
  CHECK_EQ(transitive.required_keys[0].second, "0");
  CHECK_EQ(choice_maturity(emission, -1), "custom");
  CHECK(!choice_visible(emission, -1, false));
  CHECK(!choice_visible(emission, 99, true));
  CHECK(!preview_dependencies({}, raw, ~0u, true).blocked.empty());
  // Old partial water files migrate to a complete level; unmatched custom sliders survive saving.
  Map old = code_defaults(); apply_layer(old, parse_ini("preset=high\nrt_water_refraction=1\ngi_strength=0.63\nls_strength=0.71\n"));
  CHECK(knob_value(*find_knob("exp_water"), old) == 3);
  auto custom = presentation_values(old, false);
  CHECK(custom[knob_index("rt_intensity")] == -1);
  auto retained = parse_ini(render_user_ini("gi_strength=0.63\nls_strength=0.71\n", kHigh, custom));
  CHECK_EQ(get(retained, "gi_strength"), "0.63");
  CHECK_EQ(get(retained, "ls_strength"), "0.71");
  CHECK(schema_json().find("\"maturity\": \"developer\"") != std::string::npos);
}

static void test_gui_review_safety() {
  const auto& primary=*find_knob("exp_hair_groom_primary");
  CHECK(!primary.experimental && !primary.dev_only && primary.apply==Apply::Live);   // RTX Hair: a release control since 0.9.5
  // 5m (docs/RTX_HAIR_PRIMARY.md): live both ways; its startup parts are prepared on every capable device.
  CHECK(!key_change_needs_restart("rt_hair_groom_primary","0","1"));
  CHECK(!key_change_needs_restart("rt_hair_groom_primary","1","0"));
  CHECK(!key_change_needs_restart("rt_hair_capture","0","1"));
  CHECK(!key_change_needs_restart("rt_hair_tangent_world","0","1"));
  CHECK(!key_change_needs_restart("rt_hair","1","0") && !key_change_needs_restart("rt_hair","0","1"));
  CHECK(transition_apply(primary,0,1)==Apply::Live && transition_apply(primary,1,0)==Apply::Live);
  CHECK(unmet_key_need(primary,1,parse_ini("rt=1\nsharc_device=0\n")).find("64-bit")!=std::string::npos);
  const unsigned hair=kCapRayQuery|kCapLinearSweptSpheres|kCapShaderInt64|kCapFragmentStores;
  // Capture model (2026-11-08): no local groom files needed; styles get strands once captured and converted.
  CHECK(choice_supported(primary,1,hair & ~unsigned(kCapHairGrooms)) && choice_supported(*find_knob("exp_hair_groom"),1,kCapRayQuery|kCapLinearSweptSpheres));
  CHECK(choice_supported(primary,1,hair));
  for (unsigned bit : {unsigned(kCapRayQuery),unsigned(kCapLinearSweptSpheres),unsigned(kCapShaderInt64),unsigned(kCapFragmentStores)})
    CHECK(!choice_supported(primary,1,hair & ~bit));
  Gpu gpu; gpu.ray_query=true;gpu.linear_swept_spheres=true;gpu.shader_int64=true;gpu.fragment_stores=true;gpu.hair_grooms=true;
  CHECK((gpu_caps(gpu)&hair)==hair);
  const auto& fg=*find_knob("frame_generation");
  for(int from=0;from<4;++from)for(int to=0;to<4;++to)
    CHECK(transition_apply(fg,from,to)==((from==0)!=(to==0)?Apply::Restart:Apply::Live));
  for(const auto& k:kKnobs)if(k.experimental&&!k.dev_only)CHECK_EQ(k.category,"DLSS 5");
  const auto& fresnel=*find_knob("water_surface_fresnel");
  CHECK(!choice_available(fresnel,1,false,false,~0u));
  CHECK(!choice_available(fresnel,1,false,true,~0u));
  CHECK(choice_available(fresnel,1,true,true,~0u));
  CHECK_EQ(find_knob("exp_hair_groom_crowd")->choices[1].label,"3.5 million segments");
  CHECK_EQ(find_knob("exp_hair_groom_crowd")->choices[2].label,"1.8 million segments");
  CHECK(std::string(find_knob("exp_hair_groom")->cost.gpu).find("ms")!=std::string::npos);
  // 5m: no startup latch any more; one live decision per frame (common/hair_live.h) from both hot keys.
  const auto source=read_file(BG3RTX_SOURCE_DIR "/layer/hair_primary.cpp");
  CHECK(source.find("g_startup_enabled = cfg_int(\"rt_hair_groom_primary\", 0) != 0")==std::string::npos);
  CHECK(source.find("cfg_hot(CfgHot::rt_hair_groom) != 0 && cfg_hot(CfgHot::rt_hair_groom_primary) != 0")!=std::string::npos);
  CHECK(source.find("g_live.observe(")!=std::string::npos);
}

static void test_apply_modes() {
  for(const auto& k:kKnobs) {
    CHECK(k.apply!=Apply::Unspecified);
    CHECK(apply_label(k.apply)[0]!=0);
    for(int c=0;c<choice_count(k);++c) {
      CHECK(k.choices[c].apply!=Apply::Unspecified);
      CHECK(apply_label(k.choices[c].apply)[0]!=0);
      CHECK(knob_apply(k,c)==k.choices[c].apply);
    }
  }
  CHECK_EQ(apply_label(Apply::Live),"Applies after saving");
  CHECK_EQ(apply_label(Apply::Hitch),"Applies after saving; may briefly pause");
  CHECK_EQ(apply_label(Apply::Restart),"Restart the game to apply");
  // Persisted startup resources cannot be added by a core reload (core/gi.cpp).
  CHECK(key_change_needs_restart("rt_hair_physical_origin","0","1"));
  CHECK(!key_change_needs_restart("rt_hair_physical_origin","1","0"));
  for (const auto* key : {"rt_hair_pool_trim"}) {
    const auto& knob = *find_knob(std::string("exp_") + (key + 3));
    CHECK(knob.experimental == (std::string(key) != "rt_hair_pool_trim"));
    CHECK(knob.dev_only);
    CHECK_EQ(code_default(key), "0");
    CHECK(!key_change_needs_restart(key, "0", "1"));
    for(int preset=0;preset<kPresetCount;++preset)CHECK(knob.preset[preset]==(std::string(key)=="rt_hair_pool_trim" && preset==3 ? 1 : 0));
    for(int choice=0;choice<2;++choice)CHECK(knob_apply(knob,choice)==Apply::Live);
  }
  // Player trial toggles are visible, default-off and live in both directions.
  // exp_water_compose_shift graduated to Ultra (wf9 2026-11-03).
  CHECK(!find_knob("exp_water_compose_shift")->experimental && find_knob("exp_water_compose_shift")->preset[3] == 1);
  for (const auto* id : {"rr_post",
                         "exp_hair_groom"}) {
    const auto& k=*find_knob(id);
    // exp_hair_groom is RTX Hair's strands-in-RT part since 0.9.5: still hidden, no longer experimental, so the release
    // RTX Hair card can raise it (settings::raise_needs).
    CHECK((std::string(id)=="exp_hair_groom" ? !k.experimental : k.experimental) && !knob_visible(k,false) && k.dev_only);
    CHECK(k.choices[0].apply==Apply::Live || k.choices[0].apply==Apply::Hitch);
    CHECK(k.choices[1].apply==Apply::Live || k.choices[1].apply==Apply::Hitch);
    for(int p=0;p<kPresetCount;++p)CHECK(k.preset[p]==0);
  }
  CHECK_EQ(get(on_map(*find_knob("rr_post"),0),"rr_post"),"1");
  CHECK_EQ(get(on_map(*find_knob("rr_post"),1),"rr_post"),"0");
  // rt_native_hair On is a startup reservation (the 88-byte capture layout, layer/geocapture.cpp; alphatest.cpp refuses
  // it live): settings_test checks it with the other restart keys. Off and the rest are live.
  CHECK(!key_change_needs_restart("rt_native_hair","1","0"));
  for(const char* key : {"rt_native_scalp","rt_hair_groom","rr_post"}) {
    CHECK(!key_change_needs_restart(key,"0","1"));
    CHECK(!key_change_needs_restart(key,"1","0"));
  }
  CHECK(find_knob("exp_native_coverage")->choices[2].dev);
  CHECK(key_change_needs_restart("rt_bvh_split","0","1"));
  CHECK(!key_change_needs_restart("rt_water_compose","0","0"));
  for (int c = 0; c < 4; ++c) CHECK(knob_apply(*find_knob("exp_hidden_surface"), c) == Apply::Restart);
  for (int c = 0; c < 3; ++c) CHECK(knob_apply(*find_knob("sun_shadows"), c) == Apply::Live);
  CHECK(knob_apply(*find_knob("exp_water"),0)==Apply::Live);
  CHECK(knob_apply(*find_knob("exp_water"),3)==Apply::Restart);
}

static void test_master_ab_coverage() {
  // Live master overrides must cover the independent forward-water and primary-hair
  // routes too: their device capabilities can stay enabled after rt becomes zero.
  const auto util = read_file(BG3RTX_SOURCE_DIR "/layer/util.cpp");
  const auto begin = util.find("kAbOffKeys[] = {");
  CHECK(begin != std::string::npos);
  if (begin == std::string::npos) return;
  const auto keys = util.substr(begin, util.find("};", begin) - begin);
  for (const char* key : {"rt", "gi", "rt_reflections", "rt_shadows", "rt_local_shadows",
                          "rt_emissive", "sharc", "rt_water_geometry", "rt_water_reflections", "rt_hair_groom"})
    CHECK(keys.find(std::string("\"") + key + "\"") != std::string::npos);
  // These parent gates are why the child effect keys need no duplicate override.
  const auto water = read_file(BG3RTX_SOURCE_DIR "/core/water.cpp");
  for (const char* child : {"compose", "shadows", "ls", "refr"}) {
    const auto at = water.find(std::string("bool ") + child + "_wanted()");
    CHECK(at != std::string::npos);
    if (at == std::string::npos) continue;
    CHECK(water.substr(at, water.find('\n', at) - at).find("&& water_rf_wanted()") != std::string::npos);
  }
  const auto host_water = read_file(BG3RTX_SOURCE_DIR "/layer/water.cpp");
  CHECK(host_water.find("bool water_wanted() { return g_dd && rt_enabled() && cfg_hot(CfgHot::rt_water_geometry) != 0;") != std::string::npos);
  const auto hair = read_file(BG3RTX_SOURCE_DIR "/layer/hair_primary.cpp");
  // 5m: strands_on reads the per-frame live decision, which takes rt_hair_groom from cfg_hot (A/B and rt_hair gate it).
  CHECK(hair.find("return g_live_on.load(std::memory_order_acquire) && g_header.b != VK_NULL_HANDLE;") != std::string::npos);
  CHECK(hair.find("const bool requested = cfg_hot(CfgHot::rt_hair_groom) != 0") != std::string::npos);
}

static void test_retired_rejected_controls() {
  for (const char* id : {"rr_hair_resolve", "exp_cascade_static_only", "perf_hitmat_lists", "perf_hook_state", "perf_submit_batch"}) {
    CHECK(find_knob(id) == nullptr);
    CHECK(schema_json().find(id) == std::string::npos);
  }
  for (const char* key : {"rr_hair_resolve", "rt_cascade_static_only"}) CHECK(code_default(key) == nullptr);
  for (const char* key : {"perf_hitmat_lists", "perf_hook_state", "perf_submit_batch"}) {
    CHECK_EQ(code_default(key), "0");
    for (int p=0;p<kPresetCount;++p) { Map preset; for (const auto& kv : expand_preset(p)) preset[kv.first]=kv.second; CHECK(preset.count(key) == 0); }
    Map release=code_defaults(); release[key]="1"; release["dev"]="0";
    enforce_release_policy(release); CHECK_EQ(get(release,key),"0");
    Map developer=code_defaults(); developer[key]="1"; developer["dev"]="1";
    enforce_release_policy(developer); CHECK_EQ(get(developer,key),"1");
  }
  CHECK(find_knob("rt_scene_compact_holds") == nullptr);
  CHECK_EQ(code_default("rt_scene_compact_holds"), "1");
  for (int p=0; p<kPresetCount; ++p) {
    Map preset; for (const auto& kv : expand_preset(p)) preset[kv.first]=kv.second;
    CHECK_EQ(get(preset,"rt_scene_compact_holds"),"1");
  }
  Map release=code_defaults(); release["rt_scene_compact_holds"]="0";
  enforce_release_policy(release); CHECK_EQ(get(release,"rt_scene_compact_holds"),"1");
  Map developer=release; developer["dev"]="1"; developer["rt_scene_compact_holds"]="0";
  enforce_release_policy(developer); CHECK_EQ(get(developer,"rt_scene_compact_holds"),"0");
  CHECK(find_knob("rt_compact_hit_state") == nullptr);
  CHECK_EQ(code_default("rt_compact_hit_state"), "1");
  for (int p=0; p<kPresetCount; ++p) {
    Map preset; for (const auto& kv : expand_preset(p)) preset[kv.first]=kv.second;
    CHECK_EQ(get(preset,"rt_compact_hit_state"),"1");
  }
  release=code_defaults(); release["rt_compact_hit_state"]="0";
  enforce_release_policy(release); CHECK_EQ(get(release,"rt_compact_hit_state"),"1");
  developer=release; developer["dev"]="1"; developer["rt_compact_hit_state"]="0";
  enforce_release_policy(developer); CHECK_EQ(get(developer,"rt_compact_hit_state"),"0");
  CHECK(find_knob("gi_far_roof_early") == nullptr);
  CHECK_EQ(code_default("gi_far_roof_early"), "1");
  for (int p=0; p<kPresetCount; ++p) {
    Map preset; for (const auto& kv : expand_preset(p)) preset[kv.first]=kv.second;
    CHECK_EQ(get(preset,"gi_far_roof_early"),"1");
  }
  release=code_defaults(); release["gi_far_roof_early"]="0";
  enforce_release_policy(release); CHECK_EQ(get(release,"gi_far_roof_early"),"1");
  developer=release; developer["dev"]="1"; developer["gi_far_roof_early"]="0";
  enforce_release_policy(developer); CHECK_EQ(get(developer,"gi_far_roof_early"),"0");
  CHECK(find_knob("rf_compact_probe_state") == nullptr);
  CHECK_EQ(code_default("rf_compact_probe_state"), "1");
  for (int p=0; p<kPresetCount; ++p) {
    Map preset; for (const auto& kv : expand_preset(p)) preset[kv.first]=kv.second;
    CHECK_EQ(get(preset,"rf_compact_probe_state"),"1");
  }
  release=code_defaults(); release["rf_compact_probe_state"]="0";
  enforce_release_policy(release); CHECK_EQ(get(release,"rf_compact_probe_state"),"1");
  developer=release; developer["dev"]="1"; developer["rf_compact_probe_state"]="0";
  enforce_release_policy(developer); CHECK_EQ(get(developer,"rf_compact_probe_state"),"0");
  const Map defaults=code_defaults();
  const Map legacy=parse_ini("rr_hair_resolve=1\nrt_cascade_static_only=1\nperf_hitmat_lists=1\nperf_hook_state=1\nperf_submit_batch=1\n");
  CHECK(knob_values(merge_layers({&defaults,&legacy})) == knob_values(merge_layers({&defaults})));
}

static void test_retired_hair_ini() {
  const char* keys[] = {"rt_hair_gi_cull", "rt_hair_visibility", "rt_hair_cheap", "rt_hair_gi_mean"};
  const Map defaults = code_defaults();
  const std::string schema = schema_json();
  for (const char* key : keys) {
    CHECK(code_default(key) == nullptr);
    CHECK(find_knob(std::string("exp_") + (key + 3)) == nullptr);
    CHECK(schema.find(key) == std::string::npos);
  }
  // Legacy overrides, even enabled ones, are inert unknown keys in every preset.
  for (int p = 0; p < kPresetCount; ++p) {
    for (const char* value : {"0", "1"}) {
      const std::string clean = std::string("preset=") + kPresetId[p] + "\ngi_strength=0.63\n";
      std::string legacy = clean;
      for (const char* key : keys) legacy += std::string(key) + "=" + value + "\n";
      Map old = parse_ini(legacy), current = parse_ini(clean);
      std::vector<std::string> notes;
      Map loaded = merge_layers({&defaults, &old}, &notes);
      const Map expected = merge_layers({&defaults, &current});
      CHECK(notes.empty());
      CHECK(knob_values(loaded) == knob_values(expected));
      for (const char* key : keys) {
        CHECK_EQ(get(loaded, key), value);
        loaded.erase(key);
      }
      CHECK(loaded == expected);
    }
  }
}

static void test_consolidation_policy() {
  Map m; apply_layer(m, parse_ini("preset=high\nrt_omm=0\n"));
  CHECK_EQ(get(m, "rt_omm"), "0");
  CHECK_EQ(get(m, "rt_omm_dyn"), "0");
  enforce_release_policy(m); CHECK_EQ(get(m, "rt_omm"), "0");
  namespace ab = bg3::experimental_ab;
  const auto& fresnel = *find_knob("water_surface_fresnel");
  Map shown; apply_layer(shown, parse_ini("preset=high\nexperimental_options=1\nrt_water_surface_fresnel=1\n"));
  CHECK(presentation_values(shown, false, true)[knob_index("water_surface_fresnel")] == 1);
  CHECK(presentation_values(shown, false)[knob_index("water_surface_fresnel")] == -1);
  ab::Selection selection;
  selection.touch(fresnel, 1); CHECK(!selection.pending);
  selection.touch(fresnel, 1, true); CHECK(!selection.pending); // Startup-only On remains excluded.
  m.clear(); m["experimental_options"] = "1";
  KVList keys; selection.append(keys); knob_kvs(fresnel, 0, keys);
  for (const auto& kv : keys) m[kv.first] = kv.second;
  std::string indicator;
  m["ab_target"] = fresnel.id; m["ab_choice"] = "1";
  CHECK(!ab::flip(m, indicator)); // A stale Fresnel target must not bypass restart safety.
  m["experimental_options"] = "0"; CHECK(!ab::flip(m, indicator));
  CHECK(!ab::eligible(*find_knob("exp_omm"), 1, true));
  // Only the live FG pacing candidate and the strand edge resolve (5n) can be selected as opt-in A/B targets.
  for (const char* id : kOptInKnobs)
    for (int c = 1; c < choice_count(*find_knob(id)); ++c)
      CHECK(ab::eligible(*find_knob(id), c, true) == (std::string(id)=="fg_destroy_wait_exact" || std::string(id)=="exp_hair_strand_aa"));
  const auto& live = *find_knob("exp_hair_groom");
  selection.touch(live, 1, true); CHECK(!selection.pending);
  CHECK(!opt_in_knob(live) && !knob_visible(live, false, true));

}

static void test_release_migration() {
  const std::vector<std::string> expected = {"rr", "rt_geometry", "sun_shadows", "gi", "local_shadows",
    "reflections", "frame_generation", "rt_intensity", "fps_cap", "reflex", "exp_water", "dlss5_nr",
    "exp_hidden_surface", "exp_gi_rt_pipeline", "exp_gi_rt_pipeline_reorder",
    "scene_handout",   // Low-latency scene: Performance, On in High and Ultra (user decision 2026-11-14)
    "box_lights", "rr_post_temporal", "exp_native_coverage",
    "exp_hair_groom_primary",   // RTX Hair: a release Lighting control since 0.9.5 (user request, 2026-11-08)
    "hair_distant_detail",   // RTX Hair detail at distance (user request, 2026-11-10)
    "hair_motion_stability",   // RTX Hair motion stability (user request, 2026-11-10)
    "detailed_logging"};
  std::vector<std::string> visible;
  for (const auto& k : kKnobs) {
    if (knob_visible(k, false)) { visible.push_back(k.id); CHECK(std::string(k.category) != "Advanced"); }
    else for (int c = 0; c < choice_count(k); ++c) {
      CHECK(!choice_available(k, c, false, true, ~0u));
      CHECK(choice_available(k, c, true, true, ~0u));
    }
  }
  CHECK(visible == expected);
  // Release opt-in (experimental_options=1): listed unqualified knobs only, never rejected ones.
  for (const char* id : kOptInKnobs) {
    const Knob* k = find_knob(id);
    CHECK(k && k->dev_only && !knob_visible(*k, false) && knob_visible(*k, false, true));
    if (k) CHECK(choice_available(*k, 1, false, true, ~0u, true) && !choice_available(*k, 1, false, true, ~0u));
  }
  for (const char* id : {       "exp_omm", "exp_vt_alpha_masks", "rr_post", "exp_water_compose_shift", "exp_hair_pool_trim", "exp_ls_exact_k",
       "exp_hit_reference", "exp_hair_primary_passes"})
    CHECK(find_knob(id) && !opt_in_knob(*find_knob(id)) && !knob_visible(*find_knob(id), false, true));
  {
    Map opt = parse_ini("dev=0\npreset=ultra\nrt_water_surface_fresnel=1\nrt_hair_groom=1\nperf_submit_batch=1\n");
    Map m = code_defaults(); apply_layer(m, opt);
    CHECK_EQ(get(m, "rt_water_surface_fresnel"), "0"); CHECK_EQ(get(m, "rt_hair_groom"), "0");
    opt["experimental_options"] = "1"; m = code_defaults(); apply_layer(m, opt);
    CHECK_EQ(get(m, "rt_water_surface_fresnel"), "1"); CHECK_EQ(get(m, "rt_hair_groom"), "0"); // post-release
    CHECK_EQ(get(m, "perf_submit_batch"), "0");
    Map again = m; enforce_release_policy(again); CHECK(again == m);
  }
  Map stale;
  // A realistic old user file: every hidden candidate selected, including diagnostics.
  for (const auto& k : kKnobs) if (k.dev_only) {
    KVList kvs; knob_kvs(k, choice_count(k) - 1, kvs);
    for (const auto& kv : kvs) stale[kv.first] = kv.second;
  }
  stale["dev"] = "0"; stale["rr_post"] = "0";
  stale["perf_submit_batch"] = "1"; stale["perf_hook_state"] = "1";
  stale["rt_water_rf_edge"] = "1"; stale["rt_water_rr_hitdist"] = "1";
  for (int p = 0; p < kPresetCount; ++p) {
    stale["preset"] = kPresetId[p];
    Map m = code_defaults(); apply_layer(m, stale);
    for (const auto& k : kKnobs) if (k.dev_only) {
      int want = 0;
      std::string id = k.id;
      if ((id == "exp_omm" || id == "exp_vt_alpha_masks") && (p == kHigh || p == kUltra)) want = 1;
      if ((id == "exp_water_compose_shift" || id == "exp_hair_pool_trim" ||
           id == "exp_ls_exact_k") && p == kUltra) want = 1;
      if (id == "exp_assetdb_level_vote" && p != kLow) want = 1;   // user decision 2026-11-24: where RT sun shadows are on
      CHECK(knob_value(k, m) == want);
    }
    CHECK_EQ(get(m, "perf_submit_batch"), "0"); CHECK_EQ(get(m, "perf_hook_state"), "0");
    CHECK(!m.count("rt_water_rf_edge") && !m.count("rt_water_rr_hitdist"));
    Map again = m; enforce_release_policy(again); CHECK(again == m);
    Map reloaded = code_defaults();
    apply_layer(reloaded, parse_ini(render_user_ini("rt_hair_groom_primary=1\nrt_compact_hit_state=0\n",
      p, presentation_values(m, false))));
    CHECK_EQ(get(reloaded, "rt_compact_hit_state"), "1");
    CHECK(knob_values(reloaded) == knob_values(m));
  }
  Map m = code_defaults();
  apply_layer(m, parse_ini("preset=high\nrt_native_hair=1\nrt_native_scalp=1\nrt_hair_pool_trim=0\n"));
  CHECK_EQ(get(m, "rt_hair_pool_trim"), "1"); CHECK_EQ(get(m, "rt_omm"), "1");
  CHECK_EQ(get(m, "rt_vt_alpha_masks"), "1");
  for (const char* preset : {"high", "ultra"}) {
    for (const char* override : {"rt_alpha=0\n", "rt_build=0\n"}) {
      m = code_defaults();
      apply_layer(m, parse_ini(std::string("preset=") + preset + "\n" + override));
      CHECK_EQ(get(m, "rt_omm"), "0"); CHECK_EQ(get(m, "rt_vt_alpha_masks"), "0");
    }
  }
  for (int level : {1, 2}) {
    m = code_defaults();
    KVList pairs; knob_kvs(*find_knob("exp_hidden_surface"), level, pairs);
    Map layer; for (const auto& kv : pairs) layer[kv.first] = kv.second;
    apply_layer(m, layer);
    for (const char* key : {"rt_hit_material", "rt_hit_material_instanced", "rt_hit_material_wind_rgb",
         "rt_emissive", "rt_hit_emission"}) CHECK_EQ(get(m, key), "1");
  }
  m = code_defaults();
  apply_layer(m, parse_ini("preset=ultra\nls_box=1\nls_box_honour_shadow=0\nls_shadowed=1\nrt_native_tileset=1\nrf_hit_gi=1\nrt_hit_emission=2\n"));
  CHECK_EQ(get(m, "ls_box"), "2"); CHECK_EQ(get(m, "ls_box_honour_shadow"), "1");
  CHECK_EQ(get(m, "ls_shadowed"), "3"); CHECK_EQ(get(m, "rt_native_tileset"), "0");
  CHECK_EQ(get(m, "rf_hit_gi"), "0"); CHECK_EQ(get(m, "rt_hit_emission"), "1");
  // Audit every visible knob with a hidden choice. Partial raw files must migrate too.
  std::vector<std::string> hidden_choices;
  for (const auto& k : kKnobs) if (knob_visible(k, false))
    for (int c = 0; c < choice_count(k); ++c)
      if (!choice_visible(k, c, false)) {
        CHECK(!knob_keys(k).empty());
        hidden_choices.push_back(k.id);
      }
  CHECK(hidden_choices == (std::vector<std::string>{"local_shadows", "exp_hidden_surface",
    "box_lights", "exp_native_coverage"}));
  for (int p = 0; p < kPresetCount; ++p) {
    for (const char* samples : {"0", "1"}) for (const char* enabled : {"0", "1"}) {
      Map layer = parse_ini("dev=0\nls_shadowed=1\n");
      layer["preset"] = kPresetId[p]; layer["ls_samples"] = samples;
      layer["rt_local_shadows"] = enabled;
      m = code_defaults(); apply_layer(m, layer);
      CHECK_EQ(get(m, "ls_shadowed"), std::string(samples) == "0" ? "3" : "0");
      CHECK_EQ(get(m, "ls_samples"), samples); CHECK_EQ(get(m, "rt_local_shadows"), enabled);
      CHECK(knob_value(*find_knob("local_shadows"), m) != 3);
      Map again = m; enforce_release_policy(again); CHECK(again == m);
      layer["dev"] = "1"; m = code_defaults(); apply_layer(m, layer);
      CHECK_EQ(get(m, "ls_shadowed"), "1");
    }
    for (const char* raw : {"ls_box=1\nls_box_honour_shadow=0\n", "rt_native_tileset=1\nrt_native_hair=0\n",
         "rf_hit_shade=1\n", "rf_hit_gi=1\n", "rt_hit_emission=2\n"}) {
      Map layer = parse_ini(raw); layer["dev"] = "0"; layer["preset"] = kPresetId[p];
      m = code_defaults(); apply_layer(m, layer);
      CHECK(get(m, "ls_box") != "1"); CHECK_EQ(get(m, "rt_native_tileset"), "0");
      CHECK_EQ(get(m, "rf_hit_shade"), "0"); CHECK_EQ(get(m, "rf_hit_gi"), "0");
      CHECK(get(m, "rt_hit_emission") != "2");
      Map again = m; enforce_release_policy(again); CHECK(again == m);
      layer["dev"] = "1"; m = code_defaults(); apply_layer(m, layer);
      for (const auto& kv : parse_ini(raw)) CHECK_EQ(get(m, kv.first.c_str()), kv.second);
    }
    m = code_defaults();
    apply_layer(m, parse_ini(std::string("dev=0\npreset=") + kPresetId[p] + "\nls_k=2\nls_rest_samples=4\n"));
    CHECK_EQ(get(m, "ls_k"), p == kUltra ? "1" : "0");
    CHECK_EQ(get(m, "ls_rest_samples"), "1");
  }
  for (const char* override : {"rt_local_shadows=0\n", "ls_samples=1\nls_shadowed=0\n", "rt_build=0\n"}) {
    m = code_defaults(); apply_layer(m, parse_ini(std::string("dev=0\npreset=ultra\n") + override));
    CHECK_EQ(get(m, "ls_k"), "0");
  }
  stale["dev"] = "1"; m = code_defaults(); apply_layer(m, stale);
  for (const auto& kv : stale) CHECK_EQ(get(m, kv.first.c_str()), kv.second);
}

// RTX Hair detail at distance (hair_distant_detail, user request 2026-11-10): one release control for the pixel LOD keys
// (docs/RTX_HAIR_PRIMARY.md 5v). Off / 1/4 / 1/8 write rt_hair_pixel_lod and rt_hair_pixel_lod_small_keep; live; Off in
// every preset and in data/release.ini, but a selected 1/4 or 1/8 survives the release policy.
static void test_hair_distant_detail() {
  const Knob* k = find_knob("hair_distant_detail");
  CHECK(k && !k->dev_only && !k->experimental && k->kind == Kind::Choice && knob_visible(*k, false));
  if (!k) return;
  CHECK_EQ(k->category, "Lighting");
  CHECK(choice_count(*k) == 3);
  const char* labels[3] = {"Full", "1/4 (Standard)", "1/8 (Sharper)"};
  const char* want[3] = {"rt_hair_pixel_lod=0 ", "rt_hair_pixel_lod=1 rt_hair_pixel_lod_small_keep=0.25 ",
                         "rt_hair_pixel_lod=1 rt_hair_pixel_lod_small_keep=0.125 "};
  for (int c = 0; c < 3; ++c) {
    CHECK_EQ(k->choices[c].label, labels[c]);
    KVList kvs; knob_kvs(*k, c, kvs);
    std::string s; for (const auto& kv : kvs) s += kv.first + "=" + kv.second + " ";
    CHECK_EQ(s, want[c]);
    CHECK(transition_apply(*k, (c + 1) % 3, c) == Apply::Live);
    CHECK_EQ(choice_maturity(*k, c), "qualified");
  }
  // The 1/4 choice is the layer's own default keep (common/hair_groom_budget.h kPixelLodSmallKeep).
  CHECK_EQ(code_default("rt_hair_pixel_lod_small_keep"), "0.25");
  for (const char* key : {"rt_hair_pixel_lod", "rt_hair_pixel_lod_small_keep"})
    CHECK(!key_change_needs_restart(key, "0", "1") && !key_change_needs_restart(key, "0.25", "0.125"));
  for (int p = 0; p < kPresetCount; ++p) CHECK(preset_values(p)[knob_index("hair_distant_detail")] == 0);
  CHECK(knob_value(*k, code_defaults()) == 0);

  // Release: the packaged files read Off; each selection reads back after the policy (rt_hair_pixel_lod is not pinned).
  const Map release = parse_ini(read_file(BG3RTX_SOURCE_DIR "/bg3rtx.ini") + read_file(BG3RTX_SOURCE_DIR "/data/release.ini"));
  for (int c = 0; c < 3; ++c) {
    Map user = parse_ini("preset=ultra\n");
    KVList kvs; knob_kvs(*k, c, kvs); for (const auto& kv : kvs) user[kv.first] = kv.second;
    Map m = code_defaults(); apply_layer(m, release); apply_layer(m, user);
    CHECK_EQ(get(m, "dev"), "0");
    CHECK(knob_value(*k, m) == c);
    Map again = m; enforce_release_policy(again); CHECK(again == m);
  }
  Map m = code_defaults(); apply_layer(m, release); apply_layer(m, parse_ini("preset=high\n"));
  CHECK(knob_value(*k, m) == 0);
  // A file with only the on key (no keep) reads 1/4, the code default keep.
  m = code_defaults(); apply_layer(m, release); apply_layer(m, parse_ini("rt_hair_pixel_lod=1\n"));
  CHECK(knob_value(*k, m) == 1);
}

// RTX Hair motion stability (hair_motion_stability, user request 2026-11-10): Off / On = rt_hair_mv_card 0 / 2 (5y; mode 1
// disproved, not exposed). On needs a restart (specialization 1049 at pipeline creation), Off is live; On in High and
// Ultra, Off in Low and Medium; a release player's selection survives the release policy either way.
static void test_hair_motion_stability() {
  const Knob* k = find_knob("hair_motion_stability");
  CHECK(k && !k->dev_only && !k->experimental && k->kind == Kind::Choice && knob_visible(*k, false));
  if (!k) return;
  CHECK_EQ(k->category, "Lighting");
  CHECK(choice_count(*k) == 2);
  const char* want[2] = {"rt_hair_mv_card=0 ", "rt_hair_mv_card=2 "};
  for (int c = 0; c < 2; ++c) {
    KVList kvs; knob_kvs(*k, c, kvs);
    std::string s; for (const auto& kv : kvs) s += kv.first + "=" + kv.second + " ";
    CHECK_EQ(s, want[c]);
    CHECK_EQ(choice_maturity(*k, c), "qualified");
  }
  CHECK(transition_apply(*k, 0, 1) == Apply::Restart && transition_apply(*k, 1, 0) == Apply::Live);
  CHECK(key_change_needs_restart("rt_hair_mv_card", "0", "2") && !key_change_needs_restart("rt_hair_mv_card", "2", "0"));
  // RTX Hair On writes rt_hair_groom_nearest: its trace is compiled in at pipeline creation (turning it on needs a restart).
  CHECK(key_change_needs_restart("rt_hair_groom_nearest", "0", "1") && !key_change_needs_restart("rt_hair_groom_nearest", "1", "0"));
  // Hair shadows On reserves the native-hair capture layout at startup (off is live); Detailed logging is latched at start.
  CHECK(key_change_needs_restart("rt_native_hair", "0", "1") && !key_change_needs_restart("rt_native_hair", "1", "0"));
  CHECK(key_change_needs_restart("detailed_logging", "0", "1") && key_change_needs_restart("detailed_logging", "1", "0"));
  // On in High and Ultra (user decision 2026-11-11: hm1 210705, hf2 000619), Off in Low and Medium.
  for (int p = 0; p < kPresetCount; ++p)
    CHECK(preset_values(p)[knob_index("hair_motion_stability")] == (p == kHigh || p == kUltra ? 1 : 0));
  CHECK(knob_value(*k, code_defaults()) == 1);   // High = the developer defaults
  const Map release = parse_ini(read_file(BG3RTX_SOURCE_DIR "/bg3rtx.ini") + read_file(BG3RTX_SOURCE_DIR "/data/release.ini"));
  for (int c = 0; c < 2; ++c) {
    Map user = parse_ini("preset=ultra\n");
    KVList kvs; knob_kvs(*k, c, kvs); for (const auto& kv : kvs) user[kv.first] = kv.second;
    Map m = code_defaults(); apply_layer(m, release); apply_layer(m, user);
    CHECK_EQ(get(m, "dev"), "0");
    CHECK(knob_value(*k, m) == c);
    Map again = m; enforce_release_policy(again); CHECK(again == m);
  }
  // Mode 1 (disproved) is not a choice: a file with it reads as custom.
  Map m = code_defaults(); apply_layer(m, release); apply_layer(m, parse_ini("rt_hair_mv_card=1\n"));
  CHECK(knob_value(*k, m) == -1);
  // A release player: the preset the launcher saves writes On for High and Ultra, Off for
  // Low and Medium; the release profile alone (no preset in the player's file) follows bg3rtx.ini (High): On.
  for (int p = 0; p < kPresetCount; ++p) {
    m = code_defaults(); apply_layer(m, release); apply_layer(m, parse_ini(std::string("preset=") + kPresetId[p] + "\n"));
    CHECK(knob_value(*k, m) == (p == kHigh || p == kUltra ? 1 : 0));
  }
  m = code_defaults(); apply_layer(m, release);
  CHECK(knob_value(*k, m) == 1);
}

// Low-latency scene (scene_handout, user decision 2026-11-14, handout_qual): a normal Performance control (not an opt-in
// knob), Off / On = rt_scene_handout_layout 0 / 1 with rt_scene_handout 0 / 2. On needs a restart, Off is live. Off in Low
// and Medium, On in High and Ultra. No release pin turns it off and the release policy leaves the selection alone.
static void test_scene_handout() {
  const Knob* k = find_knob("scene_handout");
  CHECK(k && !k->dev_only && !k->experimental && k->kind == Kind::Choice && knob_visible(*k, false) && !opt_in_knob(*k));
  if (!k) return;
  CHECK_EQ(k->category, "Performance");
  CHECK(choice_count(*k) == 2);
  const char* want[2] = {"rt_scene_handout_layout=0 rt_scene_handout=0 ", "rt_scene_handout_layout=1 rt_scene_handout=2 rt_scene_handout_hit_wait=1 "};
  for (int c = 0; c < 2; ++c) {
    KVList kvs; knob_kvs(*k, c, kvs);
    std::string s; for (const auto& kv : kvs) s += kv.first + "=" + kv.second + " ";
    CHECK_EQ(s, want[c]);
    CHECK_EQ(choice_maturity(*k, c), "qualified");
  }
  CHECK(transition_apply(*k, 0, 1) == Apply::Restart && transition_apply(*k, 1, 0) == Apply::Live);
  for (int p = 0; p < kPresetCount; ++p)
    CHECK(preset_values(p)[knob_index("scene_handout")] == (p == kHigh || p == kUltra ? 1 : 0));
  CHECK(knob_value(*k, code_defaults()) == 1);   // High = the developer defaults
  const Map release = parse_ini(read_file(BG3RTX_SOURCE_DIR "/bg3rtx.ini") + read_file(BG3RTX_SOURCE_DIR "/data/release.ini"));
  CHECK(release.count("rt_scene_handout") && release.at("rt_scene_handout") == "2");   // no release pin turns it off
  CHECK_EQ(get(code_defaults(), "rt_scene_handout_hit_wait"), "1");
  {  // a player file written by the launcher before the fix (two keys), and one with a stale 0: both load with the fix
    for (const char* old : {"preset=ultra\nrt_scene_handout_layout=1\nrt_scene_handout=2\n",
                            "preset=ultra\nrt_scene_handout_layout=1\nrt_scene_handout=2\nrt_scene_handout_hit_wait=0\n"}) {
      Map m = code_defaults(); apply_layer(m, release); apply_layer(m, parse_ini(old)); enforce_release_policy(m);
      CHECK_EQ(get(m, "rt_scene_handout_hit_wait"), "1");
      CHECK(knob_value(*k, m) == 1);
    }
  }
  // A release player per preset: a file with only a preset line (the existing user files) gets On in High and Ultra
  // at the next game start without any edit, Off in Low and Medium.
  for (int p = 0; p < kPresetCount; ++p) {
    Map m = code_defaults(); apply_layer(m, release); apply_layer(m, parse_ini(std::string("preset=") + kPresetId[p] + "\n"));
    CHECK_EQ(get(m, "dev"), "0");
    const bool on = p == kHigh || p == kUltra;
    CHECK(knob_value(*k, m) == (on ? 1 : 0));
    CHECK_EQ(get(m, "rt_scene_handout_layout"), on ? "1" : "0");
    CHECK_EQ(get(m, "rt_scene_handout"), on ? "2" : "0");
    CHECK_EQ(get(m, "rt_scene_handout_hit_wait"), "1");   // the handout never drops the native hit-material work
    Map again = m; enforce_release_policy(again); CHECK(again == m);
    // experimental_options=0 or 1 does not change it
    for (const char* e : {"0", "1"}) {
      Map x = code_defaults(); apply_layer(x, release);
      apply_layer(x, parse_ini(std::string("preset=") + kPresetId[p] + "\nexperimental_options=" + e + "\n"));
      CHECK(knob_value(*k, x) == (on ? 1 : 0));
    }
  }
  // The player's own choice survives in every preset, and a release profile alone follows bg3rtx.ini (High): On.
  for (int c = 0; c < 2; ++c) {
    Map user = parse_ini("preset=ultra\n");
    KVList kvs; knob_kvs(*k, c, kvs); for (const auto& kv : kvs) user[kv.first] = kv.second;
    Map m = code_defaults(); apply_layer(m, release); apply_layer(m, user);
    CHECK(knob_value(*k, m) == c);
  }
  Map m = code_defaults(); apply_layer(m, release);
  CHECK(knob_value(*k, m) == 1);
}

// 0.9.5-beta shipped with the release control RTX Hair inert: the reset of the developer-only exp_hair_* knobs undid
// the keys its On choice writes (rt_hair_groom and nine more). The selected choice of a release control now wins.
static void test_release_rtx_hair() {
  const Knob& hair = *find_knob("exp_hair_groom_primary");
  CHECK(!hair.dev_only && knob_visible(hair, false));
  // Keys a developer-only knob's reset writes, with the knob.
  Map owner;
  for (const auto& k : kKnobs) if (k.dev_only) {
    KVList kvs; knob_kvs(k, 0, kvs);
    for (const auto& kv : kvs) owner[kv.first] = k.id;
  }
  std::string zeroed;
  for (const KV& kv : hair.choices[1].kv) if (kv.key && owner.count(kv.key)) zeroed += std::string(kv.key) + "<" + owner[kv.key] + " ";
  CHECK_EQ(zeroed, "rt_hair_groom<exp_hair_groom rt_hair_groom_shadow_t<exp_hair_groom_shadow_t rt_hair_groom_ao_t<exp_hair_groom_ao_t "
    "rt_hair_groom_cascade_drop<exp_hair_groom_cascade_drop rt_hair_fibre<exp_hair_fibre rt_hair_fibre_gi<exp_hair_fibre_gi "
    "rt_hair_fibre_spec<exp_hair_fibre_spec rt_hair_fibre_mapped<exp_hair_fibre_mapped rr_hair_guides<exp_rr_hair_guides "
    "rt_hair_physical_origin<exp_hair_physical_origin rt_hair_coverage_union<exp_hair_coverage_union "
    "rt_hair_coverage_confirm<exp_hair_coverage_confirm rt_hair_slot_stable<exp_hair_slot_stable "
    "rt_hair_live_warmup<exp_hair_live_warmup rt_hair_groom_nearest<exp_hair_groom_nearest "
    "rt_hair_header_cam_gpu<exp_hair_header_cam_gpu rt_hair_header_scene_pass<exp_hair_header_scene_pass "
    "rt_hair_coverage_keep<exp_hair_coverage_keep ");
  // The rule's footprint: the only choice of a release control that writes a developer-reset key to another value.
  std::string touched;
  for (const auto& k : kKnobs) if (!k.dev_only && k.kind == Kind::Choice)
    for (int c = 0; c < choice_count(k); ++c) {
      bool differs = false;
      for (const KV& kv : k.choices[c].kv) if (kv.key && owner.count(kv.key)) {
        KVList off; knob_kvs(*find_knob(owner[kv.key].c_str()), 0, off);
        for (const auto& o : off) if (o.first == kv.key && !same_value(o.second, kv.value)) differs = true;
      }
      if (differs) touched += std::string(k.id) + ":" + k.choices[c].id + " ";
    }
  CHECK_EQ(touched, "exp_hair_groom_primary:on ");

  const Map release = parse_ini(read_file(BG3RTX_SOURCE_DIR "/bg3rtx.ini") + read_file(BG3RTX_SOURCE_DIR "/data/release.ini"));
  auto merged = [&](Map user, bool dev = false) {
    user["preset"] = "ultra"; user["experimental_options"] = "1";
    if (dev) user["dev"] = "1";
    Map m = code_defaults(); apply_layer(m, release); apply_layer(m, user);
    Map again = m; enforce_release_policy(again); CHECK(again == m);
    return m;
  };
  // On (the user's 0.9.5-beta file): the whole bundle survives; strand keys outside it are still reset.
  Map on = on_map(hair, 1); on["rt_hair_groom_tips"] = "1"; on["rt_hair_shared_key"] = "1";
  Map m = merged(on);
  CHECK_EQ(get(m, "dev"), "0"); CHECK(knob_value(hair, m) == 1);
  for (const KV& kv : hair.choices[1].kv) if (kv.key) CHECK_EQ(std::string(kv.key) + "=" + get(m, kv.key), std::string(kv.key) + "=" + kv.value);
  CHECK_EQ(get(m, "rt_hair_groom_tips"), "0"); CHECK_EQ(get(m, "rt_hair_shared_key"), "0");
  {   // 6k: a file written before 2026-11-14 may hold the six removed strand keys. It loads, the keys are carried and
      // read by nothing (no default, no knob, no choice writes them), and the bundle is whole.
    static const char* const removed[] = {"rt_hair_stale_publish", "rt_hair_row_stable", "rt_hair_watchdog_draw",
                                          "rt_hair_watchdog_one_key", "rt_hair_swap_latch", "rt_hair_coverage_min_pixels"};
    Map old_file = on_map(hair, 1);
    for (const char* key : removed) old_file[key] = "1";
    const Map with = merged(old_file), without = merged(on_map(hair, 1));
    CHECK(knob_value(hair, with) == 1);
    for (const auto& kv : without) CHECK_EQ(kv.first + "=" + get(with, kv.first.c_str()), kv.first + "=" + kv.second);
    CHECK(with.size() == without.size() + 6);
    const Map defaults = code_defaults();
    for (const char* key : removed) {
      CHECK(!defaults.count(key));
      for (const auto& k : kKnobs)
        for (int c = 0; c < choice_count(k); ++c)
          for (const KV& kv : k.choices[c].kv) CHECK(!kv.key || std::string(kv.key) != key);
    }
    for (const char* id : {"exp_hair_watchdog_draw", "exp_hair_row_stable", "exp_hair_watchdog_one_key", "exp_hair_swap_latch",
                           "exp_hair_coverage_min_pixels"})
      CHECK(find_knob(id) == nullptr);
  }
  CHECK_EQ(get(m, "rt_hair"), "1");   // the Ctrl+Shift+F7 master is a separate key (layer/util.cpp hair_gated)
  {   // Release 0.9.6 (user decision 2026-11-15: RTX Hair ships Off, opt-in). In every preset and without a user file
      // the control is Off and no bundle key is on; turning it On from the launcher keeps all 27 keys of today's bundle
      // in every preset, with and without "Show experimental options" (0.9.5-beta: the release policy undid it).
    int bundle = 0;
    for (const KV& kv : hair.choices[1].kv) if (kv.key) ++bundle;
    CHECK(bundle == 27);
    for (const int p : {-1, int(kLow), int(kMedium), int(kHigh), int(kUltra)}) {
      Map user; if (p >= 0) user["preset"] = kPresetId[p];
      Map fresh = code_defaults(); apply_layer(fresh, release); if (p >= 0) apply_layer(fresh, user);
      CHECK_EQ(get(fresh, "dev"), "0"); CHECK(knob_value(hair, fresh) == 0);
      for (const KV& kv : hair.choices[1].kv) if (kv.key) CHECK_EQ(std::string(kv.key) + "=" + get(fresh, kv.key), std::string(kv.key) + "=0");
      CHECK_EQ(get(fresh, "rt_hair_pixel_lod"), "0");
      CHECK_EQ(get(fresh, "rt_hair_mv_card"), p == kLow || p == kMedium ? "0" : "2");   // motion stability: High, Ultra (and the packaged default)
      for (const char* diag : {"rt_hair_dense_sample", "rt_hair_card_fill", "rt_hair_groom_async", "rt_as_chunk_fit",
                                "gi_far_roof_emission", "rt_mesh_pool_trim_move"})
        CHECK_EQ(std::string(diag) + "=" + get(fresh, diag), std::string(diag) + "=0");
      // confirmed by the user 2026-11-21: these four qualified keys ship on in every preset.
      for (const char* on_key : {"rt_hold_pack_base", "rt_hair_header_early", "rt_as_size_class", "rt_cascade_keep_refused"})
        CHECK_EQ(std::string(on_key) + "=" + get(fresh, on_key), std::string(on_key) + "=1");
      if (p < 0) continue;
      for (const char* opt : {"0", "1"}) {
        Map on_user = on_map(hair, 1); on_user["preset"] = kPresetId[p]; on_user["experimental_options"] = opt;
        on_user["rt_hair_dense_sample"] = "1"; on_user["rt_hair_card_fill"] = "1";   // a stale diagnostic and a developer knob
        Map r = code_defaults(); apply_layer(r, release); apply_layer(r, on_user);
        CHECK(knob_value(hair, r) == 1);
        for (const KV& kv : hair.choices[1].kv) if (kv.key) CHECK_EQ(std::string(kPresetId[p]) + opt + ":" + kv.key + "=" + get(r, kv.key), std::string(kPresetId[p]) + opt + ":" + kv.key + "=" + kv.value);
        CHECK_EQ(get(r, "rt_hair_dense_sample"), "0"); CHECK_EQ(get(r, "rt_hair_card_fill"), "0");
        Map again = r; enforce_release_policy(again); CHECK(again == r);
      }
    }
  }
  // Off with the rest of the bundle left at 1: every developer-owned key is reset, as before.
  Map off = on; off["rt_hair_groom_primary"] = "0"; off["rt_hair_capture"] = "0";
  m = merged(off);
  CHECK(knob_value(hair, m) == 0);
  for (const KV& kv : hair.choices[1].kv) if (kv.key && owner.count(kv.key)) CHECK_EQ(std::string(kv.key) + "=" + get(m, kv.key), std::string(kv.key) + "=0");
  // A stale raw key without the release control: still reset.
  { Map stale; stale["rt_hair_groom"] = "1"; m = merged(stale); }
  CHECK_EQ(get(m, "rt_hair_groom"), "0"); CHECK(knob_value(hair, m) == 0);
  // dev=1: the policy does not run.
  m = merged(off, true);
  CHECK_EQ(get(m, "rt_hair_groom"), "1"); CHECK_EQ(get(m, "rt_hair_fibre"), "1");
  // Upgrade (complete_marked_choices): a file the launcher wrote before 2026-11-10 has RTX Hair On without the four
  // keys the bundle gained. They load as the choice's values, with no launcher save.
  static const char* const grown[] = {"rt_hair_coverage_union", "rt_hair_coverage_confirm", "rt_hair_slot_stable", "rt_hair_live_warmup",
                                      "rt_hair_groom_nearest", "rt_hair_header_cam_gpu", "rt_hair_header_scene_pass",
                                      "rt_hair_coverage_keep"};
  Map old_on = on_map(hair, 1);
  for (const char* key : grown) CHECK(old_on.erase(key) == 1);
  m = merged(old_on);
  CHECK(knob_value(hair, m) == 1);
  for (const KV& kv : hair.choices[1].kv) if (kv.key) CHECK_EQ(std::string(kv.key) + "=" + get(m, kv.key), std::string(kv.key) + "=" + kv.value);
  { Map only; only["rt_hair_groom_primary"] = "1"; m = merged(only); }   // the mark alone: the whole bundle
  for (const KV& kv : hair.choices[1].kv) if (kv.key) CHECK_EQ(std::string(kv.key) + "=" + get(m, kv.key), std::string(kv.key) + "=" + kv.value);
  // A key the file sets keeps the file's value (an A/B of one bundle key survives a load).
  { Map ab = old_on; ab["rt_hair_coverage_union"] = "0"; m = merged(ab); }
  CHECK_EQ(get(m, "rt_hair_coverage_union"), "0"); CHECK_EQ(get(m, "rt_hair_slot_stable"), "1");
  CHECK(knob_value(hair, m) == 1);
  // RTX Hair off, with or without the old keys: the four stay 0.
  { Map old_off = old_on; old_off["rt_hair_groom_primary"] = "0"; old_off["rt_hair_capture"] = "0"; m = merged(old_off); }
  for (const char* key : grown) CHECK_EQ(std::string(key) + "=" + get(m, key), std::string(key) + "=0");
  m = merged(Map{});
  for (const char* key : grown) CHECK_EQ(std::string(key) + "=" + get(m, key), std::string(key) + "=0");
  CHECK(knob_value(hair, m) == 0);
  // dev=1: nothing is completed.
  m = merged(old_on, true);
  for (const char* key : grown) CHECK_EQ(std::string(key) + "=" + get(m, key), std::string(key) + "=0");
  // The mark must be in the file that lacks the keys: a later file without it completes nothing, and a file whose
  // keys already match a choice is left alone.
  {
    Map base = code_defaults(), first, second;
    first["rt_hair_groom_primary"] = "1"; first["rt_hair_coverage_union"] = "0"; first["experimental_options"] = "1";
    second["fps_cap"] = "58";
    apply_layer(base, first); apply_layer(base, second);
    CHECK_EQ(get(base, "rt_hair_coverage_union"), "0"); CHECK_EQ(get(base, "rt_hair_coverage_confirm"), "1");
  }
}

static void test_stats_window() {
  int period = 0, token = 0, seen = 0;
  const auto cfg = [&](const char* key, int) { return std::string(key) == "rt_stats_period_frames" ? period : token; };
  CHECK(bg3::stats_window::period(cfg, 120) == 120);
  CHECK(bg3::stats_window::period(cfg, 300) == 300);
  token = 9;
  CHECK(!bg3::stats_window::reset(cfg, seen)); // release path ignores reset requests
  period = 60;
  CHECK(bg3::stats_window::period(cfg, 300) == 60);
  CHECK(bg3::stats_window::reset(cfg, seen));
  CHECK(!bg3::stats_window::reset(cfg, seen)); // one reset per acknowledged token
  token = 10;
  CHECK(bg3::stats_window::reset(cfg, seen));
  token = 0;
  CHECK(!bg3::stats_window::reset(cfg, seen)); // restoring defaults is not a request
  CHECK_EQ(code_default("rt_stats_period_frames"), "0");
  CHECK_EQ(code_default("rt_stats_reset"), "0");
}

static void test_release_fg_diagnostics() {
  const char* const captures[] = {"fg_snap", "fg_snap_any", "fg_snap_full", "pan_capture", "pan_prepare", "pan_inputs", "pan_edge",
    "replay_pack", "fg_log_presents", "fg_log_camera", "sl_log_barriers", "log_presents", "log_procs",
    "sl_verbose", "sl_dev", "fg_only_interpolated"};
  const char* const statistics[] = {"rt_stats", "ls_stats", "rf_stats", "cpu_timing", "rt_stats_period_frames", "rt_stats_reset"};
  for (int detailed=0; detailed<=1; ++detailed) {
    Map stale=code_defaults(); stale["dev"]="0"; stale["detailed_logging"]=std::to_string(detailed);
    stale["fg"]="3"; stale["fps_cap"]="58"; stale["reflex"]="2"; stale["fg_input_copy"]="1";
    stale["geo_capture"]="1"; stale["rt_primary_check"]="1"; stale["rt_primary_epoch"]="1";
    stale["rt_primary_identity"]="1"; stale["rt_primary_fade_class"]="1"; stale["rr_post_check"]="1";
    for (const char* key:captures) stale[key]="120";
    for (const char* key:statistics) stale[key]="120";
    Map release=stale; enforce_release_policy(release);
    for (const char* key:captures) CHECK_EQ(get(release,key),"0");
    for (const char* key:statistics) CHECK_EQ(get(release,key), detailed ? "120" : "0");
    CHECK_EQ(get(release,"fg"),"3"); CHECK_EQ(get(release,"fps_cap"),"58");
    CHECK_EQ(get(release,"reflex"),"2"); CHECK_EQ(get(release,"fg_input_copy"),"1");
    CHECK_EQ(get(release,"geo_capture"),"1");
    for (const char* key:{"rt_primary_check","rt_primary_epoch","rt_primary_identity","rt_primary_fade_class","rr_post_check"})
      CHECK_EQ(get(release,key),"0");
    if (detailed) {
      // Saving Detailed logging On for the next start cannot enable statistics
      // in a running process whose startup-latched value remains Off.
      release["detailed_logging"]="0"; enforce_release_policy(release);
      for (const char* key:statistics) CHECK_EQ(get(release,key),"0");
    }
    Map developer=stale; developer["dev"]="1"; enforce_release_policy(developer);
    for (const char* key:captures) CHECK_EQ(get(developer,key),"120");
    for (const char* key:statistics) CHECK_EQ(get(developer,key),"120");
  }
}

static void test_detailed_logging() {
  const auto* k = find_knob("detailed_logging");
  CHECK(k && !k->dev_only && k->apply == Apply::Restart);
  CHECK_EQ(k->label, "Detailed logging");
  CHECK_EQ(k->desc, "Writes extra performance and diagnostic details to the log for bug reports. Leave it off for normal play.");
  CHECK_EQ(k->category, "Support");
  CHECK_EQ(code_default("detailed_logging"), "0");
  for (int p = 0; p < kPresetCount; ++p) {
    auto values = preset_values(p);
    CHECK(values[knob_index("detailed_logging")] == 0);
    values[knob_index("detailed_logging")] = 1;
    CHECK(matching_preset(values) == p);
    Map read = code_defaults();
    apply_layer(read, parse_ini(render_user_ini("", p, values)));
    CHECK_EQ(get(read, "detailed_logging"), "1");
    CHECK(matching_preset(knob_values(read)) == p);
  }
}

static void test_dlss5_native_setting() {
  const std::string runtime = "C:/DLSS #1/nvngx_dlssnr.dll";
  auto rendered_runtime = render_user_ini("", kHigh, preset_values(kHigh), {{"dlss5_nr_runtime", runtime}});
  CHECK_EQ(lookup(parse_ini(rendered_runtime), "dlss5_nr_runtime"), runtime);
  CHECK_EQ(lookup(parse_ini("dlss5_nr_runtime=\"C:/DLSS #1/nvngx_dlssnr.dll\" # comment\n"), "dlss5_nr_runtime"), runtime);
  const auto* k = find_knob("dlss5_nr");
  CHECK(k && k->experimental && !k->dev_only && k->apply == Apply::Restart);
  CHECK(k && !opt_in_knob(*k) && knob_visible(*k, false, true) && knob_visible(*k, false));
  CHECK_EQ(code_default("hotkey_rt_toggle"), "Ctrl+Shift+F9");
  CHECK_EQ(code_default("hotkey_dlss5"), "Ctrl+Shift+F8");
  CHECK_EQ(code_default("hotkey_rtx_hair"), "Ctrl+Shift+F7");
  CHECK_EQ(code_default("rt_hair"), "1");   // the RTX Hair live switch: on unless the hotkey or a file turns it off
  CHECK_EQ(code_default("dlss5_nr"), "0");
  CHECK_EQ(code_default("dlss5_nr_runtime"), "");
  CHECK_EQ(code_default("dlss5_nr_bypass"), "0");
  for (int p=0;p<kPresetCount;++p) CHECK(preset_values(p)[knob_index("dlss5_nr")] == 0);
  CHECK(key_change_needs_restart("dlss5_nr", "0", "1"));
  CHECK(key_change_needs_restart("dlss5_nr", "1", "0"));
  CHECK(key_change_needs_restart("dlss5_nr_runtime", "", "C:/runtime/nvngx_dlssnr.dll"));
  CHECK(!key_change_needs_restart("dlss5_nr_runtime", "same", "same"));
  Map released=code_defaults();released["dev"]="0";released["dlss5_nr"]="1";
  enforce_release_policy(released);CHECK_EQ(get(released,"dlss5_nr"),"1");
  released["experimental_options"]="1";released["dlss5_nr"]="1";
  enforce_release_policy(released);CHECK_EQ(get(released,"dlss5_nr"),"1");
}

// Review 2026-11-08 items 6/18 (docs/RTX_HAIR_PRIMARY.md 5j): one knob turns on the coherent strand path; every key
// that only acts with strands on screen is written only by choices that need that knob (directly or transitively).
static bool needs_knob(const Knob& k, int c, const char* id, int depth = 0) {
  if (depth > 8 || c < 0 || c >= choice_count(k)) return false;
  for (const Need& n : k.choices[c].need) {
    if (!n.knob) continue;
    if (std::string(n.knob) == id && n.min_choice >= 1) return true;
    const Knob* dep = find_knob(n.knob);
    if (dep && needs_knob(*dep, n.min_choice, id, depth + 1)) return true;
  }
  return false;
}
static void test_strand_bundle() {
  const Knob* p = find_knob("exp_hair_groom_primary");
  CHECK(p != nullptr);
  if (!p) return;
  const Map on = on_map(*p, 1);
  for (const char* key : {"rt_hair_groom_primary", "rt_hair_groom_primary_order", "rt_hair_groom_primary_current",
                          "rt_hair_primary_frame_tag", "rt_hair_groom_lod_keep", "rt_hair_primary_hold", "rt_hair_tangent_world",
                          // RTX Hair single option (user-tested set, 2026-11-08)
                          "rt_hair_groom", "rt_hair_groom_shadow_t", "rt_hair_groom_ao_t", "rt_hair_groom_cascade_drop",
                          "rt_hair_fibre", "rt_hair_fibre_gi", "rt_hair_fibre_spec", "rt_hair_fibre_mapped",
                          "rr_hair_guides", "rt_hair_physical_origin",
                          // 5u (live hs1 095322 and 103633, user decision 2026-11-10)
                          "rt_hair_coverage_union", "rt_hair_coverage_confirm", "rt_hair_slot_stable", "rt_hair_live_warmup",
                          // 5u (live hs1 133243)
                          "rt_hair_groom_nearest",
                          // 6g (user play log 2026-11-14; lives hc1 234025, hl1 000345 and 003637)
                          "rt_hair_header_cam_gpu",
                          // 6i (live hx1 190905: the decal pass took the header's label in 31-42 of 60 frames without it)
                          "rt_hair_header_scene_pass",
                          // 6k (live hx1 194658: "coverage stale" refusals 16-35 -> 0, entering head 10 -> 5 card frames)
                          "rt_hair_coverage_keep",
                          // r4-hitch (live r4-inn 030500: outward dolly p99 98-111 -> 40 ms). Confirmed by the user
                          // 2026-11-21.
                          "rt_hair_groom_async"}) {
    CHECK_EQ(std::string(key) + "=" + get(on, key), std::string(key) + "=1");
    CHECK_EQ(std::string(key) + "=" + code_default(key), std::string(key) + "=0");   // off by default
  }
  // Untested strand options stay out of the bundle.
  for (const char* key : {"rt_hair_groom_tips", "rt_hair_groom_coverage", "rt_hair_macro_normal", "rt_hair_coverage_footprint",
                          "rt_hair_card_fill", "rt_hair_dense_sample"})
    CHECK_EQ(std::string(key) + "=" + get(on, key), std::string(key) + "=<missing>");
  // 5m: the startup reservations left in the bundle (physical origins; since 5u also the nearest-strand trace). A game
  // started with RTX Hair off shows the restart banner for them (launcher ui_state::restart_count against the session
  // baseline); the rest of the bundle applies live.
  CHECK(key_change_needs_restart("rt_hair_physical_origin", "0", "1"));
  CHECK(!key_change_needs_restart("rt_hair_physical_origin", "1", "0"));
  {
    int restart_keys = 0;
    for (const KV& kv : p->choices[1].kv)
      if (kv.key && key_change_needs_restart(kv.key, "0", kv.value)) {
        ++restart_keys;
        // + rt_hair_groom_nearest (5u): its trace is compiled into the strand pipelines at their creation.
        CHECK(std::string(kv.key) == "rt_hair_physical_origin" || std::string(kv.key) == "rt_hair_groom_nearest");
      }
    CHECK(restart_keys == 2);
    for (const KV& kv : p->choices[0].kv) CHECK(!kv.key || !key_change_needs_restart(kv.key, "1", kv.value));
  }
  {  // the visible note says it is live, and when a restart is still needed
    std::string note = p->apply_note;
    for (char& ch : note) ch = char(tolower(static_cast<unsigned char>(ch)));
    CHECK(note.find("while playing") != std::string::npos && note.find("restart") != std::string::npos);
  }
  // The live switch rt_hair gates exactly this bundle (layer/util.cpp hair_gated): it is not part of it, and the bundle
  // holds every strand, strand-lighting and capture key.
  for (const KV& kv : p->choices[1].kv) CHECK(!kv.key || std::string(kv.key) != "rt_hair");
  CHECK_EQ(get(on, "rt_hair_capture"), "1");
  // A file with the full user-tested set reads as On (not custom), and saving it reproduces every key.
  {
    Map m = code_defaults();
    std::string ini = "dev=1\n";   // developer knob: release policy would reset it
    for (const KV& kv : p->choices[1].kv) if (kv.key) ini += std::string(kv.key) + "=" + kv.value + "\n";
    apply_layer(m, parse_ini(ini));
    CHECK(knob_value(*p, m) == 1);
  }
  CHECK(!p->experimental && !p->dev_only && p->choices[1].apply == Apply::Live);   // RTX Hair: release-visible since 0.9.5
  for (int pr = 0; pr < kPresetCount; ++pr) CHECK(p->preset[pr] == 0);   // strands stay off in every preset
  for (int pr = 0; pr < kPresetCount; ++pr) {
    Map preset;
    for (const auto& kv : expand_preset(pr)) preset[kv.first] = kv.second;
    CHECK(get(preset, "rt_hair_groom_primary") == "" || get(preset, "rt_hair_groom_primary") == "0");
  }
  // Saving RTX Hair On with the part knob exp_hair_fibre Off. Release (dev=0): the bundle wins, the whole bundle is saved
  // and loads back. Developer (dev=1): the saved part wins at load, and only that key differs.
  {
    std::vector<int> v = preset_values(kUltra);
    v[knob_index("exp_hair_groom_primary")] = 1;
    for (const auto& kv : p->choices[1].need) if (kv.knob) v[knob_index(kv.knob)] = std::max(v[knob_index(kv.knob)], kv.min_choice);
    const int fibre = knob_index("exp_hair_fibre");
    std::vector<int> loaded = v;   // the file as loaded: every part under the bundle reads On
    for (int i = 0; i < kKnobCount; ++i) {
      if (!kKnobs[i].dev_only) continue;
      KVList kvs; knob_kvs(kKnobs[i], 1, kvs);
      bool part = !kvs.empty();
      for (auto& kv : kvs) { bool in_bundle = false; for (const KV& b : p->choices[1].kv) if (b.key && kv.first == b.key && kv.second == b.value) in_bundle = true; part = part && in_bundle; }
      if (part) { v[i] = 1; loaded[i] = 1; }
    }
    v[fibre] = 0;
    Map release = code_defaults(); release["experimental_options"] = "1";
    Map saved = parse_ini(render_user_ini("", kUltra, v));
    Map m = release; apply_layer(m, saved);
    CHECK_EQ(get(m, "rt_hair_fibre"), "1"); CHECK(knob_value(*p, m) == 1);
    Map dev = code_defaults(); dev["dev"] = "1";
    const std::string text = render_user_ini("", kUltra, v, {{"dev", "1"}}, true, &loaded);
    saved = parse_ini(text);
    m = dev; apply_layer(m, saved);
    CHECK_EQ(get(m, "rt_hair_fibre"), "0");
    for (const KV& kv : p->choices[1].kv)
      if (kv.key && std::string(kv.key) != "rt_hair_fibre") CHECK_EQ(std::string(kv.key) + "=" + get(m, kv.key), std::string(kv.key) + "=" + kv.value);
    CHECK(knob_value(*p, m) == 1);
    CHECK(text.find("rt_hair_fibre=") == text.rfind("rt_hair_fibre="));   // written once
    // A part left alone while RTX Hair is turned On stays under the bundle; a file that already holds the part wins again.
    std::vector<int> untouched = v; untouched[fibre] = loaded[fibre] = 0;
    m = dev; apply_layer(m, parse_ini(render_user_ini("", kUltra, untouched, {{"dev", "1"}}, true, &loaded)));
    CHECK_EQ(get(m, "rt_hair_fibre"), "1");
    m = dev; apply_layer(m, parse_ini(render_user_ini("rt_hair_fibre=0\n", kUltra, untouched, {{"dev", "1"}}, true, &loaded)));
    CHECK_EQ(get(m, "rt_hair_fibre"), "0");
  }
  CHECK(knob_value(*p, parse_ini("rt_hair_groom_primary=1\n")) == 1);   // an old file migrates to the whole bundle
  CHECK(knob_value(*p, parse_ini("rt_hair_groom_primary=0\n")) == 0);
  // The bundle's individual keys are developer diagnostics (bg3rtx.ini only), no knob of their own.
  for (const char* id : {"exp_hair_primary_order", "exp_hair_primary_frame_tag", "exp_hair_groom_lod_keep", "exp_hair_tangent_world"})
    CHECK(find_knob(id) == nullptr);
  static const char* const strand_keys[] = {
      "rt_hair_groom_primary_order", "rt_hair_groom_primary_current", "rt_hair_primary_frame_tag", "rt_hair_primary_hold",
      "rt_hair_coverage_footprint", "rt_hair_tangent_world", "rt_hair_macro_normal", "rt_hair_groom_tips",
      "rt_hair_groom_coverage", "rt_hair_groom_cascade_drop", "rt_hair_primary_passes", "rt_hair_groom_shadow_t",
      "rt_hair_groom_ao_t", "rt_hair_fibre", "rt_hair_fibre_gi", "rt_hair_fibre_spec", "rt_hair_fibre_mapped"};
  int writers = 0;
  for (const Knob& k : kKnobs) {
    if (std::string(k.id) == p->id) continue;
    for (int c = 1; c < choice_count(k); ++c)
      for (const KV& kv : k.choices[c].kv) {
        if (!kv.key) continue;
        for (const char* sk : strand_keys)
          if (std::string(kv.key) == sk) {
            ++writers;
            if (!needs_knob(k, c, "exp_hair_groom_primary"))
              CHECK_EQ(std::string(k.id) + " choice " + k.choices[c].id + " writes " + sk + " without Strand hair on screen", "");
          }
      }
  }
  CHECK(writers > 0);
}

// Whole user files of earlier versions, loaded the way the release app loads them (bg3rtx.ini, data/release.ini, then
// the file). Every control the player sees reads back as one of its choices (never "Custom value kept"), saving
// writes a file that loads to the same choices, and saving that again changes nothing.
//   user_ini_20261101.ini (developer file, test_user_ini_migration above), launcher/user_hairtest8.ini (0.9.6-hairtest8:
//   RTX Hair On written before the three stability keys existed, experimental opt-in) and user_preset_only.ini.
static void test_old_user_files() {
  const Map release = parse_ini(read_file(BG3RTX_SOURCE_DIR "/bg3rtx.ini") + read_file(BG3RTX_SOURCE_DIR "/data/release.ini"));
  auto load = [&](const std::string& text) {
    Map m = code_defaults(); apply_layer(m, release); apply_layer(m, parse_ini(text));
    return m;
  };
  auto round_trip = [&](const std::string& name, const std::string& text, int preset, bool opt_in) {
    CHECK(!text.empty());
    const Map m = load(text);
    CHECK_EQ(get(m, "dev"), "0");
    CHECK(preset_from_id(get(parse_ini(text), "preset")) == preset);
    const std::vector<int> v = presentation_values(m, false, opt_in);
    for (int i = 0; i < kKnobCount; ++i)
      if (knob_visible(kKnobs[i], false, opt_in) && v[i] < 0) CHECK_EQ(name + ": " + kKnobs[i].id + " reads back as custom", "");
    const std::string saved = render_user_ini(text, preset, v);
    CHECK(presentation_values(load(saved), false, opt_in) == v);
    CHECK_EQ(render_user_ini(saved, preset, v), saved);   // a second save is a no-op
    return saved;
  };

  // The hairtest8 file, with two of the strand keys removed on 2026-11-14 added as a file of that time could hold them.
  const std::string hair8 = read_file(BG3RTX_SOURCE_DIR "/tests/fixtures/launcher/user_hairtest8.ini") +
                            "rt_hair_row_stable=1\nrt_hair_swap_latch=1\n";
  const Knob& hair = *find_knob("exp_hair_groom_primary");
  {
    const Map m = load(hair8);
    CHECK(knob_value(hair, m) == 1);
    // The bundle is whole on load, the keys added after the file was written included.
    for (const KV& kv : hair.choices[1].kv) if (kv.key) CHECK_EQ(std::string(kv.key) + "=" + get(m, kv.key), std::string(kv.key) + "=" + kv.value);
    for (const char* key : {"rt_hair_header_cam_gpu", "rt_hair_header_scene_pass", "rt_hair_coverage_keep"})
      CHECK(parse_ini(hair8).count(key) == 0);   // the fixture really predates them
    CHECK(knob_value(*find_knob("hair_motion_stability"), m) == 0);   // the player's explicit Off beats Ultra's On
    CHECK(knob_value(*find_knob("exp_hair_strand_aa"), m) == 2);      // opted in
    CHECK(knob_value(*find_knob("dlss5_nr"), m) == 1);
    CHECK(knob_value(*find_knob("fps_cap"), m) == 0);
    const std::string saved = round_trip("hairtest8", hair8, kUltra, true);
    const Map w = parse_ini(saved);
    for (const KV& kv : hair.choices[1].kv) if (kv.key) CHECK_EQ(std::string(kv.key) + "=" + get(w, kv.key), std::string(kv.key) + "=" + kv.value);
    // Removed keys are carried as written and select nothing; hotkeys and the runtime path survive.
    CHECK_EQ(get(w, "rt_hair_row_stable"), "1"); CHECK_EQ(get(w, "hotkey_dlss5"), "Ctrl+Shift+F6");
    CHECK(!get(w, "dlss5_nr_runtime").empty()); CHECK_EQ(get(w, "experimental_options"), "1");
    // Without the opt-in the same file keeps RTX Hair (a release control) and loses only the experimental option.
    Map plain = parse_ini(hair8); plain["experimental_options"] = "0";
    Map m0 = code_defaults(); apply_layer(m0, release); apply_layer(m0, plain);
    CHECK(knob_value(hair, m0) == 1); CHECK_EQ(get(m0, "rr_hair_strand_aa"), "0");
  }
  // A file that only names its preset: exactly the preset, for every preset, and saving adds no key.
  const std::string only = read_file(BG3RTX_SOURCE_DIR "/tests/fixtures/settings/user_preset_only.ini");
  CHECK(parse_ini(only).size() == 1);
  for (int p = 0; p < kPresetCount; ++p) {
    std::string text = only;
    const std::string from = "preset=high", to = std::string("preset=") + kPresetId[p];
    text.replace(text.find(from), from.size(), to);
    const Map m = load(text);
    const std::vector<int> v = knob_values(m), want = preset_values(p);
    for (int i = 0; i < kKnobCount; ++i)
      if (knob_visible(kKnobs[i], false) && v[i] != want[i])
        CHECK_EQ(std::string(kPresetId[p]) + ": " + kKnobs[i].id + "=" + std::to_string(v[i]), std::to_string(want[i]));
    const std::string saved = round_trip(std::string("preset-only ") + kPresetId[p], text, p, false);
    CHECK(parse_ini(saved).size() == 1);
  }
}

int main(int argc, char** argv) {
  if (argc > 1 && std::string(argv[1]) == "--write-schema") {
    std::ofstream f(BG3RTX_SOURCE_DIR "/data/settings_schema.json", std::ios::binary);
    f << schema_json();
    std::printf("wrote data/settings_schema.json\n");
    return 0;
  }
  {
    const auto* pacing=find_knob("fg_destroy_wait_exact");
    CHECK(pacing && pacing->experimental && pacing->apply==Apply::Live);
    CHECK(pacing && std::string(pacing->category)=="Advanced" && opt_in_knob(*pacing));
    CHECK_EQ(code_default("fg_destroy_wait_exact"),"0");
    for (int p=0;p<kPresetCount;++p) CHECK(preset_values(p)[knob_index("fg_destroy_wait_exact")]==0);
    Map fgtest=code_defaults();
    apply_layer(fgtest,parse_ini("preset=ultra\nexperimental_options=1\nfg_destroy_wait_exact=1\n"));
    CHECK_EQ(get(fgtest,"fg_destroy_wait_exact"),"1");
    apply_layer(fgtest,parse_ini("experimental_options=0\n"));
    CHECK_EQ(get(fgtest,"fg_destroy_wait_exact"),"0");
  }
  {
    const auto* metering=find_knob("fg_present_metering");
    CHECK(metering && metering->experimental && metering->apply==Apply::Restart);
    CHECK(metering && opt_in_knob(*metering) && std::string(metering->category)=="Advanced");
    CHECK_EQ(code_default("fg_present_metering"),"0");
    for (int p=0;p<kPresetCount;++p) CHECK(preset_values(p)[knob_index("fg_present_metering")]==0);
    CHECK(key_change_needs_restart("fg_present_metering","0","1"));
    CHECK(key_change_needs_restart("fg_present_metering","1","0"));
  }
  test_strand_bundle();
  test_old_user_files();
  test_release_rtx_hair();
  test_hair_distant_detail();
  test_hair_motion_stability();
  test_scene_handout();
  test_dlss5_native_setting();
  test_detailed_logging();
  test_release_fg_diagnostics();
  test_consolidation_policy();
  test_stats_window();
  test_release_migration();
  test_retired_rejected_controls();
  test_retired_hair_ini();
  test_master_ab_coverage();
  test_gui_review_safety();
  test_apply_modes();
  test_product_policy();
  test_parse();
  test_preset_expansion();
  test_layering();
  test_derived_rt_build();
  test_read_back();
  test_dev_ini_is_high();
  test_defaults_one_source();
  test_user_ini_writer();
  test_dependencies_and_caps();
  test_rendering_experiments();
  test_gui_levels();
  test_user_ini_migration();
  test_ultra_water();
  test_schema_file();
  std::printf("%d checks, %d failed\n", g_checks, g_failed);
  return g_failed;
}
