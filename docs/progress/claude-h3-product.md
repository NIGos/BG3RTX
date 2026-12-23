## Launcher, installer and player guide fixes from the third review (branch claude/h3-product, ready to merge, 2026-12-23)
- Play is never refused for a value the player did not choose (P1; in the published 0.9.6 a fresh install could not be
  started from the launcher on a GPU before RTX 50). Values the known GPU cannot run are lowered with the clamp and
  dependency helpers, named in the notice and written at Play. An unknown GPU blocks nothing. Any option can be turned
  Off. Basic window and `--launch` follow the same rule. `hair_motion_stability` no longer needs linear swept spheres.
- GPU series from the PCI id first; Quadro RTX is Turing (P12). No DLSS on the GPU: the game's own upscaler stays (P11).
- An install folder the game's ANSI code page cannot hold is named by Setup, the launcher and `--launch`, with the way out
  (P2). The layer half (ANSI and 8.3 paths) is on claude/h3-infra.
- Shader preparation passes ANSI list paths, and never says "Ready" when it prepared nothing (P6).
- A row says when its choice has no effect yet: no ray-traced scene (Low), or Windows GPU scheduling off for Frame
  Generation (P3, D3). Rendering on Low is unchanged.
- One settings window per install; settings changed outside the window are loaded, not overwritten (P4).
- Reports keep the start and end of a log over 4 MB, at whole lines, redacted (P5). Redaction reads only lines that can hold
  private text: a 4 MB log took minutes before, the test now takes 2 s.
- Uninstall also removes the window state, the window's browser data and the DLSS 5 file the launcher copied (only when its
  log names that file); `-KeepSettings` keeps the game folder too (P8). Player guide texts corrected (P13).
- `--launch` shows a box only for errors and the folder warning (P9, P10). A dead WebView2 reloads once, then the basic
  window opens; two cards of one model need no choice (P14).
- Reflex texts say it works only while Frame Generation is on.
- Not done: remembering the choice between two different GPUs of equal rank (it no longer blocks Play). P7 needed no
  launcher change (wide command line already); the converter fix is on claude/h3-hair.
- Not run: Setup itself, the launcher window, the game. The WebView2 failure path, the single-window path and the Setup
  folder check are compiled only.
