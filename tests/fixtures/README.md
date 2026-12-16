# Test fixtures

Files that the tests read, compiled into the test that reads them (`tests/CMakeLists.txt`), so the
WASM presets have them too.

## library_v1.cdcclib

A library file of format version 1 (`CDCCLIB`, `lib/io/format.h`), from before schemas
(`docs/plans/2026-12-11-a5-schemas-and-custom-props.md`, stage F0). `tests/lib/test_library_v1.cc`
loads it, checks every block, saves it again and loads that.

- **Made by** that test's own generator, in the commit that added this file, on master `67d8678`
  (litestl `ffbdeb7`), native-clang RelWithDebInfo, with the `--write` option the test had then.
- **It can't be made again:** builds since stage F1 write version 2, so the test lost `--write`. Ids are
  random, so a new one would differ in its bytes anyway.
- **Since F1,** the test also checks that:
  - a save of the fixture is the fixture with its version set to 2 (and its checksum fixed), and, since
    unit stage U1 (`docs/plans/2026-12-16-attachments-on-the-datapath.md`), with the scene setting
    `illuminanceUnit` ("lx") at the end of the scene's payload: a scene writes its unit settings, defaults
    too;
  - a second save gives the same bytes;
  - that save, stamped version 1 again, loads strictly;
  - the generator still runs, and makes version 2 with the same blocks.
- **What it holds,** 10 records:
  - `Scene`, with the objects `Root`, `Child` (parent `Root`) and `Grandchild` (parent `Child`), and
    `Loose`, an object in no scene with a fake user. All are `core.transform.trs`, with channels changed.
  - `PropsA`, `PropsB`, `PropsEmpty` and `Extended`, of the test's `fixture.Props`: a bag of every kind a
    bag can hold. `PropsA` sets all 17, with pointers to `PropsB` and to itself, a list with an absent
    item, and struct values; `PropsB` sets six and points back; `PropsEmpty` sets none.
  - An attachment `fixture.Tag` on `Child`, with a number and a reference to `PropsA`.
  - Two types the test doesn't register: the block `Lost` (`fixture.Lost`, which references `Root`)
    loads as a placeholder, and the attachment `fixture.LostTag` on `PropsA` as an opaque one.
  - `Extended`'s record has an extension field that no build knows: tag 7, not critical, "F0ex".
    The generator made it by appending a file built by hand (`io_fixture.h`'s `RawFile`).
