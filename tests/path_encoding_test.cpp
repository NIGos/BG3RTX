// The layer below a folder with characters outside ASCII (common/path_encoding.h, layer/shaders.cpp, layer/shader_cache.cpp):
// real temporary folders, the real DXC and the real cache. Usage: path_encoding_test <0..2 | rules> <repository root>
#include "../layer/shaders.cpp"
#include <cstdarg>
#include <filesystem>
#include <fstream>

namespace bg3 {
static std::string test_root, test_bin, logs;
static std::mutex logs_mu;
const std::string& root_dir() { return test_root; }
const std::string& bin_dir() { return test_bin; }
int cfg_int(const char*, int fallback) { return fallback; }
void aftermath_note_spirv(const char*, const void*, size_t, const char*) {}
bool write_file(const std::string& path, const void* data, size_t size) {   // layer/util.cpp's: the ANSI CRT
  FILE* f = nullptr;
  if (fopen_s(&f, path.c_str(), "wb") != 0 || !f) return false;
  const bool ok = fwrite(data, 1, size, f) == size;
  return fclose(f) == 0 && ok;
}
void log(const char* fmt, ...) {
  char text[16384];
  va_list args;
  va_start(args, fmt);
  vsnprintf(text, sizeof text, fmt, args);
  va_end(args);
  std::lock_guard<std::mutex> lock(logs_mu);
  logs += paths::log_text(text) + "\n";
}
}  // namespace bg3

// Do not use assert: CTest runs release builds too.
#define CHECK(c) do { if (!(c)) { std::fprintf(stderr, "FAIL line %d: %s\n%s", __LINE__, #c, bg3::logs.c_str()); return 1; } } while (0)
namespace fs = std::filesystem;
using namespace bg3;

static int rules(const fs::path& source) {
  // ASCII stays byte for byte: the cache keys and DXC arguments of existing installs do not move.
  const std::string ascii = "C:\\Games\\BG3 RTX\\bin";
  CHECK(paths::usable(L"C:\\Games\\BG3 RTX\\bin", 64).path == ascii);
  CHECK(paths::wide(ascii) == L"C:\\Games\\BG3 RTX\\bin");
  CHECK(paths::log_text(ascii) == ascii);
  // Log lines: valid UTF-8 stays, ANSI bytes become UTF-8.
  const std::string utf8 = "caf\xc3\xa9";
  CHECK(paths::log_text(utf8) == utf8);
  if (GetACP() == 1252) CHECK(paths::log_text("caf\xe9") == utf8);
  CHECK(paths::wide_text(utf8) == L"caf\u00e9");
  // Characters without an ANSI or 8.3 form: one clear error, never a silent '?'.
  if (GetACP() != CP_UTF8) {
    const paths::Path p = paths::usable(L"Q:\\\u7528\u6237\\\u0411", 64);
    CHECK(!p.lossless && p.error.find("ERROR") != std::string::npos);
    CHECK(p.error.find("\xe7\x94\xa8") != std::string::npos);
    SetEnvironmentVariableW(L"BG3RTX_PATH_TEST", L"Q:\\\u7528\u6237\\\u0411");
    CHECK(paths::env_path("BG3RTX_PATH_TEST", 1, log).empty() && paths::env_path("BG3RTX_PATH_TEST", 1, log).empty());
    CHECK(logs.find("ERROR") != std::string::npos && logs.find("ERROR") == logs.rfind("ERROR"));   // logged once
  }
  // Too long for the *A functions: an error too, and the path is not cut.
  const std::wstring longer = L"Q:\\" + std::wstring(300, L'a');
  const paths::Path l = paths::usable(longer, 64);
  CHECK(l.lossless && !l.error.empty() && l.path.size() == longer.size());
  SetEnvironmentVariableW(L"BG3RTX_PATH_TEST", longer.c_str());
  CHECK(paths::env("BG3RTX_PATH_TEST", 1).path.size() == longer.size());
  // The 8.3 name, also below a folder that does not exist yet ("Program Files" has one even where new folders get none).
  wchar_t shorter[MAX_PATH];
  const DWORD n = GetShortPathNameW(L"C:\\Program Files", shorter, MAX_PATH);
  if (n && n < MAX_PATH && _wcsicmp(shorter, L"C:\\Program Files") != 0) {
    const std::string want = paths::encode(shorter, CP_ACP) + "\\bg3rtx-none";
    const paths::Path s = paths::usable(L"C:\\Program Files\\bg3rtx-none", MAX_PATH - 1 - want.size());
    CHECK(s.error.empty() && s.path == want);
  } else std::puts("path encoding: no 8.3 names here, the short form is not checked");
  // One rule: no other file of the layer decodes UTF-8 (savefilter.cpp writes a save name, not a path).
  for (const auto& e : fs::directory_iterator(source / "layer")) {
    if (!e.is_regular_file() || e.path().filename() == "savefilter.cpp") continue;
    std::ifstream f(e.path(), std::ios::binary);
    const std::string text((std::istreambuf_iterator<char>(f)), {});
    if (text.find("CP_UTF8") != std::string::npos) logs += e.path().string() + " uses CP_UTF8: use common/path_encoding.h\n";
    CHECK(text.find("CP_UTF8") == std::string::npos);
  }
  std::puts("path encoding: rules passed");
  return 0;
}

