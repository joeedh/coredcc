#include "coredcc/command/literal.h"

#include "coredcc/api/ref_text.h"
#include "coredcc/api/resolve.h"
#include "coredcc/base/text.h"
#include "coredcc/lib/block_list.h"

#include <cerrno>
#include <cmath>
#include <cstdlib>
#include <cstring>

namespace coredcc {

namespace {

Status bad(const PropertyDef &def, const std::string &why)
{
  return Status::error(StatusCode::InvalidArgument,
                       (std::string(def.apiName().c_str()) + ": " + why).c_str());
}

void appendNumber(std::string &out, double v)
{
  appendDouble(out, v); /* nan, inf and -inf read back as (signed) identifiers */
}

} // namespace

Result<std::string>
formatLiteral(const Runtime &rt, const PropertyDef &def, const PropValue &value)
{
  std::string out;
  if (def.kind() == PropKind::Pointer && value.isUndefined()) {
    return std::string("\"\""); /* no pointer, as parsePointer reads it */
  }
  if (def.kind() != PropKind::Collection && value.type() != valueTypeFor(def.kind())) {
    return bad(def,
               std::string("a ") + propValueTypeName(value.type()) + " isn't a value of a " +
                   propKindName(def.kind()));
  }
  switch (def.kind()) {
  case PropKind::Bool:
    return std::string(value.asBool() ? "true" : "false");
  case PropKind::Int:
    return std::to_string(value.asInt());
  case PropKind::Float:
    appendNumber(out, value.asFloat());
    return out;
  case PropKind::String:
    appendQuoted(out, value.asString().c_str());
    return out;
  case PropKind::Enum: {
    const EnumItem *item = def.enumMeta()->findValue(value.asEnum());
    if (!item) {
      return bad(def, "the value " + std::to_string(value.asEnum()) + " has no item");
    }
    return std::string(item->key.c_str());
  }
  case PropKind::Flags: {
    uint64_t rest = value.asFlags();
    if (rest == 0) {
      return std::string("0");
    }
    std::string keys;
    for (const EnumItem &item : def.enumMeta()->items) {
      const uint64_t bit = uint64_t(item.value);
      /* All of its bits, or a multi-bit item would add the ones that are clear. */
      if (bit != 0 && (rest & bit) == bit) {
        keys += keys.empty() ? "" : "|";
        keys += item.key.c_str();
        rest &= ~bit;
      }
    }
    if (rest != 0) {
      return bad(def, "a flag bit has no item");
    }
    appendQuoted(out, keys);
    return out;
  }
  case PropKind::Vec2:
  case PropKind::Vec3:
  case PropKind::Vec4:
  case PropKind::Quat:
  case PropKind::Mat4:
    out += '(';
    for (int i = 0; i < value.componentCount(); i++) {
      out += i ? ", " : "";
      appendNumber(out, value.component(i));
    }
    out += ')';
    return out;
  case PropKind::Pointer:
    appendQuoted(out, formatRef(rt, value.asPointer()));
    return out;
  case PropKind::List: {
    const ListMeta *m = def.listMeta();
    if (value.type() != PropValue::Type::List || !m->item) {
      return bad(def, "not a list of its item def");
    }
    out += '[';
    for (size_t i = 0; i < value.listSize(); i++) {
      Result<std::string> item = formatLiteral(rt, *m->item, value.listItem(i));
      if (!item.ok()) {
        return detail::placedError(item.status(),
                                   std::string(def.apiName().c_str()) + "[" +
                                       std::to_string(i) + "]",
                                   "item");
      }
      out += i ? ", " : "";
      out += *item;
    }
    out += ']';
    return out;
  }
  case PropKind::StructValue: {
    if (value.type() != PropValue::Type::Struct) {
      return bad(def, "not a struct value");
    }
    out += '{';
    for (size_t i = 0; i < value.structSize(); i++) {
      const char *name = value.structName(i).c_str();
      const PropertyDef *field = def.structMeta()->find(name);
      if (!field) {
        return bad(def, std::string("no field '") + name + "'");
      }
      Result<std::string> item = formatLiteral(rt, *field, value.structValue(i));
      if (!item.ok()) {
        return detail::placedError(
            item.status(), std::string(def.apiName().c_str()) + "." + name, name);
      }
      /* Bare: a def's field names are identifiers. */
      out += i ? " " : "";
      out += name;
      out += '=';
      out += *item;
    }
    out += '}';
    return out;
  }
  case PropKind::Bytes: {
    const std::optional<std::span<const uint8_t>> bytes = value.tryBytes();
    if (!bytes) {
      return bad(def, "not bytes");
    }
    out += "x\"";
    appendHex(out, bytes->data(), bytes->size());
    out += '"';
    return out;
  }
  case PropKind::Collection:
    break;
  }
  return Status::error(StatusCode::Unsupported,
                       (std::string(def.apiName().c_str()) + ": " +
                        propKindName(def.kind()) + " values have no literal form")
                           .c_str());
}

namespace {

/* An integer literal; out of int64's range is an error, not a clamp. */
Result<int64_t> integer(const PropertyDef &def, const char *text)
{
  errno = 0;
  const long long v = std::strtoll(text, nullptr, 10);
  if (errno == ERANGE) {
    return bad(def, std::string("'") + text + "' is out of range");
  }
  return int64_t(v);
}

/* A scalar as a number, for numeric kinds; nan and inf are identifiers. */
Result<double> number(const PropertyDef &def, const RawScalar &s)
{
  if (s.kind == RawScalar::Kind::Number) {
    const double v = std::strtod(s.text.c_str(), nullptr);
    if (std::isinf(v)) {
      return bad(def,
                 std::string("'") + s.text.c_str() + "' is out of range (write inf)");
    }
    return v;
  }
  if (s.kind == RawScalar::Kind::Identifier) {
    const char *t = s.text.c_str();
    if (strcmp(t, "inf") == 0 || strcmp(t, "+inf") == 0) {
      return INFINITY;
    }
    if (strcmp(t, "-inf") == 0) {
      return -INFINITY;
    }
    if (strcmp(t, "nan") == 0) {
      return double(NAN);
    }
  }
  return bad(def, std::string("expected a number, got '") + s.text.c_str() + "'");
}

} // namespace

namespace {

static_assert(kRawValueMaxDepth == kValueMaxDepth);

/* `ctx` is null without one: a pointer is then a reference's text, and never a path. */
Result<PropValue>
literalValue(const Runtime &rt, Context *ctx, const PropertyDef &def, const RawValue &raw);

/* A sequence as a list: each item is a literal of the item def. */
Result<PropValue>
listLiteral(const Runtime &rt, Context *ctx, const PropertyDef &def, const RawValue &raw)
{
  const ListMeta *m = def.listMeta();
  /* The ids of blocks as text, which the inputs that are lists of pointers to blocks
   * were until A2's stage P2: read for one release (the A2 plan, section 3.10). */
  if (const RawScalar *text = raw.asString();
      text && m->item && m->item->kind() == PropKind::Pointer)
  {
    Result<litestl::util::Vector<BlockId>> ids = parseBlockIds(rt, text->text.c_str());
    if (!ids.ok()) {
      return bad(def,
                 std::string("expected a list of references, as [\"a\", \"b\"], or the "
                             "ids of blocks as text: ") +
                     ids.status().message());
    }
    return blockList(std::span<const BlockId>(ids->data(), size_t(ids->size())));
  }
  if (!raw.isSequence() || !m->item) {
    return bad(def, std::string("expected a list, as [a, b], got ") + raw.describe());
  }
  litestl::util::Vector<PropValue> items;
  for (size_t i = 0; i < raw.items.size(); i++) {
    Result<PropValue> v = literalValue(rt, ctx, *m->item, raw.items[i]);
    if (!v.ok()) {
      return detail::placedError(
          v.status(),
          std::string(def.apiName().c_str()) + "[" + std::to_string(i) + "]",
          "item");
    }
    items.append(std::move(*v));
  }
  return PropValue::makeList(std::move(items));
}

/* A struct as a struct value: each field is a literal of the field's def. A field that
 * isn't given is left out, and coerce() gives it its default. */
Result<PropValue>
structLiteral(const Runtime &rt, Context *ctx, const PropertyDef &def, const RawValue &raw)
{
  const StructMeta *m = def.structMeta();
  if (raw.kind != RawValue::Kind::Struct) {
    return bad(def,
               std::string("expected a struct, as {name=value}, got ") + raw.describe());
  }
  litestl::util::Vector<PropValue::Field> fields;
  for (size_t i = 0; i < raw.items.size(); i++) {
    const char *name = raw.names[i].c_str();
    const PropertyDef *field = m->find(name);
    if (!field) {
      std::string msg = std::string(def.apiName().c_str()) + ": no field ";
      appendQuoted(msg, name);
      Status err = Status::error(StatusCode::InvalidArgument, msg.c_str());
      Suggester sg(name);
      for (int j = 0; j < m->count(); j++) {
        sg.consider(m->at(j).apiName().c_str());
      }
      sg.addTo(err);
      return err;
    }
    Result<PropValue> v = literalValue(rt, ctx, *field, raw.items[i]);
    if (!v.ok()) {
      return detail::placedError(
          v.status(), std::string(def.apiName().c_str()) + "." + name, name);
    }
    fields.append({raw.names[i], std::move(*v)});
  }
  return PropValue::makeStruct(std::move(fields));
}

/* A literal as a value of the def's kind, whatever its range, items and length are. */
Result<PropValue>
literalValue(const Runtime &rt, Context *ctx, const PropertyDef &def, const RawValue &raw)
{
  if (ctx && def.kind() == PropKind::Pointer) {
    return parsePointer(*ctx, def, raw);
  }
  const int comps = componentCount(def.kind());
  if (comps > 1) {
    const std::string want = "expected a tuple of " + std::to_string(comps) + " numbers";
    if (!raw.isSequence() || int(raw.items.size()) != comps) {
      return bad(def, want);
    }
    double c[16];
    for (int i = 0; i < comps; i++) {
      const RawScalar *item = raw.items[size_t(i)].asScalar();
      if (!item) {
        return bad(def, want);
      }
      Result<double> d = number(def, *item);
      if (!d.ok()) {
        return d.status();
      }
      c[i] = *d;
    }
    return PropValue::ofComponents(valueTypeFor(def.kind()), c);
  }
  if (def.kind() == PropKind::List) {
    return listLiteral(rt, ctx, def, raw);
  }
  if (def.kind() == PropKind::StructValue) {
    return structLiteral(rt, ctx, def, raw);
  }
  if (def.kind() == PropKind::Bytes) {
    if (raw.kind != RawValue::Kind::Bytes) {
      return bad(def, std::string("expected bytes, as x\"00ff\", got ") + raw.describe());
    }
    return PropValue::makeBytes({raw.bytes.data(), raw.bytes.size()});
  }
  if (def.kind() == PropKind::Flags && raw.isSequence()) {
    /* [A, B]: the keys, which coerce() turns into the flags. */
    litestl::util::Vector<PropValue> keys;
    for (const RawValue &item : raw.items) {
      const RawScalar *key = item.asScalar();
      if (!key || key->kind == RawScalar::Kind::Number) {
        return bad(def, "expected flag keys, as [A, B]");
      }
      keys.append(PropValue::ofString(key->text.c_str()));
    }
    return PropValue::makeList(std::move(keys));
  }
  if (!raw.asScalar()) {
    return bad(def,
               std::string("expected a single value, not ") +
                   (raw.isSequence() ? "a tuple" : raw.describe()));
  }
  const RawScalar &s = raw.scalar;
  const char *text = s.text.c_str();
  switch (def.kind()) {
  case PropKind::Bool:
    if (s.kind == RawScalar::Kind::Identifier &&
        (strcmp(text, "true") == 0 || strcmp(text, "false") == 0))
    {
      return PropValue::ofBool(text[0] == 't');
    }
    if (s.kind == RawScalar::Kind::Number && s.isInteger) {
      Result<int64_t> i = integer(def, text);
      return i.ok() ? Result<PropValue>(PropValue::ofInt(*i))
                    : Result<PropValue>(i.status());
    }
    return bad(def, std::string("expected true or false, got '") + text + "'");
  case PropKind::Int:
    if (s.kind == RawScalar::Kind::Number && s.isInteger) {
      Result<int64_t> i = integer(def, text);
      return i.ok() ? Result<PropValue>(PropValue::ofInt(*i))
                    : Result<PropValue>(i.status());
    }
    break;
  case PropKind::String:
    if (s.kind == RawScalar::Kind::String) {
      return PropValue::ofString(text);
    }
    return bad(def, "expected a quoted string");
  case PropKind::Enum:
  case PropKind::Flags:
    if (s.kind == RawScalar::Kind::Number && s.isInteger) {
      Result<int64_t> i = integer(def, text);
      if (!i.ok()) {
        return i.status();
      }
      return def.kind() == PropKind::Enum ? PropValue::ofEnum(*i)
                                          : PropValue::ofFlags(uint64_t(*i));
    }
    if (s.kind == RawScalar::Kind::Number) {
      return bad(def, std::string("expected a key or an integer, got '") + text + "'");
    }
    return PropValue::ofString(text); /* a key, or "A|B" */
  case PropKind::Pointer: {
    if (s.kind != RawScalar::Kind::String) {
      return bad(def, "expected a quoted reference or path");
    }
    Result<StableRef> ref = parseRef(rt, text);
    return ref.ok() ? Result<PropValue>(PropValue::ofPointer(std::move(ref).value()))
                    : Result<PropValue>(bad(def, ref.status().message()));
  }
  case PropKind::Collection:
  case PropKind::List:
  case PropKind::StructValue:
  case PropKind::Bytes:
    return Status::error(StatusCode::Unsupported,
                         (std::string(def.apiName().c_str()) + ": " +
                          propKindName(def.kind()) + " values have no literal form")
                             .c_str());
  case PropKind::Float:
  case PropKind::Vec2:
  case PropKind::Vec3:
  case PropKind::Vec4:
  case PropKind::Mat4:
  case PropKind::Quat:
    break;
  }
  Result<double> d = number(def, s);
  if (!d.ok()) {
    return d.status();
  }
  return PropValue::ofFloat(*d);
}

} // namespace

Result<PropValue>
parseLiteral(const Runtime &rt, const PropertyDef &def, const RawValue &raw)
{
  Result<PropValue> v = literalValue(rt, nullptr, def, raw);
  /* With the Runtime, so that a ref of a struct that inherits from an item's is taken. */
  return v.ok() ? coerce(rt, def, *v) : v;
}

Result<PropValue>
parseLiteralText(const Runtime &rt, const PropertyDef &def, std::string_view text)
{
  Result<RawValue> raw = parseRawValue(text);
  if (!raw.ok()) {
    return raw.status();
  }
  return parseLiteral(rt, def, *raw);
}

Status checkLiteral(const Runtime &rt, const PropertyDef &def, const RawValue &raw)
{
  return (def.isDynamic() ? literalValue(rt, nullptr, def, raw) : parseLiteral(rt, def, raw))
      .status();
}

Result<PropValue> parsePointer(Context &ctx, const PropertyDef &def, const RawValue &raw)
{
  Runtime &rt = ctx.runtime();
  if (!raw.asString()) {
    return parseLiteral(rt, def, raw); /* says why not */
  }
  const std::string_view s = raw.scalar.text.c_str();
  const size_t start = s.find_first_not_of(" \t");
  if (start == std::string_view::npos) {
    return PropValue(); /* no pointer: whether it may be empty is setAt's to say */
  }
  Result<PropValue> value = PropValue();
  if (s[start] == '@') {
    value = parseLiteral(
        rt, PropertyDef::pointerProp(def.apiName().c_str(), StructId()), raw);
  } else {
    Result<ResolvedPath> rp = resolve(ctx, s);
    if (!rp.ok()) {
      return rp.status();
    }
    const bool member = rp->kind == ResolvedPath::Kind::Member &&
                        rp->member->kind() == MemberKind::Pointer;
    if (rp->kind != ResolvedPath::Kind::Struct && !member) {
      return bad(def, "'" + std::string(s) + "' is neither a struct nor a pointer");
    }
    value = getValue(ctx, *rp);
  }
  if (!value.ok()) {
    return value.status();
  }
  if (value->isUndefined()) {
    return PropValue(); /* a pointer member that is empty */
  }
  return coercePointer(rt, def, value->asPointer());
}

Result<PropValue> coercePointer(Runtime &rt, const PropertyDef &def, StableRef ref)
{
  rt.ext<ApiRegistry>(); /* it fills the struct hierarchy coerce narrows by */
  return coerce(rt, def, PropValue::ofPointer(std::move(ref)));
}

Result<PropValue> parseArgument(Context &ctx, const PropertyDef &def, const RawValue &raw)
{
  Runtime &rt = ctx.runtime();
  if (def.kind() == PropKind::Pointer) {
    return parsePointer(ctx, def, raw);
  }
  if (!def.holdsPointer()) {
    return parseLiteral(rt, def, raw);
  }
  /* Each pointer came from parsePointer, typed as its def's target already. */
  Result<PropValue> v = literalValue(rt, &ctx, def, raw);
  return v.ok() ? coerce(def, *v) : v;
}

} // namespace coredcc
