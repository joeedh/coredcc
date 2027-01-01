# The library file format

A library file, byte for byte, as version 2 of the format writes it. This document is the format's
reference: it says what each byte means without pointing at code. [schemas.md](schemas.md) says how a host
uses schemas and migrators, and [custom-properties.md](custom-properties.md) what custom properties store.

- Every integer is little-endian. Every value and tag named here keeps its meaning for good.
- **Notation:**
  - `u8`, `u16`, `u32`, `u64` are unsigned integers of that many bits; `i64` is signed.
  - `f64` is an IEEE 754 double.
  - `str` is a `u32` byte length and that many bytes of UTF-8, with no NUL among them.
  - `blob` is a `u32` byte length and that many bytes.
- The last section, [An example](#an-example), is a whole file as a hex dump.

## Ids

Where a writer knew a thing only by its 64-bit id, the file holds that id in place of the name. An id is
FNV-1a 64 over a **prefix** and then the name: no separator, no length, no NUL.

- **FNV-1a 64:** start from 0xcbf29ce484222325; for each byte, XOR it in, then multiply by 0x100000001b3
  modulo 2^64.
- **The bytes hashed:** the prefix's ASCII bytes, then the name's UTF-8 bytes, as one string.
- **Which prefix, where:**

  | Where the id appears | Prefix |
  |---|---|
  | `NAME` form 1, for a client (a block id's, a row's) | `client:` |
  | `NAME` form 1, for a block type, an attachment type or a slot namespace | `type:` |
  | the pointer struct's `ownerId` (a runtime object's type) | `type:` |
  | the pointer struct's `typeId`, and byte 2 of the `type` field's meta | `struct:` |
  | def data's `target` as an Int | `struct:` |
  | a value's name form 2: a pointer's owner type / its struct / a block's client | `type:` / `struct:` / `client:` |

- **Worked examples** (a test pins each):

  | Bytes hashed | Id | As stored, little-endian |
  |---|---|---|
  | `type:coredcc.Object` | 0x97fc5ece87720a05 | `05 0a 72 87 ce 5e fc 97` |
  | `struct:coredcc.Object` | 0x840d303c64aafb4e | `4e fb aa 64 3c 30 0d 84` |
  | `client:coredcc` | 0xc14e25e66670ce5b | `5b ce 70 66 e6 25 4e c1` |

- When **an Int stores an id** (the `target` in def data), the Int holds the bits of the `u64` id read as a
  two's complement `i64`. For example, coredcc stores 0x840d303c64aafb4e as the Int -8931429450060727474.
- The id 0 means "none" and is never a name's.
- **Two names with one hash are refused on load.** Ids aren't secret, so a file can be built with two names that
  collide, and would otherwise pass one type off as another. The load fails with InvalidArgument.

## The container

```text
"CDCCLIB\n"           8 bytes: 43 44 43 43 4c 49 42 0a
u32 version           2
u32 minReader         the oldest reader version that can read the file: 1 or 2
u64 totalBytes        the whole file's length, the checksum included
u32 chunkCount        at most 16
chunks                chunkCount of them
u64 checksum          FNV-1a, 64 bits, of every byte before it
```

- The header is 28 bytes.
- **A chunk** is `u32 tag`, `u32 flags`, `u64 raw`, `u64 stored`, then `stored` bytes.
  - The tag is four ASCII letters, the first in the lowest byte: `NAME` is `4e 41 4d 45`.
  - Flag 1, **critical**: a reader that doesn't know the tag must refuse the file. Without it, the reader
    skips the chunk and tells the user it did.
  - Flag 2, **LZ4**: the bytes are one LZ4 block, `raw` bytes when decompressed. Without it, `raw` equals
    `stored`.
- **A known tag with a flag other than these** makes a reader refuse the file. Two chunks of one tag make it
  damaged.
