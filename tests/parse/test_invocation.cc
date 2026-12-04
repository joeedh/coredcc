#include "coredcc/parse/invocation.h"

#include "litestl/tests/test_util.h"

#include <chrono>
#include <cstdio>
#include <cstring>
#include <string>

test_init;

using namespace coredcc;

static Invocation ok(const char *text)
{
  Result<Invocation> r = parseInvocation(text);
  if (!r.ok()) {
    fprintf(stderr, "parseInvocation('%s'): %s\n", text, r.status().message());
    test_assert(false);
    return Invocation();
  }
  return std::move(r).value();
}

static size_t failsAt(std::string_view text, const char *needle = nullptr)
{
  size_t off = 999;
  Result<Invocation> r = parseInvocation(text, &off);
  test_assert(!r.ok());
  if (r.ok()) {
    return 999;
  }
  if (needle && !strstr(r.status().message(), needle)) {
    fprintf(stderr, "message was: %s\n", r.status().message());
    test_assert(false);
  }
  return off;
}

static bool scalarIs(const InvocationArg *a, RawScalar::Kind kind, const char *text)
{
  return a && a->value.asScalar() && a->value.scalar.kind == kind &&
         strcmp(a->value.scalar.text.c_str(), text) == 0;
}

static void test_forms()
{
  Invocation inv = ok("mesh.extrude(dist=1.0 mode='REGION')");
  test_assert(strcmp(inv.command.c_str(), "mesh.extrude") == 0);
  test_assert(inv.args.size() == 2);
  test_assert(scalarIs(inv.find("dist"), RawScalar::Kind::Number, "1.0"));
  test_assert(!inv.find("dist")->value.scalar.isInteger);
  test_assert(scalarIs(inv.find("mode"), RawScalar::Kind::String, "REGION"));
  test_assert(inv.find("mode")->offset == 22);

  inv = ok("view.frame");
  test_assert(inv.args.size() == 0 && inv.toString() == "view.frame");
  test_assert(ok("  view.frame ( )  ").args.size() == 0);

  inv =
      ok("object.transform(offset=(0, 0, 1.5), target=\"objects[\\\"Cube\\\"]\", n=-3)");
  const InvocationArg *offset = inv.find("offset");
  test_assert(offset && offset->value.isSequence() && offset->value.items.size() == 3);
  test_assert(offset->value.items[2].scalar.kind == RawScalar::Kind::Number);
  test_assert(scalarIs(inv.find("target"), RawScalar::Kind::String, "objects[\"Cube\"]"));
  test_assert(inv.find("n")->value.scalar.isInteger);

  /* Separators: spaces, one comma, a trailing one; brackets for tuples. */
  test_assert(ok("c(a=1,b=2)") == ok("c(a=1 b=2)"));
  test_assert(ok("c(a=1 , b=2,)") == ok("c(a=1 b=2)"));
  test_assert(ok("c(v=[1 2,3,])") == ok("c(v=(1, 2, 3))"));
  test_assert(ok("c(v=())").find("v")->value.isSequence());
  test_assert(ok("c(v=(1))").find("v")->value.isSequence());
  test_assert(
      scalarIs(ok("c(flag=true)").find("flag"), RawScalar::Kind::Identifier, "true"));
  test_assert(scalarIs(ok("c(x=+5)").find("x"), RawScalar::Kind::Number, "5"));
  test_assert(scalarIs(ok("c(x=.5e-3)").find("x"), RawScalar::Kind::Number, ".5e-3"));
}

static void test_canonical()
{
  const char *inputs[] = {
      "mesh.extrude(dist=1.0 mode='REGION')",
      "c(v=[1 2,3,] s=\"a\\tb\" e=X)",
      "c",
      "c(x=-0 y=1e10 z=())",
  };
  for (const char *in : inputs) {
    const Invocation a = ok(in);
    const std::string canon = a.toString();
    test_assert(ok(canon.c_str()) == a);
    test_assert(ok(canon.c_str()).toString() == canon);
  }
  test_assert(ok("mesh.extrude(dist=1.0 mode='REGION')").toString() ==
              "mesh.extrude(dist=1.0 mode=\"REGION\")");
  test_assert(ok("c(v=[1 2,3,])").toString() == "c(v=(1, 2, 3))");
}

