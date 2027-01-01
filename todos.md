This is a todo list, use a checkmark list, e.g. [ ]: bleh

[ ]: Secret key fix: hash-key seeds must not come from `Runtime::newLocalId()`.
  - Why: the SipHash keys that protect the id index from hostile files must be secret, but
    they're drawn from the block-id source. A predictable `setGuidSource` (or a pushed id seed, which may be
    added later) would make the SipHash keys guessable. Each key drawn from the block-id source also shifts a
    deterministic id stream.
  - Add `Runtime::secretSeed()`, which always reads OS entropy and ignores the GUID source.
  - Use it in `lib/library.cc:58` (`hasher_`) and `lib/block_io.cc:395` (`compareRefs`).
  - Document the split at `newLocalId()` in `runtime.h`.
  - Test: with a constant GUID source, two Libraries still get different hash keys.

