# Enum sockets, and payload sockets registered by name

- **Status:** draft 2, 2026-12-24, after one pressure test (section 7). Approved.
  **Built** (2026-12-24), all three stages. Section 8 has what building them decided, and section 6 what UberTopo does
  next.
- **UberTopo's procedural graphs need enum sockets.** The owner decided on 2026-12-23 that enum sockets come before
  UberTopo's second generator, G2 (the host strategy, [§14](strategy/14-order-of-work.md)).
- **What they must do** is PD-011 in UberTopo's `docs/procedural-decisions.md`. The payload sockets are the first request
  under "For forge-planner" in its plan `2026-12-23-evaluator-core.md`.
- I wrote this plan after reading the code at coredcc `8e43524` and UberTopo `e7ff0b0`.
- Branch `coredcc/enum-sockets`.

## 1. What is missing

- **An enum can't be an input of a group.** A roof style or the side of a road can only be a param of a node. A group
  that wants to offer the choice needs a number in its place, such as -1 or 1.
- **A payload socket type needs a C++ type.** `addPayloadType<T>` takes its name from `PayloadTraits<T>`. UberTopo's types
  come from a table that is filled at run time, so it makes a C++ type for each name with a template
  (`dcc/proc/payload.h`), and every host has to list the names.

Both are the same gap: a socket type can't be registered from data.

## 2. The design

### 2.1 An enum value is its item's name
- A `GraphValue` of an enum socket is a **String that holds the item's key**, such as `LEFT`. There is no new
  `GraphValue::Type`, and no number.
- What this gives without further work:
  - files hold the name, so the order of the items can change;
  - `FlatGraph::structureKey()` holds it, since a string is structure and not a value. An enum picks code, so that is right;
  - an older build keeps the type's name and the value, as it does for any socket type it doesn't know.
- **A socket's type records that the socket is an enum.** For an enum value, `builtin(String)` and `typeOf` still
  answer `string`, just as they answer `vec3` for a color.

### 2.2 The items belong to the socket type
- New: `SocketTypeRegistry::addEnumType(name, items)`. `items` is a `PropertyDef` of kind Enum, which has the keys, the
  numbers, the UI names and the default already. Its own name and UI name are used for nothing.

      sockets.addEnumType("proc.side",
                          PropertyDef::enumProp("item").item("LEFT", 0).item("RIGHT", 1));

- `name` is identifiers joined by dots. The registry refuses with InvalidArgument: a def that fails `validate()`, one of
  another kind, and one that is dynamic, Optional, from the context or with items at run time.
- When a caller registers **the same name a second time,** the call succeeds if the keys, the numbers and the default
  match the first registration and the items are in the same order. Otherwise the call returns AlreadyExists. The
  first registration's UI names and owner stay.
- Busy while a graph evaluates, as for the other registrations.
- `SocketType::enumMeta()` gives the items, or null for any other type. This is how a bridge compares them with its own.
- `SocketType::holds()` is true for a String only if it is the key of an item. So a kernel that sets an output to
  `"LEFTT"` fails there, and so does `GraphInstance::setInput`.
- `SocketType::literalDef(name)` gives a new Enum `PropertyDef` with that name, the items and the default, so paths and UIs show
  a choice. Nothing else of the registered def carries over; its UI name would otherwise appear at every input.
- **One error for a value that doesn't fit:** `SocketType::checkValue(value)` is OK or says why not, with the wrong key and the keys
  there are. `setOutput`, `setInput`, foreach and `checkLiteral` (2.6) use it. Today they would say "is a proc.side, but was set
  to a String value".

### 2.3 Links
- An enum links only to a socket of the same type. The registry compares types by address, so a link compares nothing else.
- There is no conversion to or from `string`, `int` or another enum. A host may add one with `addConversion`, as for `quat`.
- **Tables don't follow this rule.** A column of a foreach has values and no socket type, so a color in such a column
  is a `vec3` already. In the same way, a text column feeds an enum input if every value is one of its keys, and an
  enum's column reads as text. A value that isn't a key fails that element with the error above.

This answers the two reasons for which [graph-evaluation.md](../graph-evaluation.md) rejects enum sockets:
- *A socket has no place for items.* It doesn't need one, since its type has them.
- *A link between two enums would have to compare them.* The items are compared once, when a type is registered again.

### 2.4 Values at paths, and in kernels
- **At a path** an enum socket behaves as every Enum member does: it reads as the item's number, and takes the key or the
  number.
- **In a kernel, a graph instance and a script's kernel** the value is the key.
  - The owner agreed to strings on 2026-12-24. Code that has to be fast converts the key to its own integer enum or bool
    once, before its hot loop. coredcc adds no helper for that.