static void test_errors()
{
  test_assert(failsAt("", "empty invocation") == 0);
  test_assert(failsAt("   ", "empty invocation") == 3);
  test_assert(failsAt("mesh.") == 5);
  test_assert(failsAt("mesh.extrude(") == 13);
  test_assert(failsAt("c(a)", "expected '='") == 3);
  test_assert(failsAt("c(a=)", "expected a value") == 4);
  test_assert(failsAt("c(a=1 a=2)", "given twice") == 6);
  test_assert(failsAt("c(a=1,,b=2)") == 6);
  test_assert(failsAt("c(a=1b)", "after a number") == 5);
  test_assert(failsAt("c(a=1.2.3)") == 7);
  test_assert(failsAt("c(a=(1 2)") == 9);
  test_assert(failsAt("c(a=1) x", "after the invocation") == 7);
  test_assert(failsAt("c(a=9223372036854775808)", "int64") == 4);
  test_assert(failsAt("c(a=-9223372036854775809)", "int64") == 4);
  test_assert(failsAt("c(a=1e999)", "out of range") == 4);
  test_assert(failsAt("c(a=1e)", "exponent") == 6);
  test_assert(failsAt("c(a=-)") == 4);
  test_assert(failsAt(std::string_view("c(a='x\0')", 9), "NUL") == 6);
  test_assert(failsAt("c(a='\\x')", "unknown escape") == 5);
  test_assert(failsAt("c(a='x)", "unterminated") == 7);
  test_assert(failsAt("c[a=1]") == 1);
}

/* In time, however many arguments there are. */
static void test_many()
{
  std::string text = "c(";
  for (int i = 0; i < 100000; i++) {
    text += "a" + std::to_string(i) + "=1 ";
  }
  const auto start = std::chrono::steady_clock::now();
  Result<Invocation> r = parseInvocation(text + ")");
  test_assert(r.ok() && r->args.size() == 100000);
  test_assert(!parseInvocation(text + "a500=1)").ok());
  test_assert(std::chrono::steady_clock::now() - start < std::chrono::seconds(10));
}

