# List, struct and bytes values

What a property value can hold beyond scalars, vectors and a pointer, and how far that has been built. The
plan, with its two pressure tests and what building found, is
[A2](plans/2026-12-04-a2-list-struct-bytes-values.md).

## The three types
| Type | Holds | Made with | Read with |
|---|---|---|---|
| `List` | values, in order | `PropValue::ofList(vector)`, `ofNumbers(span)`, `ofInts(span)` | `listSize()`, `listItem(i)`, `listNumbers(out)`, `listInts(out)` |
| `Struct` | named values, in order | `PropValue::ofStruct(fields)` | `structSize()`, `structName(i)`, `structValue(i)`, `fieldIndex(name)`, `field(name)` |
| `Bytes` | bytes coredcc doesn't look into | `PropValue::ofBytes(span)` | `asBytes()`, `tryBytes()` |

- **A struct value is not a struct of the datapath.** A registered struct (`ApiStruct`) has members and is
  reached by a pointer or a path. A struct value is data with named fields, held by value.
- **A value is immutable.** There is no `append`: build a `Vector` and make the value from it.
- **A copy shares the payload,** so copying a list of a million items costs a count. Two values with one
  payload are equal without looking at the items (`sharesPayload`).
- **For input from outside** (a file, text, a script) use `makeList`, `makeStruct` and `makeBytes`, which
  return an error where the `of` forms fail a check.
- **Limits:** 2^24 items in a list, 2^16 fields in a struct, 64 MiB of bytes, 32 levels of nesting. A
  struct's names are unique, not empty and without a NUL; they need not be identifiers.
- **Equality:** lists are equal item by item; struct values when they have the same names in the same
  order with equal values; bytes byte by byte.

## The three kinds of def
```cpp
PropertyDef::listProp("faces", PropertyDef::intProp("face"))        // a list of Ints
    .countRange(1, 64);
PropertyDef::structProp("stop", fields);                            // fields: a Vector<PropertyDef>
PropertyDef::listProp("stops", PropertyDef::structProp("stop", fields));
PropertyDef::bytesProp("thumbnail").maxSize(1 << 20).format("image/png");
```
- **The kinds are `PropKind::List`, `StructValue` and `Bytes`.** The second isn't called `Struct` because
  that is what a script is told for a path to a struct instance.
- **An item def's own name is `item`,** whatever it was made with.
- **Item and field defs** may be of any kind but Collection, a list's and a struct's included. They can't be
  dynamic, and for now can't hold a Pointer at any depth: `validate` refuses such a def.
- **Defaults:** the empty list, a struct of its fields' defaults, no bytes.
- **Use a Collection for things that are edited in place and referred to; a list value for data.** A
  Collection's items are structs with identity, reached by path and key. A list's items are values, and an
  index is a place, not an identity.

## What `coerce` takes
- **A List def** takes a List whose items its item def takes, within the count range. A list that already
  conforms comes back as it is, with its payload.
  - It also takes a Vec2, Vec3, Vec4 or Mat4 when the item def is Int, Float, Bool, Enum or Flags, since a
    script's short array of numbers arrives as one of those.
- **A StructValue def** takes a Struct. A field the value lacks gets the field's default; a field the def
  lacks is an error that names it. The result has the def's fields in the def's order.
- **A Bytes def** takes Bytes within `maxSize`.
- **A Flags def also takes a List of Strings,** its keys, and the empty list as no flags. An Enum def takes
  a List of one String.
- **An error inside names the place:** `stops[3].position: NaN is not a value`.

## In text
| Form | Is | Example |
|---|---|---|
| `[a, b, c]` or `(a, b, c)` | a sequence | `faces=[3, 7, 12]`, `offset=(0, 0, 1)` |
| `{name=value name=value}` | a struct | `stop={position=0.5 color=(1, 0, 0, 1)}` |
| `x"…"` | bytes, as hex digits in pairs | `key=x"00ff10"` |

- **A sequence is what the input's def makes of it:** a vector for a Vec, Quat or Mat4 input, a list for a
  List input, and keys for a Flags input (`modes=[A, B]`). Both brackets mean the same, so `offset=[0, 0, 1]`
  and `faces=(3, 7, 12)` work too.
- **Printed** (`formatLiteral`), a vector is `(…)` and a list `[…]`.
- **Sequences and structs nest,** to 32 levels.
- **A struct's field** is named bare when the name is an identifier and quoted otherwise: `{"my name"=1}`. A
  field that isn't given gets its default; one the def doesn't have is an error with a suggestion.
- **An error names the place:** `stops[1].position: expected a number, got 'x'`.
- **An invocation is still at most 1 MiB,** and bytes take two characters each. A script that passes a
  large set passes a value.

## In files
- **Tags:** 13 List, 14 Struct, 15 Bytes. A list is a count and then each item as its tag and body; a
  struct is a count and then each field as its name, tag and body; bytes are a length and the bytes.
- **Enums and flags inside a value are written as keys,** as top-level ones are, so an item that is
  renumbered still loads.
- **What a load forgives** when a def has changed since the save:
  - a field the struct def has gained: the value is kept, with the field at its default;
  - a key in place of an enum's value, which is the stored form.
- **Anything else leaves the entry unread, whole:** a field the def no longer has, more items than the
  count range allows, a number outside its hard range, an item of the wrong type. The property is at its
  default, and the entry is written back as it was, so a build that doesn't fit it loses nothing.
  - So a host that removes a field from a struct def hides the saved values until it migrates them.
