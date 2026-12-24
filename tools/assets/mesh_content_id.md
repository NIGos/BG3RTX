# Mesh content candidate ID v1

Runtime implementation: `layer/mesh_content_id.h`, used by `layer/bvhsplit.cpp` only with `rt_mesh_content_id=1`
(off). It is a sampled candidate fingerprint for statistics, not proof of mesh equality.

The offline pak catalogue that joined these IDs to game materials (`mesh_paks*`, cov-paks2) never matched a live
draw exactly. Its publication code left the layer on 2026-11-05; its tools, tests and 2.2 GB of generated data were
removed on 2026-12-24. The evidence is in docs/TRACK_D_REFLECTIONS.md ("Pak publication audit"); the tools are in git
history. `mesh_materials.py` (the VisualBank reader) stays: the hair converter uses it.

## Hash definition

The shared v1 canonical words are:

1. Version `1`, referenced vertex span `max_index - min_index + 1`, index count.
   For non-indexed draws the vertex count is the draw count and index count is 0.
   The span is not the number of distinct referenced vertices or allocation size.
2. For s = 0..31, corner `floor(s * (draw_count - 1) / 31)` in draw order:
   index minus min_index, then the three raw IEEE float32 position words read at
   `vertex_offset + index`. Non-indexed indices are implicit 0..draw_count-1.
3. FNV-1a 64 over all 131 uint32 words serialized little endian, offset basis
   14695981039346656037, prime 1099511628211, wrapping at 64 bits. Map hash 0 to 1.

Buffer handles, byte offsets, strides, padding, instance transforms and index
width are excluded. Indexed draws scan indices for their referenced span, then
sample 32 corners. Raw float3 triangle lists only; missing host mappings,
unsupported formats, out-of-range addressing and sampled NaN/Inf remain unknown.
No GPU copy/readback is added. Re-captures read current bytes, including reused
buffer ranges; ordinary cached draws do not compute IDs.

The log reports unique IDs in the last capture set, observed differing-sample
hash collisions, and equal samples seen in both adjacent capture sets. It prints
after two sets, every 120 sets, and when disabling the key. Different unsampled
bytes can alias and are not counted as detectable collisions. Full ordered position/UV equality, unsupported-layout rejection and material
disambiguation are enforced by the HLOD fallback; sampled statistics alone
still prove no equality. No ABI or shader changes.

## What the ID actually hashes, and why the old audit joined nothing

`layer/bvhsplit.cpp::content_sample` reads the native bound vertex input under
the tracker lock: binding offset + position attribute offset +
`(vertex_offset + index) * effective_stride`, exactly 12 bytes per sample.
Indices start at ib_offset + first_index * index_width. Pipeline float3 support
and current host mapping are required. Instance transforms are NOT applied;
XFB, world positions and mesh-pool bytes are NOT substituted. The sampler
does not apply skinning; if the engine already deformed a bound input buffer,
those current bytes are hashed.
The pak decoder calls the same v1 algorithm on native GR2 object-space float3
and original indices. These IDs CAN agree when native upload floats/index order
agree. There is no evidence that the earlier 0 full-byte replay matches meant
0 native content-ID joins: the replay packs do not contain the native index
stream or input bindings needed to reconstruct that ID.

XFB uses post-VS positions and expands indexed draws to corner order. A
non-indexed capture hashes index_count=0, vertex_span=corner_count and implicit
corner ordinals; a pak row hashes its actual index count/span/relative indices.
Position words also change under transforms, skinning, WPO and rounding.
Stride/padding themselves are excluded, but UV must be read at byte 16 in both
64- and 88-byte captures, not as tightly packed position3/UV2. The mesh pool
inverts the instance transform on the GPU, recovering approximate object-space
positions, not original float bits. Inverting again cannot undo float rounding
or skinning/WPO, nor recover the original indexed topology.
