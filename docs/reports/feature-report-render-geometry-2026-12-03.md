# Feature report: the render-geometry capability, 2026-12-03

- **Reviewed:** all five stages of A3 at `423f82d`: `RenderGeometry`
  and its sinks (`scene/render_geometry`), `GeometryBuffers` (`scene/geometry_buffers`), computed tangents
  (`scene/geometry_tangents`, `extern/mikktspace`), a script object type implementing it
  (`bind/geometry_facades`, `bind/foreign_object`, `bind/ts/geometry.ts`), and their tests.
- **Reviewer:** a fresh agent given the code and [render-geometry.md](../render-geometry.md), not the author's
  reasoning. It read and ran nothing. Every finding was checked against the code before it was acted on. All
  were right; two are left as they are, with the reason.
- **This file:** a rewrite of the review. Each finding ends with its resolution.
- **Fixes:** in the commit that adds this report.
- **The new tests can fail:** eight of the fixes in `geometry_buffers.cc` were undone one at a time (findings 1,
  2, 3, 4, 8 and 9), and a test failed for each.

## Summary
- **What the review didn't question:** no write of coredcc's own goes out of bounds. The checks on runs, on
  indices, and in MikkTSpace's callbacks hold, and a script's sink is closed after its call on both backends.
- **What it found:**
  - three ways an update could succeed and leave buffers that break what the document promises: a block that
    starts empty, bounds given with a partial fill, and values too large for their squares;
  - changed runs that could point past the end after a shrink;
  - a size a script could ask for that crashed instead of failing;
  - two places where the tangent limits could be defeated by a mesh built for it;
  - a script example that failed for a renderer that didn't ask for `uv`;
  - several things the document didn't say.

## Findings
1. **A block that starts empty and grows through `changes` lost its attributes.** A fill of no vertices marks
   every attribute as not given, since nothing was written. The next update took the partial path, which asks
   only for attributes the block gave. A block that writes what is asked wrote no `uv`, which stayed 0, 0; one
   that writes everything failed with "the attribute appeared". Every new empty mesh takes this path.
   *Fixed:* an update from no vertices, or to none, is a fill of everything, and `changes` isn't asked.
   - This also makes every source `Default` after a shrink to nothing, as the document says.
   - *Tested:* a strip emptied through `changes` and filled again; its `uv` is given.
2. **Changed runs could reach past the sizes after a shrink.** Runs add up over updates until
   `clearChanged`, and a later shrink didn't cut them. An uploader that follows the runs would read past the
   arrays. *Fixed:* the lists are cut to the sizes whenever a size shrinks.
   - The document now says what `resized()` asks of an uploader: one that makes its own buffer anew for
     another size uploads all of it, since the lists say what changed and not what a new buffer lacks.
   - *Tested:* runs at vertices 10 to 13 and indices 18 to 23, then a shrink to 12 and 18.
3. **A box given with a partial fill was checked against the written runs only.** A block could give a box
   that left out positions it hadn't written this time; `update` returned ok and `validate` then failed. A
   box given when no position was asked for was ignored. *Fixed:* a box the block gives is checked against
   every position, on every fill that gives one or changes a position.
   - The cost is one pass over the positions, which a block that gives no box already paid.
   - *Tested:* a box too small for the unwritten vertices fails the update; a box given with a `uv` change is
     taken.
4. **Finite values too large for their squares gave normals of no length, or NaN.** A given normal of
   3e19 squared to infinity and was scaled to nothing. Computed normals of a quad 1e10 across did the same,
   and one 1e20 across made infinite cross products. *Fixed:* a normal whose square overflows is brought down
   by its largest part first; computed normals of a mesh past 1e15 are made from positions scaled by a power
   of two, which changes no other mesh's result.
   - *Tested:* given normals of 3e19, and computed normals of strips 1e10, 1e20 and 1e29 across.
