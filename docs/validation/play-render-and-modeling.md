# Play rendering and game-asset modeling

## What changed

- Texture upload now scopes the OpenGL pixel-store settings and uses tightly packed RGBA, including for non-base mip levels. The immediate renderer initializes UVs when a mesh has none.
- The opaque sunlight depth pass submits positions and indices only. Material textures are neither loaded nor sampled by this pass. It submits one draw per mesh, even with multiple material sections. Software GL tests compare shadow-pass depth to full-material submission.
- Mesh Edit / Modifiers → Faces → Inset individual faces creates a border of equal width on each selected convex, planar face. The width is in object-space units. Outer edges and seams survive, center faces keep their indices, and new faces inherit the material. The operation retains interpolated UVs and vertex colors and rejects collapsed or unsupported geometry without applying a partial result. This does not implement region inset, concave inset or a general per-corner attribute model.
- Mesh Edit / Modifiers → Faces → Inset connected region creates one border around an edge-connected, coplanar selection with a convex outer loop. Adjacent center faces keep their shared edges and individual material slots. The new ring takes the material of its neighboring source face. UVs and vertex colors use source-triangle interpolation; outside seams stay on the original boundary and internal seams follow the remapped center. Regions with holes, nonplanar regions, concave boundaries and an inset that would collapse or invert a face are rejected without committing a mesh edit.
- Vertex and face selection do not rebuild edge topology for the viewport overlay. Edge-mode behavior is preserved.

## Measurement and next steps

The reproducible software GL comparison is in `make test-render` / `build/render-parity-linux.csv`; look for `shadow_submission`. The two entries use the same test mesh, view, depth precision and light settings without color writes. The benchmark includes driver completion and is not end-to-end frame rate or evidence for a specific GPU.

For Play, compare the same scene in editor preview, simulation and packaged game, with adjacent textures, untextured meshes, multiple material slots and moving objects. Record p50/p95/p99 frame times, draw calls, CPU vs GPU timing and image differences under identical settings. Verify on a Windows hardware driver as well as software GL. For Edit, profile dense vertex/edge/face selection separately: asynchronous or bounded depth readback must preserve occlusion and picking semantics. Fix measurable regressions before adding heavier tools.

For game-focused modeling, use the [Blender 5.2 Modeling & UV notes](https://developer.blender.org/docs/release_notes/5.2/modeling/) and [face inset manual](https://docs.blender.org/manual/en/latest/modeling/meshes/editing/face/inset_faces.html) as references, not parity claims. Priority after this patch: region extrusion and loop cut/slide; then precision snapping and proportional editing; then corner UVs, island/seam editing and clean GLB round trips. Each slice needs topology/UV/material fixtures, undo/redo and save/reopen coverage, and a dense-mesh performance check.
