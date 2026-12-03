# MikkTSpace

Morten S. Mikkelsen's tangent space generator, the one most bakers and renderers agree on.

- **From:** `https://github.com/mmikk/MikkTSpace`, commit `3e895b49d05ea07e4c2133156cfa94369e19e409`.
- **Licence:** zlib, in the head of both files.
- **Used by:** `source/coredcc/scene/geometry_tangents.cc`, for tangents a block doesn't write
  (`docs/render-geometry.md`).

## Changed
`mikktspace.h` is as it came. `mikktspace.c` is altered, and says so at its top; `coredcc.patch` is the
difference from the original.

- **What:** where an allocation fails, `genTangSpace` now returns false. The original went on with slower
  code in three places: `GenerateSharedVerticesIndexListSlow`, `MergeVertsSlow` and `BuildNeighborsSlow`.
- **Why:** two of those are quadratic in the size of the mesh, so a mesh too large to allocate for would run
  for hours. The third, in this version, leaves an index list unset and then calls the caller back with a
  face of -1.
- The three functions are still in the file, unused.

## Building
- `CMakeLists.txt` makes the static library `coredcc_mikktspace`, without coredcc's warning flags.
- `genTangSpace` and `genTangSpaceDefault` are renamed with compile definitions to `cdcc_genTangSpace` and
  `cdcc_genTangSpaceDefault`, so a host that links its own MikkTSpace gets no duplicate symbols.

## Updating
Take the two files from a newer commit, apply `coredcc.patch`, and write the new commit here and in the note
at the top of `mikktspace.c`.