5. **`begin` bounded its sizes for the arrays' indexing, not for memory.** A script could ask for 500 million
   vertices. litestl's `Vector` doesn't look at a failed allocation, so that crashed; on WASM the byte count
   wrapped. *Fixed:*
   - `begin` refuses more than `kGeometryMaxVertices` (2^26) or `kGeometryMaxIndices` (3 * 2^26), with which
     no array's size passes 32 bits.
   - Before the arrays grow, `begin` tries to allocate what they will need, and fails the update if it can't.
   - *Tested:* the two limits. The allocation check isn't: it needs a machine without the memory.
   - *Not fixed:* litestl's `Vector` itself still does not check for a failed allocation, and every `Vector` in
     coredcc therefore has the same flaw. A buffer that failed also keeps the memory it had, until it is
     destroyed.
6. **Some inputs got around the tangent limits.**
   - **The density check's own table:** positions made to share their slots took a step for each pair, so a
     million of them would hang it. *Fixed:* the hash is mixed once more, and a check that takes more than 64
     steps for each vertex answers `TooDense`.
   - **Arrays of the mesh's size were allocated before the size was tested.** *Fixed:* `TooLarge` is decided
     first, and also covers more than three times as many vertices as triangles are allowed.
   - *Not fixed, and said here:* MikkTSpace's edge sort picks its pivots from a fixed seed, so an edge order
     built against it could recurse deeply; and exactly opposite tangents could make its comparison of
     triangles around a vertex cost more than the square the limit assumes. Both need a mesh made for the
     purpose. The limits bound time and depth for meshes that aren't.
   - coredcc's own arrays in this code abort the process if they can't be allocated, as every allocation in
     coredcc does. `OutOfMemory` is MikkTSpace's allocations only; the document says so.
7. **The script example failed for a renderer that didn't ask for `uv`.** `writeAttribute('uv', …)` threw for a
   name that wasn't wanted, while `GeometryChangeSink.attribute` ignores one. *Fixed:* by name, an attribute
   no one asked for is skipped, and the call returns whether it was written. By index, one that doesn't exist
   is still an error.
   - *Tested:* on both backends, a skipped name, a written one, and a bad index.
8. **"Writing more than asked costs a copy and no upload" wasn't true with computed tangents.** A write
   outside the asked runs made the tangents be computed again and marked whole, a second and a half for a
   million triangles, though computed normals were left alone in the same case. *Fixed:* what `changes`
   listed decides, for tangents as for everything else.
   - *Tested:* a block that writes everything for a `color` change; no tangent is marked.
9. **A block was known by its handle and implementation only.** Handles are per Library. The same buffers
   given a block of another Library with that handle and that version kept the first document's geometry.
   *Fixed:* the buffers remember the Library, and another one is a fill of everything.
   - *Tested:* two Libraries of one Runtime with equal handles and versions.
10. **The "not less than was asked" check only counts the elements written.** A block that writes one run twice
    and skips another run passes the check. The buffers stay valid: what wasn't written is zero, or what an
    earlier fill left. *Not changed:* knowing which elements were written would cost a pass over a map of the
    arrays on every fill. The document now says that a fill checks how many elements were written, and does not
    check which elements were written.
11. **Smaller ones.**
    - A buffer that failed marked itself changed again on every frame of a bad version. *Fixed:* a failure
      marks a change only if there was something to drop.
    - A write of no values on a failed sink returned ok, and a failed write returned the sink's first error
      and not its own. *Fixed*, and tested.
    - The TS sink asked C++ for every attribute name on each call by name. *Fixed:* it asks once.
    - The TS sink tested typed arrays with `instanceof`, which refuses one made in another realm (NW.js's Node
      side and its page). *Fixed:* by their tag. Not tested: the suites run in one realm.
    - *Documented:* tangents use the first attribute of the role `normal` that was asked for; any
      `normal:<set>` the block lacks is computed from the triangles like `normal`.

## Tests the review asked for
- **Added:** each of 1 to 5, 7, 8 and 9 above; a `GeometryChangeSink` kept past its call; the Busy rule inside
  `version` and `changes`.
- **Not added:**
  - `TooLarge` and `OutOfMemory`, which need a mesh of gigabytes or a failing allocator.
  - A script test that asks for a tangent: the test app's buffers ask for `normal`, `uv`, `color` and a
    `weight`, and the script layer has nothing of its own for tangents.
  - Two buffers with different attributes on one block. Nothing is shared between two buffers.
  - `validate` checks a computed tangent against its normal only when a `normal` was asked for.