- **Chunk order:** a reader finds chunks by tag, in any order. A writer writes `NAME`, `SCHM`, `KITS`, `BLCK`,
  `DATA`, leaving out `SCHM` and `KITS` when they would be empty. Every chunk but `KITS` is written critical.
- **Versions:**
  - A file with no payload schema is version 2 with `minReader` 1, and has no `SCHM`. Apart from the version
    number it is what version 1 wrote.
  - A file with a payload schema has `minReader` 2.
  - A reader treats a file as damaged if its `minReader` is 1 but the file has `SCHM` (or a record whose
    extension has the field 0x80000001).

## NAME: the names

```text
u32 count
per name:   u8 form, then
              form 0: str text
              form 1: u64 id       (a name the writer knew only by its 64-bit id)
```

- Other chunks refer to a name by its index here **plus 1**, as a `u32`. The value 0 means "none".
- Clients, block types, attachment types and slot namespaces are named here.

## SCHM: the payload schemas

```text
u32 count
per schema: blob          the bytes of a litestl record type
```

- A schema is a litestl record type: litestl's `documentation/serialization.md` gives its bytes, and the
  record bytes a payload of it holds.
- **Order:** as payloads first use them. That is record by record, the block's payload first and then its
  attachments' in the record's order. Each distinct schema is written once.
