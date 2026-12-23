# BG3RTX 0.9.8-beta: release notes

What changed since 0.9.7-beta. This version comes from a review of the whole code: it fixes faults, it adds no new effect.
Everything else is unchanged: [RELEASE_NOTES_0.9.7.md](RELEASE_NOTES_0.9.7.md), [RELEASE_NOTES_0.9.6.md](RELEASE_NOTES_0.9.6.md).

## In short

- Play works again on RTX 20, 30 and 40 cards.
- Folders with accents or other special characters work, or you get a clear message.
- Ray tracing and RTX Hair recover from failures that used to last until a restart.

## Launcher and installer

- **Play is no longer refused for an option you did not choose.** On RTX 20, 30 and 40 cards a new install, or an update
  with High or Ultra, could answer "... is unavailable on this GPU". Options your card cannot run are now lowered, named
  in a notice and saved when you press Play. These cards are still untested in the game.
- **Card detection.** Workstation cards such as RTX 5000 Ada or Quadro RTX are read as the right series.
- **Clearer choices.** An option that has no effect yet says why: no ray-traced scene on Low, or Windows GPU scheduling
  off for Frame Generation. The Reflex text says that it works only while Frame Generation is on.
- **Settings.** One launcher window per install; settings changed outside it are loaded, not overwritten.
- **Problem reports** can be made while the game runs, are much faster with a long log, and keep its start and end.
- **Uninstall** also removes the launcher's own window data.

## Stability

- **Folders with accents or other special characters.** An accent in the install or user folder could stop every shader
  and Frame Generation. It works now. A folder that Windows cannot give to the game is named, with the way out.
- **Ray tracing recovers.** After a failed memory allocation or a dropped frame the ray-traced scene could stay wrong or
  stop updating until a restart.
- **Without Frame Generation support** (card, driver or Windows) the game keeps its own DLSS.
- **Hotkeys** act only while the game window has the focus.
- **Level recognition** needs less processor time and tries again when it loses the level.

## RTX Hair (beta, off by default)

- Styles whose converted file is missing are converted again. A disk error or a file in use is no longer remembered as
  "cannot be converted". Folder names in any language work in the converter.

## Known issues

- Tested only on an RTX 5090 with driver 621.01. No other card or driver has been tested.
- There are still no tested video memory recommendations for any card. Start with Low and raise step by step.
- Water lighting covers renders up to about 5.2 million pixels. Above that, for example 4K without upscaling, the game's
  own water stays. DLSS Quality at 4K is well below the limit.
- The foliage shadow speed-up (opacity micromaps) is still not active in the downloads:
  [RELEASE_NOTES_0.9.7.md](RELEASE_NOTES_0.9.7.md#correction-opacity-micromaps-are-not-active).
- After a fast zoom out in a large interior, ray-tracing memory stays high for about 15 seconds.
- The first game start after installing can spend 15 to 50 seconds longer creating hair shader variants, also with
  RTX Hair off. Later starts reuse them from the driver's cache.
- Act 2 and most of Act 3 are not systematically tested. Sessions of several hours are not tested.
- RTX Hair (beta, off by default): a style that is not converted yet stays as the game's hair, distant hair can look
  softer, a head seen for the first time shows the game's hair for about 0.6 seconds, its cost is not measured
  across scenes yet, and strand edges can still show light dithering in motion. Details:
  [RELEASE_NOTES_0.9.6.md](RELEASE_NOTES_0.9.6.md#rtx-hair-beta-off-by-default).

Requirements, how to report a problem, licence and source: as in [RELEASE_NOTES_0.9.6.md](RELEASE_NOTES_0.9.6.md).