/* Sequences that nest, structs and bytes. */
static void test_trees()
{
  const Invocation inv =
      ok("ramp.add(stop={position=0.5 color=(1, 0, 0, 1)}, faces=[3, 7 12], key=x\"00fF10\")");
  const RawValue &stop = inv.find("stop")->value;
  test_assert(stop.kind == RawValue::Kind::Struct && stop.items.size() == 2);
  test_assert(strcmp(stop.names[0].c_str(), "position") == 0);
  test_assert(stop.items[0].asScalar() && stop.items[1].isSequence());
  test_assert(stop.items[1].items.size() == 4);
  test_assert(strcmp(stop.describe(), "a struct") == 0);
  const RawValue &faces = inv.find("faces")->value;
  test_assert(faces.isSequence() && faces.items.size() == 3);
  test_assert(strcmp(faces.items[2].scalar.text.c_str(), "12") == 0);
  const RawValue &key = inv.find("key")->value;
  test_assert(key.kind == RawValue::Kind::Bytes && key.bytes.size() == 3);
  test_assert(key.bytes[0] == 0 && key.bytes[1] == 0xff && key.bytes[2] == 0x10);
  test_assert(!key.asScalar() && !key.asString() && faces.asScalar() == nullptr);

  /* Both brackets nest, and are one kind of sequence. */
  const RawValue grid = ok("c(g=[[1, 2], (3), []])").find("g")->value;
  test_assert(grid.items.size() == 3 && grid.items[0].items.size() == 2);
  test_assert(grid.items[1].isSequence() && grid.items[2].items.empty());
  test_assert(ok("c(g=((1 2) [3] ()))").find("g")->value == grid);
  test_assert(!(ok("c(g=[[1, 2], 3, []])").find("g")->value == grid));
  /* A struct's names count, and so does their order. */
  const RawValue ab = ok("c(s={a=1 b=2})").find("s")->value;
  test_assert(ok("c(s={a=1, b=2})").find("s")->value == ab);
  test_assert(!(ok("c(s={a=1 c=2})").find("s")->value == ab));
  test_assert(!(ok("c(s={b=2 a=1})").find("s")->value == ab));
  test_assert(!(ok("c(s=(1 2))").find("s")->value == ab));
  /* A list of structs, a struct in a struct, quoted names, an empty struct. */
  const RawValue stops = ok("c(s=[{p=0}, {p=1 'my name'={}}])").find("s")->value;
  test_assert(stops.items.size() == 2 && stops.items[1].items.size() == 2);
  test_assert(strcmp(stops.items[1].names[1].c_str(), "my name") == 0);
  test_assert(stops.items[1].items[1].kind == RawValue::Kind::Struct);
  test_assert(ok("c(k=x'')").find("k")->value.bytes.size() == 0);
  /* An identifier that starts with x is one still, and so is x alone. */
  test_assert(scalarIs(ok("c(a=xy)").find("a"), RawScalar::Kind::Identifier, "xy"));
  test_assert(scalarIs(ok("c(a=x)").find("a"), RawScalar::Kind::Identifier, "x"));

  /* The canonical spelling comes back equal. */
  for (const char *text :
       {"c(s=({p=0}, {p=1 \"my name\"={}}) g=((1, 2), (3), ()) k=x\"00ff10\")",
        "c(a={} b=() c=x\"\")", "c(deep=((((1)))))"})
  {
    const Invocation a = ok(text);
    test_assert(a.toString() == text);
    test_assert(ok(a.toString().c_str()) == a);
  }
  test_assert(ok("c(k=x'0A')").toString() == "c(k=x\"0a\")");

  /* 32 levels parse, and 33 are an error at the bracket that is one too many. */
  std::string deep = "c(a=";
  deep.append(size_t(kRawValueMaxDepth), '[');
  const size_t last = deep.size();
  std::string closing(size_t(kRawValueMaxDepth), ']');
  test_assert(parseInvocation(deep + closing + ")").ok());
  test_assert(failsAt(deep + "[" + closing + "])", "nested more than 32") == last);
  std::string braces = "c(a=";
  for (int i = 0; i < kRawValueMaxDepth + 1; i++) {
    braces += "{f=";
  }
  test_assert(failsAt(braces, "nested more than 32") == braces.size() - 3);
  /* Far deeper input is refused the same way, and doesn't run out of stack. */
  test_assert(failsAt("c(a=" + std::string(200000, '('), "nested more than 32") == last);

  test_assert(failsAt("c(a={1})", "expected a field name") == 5);
  test_assert(failsAt("c(a={f})", "expected '=' after 'f'") == 6);
  test_assert(failsAt("c(a={f=})", "expected a value") == 7);
  test_assert(failsAt("c(a={f=1 f=2})", "field 'f' given twice") == 9);
  test_assert(failsAt("c(a={''=1})", "a field needs a name") == 5);
  test_assert(failsAt("c(a={f=1)", "expected ',' or '}'") == 8);
  test_assert(failsAt("c(a=[1 2)", "expected ',' or ']'") == 8);
  test_assert(failsAt("c(a=x'0')", "odd one") == 4);
  test_assert(failsAt("c(a=x'0g')", "'0g' isn't one") == 4);
  test_assert(failsAt("c(a=x'00)", "unterminated") == 9);
  test_assert(failsAt("c(a=x 'ab')", "expected an argument name") == 6);
}

int main()
{
  test_forms();
  test_canonical();
  test_errors();
  test_many();
  test_trees();
  return test_end();
}