- **An item of a tag this build doesn't know,** inside a list or struct, leaves the whole entry as bytes
  with its references, written back the same. Dropping the one item would shift every later index.
  - A pointer inside a value will be written with a tag of its own, 16, when pointers inside values exist.
    Today's builds keep such an entry whole.
- **A graph definition with such a parameter** becomes a placeholder, as it does for any value of an
  unknown type, and is kept and written back.
- **A pointer inside a list or struct** can't be written yet: the write fails and says so.
- **A load's budget is charged** for a list's items, a struct's fields and bytes before they are made, so
  a file can't make a load allocate far more than its size.
- **A build from before these tags** keeps a block entry of them as bytes and writes it back, and can't
  open a graph definition that has a parameter of these kinds: the graph is a placeholder there.

## From a script
- **Read,** a list is an array, a struct value an object without a prototype, and bytes a `Uint8Array`
  that is a copy. Items are what they would be alone: an Int past 2^53 is a bigint, a pointer a `Ref`,
  an enum its number.
- **Written,** in this order:
  1. a `Ref`, `float()`, `quat()` and a bound value: as before;
  2. `list(x)`: a list of `x`'s items, whatever its length;
  3. a `Uint8Array`, a Node `Buffer` among them: bytes, at any length;
  4. an array or typed array of 2, 3, 4 or 16 numbers, bigints or booleans: a vector or a matrix, as
     before. A List property of numbers, enums or booleans takes those, so `faces: [3, 7, 12]` works;
  5. any other array, the empty one too: a list of its items, each made as it would be alone;
  6. a plain object: a struct value of its own enumerable properties, without those that are undefined.
- **A Flags property takes a list of its keys,** so `set(ctx, 'flags', ['SELECT', 'HIDE'])` and `[]` work as
  they did. An Enum property takes a list of one key.
- **What changed for scripts that worked:**
  - An array of strings is a list. Written to a String property it is refused; it used to be the text
    `"A|B"`.
  - A `Uint8Array` of 2, 3, 4 or 16 bytes is bytes, where it was a vector.
  - `[1, '2']` and `[null, 0]` at a vector's lengths are lists, where they were vectors.
  - What isn't a key of a Flags property (`['']`, `['A|B']`), an array of another length given to a vector,
    and a plain object given to a scalar are refused by the property with a ScriptError; they were
    TypeErrors from the conversion.
- **Arrays, typed arrays and plain objects are told by their tag,** not by `instanceof`, so one made in
  NW.js's other realm is taken. An object of a class isn't a value.
- **Lists of numbers cross in one call each way:** 100,000 take about 13 ms on N-API. A list whose items
  are all Floats, or all Ints that a number holds exactly, is read into a `Float64Array`; an array whose
  numbers are all whole, or none whole, is written from one. Anything else goes item by item.
- **Not yet:** `{names: true}` for enums inside a value (they read as numbers), typed item and field types
  in the typed paths, and script-defined inputs of these kinds, which wait for the script-inputs plan.

## On the datapath
- **A struct member may be of the three kinds.** It is read and written whole: `getValue(ctx, "tool.stops")`
  gives the list, and `setValue` takes one, which the member's def coerces first.
- **`addField` takes these field types:**
  | Field | For a def of | Reads |
  |---|---|---|
  | `PropValue` | a List, a StructValue or Bytes | give the value the member keeps: a count, no copy |
  | `Vector<double>`, `Vector<float>`, `Vector<int64_t>`, `Vector<int32_t>` and other integers, `Vector<bool>`, `Vector<string>` | a List of those | make a list at each read |
  | `Vector<uint8_t>` | Bytes | copy the bytes at each read |
  - **A member that is read often keeps a `PropValue`.** A watcher re-reads its path at each flush, and a
    vector field allocates the whole list each time.
  - An Int that the field's item type can't hold (2^40 into a `Vector<int32_t>`) is refused, and the field
    keeps what it had.
  - A `PropValue` field should start as its def's default (`PropValue::ofList({})`), since a read gives
    what the field holds.
- **Any other storage** goes through `ApiStruct::add` with a `ValueAccessor`, which gets and takes the whole
  value.
- **With undo** (`setValueUndo`, a script's `set`), a write is one step that keeps the old and the new
  value, which for these kinds are two counts.
- **A watcher** of such a member hears a change of the whole value, and not a set of an equal one.
- **A path into a value doesn't resolve yet:** `tool.stops[2].position` is an error. Read the list, and
  write the whole list back.

## What works today, and what doesn't yet
| Where | State |
|---|---|
| In memory: values, defs, `coerce`, a `PropertyBag`, command inputs and outputs from C++ | works |
| Display (`formatValue`) | a list as `[a, b, c]`, a struct as `{name: value}`, bytes as their size, cut after 64 parts |
| A property's metadata JSON | the item def, the fields, the limits, and the default (a list as an array, a struct as an object, bytes as hex) |
| Text: an invocation, a layout argument | works: see "In text" below |
| Files: a block's properties and entries, a graph definition's parameters, a duplicate, a block snapshot | works: see "In files" below |
| Scripts: reading and writing the values | works: see "From a script" below |
| The datapath: a struct member of these kinds, read and written whole, with undo and watchers | works: see "On the datapath" below |
| The datapath: a path into a value (`stops[2].position`), and commands that insert, remove and move a list's items | not yet: the second part of stage V5 |
| A pointer inside a list or struct | refused by `validate`: stage P1, after the optional-properties plan |
| Remembered inputs and tool settings | never: a list, struct or bytes input starts each run at its default |

- **An input of these kinds isn't remembered** because the next run without one would get the last set
  again: `mesh.extrude(faces=[3, 7, 12])` and then `mesh.extrude()`.
