#include "coredcc/command/last_used.h"

#include "coredcc/api/change_bus.h"
#include "coredcc/base/kit.h"
#include "coredcc/base/text.h"
#include "coredcc/command/executor.h"
#include "coredcc/command/literal.h"
#include "coredcc/parse/invocation.h"

#include <cstring>

namespace coredcc {

namespace {

/* A list, struct or bytes input isn't remembered: a later run that passes no set must
 * not get the last one, and an older build can't read their text. Nor is a fromContext
 * input: a remembered value would be applied as given, and stop every later capture. */
bool storable(const PropertyDef &def)
{
  if (def.isFromContext()) {
    return false;
  }
  switch (def.kind()) {
  case PropKind::Pointer:
  case PropKind::Collection:
  case PropKind::List:
  case PropKind::StructValue:
  case PropKind::Bytes:
    return false;
  case PropKind::Bool:
  case PropKind::Int:
  case PropKind::Float:
  case PropKind::String:
  case PropKind::Enum:
  case PropKind::Flags:
  case PropKind::Vec2:
  case PropKind::Vec3:
  case PropKind::Vec4:
  case PropKind::Mat4:
  case PropKind::Quat:
    return !def.hasAccess(PropAccess::NotRemembered);
  }
  return false;
}

constexpr const char *kItemBase = "coredcc.CommandDefaults";

} // namespace

LastUsedStore::~LastUsedStore()
{
  destroyEntries();
  for (Entry *e : retired_) {
    litestl::alloc::Delete(e);
  }
}

void LastUsedStore::putAway(const CommandDef &def)
{
  adoptKept(def);
  changed(); /* paths and watchers look the command up again */
  Entry *const *found = byId_.lookup_ptr(def.id().value);
  if (!found) {
    return;
  }
  Entry *e = *found;
  if (std::string line = lineOf(*e); !line.empty()) {
    unknown_.append(Unknown{def.name().c_str(), std::move(line)});
  }
  e->resetAll();
  for (int i = 0; i < int(entries_.size()); i++) {
    if (entries_[i] == e) {
      entries_.remove_at(i);
      break;
    }
  }
  byId_.remove(def.id().value);
  retired_.append(e);
}

LastUsedStore::Entry &LastUsedStore::entry(const CommandDef &def)
{
  adoptKept(def);
  if (Entry **e = byId_.lookup_ptr(def.id().value)) {
    return **e;
  }
  Entry *e = litestl::alloc::New<Entry>("coredcc::LastUsedStore::Entry");
  static_cast<PropertyBag &>(*e) = def.newInputs();
  e->command = &def;
  entries_.append(e);
  byId_.add(def.id().value, e);
  return *e;
}

const LastUsedStore::Entry *LastUsedStore::findEntry(const CommandDef &def) const
{
  if (def.retired()) {
    return nullptr; /* the entry of its id is another def's, of another shape */
  }
  /* Reading a kept line moves values within the store without changing them. */
  const_cast<LastUsedStore *>(this)->adoptKept(def);
  Entry *const *e = byId_.lookup_ptr(def.id().value);
  return e ? *e : nullptr;
}

void LastUsedStore::adoptKept(const CommandDef &def)
{
  if (unknown_.size() == 0) {
    return;
  }
  const CommandRegistry &commands = rt_.ext<CommandRegistry>();
  for (int i = 0; i < int(unknown_.size());) {
    if (commands.find(unknown_[i].command) != &def) {
      i++;
      continue;
    }
    const std::string line = std::move(unknown_[i].line);
    unknown_.remove_at(i);
    Result<Invocation> inv = parseInvocation(line);
    if (inv.ok()) {
      readArgs(def, *inv, false);
    }
  }
}

void LastUsedStore::adoptAllKept()
{
  const CommandRegistry &commands = rt_.ext<CommandRegistry>();
  for (int i = 0; i < int(unknown_.size());) {
    if (const CommandDef *def = commands.find(unknown_[i].command)) {
      adoptKept(*def); /* removes this line */
    } else {
      i++;
    }
  }
}

void LastUsedStore::readArgs(const CommandDef &def, const Invocation &inv, bool notify)
{
  Entry &e = entry(def);
  for (bool dynamic : {false, true}) {
    for (const InvocationArg &arg : inv.args) {
      const int i = e.indexOf(arg.name.c_str());
      if (i < 0 || e.def(i).isDynamic() != dynamic) {
        continue;
      }
      Result<PropValue> v = parseLiteral(rt_, e.resolvedDef(i), arg.value);
      if (v.ok()) {
        put(def, arg.name.c_str(), *v, notify).ignore();
      }
    }
  }
}

void LastUsedStore::remember(const CommandDef &def, const PropertyBag &inputs)
{
  /* An input given as unset (givenUnset) isn't recorded, so the value remembered before
   * stays, and the next run that doesn't give the input gets it back (plan 13, OQ-O10).
   * The bag's "given as unset" state would let this become a policy: erase on unset. */
  if (def.retired()) {
    return;
  }
  for (int i : inputs.setOrder()) {
    if (inputs.wasSet(i) && storable(inputs.def(i))) {
      set(def, inputs.def(i).apiName().c_str(), inputs.value(i)).ignore(); /* coerced */
    }
  }
}

void LastUsedStore::apply(const CommandDef &def, PropertyBag &bag) const
{
  const Entry *e = findEntry(def);
  if (!e) {
    return;
  }
  for (int i : e->setOrder()) {
    const char *name = e->def(i).apiName().c_str();
    const int at = bag.indexOf(name);
    /* An input given as unset stays so: run(id, {pivot: null}) means no pivot. */
    if (e->wasSet(i) && at >= 0 && !bag.givenUnset(at)) {
      bag.setAt(at, e->value(i)).ignore(); /* a def that changed: keep the default */
    }
  }
}

const PropValue *LastUsedStore::get(const CommandDef &def, std::string_view input) const
{
  const Entry *e = findEntry(def);
  return e && e->isSet(input) ? e->PropertyBag::get(input) : nullptr;
}

Status
LastUsedStore::set(const CommandDef &def, std::string_view input, const PropValue &value)
{
  return put(def, input, value, true);
}

Status LastUsedStore::put(const CommandDef &def,
                          std::string_view input,
                          const PropValue &value,
                          bool notify)
{
  if (def.retired()) {
    return Status::error(StatusCode::FailedPrecondition,
                         (std::string("last-used value '") + std::string(input) +
                          "': " + rt_.ext<CommandRegistry>().whatBecameOf(def))
                             .c_str());
  }
  const PropertyDef *in = def.findInput(input);
  if (!in) {
    return Status::error(
        StatusCode::NotFound,
        (std::string(def.name().c_str()) + " has no input '" + std::string(input) + "'")
            .c_str());
  }
  if (!storable(*in)) {
    return Status::error(StatusCode::Unsupported,
                         (std::string(input) +
                          ": Pointer, Collection and NotRemembered inputs aren't kept")
                             .c_str());
  }
  Entry &e = entry(def);
  const int i = e.indexOf(input);
  const PropValue before = e.value(i);
  const bool wasSet = e.wasSet(i);
  CDCC_TRY(e.setAt(i, value));
  if (notify && (e.wasSet(i) != wasSet || !(e.value(i) == before))) {
    changed();
  }
  return Status();
}

void LastUsedStore::forget(const CommandDef &def)
{
  if (def.retired()) {
    return;
  }
  adoptKept(def); /* a kept line of the command's goes too */
  if (Entry **e = byId_.lookup_ptr(def.id().value)) {
    (*e)->resetAll();
    changed();
  }
}

void LastUsedStore::clear()
{
  destroyEntries();
  unknown_.clear();
  changed();
}

void LastUsedStore::changed()
{
  /* Not a notify: the owner of the values is whatever root has the collection. */
  rt_.ext<ChangeBus>().bumpEpoch();
}

void LastUsedStore::destroyEntries()
{
  for (Entry *e : entries_) {
    litestl::alloc::Delete(e);
  }
  entries_.clear();
  byId_.clear();
}

std::string LastUsedStore::lineOf(const Entry &e) const
{
  std::string args;
  for (int i = 0; i < e.size(); i++) {
    if (!e.wasSet(i)) {
      continue;
    }
    Result<std::string> lit = formatLiteral(rt_, e.resolvedDef(i), e.value(i));
    if (lit.ok()) {
      args += (args.empty() ? "" : " ") + std::string(e.def(i).apiName().c_str()) + "=" +
              *lit;
    }
  }
  return args.empty() ? args
                      : std::string(e.command->name().c_str()) + "(" + args + ")";
}

std::string LastUsedStore::serialize() const
{
  const_cast<LastUsedStore *>(this)->adoptAllKept(); /* so each command has one line */
  std::string out;
  for (const Entry *e : entries_) {
    if (const std::string line = lineOf(*e); !line.empty()) {
      out += line + "\n";
    }
  }
  for (const Unknown &u : unknown_) {
    out += u.line + "\n"; /* commands that still aren't registered */
  }
  return out;
}

litestl::util::Vector<std::string> LastUsedStore::unknownCommands() const
{
  const_cast<LastUsedStore *>(this)->adoptAllKept();
  litestl::util::Vector<std::string> out;
  for (const Unknown &u : unknown_) {
    out.append(u.command);
  }
  return out;
}

Status LastUsedStore::load(std::string_view text)
{
  Status first; /* the first bad line; the rest still load */
  int line = 0;
  size_t pos = 0;
  while (pos < text.size()) {
    size_t end = text.find('\n', pos);
    if (end == std::string_view::npos) {
      end = text.size();
    }
    std::string_view ln = text.substr(pos, end - pos);
    pos = end + 1;
    line++;
    while (!ln.empty() && (ln.back() == '\r' || ln.back() == ' ' || ln.back() == '\t')) {
      ln.remove_suffix(1);
    }
    if (ln.empty() || ln[0] == '#') {
      continue;
    }
    Result<Invocation> inv = parseInvocation(ln);
    if (!inv.ok()) {
      if (first.ok()) {
        first = Status::error(
            StatusCode::InvalidArgument,
            ("LastUsed line " + std::to_string(line) + ": " + inv.status().message())
                .c_str());
      }
      continue;
    }
    const CommandDef *def = rt_.ext<CommandRegistry>().find(inv->command.c_str());
    int kept = -1;
    for (int i = 0; i < int(unknown_.size()); i++) {
      kept = unknown_[i].command == inv->command.c_str() ? i : kept;
    }
    if (!def) {
      /* A command that's gone, or an addon that's off: kept, once per command. */
      if (kept >= 0) {
        unknown_[kept].line = std::string(ln);
      } else {
        unknown_.append(Unknown{inv->command.c_str(), std::string(ln)});
      }
      continue;
    }
    readArgs(*def, *inv, true); /* `entry` reads a kept line of def's first */
  }
  return first;
}

/* ---- datapath ---- */

StructId LastUsedStore::baseStruct()
{
  return StructId::of(kItemBase);
}

StructId LastUsedStore::itemStruct(const CommandDef &def)
{
  ApiRegistry &reg = rt_.ext<ApiRegistry>();
  if (def.retired() || !reg.find(baseStruct())) {
    return StructId();
  }
  std::string name = std::string(kItemBase) + ":" + def.name().c_str();
  if (def.generation() > 1) {
    name += "@" + std::to_string(def.generation()); /* a struct can't change */
  }
  const StructId id = StructId::of(name);
  if (reg.find(id)) {
    return id;
  }
  ApiStruct st(name);
  st.parent(baseStruct());
  for (int i = 0; i < def.inputCount(); i++) {
    const PropertyDef &in = def.inputDef(i);
    if (!storable(in)) {
      continue;
    }
    const std::string input = in.apiName().c_str();
    const CommandDef *command = &def; /* registered, so it stays, if only as retired */
    /* What a retired one's accessor reads: a value that no reader takes for this input's,
     * so each gives an error. Undefined would be a valid answer of an Optional one. */
    const PropValue none =
        in.kind() == PropKind::Bool ? PropValue::ofInt(0) : PropValue::ofBool(false);
    ValueAccessor a;
    a.get = [command, input, none](const PointerRef &self, Context &) {
      const PropertyBag &bag = *static_cast<const PropertyBag *>(self.data);
      return command->retired() ? none : bag.value(bag.indexOf(input));
    };
    a.set = [this, command, input](const PointerRef &, Context &, const PropValue &v) {
      return set(*command, input, v);
    };
    PropertyDef d = in;
    d.access(PropAccess::NoUndo); /* preferences, not document edits */
    st.add(std::move(d), std::move(a));
  }
  /* The struct is the command's owner's. */
  DerivedKitScope scope(rt_, rt_.kits().ownerOf<CommandRegistry>(def.name().c_str()));
  Result<const ApiStruct *> added = reg.add(std::move(st));
  CDCC_CHECK(added.ok(), "LastUsedStore: registering a commandDefaults struct failed");
  return id;
}

void LastUsedStore::addCollectionTo(ApiStruct &root, std::string_view memberName)
{
  ApiRegistry &reg = rt_.ext<ApiRegistry>();
  if (!reg.find(baseStruct())) {
    CoreKitScope scope(rt_); /* a host calls this while it builds its own root */
    CDCC_CHECK(reg.add(ApiStruct(kItemBase)).ok(), "LastUsedStore: base struct");
  }
  CollectionAccessor c;
  c.length = [this](const PointerRef &, Context &) {
    return int64_t(rt_.ext<CommandRegistry>().size());
  };
  c.at = [this](const PointerRef &, Context &, int64_t i) {
    const CommandDef &def = rt_.ext<CommandRegistry>().at(int(i));
    return PointerRef{
        static_cast<PropertyBag *>(&entry(def)), itemStruct(def), OwnerKey()};
  };
  c.lookup = [this](const PointerRef &, Context &, const KeySegment &key) {
    const CommandDef *def = key.kind == KeySegment::Kind::StringKey
                                ? rt_.ext<CommandRegistry>().find(key.text.c_str())
                                : nullptr;
    PropertyBag *bag = def ? &entry(*def) : nullptr;
    return bag ? PointerRef{bag, itemStruct(*def), OwnerKey()} : PointerRef();
  };
  c.staticItem = [this](const KeySegment &key) -> Result<StructId> {
    const CommandRegistry &commands = rt_.ext<CommandRegistry>();
    const CommandDef *def = key.kind == KeySegment::Kind::StringKey
                                ? commands.find(key.text.c_str())
                                : nullptr;
    return def ? Result<StructId>(itemStruct(*def)) : commands.unknown(key.text.c_str());
  };
  c.keyOf = [](const PointerRef &, Context &, const PointerRef &item) {
    const auto *e =
        static_cast<const Entry *>(static_cast<const PropertyBag *>(item.data));
    return KeySegment::stringKey(e->command->name().c_str());
  };
  root.addCollection(
      PropertyDef::collectionProp(memberName, baseStruct()).access(PropAccess::NoUndo),
      std::move(c));
}

Status LastUsedStore::validate() const
{
  if (int(byId_.size()) != int(entries_.size())) {
    return Status::error(StatusCode::Internal, "LastUsedStore: index and list differ");
  }
  return Status();
}

} // namespace coredcc
