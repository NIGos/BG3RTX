// The one rule for paths in the layer: a path in a std::string is in the process's ANSI code page (CP_ACP), as every
// *A function and fopen of the static CRT read it; wide() is the only way to a wide path. Text written to the log is
// UTF-8 (log_text). Decoding ANSI paths as UTF-8 broke every shader below a folder such as C:\Users\Jose with an accent
// (hunt 3, I1). Paths the code page cannot hold use their 8.3 name; without one, the caller gets an error to log.
#pragma once
#include <windows.h>
#include <algorithm>
#include <mutex>
#include <set>
#include <string>

namespace bg3::paths {

inline std::wstring decode(const std::string& s, UINT page, DWORD flags = 0) {
  if (s.empty()) return {};
  const int n = MultiByteToWideChar(page, flags, s.data(), int(s.size()), nullptr, 0);
  std::wstring w(size_t(n > 0 ? n : 0), L'\0');
  if (n > 0) MultiByteToWideChar(page, flags, s.data(), int(s.size()), w.data(), n);
  return w;
}
inline std::string encode(const std::wstring& w, UINT page) {
  if (w.empty()) return {};
  const int n = WideCharToMultiByte(page, 0, w.data(), int(w.size()), nullptr, 0, nullptr, nullptr);
  std::string s(size_t(n > 0 ? n : 0), '\0');
  if (n > 0) WideCharToMultiByte(page, 0, w.data(), int(w.size()), s.data(), n, nullptr, nullptr);
  return s;
}

inline std::wstring wide(const std::string& ansi_path) { return decode(ansi_path, CP_ACP); }
inline std::string utf8(const std::wstring& w) { return encode(w, CP_UTF8); }
// Text from outside the layer (the launcher sends UTF-8): UTF-8 when it is valid, else ANSI.
inline std::wstring wide_text(const std::string& s) {
  std::wstring w = decode(s, CP_UTF8, MB_ERR_INVALID_CHARS);
  return w.empty() ? wide(s) : w;
}
// A log line as UTF-8: ANSI bytes (a path) are converted, ASCII and valid UTF-8 (DXC, Streamline) stay as they are.
inline std::string log_text(const std::string& line) {
  if (std::none_of(line.begin(), line.end(), [](char c) { return static_cast<unsigned char>(c) >= 0x80; })) return line;
  return utf8(wide_text(line));
}

// The ANSI form of `w` when it decodes back to the same path. A double-byte character with a separator as its second
// byte (code page 932) is refused too: the code splits paths at '\' bytes.
inline bool exact(const std::wstring& w, std::string& out) {
  const std::string s = encode(w, CP_ACP);
  if (wide(s) != w) return false;
  const auto sep = [](auto c) { return c == '\\' || c == '/'; };
  if (std::count_if(s.begin(), s.end(), sep) != std::count_if(w.begin(), w.end(), sep)) return false;
  out = s;
  return true;
}

struct Path {
  std::string path;    // ANSI; lossy when `error` says that no usable form exists
  std::string error;   // empty, or one UTF-8 log line
  bool lossless = true;
};
// `w` for the *A functions, with room for `reserve` more characters below MAX_PATH.
inline Path usable(const std::wstring& w, size_t reserve) {
  Path p;
  const auto fits = [&](const std::string& s) { return s.size() + reserve < MAX_PATH; };
  const bool same = exact(w, p.path);
  if (same && fits(p.path)) return p;
  // The 8.3 name of the longest part that exists (a file or folder still to be created keeps its own name).
  const bool prefixed = w.size() >= MAX_PATH && w[1] == L':';
  std::wstring shorter(32768, L'\0');
  DWORD n = 0;
  size_t end = w.size();
  while (n == 0 && end != std::wstring::npos && end > 3) {
    const std::wstring part = (prefixed ? L"\\\\?\\" : L"") + w.substr(0, end);
    n = GetShortPathNameW(part.c_str(), shorter.data(), DWORD(shorter.size()));
    if (n == 0) end = w.find_last_of(L"\\/", end - 1);
  }
  shorter.resize(n < shorter.size() ? n : 0);
  if (prefixed && shorter.size() > 4) shorter.erase(0, 4);
  if (!shorter.empty()) shorter += w.substr(end);
  std::string s;
  if (!shorter.empty() && exact(shorter, s) && fits(s)) {
    p.path = s;
    return p;
  }
  if (!same) {
    p.path = encode(w, CP_ACP);
    p.lossless = false;
    p.error = "[paths] ERROR: BG3RTX cannot use the folder \"" + utf8(w) + "\": its characters are not in this Windows' "
              "code page and it has no short (8.3) name. Use a folder with plain English letters.";
  } else {
    p.error = "[paths] ERROR: the folder \"" + utf8(w) + "\" is too long (" + std::to_string(w.size()) +
              " characters): some BG3RTX files cannot be opened. Use a shorter folder.";
  }
  return p;
}

// The file of a module, read wide with a buffer that grows (never truncated at MAX_PATH).
inline std::wstring module_file(HMODULE module) {
  std::wstring w(MAX_PATH, L'\0');
  for (;;) {
    const DWORD n = GetModuleFileNameW(module, w.data(), DWORD(w.size()));
    if (n < w.size()) { w.resize(n); return w; }
    w.resize(w.size() * 2);
  }
}

// A path in an environment variable (empty path: unset).
inline Path env(const char* name, size_t reserve) {
  const std::wstring key = wide(name);
  std::wstring w;
  for (DWORD n = GetEnvironmentVariableW(key.c_str(), nullptr, 0); n > w.size();) {
    w.resize(n);
    n = GetEnvironmentVariableW(key.c_str(), w.data(), DWORD(w.size()));
    if (n < w.size()) { w.resize(n); break; }
  }
  return w.empty() ? Path{} : usable(w, reserve);
}
// The same for a caller with a log: a problem is logged once per variable, and a path without a usable form is "".
inline std::string env_path(const char* name, size_t reserve, void (*log)(const char*, ...)) {
  const Path p = env(name, reserve);
  if (!p.error.empty()) {
    static std::mutex mu;
    static std::set<std::string> told;
    std::lock_guard<std::mutex> lock(mu);
    if (told.insert(name).second) log("%s (%s)", p.error.c_str(), name);
  }
  return p.lossless ? p.path : std::string();
}

}  // namespace bg3::paths