- Two functions of `SocketType` translate, and are the identity for every other type:
  - `Result<GraphValue> fromProp(const PropValue &)`: a coerced value as a socket's value (number to key);
  - `PropValue toProp(const GraphValue &)`: the reverse, for the getters of paths.
- **What a def stores** is always the key, as a String `PropValue`: literals and the defaults of interface inputs.

These places call `GraphValue::fromProp` or `toProp` on what a path or a caller gives or gets, and have to use the new ones:

| Place | What it does |
|---|---|
| `GraphDef::setLiteral`, `setInterfaceDefault` | store what was coerced |
| `NodeTypeRegistry::build` | an input's default |
| `graph/api.cc`: `inputsStruct`, `addSocketStructs` (`value` and `default`) | getters |
| `bind/graph_instance_facades.cc`: `fromScript` | a script's value for a socket |

The following callers must keep using the plain `toProp`: `useLiteral` (`def_edit.cc`), `KeyWriter` (`flat_key.cc`),
`toScript` (`graph_instance_facades.cc`) and `script_table.cc`. If they did not, they would store, hash or hand to a
kernel a number.

### 2.5 Node types
- **Inputs:** `NodeTypeDef::enumInput(name, socketType, defaultKey = {}, uiName = {})`. An empty `defaultKey` is the type's
  default. `input(PropertyDef)` of an Enum stays an error, whose text now names `enumInput`, because a `PropertyDef` doesn't
  say which enum type it is. `inputDef(name)` finds nothing for an enum input, as for a payload input.
- **Errors** come when the node type is registered: NotFound for an unknown socket type or `defaultKey`, InvalidArgument for a
  socket type that isn't an enum.
- **Outputs** need nothing: `output(name, socketType)` takes any registered type.
- The enum type has to be registered before the node type, as a payload type has to be.
- `build()` makes the input's `PropertyDef` from the type's items. Today it copies `NodeTypeDef::literalDefs_` into the type
  at the end, which would drop it, so the list is filled as the inputs are read.

### 2.6 Stored values that no longer fit
An item can go away, a group's input can change from one enum to another, and a file can hold anything.

- **Reading:** such a value isn't used. The input has its default, as today for a value of another type.
- **A file holds at most one literal of a value type for each input** (`readValues` refuses two), and
  `GraphNode::literals` promises the same. Today `setLiteral` and `useLiteral` look for the literal to replace with
  `holds()`. With enums, a stored `LEFT` isn't held by a type without that item. A new value would then be *added*, and the
  saved file couldn't be loaded. So both look by value type (`v.type() == valueType`), and an enum's literal takes the place of
  any String at that input.
- **One text for each input has a price.** An input that changes between `string` and an enum, or between two enums, keeps its
  text:
  - if the text is a key of the new type, it is used. `LEFT` of one enum becomes `LEFT` of the other;
  - if not, the input has its default and `checkLiteral` reports the text;
  - setting a value under the new type replaces the text, so changing the type back doesn't bring it back. Undo does.
    The comment at `GraphNode::literals` promises more than that and is corrected.
- **An interface's own default** goes when the new type doesn't hold it, as today (`setInterfaceType`). The literals of the nodes
  that use the group stay, because they are in other defs.
- **`useLiteral(on)`** of a value that doesn't fit is FailedPrecondition with the reason. It would otherwise put the default in
  the place of what is stored. `useLiteral(off)` works.
