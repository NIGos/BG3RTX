// bg3rtx_hairconv core against the Python reference (tools/hair_groom/hcap.py fixture): tests/fixtures/hairconv has
// cards.hcap (synthetic cards and mask, no game data), the reference record cards.json and the reference v3 groom.
// The native pipeline must give the same verdict, strand and segment counts and IoU/coverage/radiance (3 decimals),
// and a v3 groom whose decoded LODs equal the reference's: triangles, roots and segments exact, barycentrics within
// half a quantisation step, radii within the 16-bit log step.
#include "../tools/hairconv/hairconv.h"
#include "../common/hair_groom_v3.h"
#include "../common/hair_groom_lzms.h"

#include "../tools/hairconv/pipeline.h"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>

using namespace hairconv;
namespace hg = bg3::hair_groom;
#define CHECK(x) do { if (!(x)) { std::printf("FAIL %d: %s\n", __LINE__, #x); std::exit(1); } } while (0)

static std::string text(const std::filesystem::path& p) {
  std::ifstream f(p, std::ios::binary);
  return std::string((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
}
static double field(const std::string& j, const std::string& key, int index = -1) {
  size_t at = j.find("\"" + key + "\":");
  CHECK(at != std::string::npos);
  at = j.find(':', at) + 1;
  if (index >= 0) {
    at = j.find('[', at) + 1;
    for (int i = 0; i < index; ++i) at = j.find(',', at) + 1;
  }
  return std::strtod(j.c_str() + at + strspn(j.c_str() + at, " \n"), nullptr);
}

namespace fs = std::filesystem;
// The converter as the launcher starts it: a wide command line. Returns its exit code.
static int convert_with(const std::wstring& exe, const fs::path& captures, const fs::path& out, const fs::path& report) {
  std::wstring cmd = L"\"" + exe + L"\" \"" + captures.wstring() + L"\" --out \"" + out.wstring() + L"\" --report-dir \"" +
                     report.wstring() + L"\" --threads 2 --jobs 1 --check cheap";
  STARTUPINFOW si{sizeof si};
  PROCESS_INFORMATION pi{};
  CHECK(CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi));
  WaitForSingleObject(pi.hProcess, INFINITE);
  DWORD code = 1;
  GetExitCodeProcess(pi.hProcess, &code);
  CloseHandle(pi.hThread);
  CloseHandle(pi.hProcess);
  return int(code);
}
// Runs in folders the ANSI code page cannot hold; a deleted groom, a file in use, and states older versions wrote.
static void runs(const fs::path& fixture, const std::wstring& exe, const std::string& groom) {
  const fs::path dir = fs::temp_directory_path() / (L"hairconv_test_" + std::to_wstring(GetCurrentProcessId()));
  int folder = 0;
  for (const wchar_t* name : {L"Jos\u00e9 \u00dcber", L"\u0416\u0435\u043d\u044f", L"\u9aea \u0142"}) {
    const fs::path root = dir / name, captures = root / L"hair_capture", out = root / L"hair_grooms", rep = root / L"hair_batch";
    fs::create_directories(captures);
    fs::copy_file(fixture / "cards.hcap", captures / L"cards.hcap");
    const fs::path hgrm = out / groom, state = rep / "state.json";
    CHECK(convert_with(exe, captures, out, rep) == 0 && fs::exists(hgrm));
    CHECK(text(rep / "preparation.json").find("\"line\": \"1 of 1 styles ready") != std::string::npos);
    if (folder++) continue;   // the state rules once
    // Unchanged: nothing is converted again and the state stays as it is.
    const std::string good = text(state);
    const auto written = fs::last_write_time(hgrm);
    CHECK(convert_with(exe, captures, out, rep) == 0 && fs::last_write_time(hgrm) == written && text(state) == good);
    // The groom was deleted (or the state belongs to another install folder): converted again.
    fs::remove(hgrm);
    CHECK(convert_with(exe, captures, out, rep) == 0 && fs::exists(hgrm));
    CHECK(convert_with(exe, captures, root / L"other", rep) == 0 && fs::exists(root / L"other" / groom));
    // The groom is in use while a changed capture converts: exit code, no stored verdict, done by the next run.
    const auto touch = [&] { fs::last_write_time(captures / L"cards.hcap", fs::file_time_type::clock::now() + std::chrono::seconds(++folder)); };
    touch();
    HANDLE h = CreateFileW(hgrm.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    CHECK(h != INVALID_HANDLE_VALUE);
    CHECK(convert_with(exe, captures, out, rep) == kExitIo && text(state).find("reject") == std::string::npos);
    CHECK(text(rep / "preparation.json").find("\"state\": \"waiting\"") != std::string::npos);
    CloseHandle(h);
    CHECK(convert_with(exe, captures, out, rep) == 0 && text(state).find("\"verdict\": \"pass\"") != std::string::npos);
    // A capture in use is the same.
    touch();
    h = CreateFileW((captures / L"cards.hcap").c_str(), GENERIC_READ, 0, nullptr, OPEN_EXISTING, 0, nullptr);
    CHECK(h != INVALID_HANDLE_VALUE);
    CHECK(convert_with(exe, captures, out, rep) == kExitIo);
    CloseHandle(h);
    CHECK(convert_with(exe, captures, out, rep) == 0);
    // States of older versions, with the current key: a stored I/O failure is retried, a real reject stays.
    const std::string line = text(state), head = line.substr(0, line.find('\t', line.find('\t') + 1) + 1);
    for (const char* why : {"cannot replace C:\\\\x\\\\a.hgrm", "cards: unreadable", "no strands"}) {
      fs::remove(hgrm);
      std::ofstream(state, std::ios::binary) << head << "{\"name\": \"cards\", \"verdict\": \"reject\", \"reasons\": [\"" << why
                                             << "\"], \"tile_grid\": [8, 1]}\n";
      CHECK(convert_with(exe, captures, out, rep) == 0);
      CHECK(fs::exists(hgrm) == (std::string(why) != "no strands"));
    }
  }
  CHECK(io_failure("Shared.pak: truncated read") && io_failure("mask: a.dds: Textures.pak: cannot open part 1"));
  CHECK(!io_failure("silhouette IoU 0.50") && !io_failure("mask texture not found (a.dds)") && !io_failure("strand longer than 65535 points"));
  fs::remove_all(dir);
}

int wmain(int argc, wchar_t** argv) {
  CHECK(argc >= 3);
  const std::filesystem::path dir = argv[1];
  Input in;
  std::string error;
  CHECK(read_hcap(utf8_of(dir / "cards.hcap"), in, &error));
  const std::string ref = text(dir / "cards.json");
  int grid[2];
  double fit = 0;
  detect_tile_grid(in.mesh, grid, &fit);
  CHECK(grid[0] == int(field(ref, "tile_grid", 0)) && grid[1] == int(field(ref, "tile_grid", 1)));
  Report rep;
  Groom g = convert(in.mesh, in.mask, grid, rep, 4);
  int dropped = 0;
  g = dedupe(g, &dropped, 4);
  CHECK(int(g.strands()) == int(field(ref, "strands")) && int(g.points_count() - g.strands()) == int(field(ref, "segments")));
  if (dropped != int(field(ref, "dedupe_dropped")) || rep.cards != int(field(ref, "cards")))
    std::printf("dropped %d (ref %g), cards %d (ref %g)\n", dropped, field(ref, "dedupe_dropped"), rep.cards, field(ref, "cards"));
  CHECK(dropped == int(field(ref, "dedupe_dropped")) && rep.cards == int(field(ref, "cards")));
  Validation v = validate_full(in.mesh, in.mask, g, in.head, 4);
  for (int k = 0; k < 3; ++k) {
    CHECK(std::fabs(std::nearbyint(v.iou[k] * 1000) / 1000 - field(ref, "iou", k)) < 1e-9);
    CHECK(std::fabs(std::nearbyint(v.coverage[k] * 1000) / 1000 - field(ref, "coverage_delta", k)) < 1e-9);
    CHECK(std::fabs(std::nearbyint(v.radiance[k] * 1000) / 1000 - field(ref, "radiance_delta", k)) < 1e-9);
  }
  // The v3 groom against the reference file (written by the fixture whatever the verdict).
  char name[32];
  std::snprintf(name, sizeof name, "%016llx.hgrm", (unsigned long long)index_id(in.mesh));
  const std::string want = text(dir / name);
  CHECK(!want.empty());
  const std::filesystem::path out = std::filesystem::temp_directory_path() / ("hairconv_test_" + std::string(name));
  CHECK(write_v3(utf8_of(out), in.mesh, g, &error) > 0);
  const std::string got = text(out);
  std::filesystem::remove(out);
  hg::Asset ha, hb;
  CHECK(hg::parse_header((const uint8_t*)got.data(), got.size(), ha) && hg::parse_header((const uint8_t*)want.data(), want.size(), hb));
  CHECK(ha.index_id == hb.index_id && ha.position_id == hb.position_id && ha.lod_count == 3);
  for (uint32_t l = 0; l < 3; ++l) {
    std::vector<uint8_t> a, b;
    CHECK(hg::decode_v3_lod((const uint8_t*)got.data(), got.size(), l, hg::lzms_inflate, a));
    CHECK(hg::decode_v3_lod((const uint8_t*)want.data(), want.size(), l, hg::lzms_inflate, b));
    hg::Lod la, lb;
    uint64_t at = 0, bt = 0;
    CHECK(hg::parse_lod(a.data(), a.size(), at, ha.indices / 3, la) && hg::parse_lod(b.data(), b.size(), bt, hb.indices / 3, lb));
    CHECK(la.points == lb.points && la.segments == lb.segments);
    for (uint32_t i = 0; i < la.points; ++i) {
      CHECK(la.triangle[i] == lb.triangle[i] && la.root[i] == lb.root[i]);
      CHECK(std::fabs(la.bary[2 * i] - lb.bary[2 * i]) < 2e-5 && std::fabs(la.bary[2 * i + 1] - lb.bary[2 * i + 1]) < 2e-5);
      CHECK(std::fabs(la.radius[i] / lb.radius[i] - 1) < 4e-4);
    }
    for (uint32_t i = 0; i < la.segments; ++i) CHECK(la.segment[i] == lb.segment[i]);
  }
  runs(dir, argv[2], name);
  std::printf("hairconv: fixture matches the Python reference (%u strands, grid %dx%d)\n", g.strands(), grid[0], grid[1]);
  return 0;
}