- A reader accepts a `SCHM` with no schemas, or with schemas no payload names. A writer writes neither.
- What a payload of fields holds is in [Payloads](#payloads).

## BLCK: the blocks

```text
u32 count
per record: blob, holding
  u32 client            NAME index + 1 of the block id's client
  u64 hi, u64 lo        the block id's local part
  u32 type              NAME index + 1 of the block type
  str name              the block's name
  u32 flags             1 root, 2 fake user; other bits are reserved and written 0
  u8  storage           0: the record has a payload; 1: it has none (host-owned)
  u32 payloadVersion    the type's payload version when it was written
  u32 source            NAME index + 1 of the source library, or 0
  rows                  the payload's ref table
  u32 slot count
  per slot:             u32 namespace (NAME index + 1), i64 key, row
  u32 attachment count
  per attachment:       u32 type (NAME index + 1), u32 version, u32 blob (DATA index + 1, or 0), rows
  u32 blob              the block's payload: DATA index + 1, or 0 for no bytes
  extension
```

- **rows:** `u32 count`, then that many rows. A row is 21 bytes: `u8 kind`, `u32 client` (NAME index + 1),
  `u64 hi`, `u64 lo`.
  - Kinds: 0 strong, 1 optional strong, 2 weak.
  - A row whose client is 0 and whose id is 0 is a null reference: one a save cut because its target wasn't
    saved.
- **A DATA index is used at most once** in the file.
- **extension:** `u32 length`, then that many bytes of fields. A field is `u32 tag`, `u32 length`, then that
  many bytes. Tags ascend.
  - A tag with the top bit (0x80000000) set is critical: a reader that doesn't know it keeps the record but
    doesn't read the block's data.
  - A reader keeps the fields it doesn't know and writes them back unchanged.
  - **0x80000001, schemas:** `u32` for the block's payload, then a `u32` for each attachment in the record's
    order. Each is 0 for no schema, else a `SCHM` index + 1. A writer writes the schemas field only when at
    least one of these `u32` values isn't 0. A record without a payload has 0 first.

## DATA: the payload bytes

```text
u32 count
per blob:   u8 lz4, u64 raw, u64 stored, then stored bytes
```

- `lz4` 1: the bytes are one LZ4 block of `raw` bytes. 0: they are stored as they are, and `raw` equals
  `stored`.
- A writer never compresses the whole `DATA` chunk with LZ4. Instead, the writer compresses each blob in the
  chunk separately.

## KITS: which kit each type comes from

Not critical. Written only when a saved block or attachment type comes from a kit other than `core`, or when
the loaded file had sections of kinds the writer doesn't know (below).

```text
u8  layout                0. Any other value: a reader skips the chunk and tells the user.
u32 section count
per section, kinds ascending, each kind once:
  u8  kind
  blob                    the section's body
```

- **Kind 0** lists block types and **kind 1** attachment types. Their body is
  ```text
  u32 kit count
  per kit, by id ascending (bytewise):    str id, u32 version, u32 type count
    per type, by name ascending:          str name
  ```
  - Ids and names ascend strictly, so none repeats, and none is empty. A section is damaged if it breaks these
    rules (or has bytes after its kits). A reader drops a damaged section, tells the user, and reads the other
    sections.
- **Damaged framing** (a section length past the chunk, kinds out of order or twice) or a `layout` other than
  0: a reader goes on without the whole chunk and tells the user.
- **Other kinds** are for kinds of type a later version adds. A reader that doesn't know a kind keeps the
  section's bytes, unread, and a writer writes them back unchanged, after the sections it writes itself.
  - Kept sections are never pruned, even when no block of the file still needs them. Only a fresh load into
    an empty library clears them.
  - A library that appends a second file keeps one section per kind, and the later file's wins. That is the
    same rule as for a type the reader knows: a later file's kit for it replaces an earlier one's (unless the
    earlier named a later version of the same kit).
- A `KITS` chunk from before this layout starts with its kit count, not a 0, and so is skipped as a later
  layout would be.

## Payloads

A payload is the bytes of a block's or an attachment's data (a `DATA` blob) and the ref table beside it (the
record's rows). A payload never holds a block id: it holds the index of a row of its ref table.

- **If a payload has no schema,** the payload holds bytes in a format that the type defines. Two shapes are standard:
  - **named entries**, below;
  - anything else the type writes, which only the type reads.
- **With a schema,** the payload is one litestl record of the schema's type: a record of fields.

### Named entries

```text
u32 entry count
per entry:  str name, u8 tag, u32 ref count, ref count x u32 row, blob body
```

- The tag is a value's (0 to 15, [Values](#values)), and the body that value's body. Any other tag is a later
  version's: a reader that doesn't know it keeps the entry's bytes and writes them back.
- **The format reserves tags 0xFE and 0xFF,** so no value ever has either tag.
  - **0xFF, a kept field:** a field of a record that a reader couldn't read, which a type that went back from
    records of fields to named entries wrote as an entry. The entry's name is the field's; its body is `u32
    length`, that many bytes of a one-field litestl record type (the field's type and meta), then the field's
    value as that type's record would hold it; its references are the field's Refs, in order. A reader of
    records of fields reads it as that field: a definition of its name takes it, and it is written back as
    the field. A reader of named entries keeps it like any unknown tag. One whose bytes aren't such a field
    is kept as an unknown tag.
  - **0xFE** is not written in named entries; it is the field type of [Records of fields](#records-of-fields)
    that holds an entry.
- The `u32 row`s are the entry's references, each an index into the payload's ref table. Every row of the
  table is some entry's, in order.
- Of two entries with the same name, the later stands.

### Records of fields

- The schema's record type has one top-level field per stored field. Each top-level field's **meta** holds the
  field's definition as **def data** ([Def data](#def-data)), so a reader without the writer's code knows what
  the field is.
- **Field types** by kind of definition (litestl's field kinds):

  | Definition | Field type |
  |---|---|
  | BOOL, INT, FLOAT, STRING, BYTES | Bool, I64, F64, String, Bytes |
  | VEC2, VEC3, VEC4, QUAT, MAT4 | a fixed Array of 2, 3, 4, 4 or 16 F64 |
  | ENUM, FLAGS whose items are fixed | Enum, Flags, with the items' keys |
  | ENUM, FLAGS whose items come at run time | String: the keys (`A`, `A\|B`), or the number as text when no item has it |
  | LIST | an Array of the item's type, whose items may be absent |
  | STRUCT_VALUE | a Struct of its fields' types |
  | POINTER | the pointer struct, below |
  | COLLECTION | none: a field is never a COLLECTION, at any depth. The kind is in def data's `kind` list only because def data describes definitions in general |

- **The pointer struct** has six fields, in this order, each present only when it holds something:
  1. `block`, a Ref: the row of the block it points into;
  2. `owner`, a String: the name of the runtime object it points into;
  3. `ownerId`, a U64: that object's id, when the writer knew no name;
  4. `key`, an Array of Structs of `member` (String), `key` (String) and `handle` (I64, never negative),
     exactly one of the three present in each;
  5. `type`, a String: the name of the struct it points to;
  6. `typeId`, a U64: that struct's id, when the writer knew no name.
  - At most one of `block`, `owner` and `ownerId` is present. A pointer with none of the six is null.
  - `type` and `typeId` are left out when the struct is the definition's own target. The meta of the
    `type` field names that target: byte 1 and the name's bytes, or byte 2 and the id as 8 bytes, or nothing
    for no target. So two targets give two field types.
- **Field type 0xFE** is coredcc's own, in the range litestl reserves for its clients (0xF0 to 0xFF,
  `kFirstClientTag` to `kLastClientTag` in litestl's `io/record.h`), which litestl never defines. It holds a
  named entry whose value has no field type (a value tag a later version adds, or a list or struct holding
  one):
  - the type's body, after its varint length of 1, is one byte: the entry's tag;
  - the value is litestl's for a type it doesn't know: a varint length, a varint count of Refs, then the bytes,
    which are the entry's body as in [Named entries](#named-entries);
  - the Refs are the entry's references, in order.
- **Absent fields:** a field the writer didn't set is absent from the record.
- **Two top-level fields of one name** may be in a record: the reader reads them in order and the later
  stands, as for named entries. A writer writes one field of each name of its own, but a field it kept
  unread may share a name with one of its own; it writes the kept ones first, so its own comes later and
  stands.
- **Fields this build can't read** (a later version's, or of a type it doesn't know) are kept as their type and
  bytes, and written back unchanged, before the fields it writes itself. A reader may also keep a field
  that no definition of its own takes and that the record leaves out, and write it back absent, so the
  schema is unchanged (coredcc's objects do).

### `coredcc.Object`

coredcc's objects are records of fields (payload version 2) with one record type per transform type and
version, so a foreign reader finds which by the record type's name before it reads a field
([schemas.md](schemas.md), "Objects: a layout per transform type"):

- **`coredcc.Object:<T>:<v>`, typed:** T is the transform type's name (it may hold `:` and `.`), v its
  version in decimal, `0` or without leading zeros, below 2^31. Parse from the right: v is the digits after
  the last `:`.
- **`coredcc.Object`, numbered:** the channels are one field `channels`, an Array of F64 in channel order,
  and the type is in the `transformType` field.
- **Own fields:** `transformType` (String), `transformVersion` (I64, absent for 0 unless the writer keeps a
  field of that name), `flags` (I64, 0 to
  2^32 − 1), `locks` (String: names of locked channels, space-separated; `#i` for channel i of a numbered
  object), `parent` and `data` (pointers to `coredcc.SceneObject` and `coredcc.ObjectData`).
- **Order:** fields the writer kept unread first, each as it read it (type, def or none, bytes, and absent
  if it was absent). Then, typed: one field per channel def by its name, then the own fields; numbered: the
  own fields, then `channels`. A record may hold two fields of one name: a kept one, then the writer's.
- **Writing an own field present:** a writer that keeps a field named like an own field (or, numbered,
  `channels`) must write its own field of that name present, its default too (a null pointer, `flags` 0,
  `transformVersion` 0), so that the last field of the name is the object's.
- **Reading by position:** a reader whose own layout for the record name is exactly the record's last
  fields (each field's name, def and type) may take those last fields as the object's, by index, and keep
  every field before them, whatever its name. coredcc does: a file its own build wrote keeps what it kept.
- **A reader reads every other record by name.** For an own field (and for `channels`), the reader takes the
  **last** field with that name, and every earlier field of that name is a kept one, to keep and write back. If
  the record has no field with an own field's name, the own field takes its default. A channel takes each field
  of its name whose value it accepts, and the last accepted stands; the others are kept and written back. So a
  value the writer's channel refused is among its kept fields, and the writer's own value of that channel
  follows it.
- In a typed record, `transformType` and `transformVersion` must agree with the name; a reader refuses one
  that doesn't. Every writer keeps them in step, also for an object whose type it doesn't have.
- A numbered record must have a nonempty `transformType`.
- **Version 1** objects without a schema were named entries; this build keeps them as placeholders and
  writes them back unchanged. A reader treats version 0 (or version 1 with a schema) as damaged.

## Values

The binary form of a value: in named entries, in def data, and in a `default`. A value is `u8 tag`, then its
body.

| Tag | Kind | Body |
|---|---|---|
| 0 | none | nothing |
| 1 | Bool | `u8`: 0 or 1 |
| 2 | Int | `i64` |
| 3 | Float | `f64` |
| 4 | String | `str` |
| 5, 6, 7 | Vec2, Vec3, Vec4 | 2, 3 or 4 `f64` |
| 8 | Mat4 | 16 `f64`, column by column |
| 9 | Quat | 4 `f64`: x, y, z, w |
| 10 | Enum | `i64`: the item's value |
| 11 | Flags | `u64`: the bits |
| 12 | Pointer | a pointer, below |
| 13 | List | `u32` count, then each item as a tag and a body |
| 14 | Struct | `u32` count, then each field as a `str` name, a tag and a body |
| 15 | Bytes | `blob` |
| 16 | a pointer inside a List or Struct | a pointer, below |

- **A pointer** is `u8 owner`, then:
  - owner 0: null, and nothing follows;
  - owner 1, a block: the block, then the key and the struct;
  - owner 2, a runtime object: its type's name (below), then the key and the struct.
  - **The block,** in a payload, is a `u32`: the index of one of the entry's references. A writer gives an
    entry's pointers 0, 1, 2 and so on, in the order it writes them. Elsewhere (a `default` in def data) it is
    a name (the client) and `u64 hi`, `u64 lo`.
  - **The key** is `u32` count, then per segment `u8 form`: 0 and a `str` member, 1 and a `str` string key, or
    2 and an `i64` handle, never negative.
  - **The struct** is a name.
  - **A name** is `u8 form`: 0 for none; 1 and a `str`; 2 and a `u64` id, never 0, for a name the writer
    didn't know.
- A writer gives a pointer **inside a List or Struct** tag 16 and never tag 12. A reader that doesn't know
  a tag inside a List or Struct keeps the whole value as its bytes.

## Def data

A field's meta is its definition as a value of tag 14 (a Struct). Each part is a field of that struct. A part
is left out when it equals its **format constant**, the value a reader puts in for it. Parts are found by name;
a reader ignores a part it doesn't know.

| Part | Value | Format constant: left out when |
|---|---|---|
| `kind` | String: BOOL, INT, FLOAT, STRING, ENUM, FLAGS, VEC2, VEC3, VEC4, MAT4, QUAT, POINTER, COLLECTION, LIST, STRUCT_VALUE, BYTES | never left out |
| `name` | String: the name in scripts and paths | never left out |
| `uiName` | String | it equals `name` |
| `description`, `icon` | String | empty |
| `subtype` | String: NONE, COLOR, COLOR_GAMMA, ANGLE, DISTANCE, FACTOR, PERCENTAGE, TIME, DIRECTION, EULER, XYZ, FILE_PATH, PASSWORD | NONE |
| `access` | Int: bits, below | 0 |
| `ui` | Struct of `iconsOnly`, `expand`, `multiline` (Bool) and `slider` (String: DEFAULT, SLIDER, NUMBER) | all false, slider DEFAULT |
| `default` | a value of the definition's kind | it equals the kind's default, below |
| `context` | String: a path the value is read from | empty |
| `itemsAtRunTime` | Bool | false |
| `dynamic` | Bool: the writer computed parts of the definition at run time | false |
| `hardMin`, `hardMax`, `softMin`, `softMax` | Float | -inf, +inf, -inf, +inf |
| `step` | Float | 0 |
| `precision` | Int | 0 for INT, 3 for FLOAT, VEC2, VEC3, VEC4, QUAT and MAT4 |
| `unit` | String: NONE, LENGTH, ANGLE, TIME, MASS, FACTOR, ILLUMINANCE, LUMINOUS_INTENSITY, LUMINANCE, EXPOSURE | NONE |
| `displayUnit` | String | empty |
| `items` | List of Struct of `key` (String), `value` (Int), `uiName`, `description`, `icon` (String) | not an ENUM or FLAGS. An item's `uiName` is left out when it equals its `key` |
| `maxLength` | Int | 0 (no limit) |
| `target` | String: the name of the struct a POINTER points to; Int: its id when the writer knew no name | no target |
| `item` | Struct: the LIST's item definition, as def data | not a LIST |
| `minCount`, `maxCount` | Int | 0 and 16,777,216 |
| `fields` | List of Struct: a STRUCT_VALUE's field definitions, as def data | not a STRUCT_VALUE |
| `maxSize` | Int | 67,108,864 |
| `format` | String | empty |

- **Each kind's default,** what a left-out `default` means:

  | Kind | Default |
  |---|---|
  | BOOL | false |
  | INT | 0 |
  | FLOAT | 0.0 |
  | STRING | empty |
  | VEC2, VEC3, VEC4 | all zeros |
  | QUAT | x, y, z, w = 0, 0, 0, 1 |
  | MAT4 | the identity |
  | ENUM | the first item's value in `items`; 0 when there are none |
  | FLAGS | 0 |
  | POINTER | null (tag 0) |
  | LIST, BYTES | empty |
  | STRUCT_VALUE | a Struct of each field's default, in the order of `fields`, leaving out the optional ones |

  A writer leaves `default` out only when the definition's default equals this. A writer may still write it
  when it is equal.
- **`access` bits:** 1 read-only, 2 private, 4 no undo, 8 optional, 16 remember the last value, 32 animatable,
  64 not remembered. A reader ignores a bit it doesn't know: the definition reads without that flag, and the
  reader says so. Writing the definition again from what was read drops the bit; writing the meta it read
  back unchanged keeps it.
- **Ranges** (`hardMin` to `step`, `precision`, `unit`, `displayUnit`) belong to INT, FLOAT, VEC2, VEC3, VEC4,
  QUAT and MAT4; `maxLength` to STRING; `maxSize` and `format` to BYTES; `minCount` and `maxCount` to LIST.
- A `subtype`, `unit` or `slider` key a reader doesn't know reads as NONE, NONE or DEFAULT. A `kind` it doesn't
  know makes the definition unreadable; the field is then read without one.
- **`dynamic`** means something to a reader only on an ENUM or FLAGS, where it reads as `itemsAtRunTime`. On
  any other kind a reader keeps nothing of it: writing the definition again from what was read leaves it
  out.
- **An empty `uiName`** reads as `name`, the same as a left-out one: a definition can't have an empty UI
  name in a file.

## An example

A file with one block, `lamp`, of the type `test.Fld`, whose payload has one field, `size`, a FLOAT of 0.5.
The block's id is the client `coredcc` and the local part 7, 1. A test writes this file and fails if its bytes
differ from the dump.

<!-- hex dump: begin -->
```text
0000  43 44 43 43 4c 49 42 0a  02 00 00 00 02 00 00 00  CDCCLIB.........
0010  69 01 00 00 00 00 00 00  04 00 00 00 4e 41 4d 45  i...........NAME
0020  01 00 00 00 1d 00 00 00  00 00 00 00 1d 00 00 00  ................
0030  00 00 00 00 02 00 00 00  00 07 00 00 00 63 6f 72  .............cor
0040  65 64 63 63 00 08 00 00  00 74 65 73 74 2e 46 6c  edcc.....test.Fl
0050  64 53 43 48 4d 01 00 00  00 55 00 00 00 00 00 00  dSCHM....U......
0060  00 55 00 00 00 00 00 00  00 01 00 00 00 4d 00 00  .U...........M..
0070  00 01 08 74 65 73 74 2e  46 6c 64 01 04 73 69 7a  ...test.Fld..siz
0080  65 3b 0e 03 00 00 00 04  00 00 00 6b 69 6e 64 04  e;.........kind.
0090  05 00 00 00 46 4c 4f 41  54 04 00 00 00 6e 61 6d  ....FLOAT....nam
00a0  65 04 04 00 00 00 73 69  7a 65 06 00 00 00 75 69  e.....size....ui
00b0  4e 61 6d 65 04 04 00 00  00 53 69 7a 65 0b 42 4c  Name.....Size.BL
00c0  43 4b 01 00 00 00 55 00  00 00 00 00 00 00 55 00  CK....U.......U.
00d0  00 00 00 00 00 00 01 00  00 00 4d 00 00 00 01 00  ..........M.....
00e0  00 00 07 00 00 00 00 00  00 00 01 00 00 00 00 00  ................
00f0  00 00 02 00 00 00 04 00  00 00 6c 61 6d 70 01 00  ..........lamp..
0100  00 00 00 01 00 00 00 00  00 00 00 00 00 00 00 00  ................
0110  00 00 00 00 00 00 00 01  00 00 00 0c 00 00 00 01  ................
0120  00 00 80 04 00 00 00 01  00 00 00 44 41 54 41 01  ...........DATA.
0130  00 00 00 1e 00 00 00 00  00 00 00 1e 00 00 00 00  ................
0140  00 00 00 01 00 00 00 00  09 00 00 00 00 00 00 00  ................
0150  09 00 00 00 00 00 00 00  01 00 00 00 00 00 00 e0  ................
0160  3f a1 f3 82 d6 0a f1 40  28                       ?......@(
```
<!-- hex dump: end -->

Read in order:

- **0x0000, the header:** the magic; version 2; `minReader` 2, since a payload has a schema; 0x169 = 361 bytes
  in all; 4 chunks.
- **0x001c, `NAME`:** flags 1 (critical), 29 bytes raw and stored. Two names, each form 0 and a `str`:
  `coredcc` (name 1) and `test.Fld` (name 2).
- **0x0051, `SCHM`:** critical, 85 bytes. One schema, 0x4d = 77 bytes long, in litestl's form:
  - `01`, the format byte; `08 test.Fld`, the type's name (litestl's lengths are LEB128); `01`, one field;
  - `04 size`, its name; `3b`, 59 bytes of meta;
  - the meta, def data: `0e` (a Struct) of 3 fields: `kind` `FLOAT`, `name` `size`, and `uiName` `Size`
    (written because it differs from `name`). Every other part equals its format constant and is left out;
  - `0b`, the field type F64.
- **0x00be, `BLCK`:** critical, 85 bytes. One record, 77 bytes long:
  - client 1 (`coredcc`), hi 7, lo 1; type 2 (`test.Fld`); name `lamp`; flags 1 (root); storage 0;
    payload version 1; source 0;
  - no rows, no slots, no attachments; the payload is blob 1;
  - the extension: 12 bytes, holding the field 0x80000001 (4 bytes long) with schema 1 for the payload.
- **0x012b, `DATA`:** critical, 30 bytes. One blob, not LZ4, 9 bytes: the record `01` (the presence bits:
  field 0 is present) and `00 00 00 00 00 00 e0 3f`, the f64 0.5.
- **0x0161, the checksum:** FNV-1a of the 353 bytes before it.