- **New:** `GraphDef::checkLiteral(node, key)` and `checkInterfaceDefault(id)` give the reason, as `checkParam` does. A value of
  another value type is no error, nor is a literal that is `off`: those are kept on purpose. Whether the input is linked is not
  looked at. A bridge that refuses graphs with bad values (UberTopo's PD-016) calls them for its unlinked inputs.
- **`GraphInstance::setInput`:** a value set before the interface changed its type is used if the new type holds it, and
  otherwise ignored, as today.

### 2.7 Payload types by name
- New: `SocketTypeRegistry::addNamedPayloadType(name)`, for graphs whose values are never made in coredcc, as those of a
  compiled kind.
- The type is an ordinary payload type: no literal, a null default, links only to itself.
- **Registering an enum type by name and calling `addPayloadType<T>` with that name** gives one type, whichever call
  comes first. The C++ type claims the name when it comes second. A second C++ type is AlreadyExists, as today. This
  lets UberTopo move over without breaking a host that still has the template. The first registration's kit owns the
  name.
- The name follows the same rule as an enum type's.
- A name that a type with a literal has (`float`, or an enum) is AlreadyExists. The check has to look at the value type, since
  neither those nor a type registered by name have a C++ type to compare.

### 2.8 Struct registration
- Each type with a literal has two `ApiStruct`s (`addSocketStructs`). They are made once today, when `NodeTypeRegistry` is
  created, because no such type could come later.
- `addEnumType` first asks the Runtime for `NodeTypeRegistry`, which creates it if need be, and then makes the two structs
  itself. So there is one order of events, and the structs belong to the kit that registers the enum.
- It checks that the structs' names are free before it registers anything. `addSocketStructs` returns a Status instead of
  aborting. The ChangeBus's epoch moves as for a new node type.

## 3. What doesn't change
- The payload version of graphs (2), and the format of the structure key (1).
- Existing graphs, node types and hosts. forgedcc registers one payload type (`render.Closure`) and nothing else here.
- Enum params, and the evaluator.

## 4. Not in scope
- **This plan does not let scripts register enum types or enum inputs.** Nobody has asked to register enum types or
  enum inputs from a script. A script can set and read enum sockets, and use graphs that have them. The bindings can
  be added later.
- **Constant nodes** (`value.*`) for enum types. A kit registers its own.
- **A renamed item.** Enum params have no alias for one either. A renamed *type* works through `TypeAliases`.
- **Flags sockets.**

## 5. Stages
One pull request with a commit for each stage. Each stage updates the documents it makes wrong.

| Stage | What | Tests |
|---|---|---|
| E1 | `addNamedPayloadType`, `addEnumType`, `enumMeta`, `holds`, `checkValue`, `literalDef`, `fromProp`, `toProp`, the structs | registering in every order, twice, and with what is refused; before and after `NodeTypeRegistry`; kit owners |
| E2 | `enumInput`, literals, interface defaults, the lookup by value type, `checkLiteral`, `checkInterfaceDefault` | set, read, undo and reset at a node, a group and an interface; change an interface from `string` to an enum and from one enum to another, set, undo, save and load; a file whose type isn't registered, saved again byte for byte |
| E3 | Evaluating, flattening, foreach, scripts | an enum through two nested groups; text and enum columns into an enum input; a wrong key from a kernel; the structure key differs by item and not by the items' order; a script sets one by key |

- Documents: `graph-evaluation.md` ("Rejected"), `embedding.md` ("Socket types and conversions"), `modules.md`, and the doc
  comments that say a host can't add a type with a literal, or that enums aren't sockets.
- `tests/graph/random_world.h` and `naive_eval.h`, the evaluator written again for the tests, get an enum type. The random
  tests of the evaluator and of flattening then cover it.

## 6. For UberTopo, when it is merged
- **Done in UberTopo#14** (merged 2026-12-24). Building it corrected this section: the points marked "added" and the list of
  tests.
- `proc_socket_name` of an enum type gives `proc.` + its name, and `register_proc_graphs` registers enum and payload types from
  the op table itself. `dcc/proc/payload.h` can go, with its uses in `proc_facade.h`, `proc_generators.h` and five tests
  (`test_dcc_proc`, `_lists`, `_collections`, `_facade` and `_placement`), and the text in `check_socket` that names it.
- `node_type` calls `enumInput` for an input of an enum type. `input(property_of(...))` stays an error for one.
- `value_of` has to take both forms: a param is still an Enum with a number, and `GraphDef::literalValue` gives a String with
  the key.
- The bridge calls `checkLiteral` for every unlinked input, optional ones too. For a stored key that isn't an item,
  `usesLiteral` is false, and an optional input would silently be `none`.
- **Added:** it also calls `checkLiteral` for the literals at a group's output node, and `checkInterfaceDefault` wherever an
  interface's default is used.
- **Added:** the message of `checkLiteral` doesn't name the input, so the bridge adds it.
- **Added: when a stored key goes bad.** One Runtime never gives a type fewer items, since `addEnumType` refuses other items
  under the same name. It happens when another build loads the file, when types are registered after loading, or when an
  interface input changes from `string` to an enum.

## 7. The pressure test
A fresh agent had the plan and the code, but not the reasoning, and tried to prove the plan wrong on 2026-12-24. It read code and
ran nothing, so no behavior at run time has been tried.

**Broke in draft 1, and what changed:**

| Claim | What is true | Change |
|---|---|---|
| Nothing converts between an enum and text | A foreach's columns have no socket type | 2.3 says so, with an error of its own |
| Values of another type are kept, so nothing is lost | `string` and all enums share one stored text | 2.6 states the price; `checkLiteral` skips `off` |
| The structs can wait for `NodeTypeRegistry` | They would belong to `core`, and a name clash would abort | 2.8: one order, and a Status |
| The def's own name is ignored | `validate()` looks at it | 2.2: it has to be valid, and is used for nothing |
| Section 6 lists what UberTopo changes | `node_type`, params and optional inputs were missing | Section 6 |

It also found the calls that must stay as they are (2.4), the UI name that would leak (2.2), and `naive_eval.h` (section 5).
Rules that draft 1 left open are now in 2.2, 2.5 and 2.7.

**Survived:**
- `builtin(String)` and `typeOf` go on answering `string`, and links compare types by address.
- The structure key holds the item's key, and not the order of the items.
- Looking a literal up by `holds()` would add a second one that the reader refuses. Looking up by value type prevents that, and
  changes nothing for other types.
- Undo and redo restore stored values, interface types and defaults as they were.
- A type registered after a file was loaded is noticed, and an older build keeps the type's name and the value.
- Payload types by name work in both orders, and points 1 to 5 of PD-011 are met. Point 6 is met for links, not for tables.

## 8. Decisions made while building

**E1:**
- **`checkValue` is a TypeMismatch for every value that doesn't fit,** a wrong key included. The text of a wrong key lists
  all the keys, and close ones are suggestions of the Status. The error of a conversion that gives a wrong value
  (Internal) now has this text too.
- **`fromProp` translates only an Enum value.** A number that no item has is OutOfRange. A String comes back as it is,
  since that is how a def stores a key; whether it is a key is for `holds` or `checkValue` to say.
- **`toProp` of a value that an enum type doesn't hold is Undefined.**
- **`literalDef` always sets the default explicitly,** also when it is the first item. An input made from it is never
  "required" (`PropertyDef::isRequired`).
- **`addEnumType` checks its arguments, then makes `NodeTypeRegistry`, then looks the name up.** The registry adds a
  payload type of its own (`Elements`), which could have the name. So a name or a def that is refused as invalid
  makes no registry, and a name that is taken does.
- **`addEnumType` adds the two structs before it adds the type.** If `addEnumType` can't add one of the structs, it
  doesn't add the type, so a type never exists without its structs.
- **`addPayloadType<T>` doesn't check the form of its name,** as before. Only the types registered by name follow the
  rule for names.
- **A C++ type that takes over a name** changes no stamp, since nothing that a graph can see changes.
- **`inputsStruct` still uses the plain `toProp`.** No node type can have an enum input until E2, which changes it. The
  getters of `addSocketStructs` are done. The setters are not: `GraphDef::setLiteral` and `setInterfaceDefault`
  accept an enum's value and store its number instead of its key, so it reads as the type's default. E2 has to store
  the key (`SocketType::fromProp`). Until then only the `restore` calls can give an enum socket a value.

**E2:**
- **`GraphNode::storedLiteral(key, type)`** is the one lookup by value type. `setLiteral`, `useLiteral` and
  `checkLiteral` use it. It is public, since `literal` gives only a value that is in use and fits.
- **`checkLiteral` gives the Status of `SocketType::checkValue` as it is,** a TypeMismatch that names the socket type, the text
  and the items, but not the input. It is OK for whatever it can't judge: no such input, a payload, or a type that isn't
  registered. `checkInterfaceDefault` is the same for an unknown id.
- **`useLiteral(on)` is refused also when the value that doesn't fit is in use already.** Nothing changes then, not even
  a version.
- **When `setLiteral` or `setInterfaceDefault` gets a wrong key or number,** the call returns the same errors as an
  Enum property does: NotFound and OutOfRange.
- **`NodeTypeRegistry::checkReplace` needed no change.** It compares the inputs' socket types by address, so an enum with
  the same items under another name is another type. Defaults still don't count.
- **At a path** a stored value that doesn't fit can be replaced, but not reset, as for any member that isn't Optional. A
  reset is `setLiteral` with Undefined, or that of `GraphEdit`, which can be undone.

**E3:**
- **One form for the three places that use `checkValue`:** the kind and name of the place, then the text of `checkValue`, as in
  `output 'side': a socket of type 'proc.side' can't be 'LEFTT', ...`. `withPlace` (`base/text.h`) adds the place and
  keeps the code and the suggestions. So the messages of `setOutput` and `setInput` changed for every type, not only
  for enums. The codes didn't.
- **In a foreach, `checkValue` speaks only for a text in an enum's column, and only if there is no conversion from `string`
  to that enum.** With an added conversion, the texts that aren't keys go to it, and its errors are its own. A key is
  never converted. A column of numbers still says that there is no conversion.
- **A script's wrong key** has the errors of any Enum property, in `graphSetInput` and `nodeSetOutput`: NotFound with
  suggestions, and OutOfRange for a number. `checkValue` never sees it, since `coerce` comes first.
- **The default runs of the random tests assert** that keys, texts that aren't keys and added conversions all came up.
  Half of the worlds of `random_world.h` add the conversion from `string` to an enum at the start. The default runs of
  `test_graph_random` and `test_graph_flat_key_random` have 10 worlds more, since the enums thin out the other types.

**We made the following change after CI first ran on the pull request:**
- **`SocketType::checkValue` was called `check`,** which broke all four native builds in `test_compile_embed`. That test
  includes the public headers after a macro `check`, as Unreal defines one. The stages were built without that test, so
  only CI found it. A change to a public header should build `test_compile_embed` locally.
