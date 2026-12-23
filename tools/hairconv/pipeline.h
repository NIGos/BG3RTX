#pragma once
// One style through the converter (batch.process / hcap.reference), shared by the capture mode (main.cpp) and the
// all-styles mode (all.cpp).
#include "hairconv.h"

#include <filesystem>
#include <string>
#include <vector>

namespace hairconv {

constexpr const char* kVersion = "hairconv-1";

struct Rec {
  std::string name, verdict, asset, json;
  std::vector<std::string> reasons;
  int strands = 0;
  uint64_t bytes = 0;
  double seconds = 0;
  std::string index_id;   // 16 hex digits, every verdict (the layer's join key)
  int indices = 0;
};

struct Options {
  std::string out_dir;
  int threads = 4;
  bool full = true, accept_review = false;
};

// grid_ref: the mesh the atlas grid is detected on (LOD1 rows: their LOD0 mesh, batch.py read_cards); null = in.mesh.
// in.has_grid still overrides it. extra_json is appended to the record (", \"key\": value" pairs).
Rec process(const std::string& name, const Input& in, const Mesh* grid_ref, const Options& o, const std::string& extra_json = {});
Rec reject(const std::string& name, const std::string& reason, const std::string& extra_json = {});

// Exit code of a run in which a style could not be read or written: nothing is stored for it, the next run retries it.
constexpr int kExitIo = 5;
constexpr int kMaxWriteFailures = 3;   // in a row (disk full): the run stops instead of tracing styles it cannot save
// A failure of the disk or of a file in use, not of the style: never a verdict.
bool io_failure(const std::string& reason);
bool write_failure(const std::string& reason);
std::string io_message(size_t styles, bool writing);   // the last line of such a run
// A stored record that no longer holds: its groom file is gone from out_dir, or an older converter stored a passing
// I/O failure as a reject. The style is converted again; every other record stays valid.
bool stale(const std::string& record, const std::string& out_dir);

std::string json_escape(const std::string& s);
bool write_text(const std::filesystem::path& p, const std::string& text);   // tmp + rename
std::string read_text(const std::filesystem::path& p);

// bg3rtx_hairconv --all (all.cpp). argv after the program name, UTF-8; returns the exit code.
int run_all(int argc, char** argv);

}  // namespace hairconv
