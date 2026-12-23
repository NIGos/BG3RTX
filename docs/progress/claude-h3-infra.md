## Layer infrastructure fixes from hunt 3 (branch claude/h3-infra, offline tests only, 2026-12-23)
- Paths (`common/path_encoding.h`): one rule. A path in a string is ANSI and is decoded as ANSI. Before, an accent in the
  install or user folder broke every shader, the shader cache and Streamline (decoded as UTF-8).
  Characters outside the code page use the 8.3 name; without one, one clear `[paths] ERROR` line in `bg3rtx.log`, which
  still opens beside the real folder. Paths over MAX_PATH are no longer cut in silence. The log is always UTF-8.
  ASCII installs: same strings, so the same cache keys and DXC arguments (golden key test passes).
- Core load: a failed load is tried again when the file changes, or after 1 s doubling to 60 s (was four times a second,
  with a copy and a queue wait each). The failed copy is deleted. No queue wait when no core runs.
- A core that faulted is no longer unloaded (a lock it held could hang the game). It stays in memory until the game exits.
- Tracker: shader modules, pipelines, framebuffers, render passes, update templates, command buffers, pools and swapchain
  images are forgotten before the driver destroys them (handle reuse on another thread). Swapchain images were never
  forgotten: after a resize a reused handle kept the old size.
- Device and instance creation retries start from our own layer link again (a retry with another layer below skipped it).
  Dispatch keys are read before the destroy.
- Hotkeys act only while a window of the game has the focus. The test runner uses the `ab_off` key, not the hotkeys.
- Logs: `discard filter` and `recorded EXT build` need detailed logging; repeated `slDLSSGSetOptions` failures and
  `temporal REFUSED` are logged four times, then every 300th.
- No ABI change, no new key, no shader change.
- Live check left: start from a folder with an accent, resize the window, Ctrl+Shift+F9 with and without focus, clean exit.
