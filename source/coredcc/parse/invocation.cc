#include "coredcc/parse/invocation.h"

#include "coredcc/base/text.h"
#include "coredcc/parse/lex.h"
#include "coredcc/parse/path.h"

#include <cstring>
#include <unordered_set>

namespace coredcc {

using litestl::util::string;
using parse_detail::Failure;
using parse_detail::Lexer;

bool RawScalar::operator==(const RawScalar &b) const
{
  return kind == b.kind && isInteger == b.isInteger &&
         strcmp(text.c_str(), b.text.c_str()) == 0;
}

RawValue RawValue::of(RawScalar s)
{
  RawValue v;
  v.scalar = std::move(s);
  return v;
}

const char *RawValue::describe() const
{
  switch (kind) {
  case Kind::Scalar:
    return scalar.kind == RawScalar::Kind::Number   ? "a number"
           : scalar.kind == RawScalar::Kind::String ? "a string"
                                                    : "an identifier";
  case Kind::Sequence:
    return "a sequence";
  case Kind::Struct:
    return "a struct";
  case Kind::Bytes:
    return "bytes";
  }
  return "a value";
}

bool RawValue::operator==(const RawValue &b) const
{
  if (kind != b.kind || items.size() != b.items.size() ||
      bytes.size() != b.bytes.size() || names.size() != b.names.size())
  {
    return false;
  }
  if (kind == Kind::Scalar) {
    return scalar == b.scalar;
  }
  for (size_t i = 0; i < items.size(); i++) {
    if (!(items[i] == b.items[i])) {
      return false;
    }
  }
  for (size_t i = 0; i < names.size(); i++) {
    if (strcmp(names[i].c_str(), b.names[i].c_str()) != 0) {
      return false;
    }
  }
  return bytes.size() == 0 || memcmp(bytes.data(), b.bytes.data(), bytes.size()) == 0;
}

const InvocationArg *Invocation::find(std::string_view name) const
{
  for (const InvocationArg &a : args) {
    if (name == a.name.c_str()) {
      return &a;
    }
  }
  return nullptr;
}

bool Invocation::operator==(const Invocation &b) const
{
  if (strcmp(command.c_str(), b.command.c_str()) != 0 || args.size() != b.args.size()) {
    return false;
  }
  for (int i = 0; i < int(args.size()); i++) {
    if (strcmp(args[i].name.c_str(), b.args[i].name.c_str()) != 0 ||
        !(args[i].value == b.args[i].value))
    {
      return false;
    }
  }
  return true;
}

namespace {

void appendScalar(std::string &out, const RawScalar &s)
{
  if (s.kind == RawScalar::Kind::String) {
    appendQuoted(out, s.text.c_str());
  } else {
    out += s.text.c_str();
  }
}

void appendValue(std::string &out, const RawValue &v)
{
  switch (v.kind) {
  case RawValue::Kind::Scalar:
    appendScalar(out, v.scalar);
    break;
  case RawValue::Kind::Sequence:
    out += '(';
    for (size_t i = 0; i < v.items.size(); i++) {
      out += i ? ", " : "";
      appendValue(out, v.items[i]);
    }
    out += ')';
    break;
  case RawValue::Kind::Struct:
    out += '{';
    for (size_t i = 0; i < v.items.size(); i++) {
      const char *name = v.names[i].c_str();
      out += i ? " " : "";
      if (isIdentifier(name)) {
        out += name;
      } else {
        appendQuoted(out, name);
      }
      out += '=';
      appendValue(out, v.items[i]);
    }
    out += '}';
    break;
  case RawValue::Kind::Bytes:
    out += "x\"";
    appendHex(out, v.bytes.data(), v.bytes.size());
    out += '"';
    break;
  }
}

} // namespace

std::string Invocation::toString() const
{
  std::string out = command.c_str();
  if (args.size() == 0) {
    return out;
  }
  out += '(';
  for (int i = 0; i < int(args.size()); i++) {
    if (i) {
      out += ' ';
    }
    out += args[i].name.c_str();
    out += '=';
    appendValue(out, args[i].value);
  }
  out += ')';
  return out;
}

namespace {

string toLs(std::string_view s)
{
  return string(std::string(s).c_str());
}

bool parseScalar(Lexer &lx, RawScalar &out, Failure &fail)
{
  const char c = lx.peek();
  std::string_view ident;
  if (c == '"' || c == '\'') {
    std::string s;
    if (!lx.quoted(s, fail)) {
      return false;
    }
    out.kind = RawScalar::Kind::String;
    out.text = toLs(s);
    return true;
  }
  if (lx.identifier(ident)) {
    out.kind = RawScalar::Kind::Identifier;
    out.text = toLs(ident);
    return true;
  }
  /* A signed identifier, for -inf: the sign stays part of the text. */
  const char next = lx.peek(1);
  if ((c == '-' || c == '+') && parse_detail::isIdentStart(next)) {
    lx.eat(c);
    lx.identifier(ident);
    out.kind = RawScalar::Kind::Identifier;
    out.text = toLs(std::string(1, c) + std::string(ident));
    return true;
  }
  if (parse_detail::isDigit(c) || c == '-' || c == '+' || c == '.') {
    std::string num;
    if (!lx.number(num, out.isInteger, fail)) {
      return false;
    }
    out.kind = RawScalar::Kind::Number;
    out.text = toLs(num);
    return true;
  }
  fail = lx.failHere("expected a value, got " + lx.describeHere());
  return false;
}

/* Skips a separator: whitespace, or one comma with whitespace around it. Returns
 * whether there was one. */
bool separator(Lexer &lx)
{
  const size_t start = lx.pos();
  lx.skipSpace();
  if (lx.eat(',')) {
    lx.skipSpace();
  }
  return lx.pos() != start;
}

int hexDigit(char c)
{
  return c >= '0' && c <= '9'   ? c - '0'
         : c >= 'a' && c <= 'f' ? c - 'a' + 10
         : c >= 'A' && c <= 'F' ? c - 'A' + 10
                                : -1;
}

/* x"00ff10": the lexer is at the x. */
bool parseBytes(Lexer &lx, RawValue &out, Failure &fail)
{
  const size_t start = lx.pos();
  lx.eat('x');
  std::string hex;
  if (!lx.quoted(hex, fail)) {
    return false;
  }
  if (hex.size() % 2 != 0) {
    fail = Failure{start, "bytes are hex digits in pairs, and this has an odd one"};
    return false;
  }
  out.kind = RawValue::Kind::Bytes;
  for (size_t i = 0; i < hex.size(); i += 2) {
    const int hi = hexDigit(hex[i]), lo = hexDigit(hex[i + 1]);
    if (hi < 0 || lo < 0) {
      fail = Failure{start, "bytes are hex digits in pairs, and '" + hex.substr(i, 2) +
                                "' isn't one"};
      return false;
    }
    out.bytes.push_back(uint8_t(hi * 16 + lo));
  }
  return true;
}

/* What follows an item of a sequence or struct: its end, or a separator and more. */
bool closedOrSeparated(Lexer &lx, char close, bool &closed, Failure &fail)
{
  const bool sep = separator(lx);
  closed = lx.eat(close); /* a trailing separator is fine */
  if (!closed && !sep) {
    fail = lx.failHere(std::string("expected ',' or '") + close + "', got " +
                       lx.describeHere());
    return false;
  }
  return true;
}

bool parseValue(Lexer &lx, RawValue &out, Failure &fail, int depth = 0)
{
  const char open = lx.peek();
  if (open == 'x' && (lx.peek(1) == '"' || lx.peek(1) == '\'')) {
    return parseBytes(lx, out, fail);
  }
  if (open != '(' && open != '[' && open != '{') {
    return parseScalar(lx, out.scalar, fail);
  }
  if (depth == kRawValueMaxDepth) {
    fail = lx.failHere("a value nested more than " + std::to_string(kRawValueMaxDepth) +
                       " levels");
    return false;
  }
  const char close = open == '(' ? ')' : (open == '[' ? ']' : '}');
  lx.eat(open);
  out.kind = open == '{' ? RawValue::Kind::Struct : RawValue::Kind::Sequence;
  lx.skipSpace();
  if (lx.eat(close)) {
    return true;
  }
  std::unordered_set<std::string> names;
  for (bool closed = false; !closed;) {
    if (open == '{') {
      const size_t at = lx.pos();
      std::string name;
      std::string_view ident;
      if (lx.peek() == '"' || lx.peek() == '\'') {
        if (!lx.quoted(name, fail)) {
          return false;
        }
      } else if (lx.identifier(ident)) {
        name = ident;
      } else {
        fail = lx.failHere("expected a field name, got " + lx.describeHere());
        return false;
      }
      if (name.empty() || !names.insert(name).second) {
        fail = Failure{at, name.empty() ? std::string("a field needs a name")
                                        : "field '" + name + "' given twice"};
        return false;
      }
      lx.skipSpace();
      if (!lx.eat('=')) {
        fail = lx.failHere("expected '=' after '" + name + "', got " + lx.describeHere());
        return false;
      }
      lx.skipSpace();
      out.names.push_back(toLs(name));
    }
    RawValue item;
    if (!parseValue(lx, item, fail, depth + 1)) {
      return false;
    }
    out.items.push_back(std::move(item));
    if (!closedOrSeparated(lx, close, closed, fail)) {
      return false;
    }
  }
  return true;
}

bool parseArgs(Lexer &lx, Invocation &out, Failure &fail)
{
  lx.skipSpace();
  if (lx.eat(')')) {
    return true;
  }
  std::unordered_set<std::string_view> names;
  while (true) {
    InvocationArg arg;
    arg.offset = uint32_t(lx.pos());
    std::string_view name;
    if (!lx.identifier(name)) {
      fail = lx.failHere("expected an argument name, got " + lx.describeHere());
      return false;
    }
    if (!names.insert(name).second) {
      fail = Failure{arg.offset, "argument '" + std::string(name) + "' given twice"};
      return false;
    }
    arg.name = toLs(name);
    lx.skipSpace();
    if (!lx.eat('=')) {
      fail = lx.failHere("expected '=' after '" + std::string(name) + "', got " +
                         lx.describeHere());
      return false;
    }
    lx.skipSpace();
    if (!parseValue(lx, arg.value, fail)) {
      return false;
    }
    out.args.append(std::move(arg));
    const bool sep = separator(lx);
    if (lx.eat(')')) {
      return true; /* a trailing separator is fine */
    }
    if (!sep) {
      fail = lx.failHere("expected ',' or ')', got " + lx.describeHere());
      return false;
    }
  }
}

bool parseInto(Lexer &lx, Invocation &out, Failure &fail)
{
  lx.skipSpace();
  std::string_view part;
  if (!lx.identifier(part)) {
    fail = lx.failHere(lx.atEnd() ? std::string("empty invocation")
                                  : "expected a command id, got " + lx.describeHere());
    return false;
  }
  std::string id(part);
  while (lx.eat('.')) {
    if (!lx.identifier(part)) {
      fail = lx.failHere("expected a name after '.', got " + lx.describeHere());
      return false;
    }
    id += '.';
    id += part;
  }
  out.command = toLs(id);
  lx.skipSpace();
  if (lx.eat('(') && !parseArgs(lx, out, fail)) {
    return false;
  }
  lx.skipSpace();
  if (!lx.atEnd()) {
    fail = lx.failHere("unexpected " + lx.describeHere() + " after the invocation");
    return false;
  }
  return true;
}

} // namespace

Result<Invocation> parseInvocation(std::string_view text, size_t *errorOffset)
{
  Lexer lx(text);
  Invocation inv;
  Failure fail;
  if (text.size() > kMaxPathLength) {
    fail =
        Failure{0, "invocation longer than " + std::to_string(kMaxPathLength) + " bytes"};
  }
  if (!fail.what.empty() || !parseInto(lx, inv, fail)) {
    if (errorOffset) {
      *errorOffset = fail.offset;
    }
    return parse_detail::toStatus("invocation", fail);
  }
  return inv;
}

Result<RawValue> parseRawValue(std::string_view text, size_t *errorOffset)
{
  Lexer lx(text);
  RawValue value;
  Failure fail;
  if (text.size() > kMaxPathLength) {
    fail = Failure{0, "value longer than " + std::to_string(kMaxPathLength) + " bytes"};
  } else {
    lx.skipSpace();
    if (parseValue(lx, value, fail)) {
      lx.skipSpace();
      if (!lx.atEnd()) {
        fail = lx.failHere("unexpected " + lx.describeHere() + " after the value");
      }
    }
  }
  if (!fail.what.empty()) {
    if (errorOffset) {
      *errorOffset = fail.offset;
    }
    return parse_detail::toStatus("value", fail);
  }
  return value;
}

} // namespace coredcc
