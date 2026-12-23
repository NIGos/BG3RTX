## Hair fixes from hunt 3 (branch claude/h3-hair, ready to merge, 2026-12-23)

- Converter paths (H2): every path is Unicode (wmain, UTF-8 inside). Accents, Cyrillic and Chinese folder names work in
  both modes; before, "granny2.dll not found" or an abort. The command line is unchanged.
- Deleted grooms (H1): a style is done only if its .hgrm is in the output folder. A deleted groom, or a state kept from
  another install folder, is converted again. "Ready" counts the current captures only.
- I/O failures (H3): a disk or file-in-use failure is not stored as a reject. The run ends with exit 5 and a plain last
  line for the launcher; three failed writes in a row stop it. Wrong rejects stored by older versions are found by their
  reason and retried. Real rejects, grooms and state stay valid: converter version unchanged, no forced reconversion.
- Packages (H6): a .pak that is not LSPK v18 or has a cut file list is logged and skipped. One that cannot be opened still
  stops the run (a Steam update must not look like a finished conversion).
- Pixel record (H5): the header tag is cleared before the new record is allocated, so a failed allocation no longer leaves
  the strand passes on a freed buffer.
- Captures (H8): a dropped or unwritten capture is tried again after 300 frames, at most 20 times.
- Groom files (H9 to H11): the decode worker waits up to 0.4 s for a file in use; a wrapped point index and stream sizes
  the header does not imply are refused before use; running out of memory keeps the cards.
- Exit (H13): the capture worker's thread object is never destroyed (no abort if the game leaves without a device destroy).
- Not done: H12 (two styles with one index count in one session): needs an index hash per draw, and the next session
  captures the second style. H4 and H7 belong to claude/h3-scene.
- No GPU cost change, no new key, no shader change, no ABI change.
- Check in game: turn RTX Hair on, change the resolution or DLSS mode, hair must stay strands.