int main(int argc, char** argv) {
  SetPriorityClass(GetCurrentProcess(), BELOW_NORMAL_PRIORITY_CLASS);
  if (argc < 3) return 2;
  if (!std::strcmp(argv[1], "rules")) return rules(argv[2]);
  static const wchar_t* const kNames[] = {L"Jos\u00e9 Mu\u00f1oz", L"\u0418\u0433\u0440\u044b", L"\u7528\u6237 \u30e6\u30fc\u30b6\u30fc"};
  const int k = std::atoi(argv[1]);
  wchar_t temp[MAX_PATH];
  CHECK(GetTempPathW(MAX_PATH, temp));
  const fs::path base = std::wstring(temp) + L"bg3rtx-path-" + std::to_wstring(GetCurrentProcessId());
  const fs::path root = base / kNames[k];
  fs::create_directories(root / "shaders" / "inc");
  fs::create_directories(root / "common");
  struct Clean { fs::path p; ~Clean() { std::error_code e; fs::remove_all(p, e); } } clean{base};

  // The folder of a module there, as dir_of_module reads it.
  wchar_t sys[MAX_PATH];
  CHECK(GetSystemDirectoryW(sys, MAX_PATH));
  fs::copy_file(fs::path(sys) / "version.dll", root / "probe.dll");
  HMODULE probe = LoadLibraryExW((root / "probe.dll").c_str(), nullptr, DONT_RESOLVE_DLL_REFERENCES);
  CHECK(probe);
  const std::wstring module = paths::module_file(probe);
  FreeLibrary(probe);
  CHECK(fs::equivalent(fs::path(module).parent_path(), root));

  const paths::Path p = paths::usable(fs::path(module).parent_path().wstring(), 64);
  if (!p.lossless) {   // a volume without 8.3 names: the error is the correct result
    CHECK(!p.error.empty());
    std::printf("path encoding: no ANSI or 8.3 form of this folder here; error reported: %s\n", p.error.c_str());
    return 0;
  }
  CHECK(fs::equivalent(fs::path(paths::wide(p.path)), root));
  test_root = p.path;
  const std::string sdk = paths::env_path("VULKAN_SDK", 32, log);
  CHECK(!sdk.empty());
  test_bin = sdk + "\\Bin";
  SetEnvironmentVariableW(L"BG3RTX_SHADER_CACHE", (root / "cache").c_str());   // created by the layer

  // ANSI and wide functions agree on the folder.
  const auto put = [](const std::string& path, const std::string& text) { return write_file(path, text.data(), text.size()); };
  CHECK(put(test_root + "\\shaders\\entry.hlsl",
            "#include \"inc/value.hlsli\"\n#include \"../common/shared.h\"\nRWStructuredBuffer<uint> o;\n"
            "[numthreads(1,1,1)] void main() { o[0] = VALUE + SHARED; }\n"));
  CHECK(put(test_root + "\\shaders\\inc\\value.hlsli", "#define VALUE 5\n"));
  CHECK(put(test_root + "\\common\\shared.h", "#define SHARED 7\n"));
  CHECK(fs::exists(root / "shaders" / "entry.hlsl"));

  const auto tree = sc::Tree::from_disk(test_root, "");
  CHECK(tree->closure("shaders/entry.hlsl").size() >= 3);
  Bg3ShaderBlob blob{};
  CHECK(shader_get("entry.hlsl", "main", "cs_6_6", &blob));
  CHECK(g_compiled == 1 && g_hits == 0);
  CHECK(fs::exists(root / "cache" / "runtime"));
  // The stored SPIR-V is found again.
  {
    std::lock_guard<std::mutex> lock(g_mu);
    g_entries.clear();
  }
  CHECK(shader_get("entry.hlsl", "main", "cs_6_6", &blob));
  CHECK(g_compiled == 1 && g_hits == 1);
  // The launcher's list paths are UTF-8.
  CHECK(put(test_root + "\\list.txt", "entry.hlsl\tmain\tcs_6_6\n"));
  CHECK(precompile_list(paths::utf8((root / "list.txt").wstring()).c_str()).size() == 1);
  CHECK(precompile_list((test_root + "\\list.txt").c_str()).size() == 1);
  std::printf("path encoding: folder %d compiled, included, stored and loaded\n", k);
  std::fflush(stdout);
  return 0;
}
