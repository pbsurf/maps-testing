// Tests for gaml (tangram-es/core/deps/gaml/src/yaml.cpp), the YAML/JSON parser and writer used for scene
//  files, config and JSON from plugins
// build and run (from explore root): make -f testing/gaml.mk  (builds build/Gaml/gamltest w/ ASan + UBSan)
// - parse results are compared against a compact representation (see repr()) which shows node types and quoting
// - writer tests round trip: parse -> write -> parse must give the same tree (including string quoting style)
// - every failed check is printed; exit code is the number of failures (capped at 255)
#define GAML_LIB_ONLY 1
#define GAML_DOUBLE_CONV 1
#define GAML_LOG(msg, ...) gamlLog(msg, ## __VA_ARGS__)
#include <stdio.h>
#include <stdarg.h>
#include <string>
static std::string lastLog;
static void gamlLog(const char* fmt, ...)
{
  char buf[1024];
  va_list args;
  va_start(args, fmt);
  vsnprintf(buf, sizeof(buf), fmt, args);
  va_end(args);
  lastLog = buf;
}
// GAML_YAML_CPP (set by gaml.mk) allows testing a copy of yaml.cpp
#ifndef GAML_YAML_CPP
#define GAML_YAML_CPP "../../tangram-es/core/deps/gaml/src/yaml.cpp"
#endif
#include GAML_YAML_CPP
#include <math.h>
#include <vector>
#include <map>
#include <random>
#if defined(__SANITIZE_ADDRESS__)
#include <sanitizer/asan_interface.h>
#endif

using YAML::Node;
using YAML::Tag;

static int nfail = 0, ncheck = 0;
static const char* section = "";

static void fail(int line, const std::string& msg)
{
  ++nfail;
  fprintf(stderr, "FAIL [%s] line %d: %s\n", section, line, msg.c_str());
}

#define CHECK(cond) do { ++ncheck; if(!(cond)) fail(__LINE__, #cond); } while(0)
#define CHECK_EQ(a, b) do { ++ncheck; auto _a = (a); auto _b = (b); \
  if(!(_a == _b)) fail(__LINE__, std::string(#a " == " #b "\n    got:      ") + toStr(_a) + "\n    expected: " + toStr(_b)); } while(0)

static std::string toStr(const std::string& s) { return s; }
static std::string toStr(double x) { char buf[64]; snprintf(buf, sizeof(buf), "%.17g", x); return buf; }
static std::string toStr(int x) { return std::to_string(x); }
static std::string toStr(bool x) { return x ? "true" : "false"; }
static std::string toStr(YAML::Error e) { return YAML::jsonStrError(e); }
static std::string toStr(Tag t) { return std::to_string(int(t)); }

// compact representation of a Node showing types:
//  unquoted string: abc   single quoted: 'abc'   double quoted: "abc"   block: |"abc"   (escapes as in C)
//  number: #1.5   bool: true! false!   JSON null: null!   comment: <#text>   undefined: <undef>   invalid: <invalid>
//  array: [a, b]   object: {k: v}   flow style is marked with a ~ prefix: ~[a, b] ~{k: v}
static std::string escStr(const std::string& s)
{
  std::string res;
  for(char c : s) {
    if(c == '\n') res += "\\n";
    else if(c == '\r') res += "\\r";
    else if(c == '\t') res += "\\t";
    else if(c == '\\') res += "\\\\";
    else res.push_back(c);
  }
  return res;
}

static std::string repr(const Node& n)
{
  bool flow = !!(n.getFlags() & Tag::YAML_FLOW);
  switch(n.getTag()) {
  case Tag::UNDEFINED: return "<undef>";
  case Tag::INVALID: return "<invalid>";
  case Tag::NUMBER: return "#" + toStr(n.getNumber());
  case Tag::JSON_BOOL: return n.getBoolean() ? "true!" : "false!";
  case Tag::JSON_NULL: return "null!";
  case Tag::YAML_COMMENT: return "<#" + escStr(n.getString()) + ">";
  case Tag::STRING:
    switch(n.getFlags() & Tag::YAML_STRINGMASK) {
    case Tag::YAML_SINGLEQUOTED: return "'" + escStr(n.getString()) + "'";
    case Tag::YAML_DBLQUOTED: return "\"" + escStr(n.getString()) + "\"";
    case Tag::YAML_BLOCKSTRING: return "|\"" + escStr(n.getString()) + "\"";
    default: return escStr(n.getString());
    }
  case Tag::ARRAY: {
    std::string res = flow ? "~[" : "[";
    for(auto item : n.items()) {
      if(res.back() != '[') res += ", ";
      res += repr(item->value);
    }
    return res + "]";
  }
  case Tag::OBJECT: {
    std::string res = flow ? "~{" : "{";
    for(auto item : n.items()) {
      if(res.back() != '{') res += ", ";
      if(item->value.getTag() == Tag::YAML_COMMENT) res += repr(item->value);
      else res += repr(item->key) + ": " + repr(item->value);
    }
    return res + "}";
  }
  default: return "<tag " + toStr(n.getTag()) + ">";
  }
}

// content only: strings w/o quote style, no flow markers; for comparing trees where writer may change style
static std::string reprContent(const Node& n)
{
  switch(n.getTag()) {
  case Tag::STRING: {  // plain scalar read as number, bool, null shown as such (JSON output writes them so)
    bool isnum = false, isbool = false;
    double val = n.as<double>(0, &isnum);
    bool b = n.as<bool>(false, &isbool);
    if(!(n.getFlags() & Tag::PARSED) || !(isnum || isbool || n.IsNull()))
      return "\"" + escStr(n.getString()) + "\"";
    return isnum ? repr(Node(val)) : isbool ? repr(Node(b)) : repr(Node(Tag::JSON_NULL));
  }
  case Tag::ARRAY: {
    std::string res = "[";
    for(auto item : n.items()) {
      if(res.back() != '[') res += ", ";
      res += reprContent(item->value);
    }
    return res + "]";
  }
  case Tag::OBJECT: {
    std::string res = "{";
    for(auto item : n.items()) {
      if(res.back() != '{') res += ", ";
      if(item->value.getTag() == Tag::YAML_COMMENT) res += repr(item->value);
      else res += reprContent(item->key) + ": " + reprContent(item->value);
    }
    return res + "}";
  }
  default: return repr(n);
  }
}

// all inputs parsed by the tests, reparsed w/o terminating '\0' by testUnterminated()
static std::vector<std::pair<std::string, int>> allInputs;

// parse w/ explicit length; if !terminated, input is copied to a buffer w/o terminating '\0' so that reads
//  past the end are caught by ASan (callers like Importer::addSceneYaml() pass unterminated buffers)
static Node parseExact(const std::string& src, int flags = 0, YAML::ParseResult* resout = nullptr, bool terminated = true)
{
  if(terminated) allInputs.emplace_back(src, flags);
  std::vector<char> buf(src.begin(), src.end());
  if(terminated || buf.empty()) buf.push_back('\0');  // len == 0 means strlen() is used
  YAML::ParseResult res;
  lastLog.clear();
  Node doc = YAML::parse(buf.data(), src.size(), flags, &res);
  if(resout) *resout = res;
  return doc;
}

static std::string parseRepr(const std::string& src, int flags = 0)
{
  YAML::ParseResult res;
  Node doc = parseExact(src, flags, &res);
  if(res.error != YAML::Error::OK)
    return std::string("ERROR: ") + YAML::jsonStrError(res.error) + " (line " + toStr(res.linenum) + ")";
  return repr(doc);
}

static YAML::Error parseError(const std::string& src, int flags = 0, int* linenum = nullptr)
{
  YAML::ParseResult res;
  parseExact(src, flags, &res);
  if(linenum) *linenum = res.linenum;
  return res.error;
}

#define CHECK_PARSE(src, expected) CHECK_EQ(parseRepr(src), std::string(expected))
#define CHECK_PARSE_FLAGS(src, flags, expected) CHECK_EQ(parseRepr(src, flags), std::string(expected))
#define CHECK_ERROR(src, err) CHECK_EQ(parseError(src), YAML::Error::err)

static void testScalars()
{
  section = "scalars";
  CHECK_PARSE("abc", "abc");
  CHECK_PARSE("abc def  ", "abc def");
  CHECK_PARSE("  abc", "abc");
  CHECK_PARSE("a", "a");
  CHECK_PARSE("5", "5");  // numbers are unquoted strings unless PARSE_JSON
  CHECK_PARSE("-5", "-5");
  CHECK_PARSE("-", "[]");  // same as "-\n"
  CHECK_PARSE("abc # comment", "abc");
  CHECK_PARSE("abc#not-a-comment", "abc#not-a-comment");
  CHECK_PARSE("a:b", "a:b");  // colon must be followed by space to make a key
  CHECK_PARSE("url: http://host:8080/path", "{url: http://host:8080/path}");
  CHECK_PARSE("abc\n", "abc");
  CHECK_PARSE("abc\r\n", "abc");
  CHECK_PARSE("", "<undef>");
  CHECK_PARSE("   \n  \n", "<undef>");
  CHECK_PARSE("# only a comment\n", "<undef>");

  // single quoted
  CHECK_PARSE("'abc'", "'abc'");
  CHECK_PARSE("'it''s'", "'it's'");
  CHECK_PARSE("''", "''");
  CHECK_PARSE("''''", "'''");
  CHECK_PARSE("'a \\n b'", "'a \\\\n b'");  // no escapes in single quoted strings
  CHECK_PARSE("'a # b'", "'a # b'");
  CHECK_PARSE("'a: b'", "'a: b'");
  CHECK_PARSE("'5'", "'5'");

  // double quoted
  CHECK_PARSE("\"abc\"", "\"abc\"");
  CHECK_PARSE("\"\"", "\"\"");
  CHECK_PARSE("\"a\\nb\\tc\\\\d\\\"e\\/f\\rg\"", "\"a\\nb\\tc\\\\d\"e/f\\rg\"");
  CHECK_EQ(parseExact("\"\\b\\f\"").getString(), std::string("\b\f"));
  CHECK_EQ(parseExact("\"\\u0041\\u00e9\\u20AC\"").getString(), std::string("A\xC3\xA9\xE2\x82\xAC"));
  CHECK_EQ(parseExact("\"line \\\ncontinued\"").getString(), std::string("line continued"));
  // line continuation skips leading whitespace on next line; "\ " is an escaped space
  CHECK_EQ(parseExact("\"line \\\n    continued\"").getString(), std::string("line continued"));
  CHECK_EQ(parseExact("\"line \\\r\n  \tcontinued\"").getString(), std::string("line continued"));
  CHECK_EQ(parseExact("\"a\\n\\\n    \\  b\"").getString(), std::string("a\n  b"));
  CHECK_EQ(parseExact("\"tab\\\tx\"").getString(), std::string("tab\tx"));
  CHECK_EQ(parseExact("\"\\ \"").getString(), std::string(" "));
  CHECK_PARSE("a: \"x \\\n  y\"\nb: 1\n", "{a: \"x y\", b: 1}");
  CHECK_PARSE("\"a # b\"", "\"a # b\"");
  CHECK_PARSE("\"a: b\"", "\"a: b\"");
  CHECK_PARSE("\"multi\nline\"", "\"multi\\nline\"");  // newline kept as is (YAML would fold it)
  CHECK_ERROR("\"bad \\q escape\"", BAD_STRING);
  CHECK_ERROR("\"bad \\u12G4\"", BAD_STRING);
  CHECK_ERROR("\"short \\u12", BAD_STRING);
  CHECK_ERROR("\"trailing\"x", BAD_STRING);
  CHECK_ERROR("'trailing'x", BAD_STRING);
  CHECK_ERROR("\"ends with backslash\\", BAD_STRING);
  CHECK_ERROR("\"unterminated", BAD_STRING);
  CHECK_ERROR("'unterminated", BAD_STRING);
  CHECK_ERROR("a: \"unterminated\nb: 1\n", BAD_STRING);
  CHECK_ERROR("['unterminated]", BAD_STRING);

  // yaml-cpp compatible accessors
  Node n = parseExact("abc");
  CHECK(n.IsScalar());
  CHECK(!n.IsQuoted());
  CHECK(parseExact("'abc'").IsQuoted());
  CHECK(parseExact("\"abc\"").IsQuoted());
  CHECK_EQ(n.Scalar(), std::string("abc"));
  CHECK(n == "abc");
  CHECK(n != "abd");
  CHECK(n == std::string("abc"));
  CHECK(n.Type() == YAML::NodeType::Scalar);
  CHECK(!n.IsSequence() && !n.IsMap());
}

static void testConversions()
{
  section = "conversions";
  auto num = [](const char* src, double dflt = -999) { return parseExact(src).as<double>(dflt); };
  CHECK_EQ(num("0"), 0.0);
  CHECK_EQ(num("42"), 42.0);
  CHECK_EQ(num("-42"), -42.0);
  CHECK_EQ(num("0.25"), 0.25);
  CHECK_EQ(num("-0.5"), -0.5);
  CHECK_EQ(num("1.5e3"), 1500.0);
  CHECK_EQ(num("1.5E+3"), 1500.0);
  CHECK_EQ(num("25e-2"), 0.25);
  CHECK_EQ(num(".5"), 0.5);
  CHECK_EQ(num("5."), 5.0);
  CHECK_EQ(num("0x1F"), 31.0);
  CHECK_EQ(num("0b101"), 5.0);
  CHECK_EQ(num("0o17"), 15.0);
  // decimal strings must give the nearest double (as strtod does)
  for(const char* s : {"0.1", "0.3", "1.1", "2.675", "123.456", "0.0001", "1e-7", "6.02214076e23", "3.14159265358979",
      "40.7128", "-74.0060", "1.45435515E-45", "1e300", "0.000123456789"}) {
    ++ncheck;
    if(num(s) != strtod(s, nullptr))
      fail(__LINE__, std::string("as<double>(\"") + s + "\") = " + toStr(num(s)) + ", strtod: " + toStr(strtod(s, nullptr)));
  }
  // random decimals w/ 1 - 18 digits (fast path up to 15 digits, else fallback), w/ and w/o exponent
  std::mt19937 rng(1);
  for(int ii = 0; ii < 20000; ++ii) {
    std::string str = rng() % 2 ? "-" : "";
    int ndigits = 1 + rng() % 18, dot = rng() % (ndigits + 1);
    for(int jj = 0; jj < ndigits; ++jj) { if(jj == dot && jj > 0) str += '.'; str += char('0' + rng() % 10); }
    if(rng() % 4 == 0) str += "e" + std::to_string(int(rng() % 60) - 30);
    ++ncheck;
    if(num(str.c_str()) != strtod(str.c_str(), nullptr)) {
      fail(__LINE__, "as<double>(\"" + str + "\") = " + toStr(num(str.c_str())) + ", strtod: " + toStr(strtod(str.c_str(), nullptr)));
      break;
    }
  }
  CHECK(std::signbit(num("-0")));
  CHECK_EQ(num("+5"), 5.0);
  CHECK_EQ(num("0123"), 123.0);
  CHECK_EQ(num("00.5"), 0.5);
  CHECK_EQ(num("-0x10"), -999.0);
  // not numbers
  CHECK_EQ(num("abc"), -999.0);
  CHECK_EQ(num("1.2.3"), -999.0);
  CHECK_EQ(num("12px"), -999.0);
  CHECK_EQ(num("0xZZ"), -999.0);
  CHECK_EQ(num("'5'"), -999.0);  // quoted strings are not converted
  CHECK_EQ(num("\"5\""), -999.0);
  CHECK_EQ(num("[5]"), -999.0);
  bool ok = true;
  CHECK_EQ(parseExact("abc").as<double>(1, &ok), 1.0);
  CHECK(!ok);
  CHECK_EQ(parseExact("2.5").as<double>(1, &ok), 2.5);
  CHECK(ok);
  // integer conversions truncate
  CHECK_EQ(parseExact("5.6").as<int>(), 5);
  CHECK_EQ(parseExact("-5.6").as<int>(), -5);
  CHECK_EQ(parseExact("5.6").as<float>(), 5.6f);
  CHECK_EQ(Node(7).as<int>(), 7);

  // bool: YAML 1.2 only allows true/false
  auto boolval = [](const char* src, bool dflt, bool* ok = nullptr) { return parseExact(src).as<bool>(dflt, ok); };
  CHECK_EQ(boolval("true", false), true);
  CHECK_EQ(boolval("True", false), true);
  CHECK_EQ(boolval("TRUE", false), true);
  CHECK_EQ(boolval("false", true), false);
  CHECK_EQ(boolval("False", true), false);
  CHECK_EQ(boolval("FALSE", true), false);
  CHECK_EQ(boolval("yes", false, &ok), false);
  CHECK(!ok);
  CHECK_EQ(boolval("tRue", false), false);
  CHECK_EQ(boolval("'true'", false), false);
  CHECK_EQ(Node(1.0).as<bool>(false), true);
  CHECK_EQ(Node(0.0).as<bool>(true), false);
  CHECK_EQ(Node(true).as<bool>(false), true);

  // string
  CHECK_EQ(parseExact("abc").as<std::string>(), std::string("abc"));
  CHECK_EQ(parseExact("'abc'").as<std::string>(), std::string("abc"));
  CHECK_EQ(Node(1.5).as<std::string>(), std::string("1.5"));
  CHECK_EQ(Node(true).as<std::string>(), std::string("true"));
  CHECK_EQ(Node(false).as<std::string>(), std::string("false"));
  CHECK_EQ(parseExact("[a]").as<std::string>("dflt", &ok), std::string("dflt"));
  CHECK(!ok);
  CHECK_EQ(Node().as<std::string>("dflt"), std::string("dflt"));

  // null
  CHECK(parseExact("~").IsNull());
  CHECK(parseExact("null").IsNull());
  CHECK(parseExact("Null").IsNull());
  CHECK(parseExact("NULL").IsNull());
  CHECK(!parseExact("'null'").IsNull());
  CHECK(!parseExact("nil").IsNull());
  CHECK(parseExact("a:").at("a").IsNull());
}

static void testBlockCollections()
{
  section = "block collections";
  CHECK_PARSE("a: 1", "{a: 1}");
  CHECK_PARSE("a: 1\nb: 2\n", "{a: 1, b: 2}");
  CHECK_PARSE("a: 1\r\nb: 2\r\n", "{a: 1, b: 2}");
  CHECK_PARSE("a:   spaced value   \n", "{a: spaced value}");
  CHECK_PARSE("a: x # comment\nb: y\n", "{a: x, b: y}");
  CHECK_PARSE("a:\n  b: 1\n  c: 2\nd: 3\n", "{a: {b: 1, c: 2}, d: 3}");
  CHECK_PARSE("a:\n    b:\n        c: 1\n    d: 2\ne: 3", "{a: {b: {c: 1}, d: 2}, e: 3}");
  CHECK_PARSE("a:\n  b:\n    c: 1\nd: 2", "{a: {b: {c: 1}}, d: 2}");  // dedent by two levels
  CHECK_PARSE("'a b': 1\n\"c:d\": 2\n", "{'a b': 1, \"c:d\": 2}");
  CHECK_PARSE("a:b: 1", "{a:b: 1}");
  CHECK_PARSE("a: b: c", "ERROR: unexpected character (line 1)");
  // keys w/o values -> "~"
  CHECK_PARSE("a:", "{a: ~}");
  CHECK_PARSE("a:  ", "{a: ~}");
  CHECK_PARSE("a: 1\nb:", "{a: 1, b: ~}");
  CHECK_PARSE("a:\n  b:", "{a: {b: ~}}");
  CHECK_PARSE("- a:", "[{a: ~}]");
  CHECK_PARSE("a:\nb:\n", "{a: ~, b: ~}");
  CHECK_PARSE("a:\n  b:\nc: 1\n", "{a: {b: ~}, c: 1}");
  CHECK_PARSE("a:\n  b:\n", "{a: {b: ~}}");
  CHECK_PARSE("a:\n# comment\nb: 1\n", "{a: ~, b: 1}");
  // blank lines and comments between entries
  CHECK_PARSE("# head\n\na: 1\n\n  # indented comment\n\nb:\n\n  c: 2\n", "{a: 1, b: {c: 2}}");

  // sequences
  CHECK_PARSE("- a\n- b\n", "[a, b]");
  CHECK_PARSE("- a\r\n- b\r\n", "[a, b]");
  CHECK_PARSE("-   a\n-   'b'\n", "[a, 'b']");
  CHECK_PARSE("- - a\n  - b\n- c\n", "[[a, b], c]");
  CHECK_PARSE("- a: 1\n  b: 2\n- c: 3\n", "[{a: 1, b: 2}, {c: 3}]");
  CHECK_PARSE("a:\n  - x\n  - y\nb: z\n", "{a: [x, y], b: z}");
  // sequence at same indent as parent key ("-" counts as indentation)
  CHECK_PARSE("a:\n- x\n- y\nb: z\n", "{a: [x, y], b: z}");
  CHECK_PARSE("a:\n- x\n- y\n", "{a: [x, y]}");
  CHECK_PARSE("a:\n- x\n- y", "{a: [x, y]}");
  CHECK_PARSE("a:\r\n- x\r\n# comment\r\n- y\r\nb: z\r\n", "{a: [x, y], b: z}");
  CHECK_PARSE("a:\n- x: 1\n  y: 2\n- z\nb: 3\n", "{a: [{x: 1, y: 2}, z], b: 3}");
  CHECK_PARSE("a:\n- - x\n  - y\n- z\n", "{a: [[x, y], z]}");
  CHECK_PARSE("a:\n  b:\n  - x\n  c:\n  - y\nd: 1\n", "{a: {b: [x], c: [y]}, d: 1}");
  CHECK_PARSE("a:\n  b:\n  - x\nd:\n- y\n", "{a: {b: [x]}, d: [y]}");
  CHECK_PARSE("a:\n- |\n  text\n- y\nb: 1\n", "{a: [|\"text\\n\", y], b: 1}");
  CHECK_PARSE("a: x\n- y\n", "ERROR: unexpected character (line 2)");  // key has a value
  CHECK_PARSE("- a:\n  - x\n  b: 1\n", "[{a: [x], b: 1}]");
  CHECK_PARSE("- a\n- - b\n  - c\n", "[a, [b, c]]");
  CHECK_PARSE("- -1\n- -x\n", "[-1, -x]");
  CHECK_PARSE("-1", "-1");
  CHECK_PARSE("- a\n-b\n", "ERROR: unexpected character (line 2)");
  CHECK_PARSE("  a: 1\nb: 2\n", "ERROR: unexpected character (line 2)");  // less indented than top level collection
  CHECK_PARSE("a:\n  - x\n - y\n", "ERROR: unexpected character (line 3)");
  CHECK_PARSE("a: 1\n}\n", "ERROR: unexpected character (line 2)");  // flow indicators in block context
  CHECK_PARSE("- a\n]\n", "ERROR: unexpected character (line 2)");
  CHECK_PARSE("- 'a', b\n", "ERROR: unexpected character (line 1)");
  CHECK_PARSE("a: 'x' [b]\n", "ERROR: unexpected character (line 1)");
  // sequence item w/ comment
  CHECK_PARSE("- a # comment\n- b\n", "[a, b]");

  // structure accessors
  Node doc = parseExact("a:\n  b: [1, 2]\n  c: x\nd:\n  - p\n  - q: r\n");
  CHECK(doc.IsMap());
  CHECK(doc.Type() == YAML::NodeType::Map);
  CHECK_EQ(doc.size(), 2);
  CHECK(doc["a"]["b"].IsSequence());
  CHECK_EQ(doc["a"]["b"].size(), 2);
  CHECK_EQ(doc["a"]["b"][1].as<int>(), 2);
  CHECK_EQ(doc["d"][1]["q"].Scalar(), std::string("r"));
  CHECK(doc.has("a"));
  CHECK(!doc.has("z"));
  CHECK(doc["a"].has("c"));
  CHECK_EQ(doc.at("a").at("c").Scalar(), std::string("x"));
  CHECK_EQ(doc.at(std::string("d")).at(0).Scalar(), std::string("p"));
  // missing / wrong type
  const Node& cdoc = doc;
  CHECK_EQ(cdoc["zz"].getTag(), Tag::UNDEFINED);
  CHECK_EQ(cdoc["zz"]["yy"].getTag(), Tag::UNDEFINED);
  CHECK_EQ(cdoc["a"]["c"]["x"].getTag(), Tag::INVALID);  // key lookup in string
  CHECK_EQ(cdoc["a"][0].getTag(), Tag::INVALID);  // index lookup in object
  CHECK_EQ(cdoc["d"]["x"].getTag(), Tag::INVALID);  // key lookup in array
  CHECK_EQ(cdoc["d"][5].getTag(), Tag::UNDEFINED);
  CHECK(!cdoc["zz"]);
  CHECK(!cdoc["a"]["c"]["x"]);
  CHECK_EQ(doc.size(), 2);  // lookups through const ref didn't add anything
}

static void testFlowCollections()
{
  section = "flow collections";
  CHECK_PARSE("[a, b, c]", "~[a, b, c]");
  CHECK_PARSE("[]", "~[]");
  CHECK_PARSE("{}", "~{}");
  CHECK_PARSE("[a,b]", "~[a, b]");
  CHECK_PARSE("[ a , b ]", "~[a, b]");
  CHECK_PARSE("[a, b,]", "~[a, b]");  // trailing comma OK
  CHECK_PARSE("{a: 1, b: 2}", "~{a: 1, b: 2}");
  CHECK_PARSE("{a: 1, b: 2,}", "~{a: 1, b: 2}");
  CHECK_PARSE("{a: [1, 2], b: {c: d}}", "~{a: ~[1, 2], b: ~{c: d}}");
  CHECK_PARSE("[[1, 2], [], {}]", "~[~[1, 2], ~[], ~{}]");
  CHECK_PARSE("['a, b', \"c]\"]", "~['a, b', \"c]\"]");
  CHECK_PARSE("[a b, c d]", "~[a b, c d]");
  CHECK_PARSE("{url: http://host/a.png}", "~{url: http://host/a.png}");
  CHECK_PARSE("{url: path/tex.png#frag, x: y}", "~{url: path/tex.png#frag, x: y}");
  CHECK_PARSE("{a:1}", "ERROR: unexpected character (line 1)");  // "a:1" is a key w/o ':'
  CHECK_PARSE("{a: 1 # comment\n, b: 2}", "~{a: 1, b: 2}");
  // multiline flow
  CHECK_PARSE("[a,\n b,\n   c]", "~[a, b, c]");
  CHECK_PARSE("{\n  a: 1,\n  b: [\n    2, 3\n  ]\n}\n", "~{a: 1, b: ~[2, 3]}");
  CHECK_PARSE("{\r\n  a: 1,\r\n  b: 2\r\n}\r\n", "~{a: 1, b: 2}");
  // flow inside block
  CHECK_PARSE("a: [1, 2]\nb: {c: 3}\nd: e\n", "{a: ~[1, 2], b: ~{c: 3}, d: e}");
  CHECK_PARSE("- [1, 2]\n- {a: b}\n", "[~[1, 2], ~{a: b}]");
  CHECK_PARSE("a: [1,\n  2]\nb: 3\n", "{a: ~[1, 2], b: 3}");
  // errors
  CHECK_ERROR("[a, b", MISMATCH_BRACKET);
  CHECK_ERROR("{a: 1", MISMATCH_BRACKET);
  CHECK_ERROR("[a, b}", MISMATCH_BRACKET);
  CHECK_ERROR("{a: 1]", MISMATCH_BRACKET);
  CHECK_ERROR("[a,, b]", UNEXPECTED_CHAR);
  CHECK_ERROR("[, a]", UNEXPECTED_CHAR);
  CHECK_ERROR("{a: 1, b}", UNEXPECTED_CHAR);
  CHECK_ERROR("{a: 1: 2}", UNEXPECTED_CHAR);
  CHECK_ERROR("{[a]: 1}", UNQUOTED_KEY);
  CHECK_ERROR("]", UNEXPECTED_CHAR);
  CHECK(parseError(std::string(31, '[') + std::string(31, ']')) == YAML::Error::OK);  // max depth 31
  CHECK(parseError(std::string(32, '[') + std::string(32, ']')) == YAML::Error::STACK_OVERFLOW);
  CHECK(parseError("a: ]") != YAML::Error::OK);
  CHECK(parseError("a: [1, 2]]") != YAML::Error::OK);
  // nesting depth limit (PARSE_STACK_SIZE = 32)
  CHECK_EQ(parseRepr(std::string(31, '[') + std::string(31, ']')).substr(0, 4), std::string("~[~["));
  CHECK_ERROR(std::string(40, '[') + std::string(40, ']'), STACK_OVERFLOW);
}

static void testBlockScalars()
{
  section = "block scalars";
  CHECK_PARSE("a: |\n  line1\n  line2\n", "{a: |\"line1\\nline2\\n\"}");
  CHECK_PARSE("a: |\n  line1\n  line2", "{a: |\"line1\\nline2\\n\"}");  // no newline at end of input
  CHECK_PARSE("a: |-\n  line1\n  line2\n", "{a: |\"line1\\nline2\"}");
  CHECK_PARSE("a: |+\n  line1\n  line2\n\n\nb: 1\n", "{a: |\"line1\\nline2\\n\\n\\n\", b: 1}");
  CHECK_PARSE("a: |\n  line1\n\n\n  line2\n\n\nb: 1\n", "{a: |\"line1\\n\\n\\nline2\\n\", b: 1}");
  CHECK_PARSE("a: |\n  line1\n    indented\n  line3\n", "{a: |\"line1\\n  indented\\nline3\\n\"}");
  CHECK_PARSE("a: |\n    deeper\n    indent\nb: 2\n", "{a: |\"deeper\\nindent\\n\", b: 2}");
  CHECK_PARSE("a: |\n  # not a comment\n  x: 1\n", "{a: |\"# not a comment\\nx: 1\\n\"}");
  CHECK_PARSE("a: |\nb: 1\n", "{a: |\"\", b: 1}");  // empty block
  CHECK_PARSE("a: |\n", "{a: |\"\"}");
  CHECK_PARSE("a: >\n  folded\n  text\n", "{a: |\"folded text\\n\"}");
  CHECK_PARSE("a: >-\n  folded\n  text\n", "{a: |\"folded text\"}");
  CHECK_PARSE("a: >+\n  folded\n  text\n\n", "{a: |\"folded text\\n\\n\"}");
  CHECK_PARSE("a: >\n  one\n  two\n\n  three\n\n\n  four\n", "{a: |\"one two\\nthree\\n\\nfour\\n\"}");
  CHECK_PARSE("a: >\n  one\n    more indented\n  two\n", "{a: |\"one\\n  more indented\\ntwo\\n\"}");
  CHECK_PARSE("a: >\n  one\n", "{a: |\"one\\n\"}");
  CHECK_PARSE("a: >\nb: 1\n", "{a: |\"\", b: 1}");
  CHECK_PARSE("a:\n  b: |\n    x\n    y\n  c: 1\nd: 2\n", "{a: {b: |\"x\\ny\\n\", c: 1}, d: 2}");
  CHECK_PARSE("- |\n  item\n- b\n", "[|\"item\\n\", b]");
  CHECK_PARSE("- |\n item\n- >\n    x\n    y\n", "[|\"item\\n\", |\"x y\\n\"]");
  CHECK_PARSE("- a: |\n    x\n  b: 1\n", "[{a: |\"x\\n\", b: 1}]");
  CHECK_PARSE("a:\n  - |-\n    x\n  - y\n", "{a: [|\"x\", y]}");
  // comment after header
  CHECK_PARSE("a: |  # comment\n  x\nb: 1\n", "{a: |\"x\\n\", b: 1}");
  CHECK_PARSE("a: |-\t# comment\n  x\n", "{a: |\"x\"}");
  CHECK_PARSE("a: > # comment\r\n  x\r\n  y\r\n", "{a: |\"x y\\n\"}");
  CHECK_ERROR("a: | x\n  y\n", BAD_STRING);
  CHECK_PARSE("|\n  top level\n", "|\"top level\\n\"");
  // CRLF
  CHECK_PARSE("a: |\r\n  l1\r\n  l2\r\nb: 2\r\n", "{a: |\"l1\\nl2\\n\", b: 2}");
  CHECK_PARSE("a: |-\r\n  l1\r\n  \r\n  l3\r\n", "{a: |\"l1\\n\\nl3\"}");
  // less indented line inside block (but more than key) is an error
  CHECK_ERROR("a:\n  b: |\n      x\n    y\n", BAD_STRING);
}

static void testComments()
{
  section = "comments";
  CHECK_PARSE_FLAGS("- a\n# comment\n- b # trailing\n", YAML::PARSE_COMMENTS, "[a, <# comment>, b, <# trailing>]");
  CHECK_PARSE_FLAGS("[a, # comment\n b]", YAML::PARSE_COMMENTS, "~[a, <# comment>, b]");
  // comments in objects are stored as items w/ YAML_COMMENT value (Writer::convertHash() expects this)
  CHECK_PARSE_FLAGS("a: 1 # trailing\nb: 2\n", YAML::PARSE_COMMENTS, "{a: 1, <# trailing>, b: 2}");
  CHECK_PARSE_FLAGS("# head\na: 1\n# between\nb: 2\n", YAML::PARSE_COMMENTS, "{<# head>, a: 1, <# between>, b: 2}");
  CHECK_PARSE_FLAGS("a: # c\n  b: 1\n", YAML::PARSE_COMMENTS, "{<# c>, a: {b: 1}}");  // comment before value
  CHECK_PARSE_FLAGS("a:\n# c\nb: 1\n", YAML::PARSE_COMMENTS, "{<# c>, a: ~, b: 1}");
  CHECK_PARSE_FLAGS("a:\n  b: 1\n  # c\nd: 2\n", YAML::PARSE_COMMENTS, "{a: {b: 1, <# c>}, d: 2}");
  CHECK_PARSE_FLAGS("{a: 1, # c\n b: 2}", YAML::PARSE_COMMENTS, "~{a: 1, <# c>, b: 2}");
  CHECK_PARSE_FLAGS("# c\nscalar # d\n", YAML::PARSE_COMMENTS, "scalar");  // comments w/o collection dropped
  CHECK_PARSE_FLAGS("# c\n- a\n- [\n", YAML::PARSE_COMMENTS, "ERROR: mismatched bracket (line 4)");
  CHECK_PARSE_FLAGS("# c\n# d\n]\n", YAML::PARSE_COMMENTS, "ERROR: unexpected character (line 3)");  // comments w/o collection freed
  // at() skips comments in arrays
  Node arr = parseExact("- a\n# comment\n- b\n", YAML::PARSE_COMMENTS);
  const Node& carr = arr;
  CHECK_EQ(carr[0].Scalar(), std::string("a"));
  CHECK_EQ(carr[1].Scalar(), std::string("b"));
  CHECK_EQ(carr[2].getTag(), Tag::UNDEFINED);
}

static void testDocuments()
{
  section = "documents";
  // '---' before the document is skipped; only a single document is supported, so '---' after content is an error
  CHECK_PARSE("---\na: 1\n", "{a: 1}");
  CHECK_PARSE("--- \na: 1\n", "{a: 1}");
  CHECK_PARSE("--- # comment\r\na: 1\n", "{a: 1}");
  CHECK_PARSE("# comment\n---\n- a\n", "[a]");
  CHECK_PARSE("---\nscalar", "scalar");
  CHECK_PARSE("---", "<undef>");
  CHECK_PARSE("---\n", "<undef>");
  CHECK_ERROR("--- a: 1\n", UNEXPECTED_CHAR);  // content on same line not supported
  CHECK_ERROR("a: 1\n---\nb: 2\n", UNEXPECTED_CHAR);
  CHECK_ERROR("- a\n---\n", UNEXPECTED_CHAR);
  CHECK_ERROR("---\n---\n", UNEXPECTED_CHAR);
  CHECK_PARSE("a: ---\n", "{a: ---}");
  CHECK_PARSE("a:\n  ---\n", "{a: ---}");
  CHECK_PARSE("- ---\n", "[---]");
  CHECK_PARSE("--", "--");
  CHECK_PARSE("---x", "---x");
}

static void testErrors()
{
  section = "errors";
  // unsupported YAML features
  CHECK_ERROR("a: &anchor 1", UNEXPECTED_CHAR);
  CHECK_ERROR("a: *alias", UNEXPECTED_CHAR);
  CHECK_ERROR("a: !!str 1", UNEXPECTED_CHAR);
  CHECK_ERROR("? complex key\n: value\n", UNEXPECTED_CHAR);
  CHECK_ERROR("a: @x", UNEXPECTED_CHAR);
  CHECK_ERROR("a: `x", UNEXPECTED_CHAR);
  // but these characters are fine inside a scalar
  CHECK_PARSE("a: b&c*d!e@f", "{a: b&c*d!e@f}");
  // line numbers
  int line = 0;
  CHECK_EQ(parseError("a: 1\nb: 2\nc: &x 3\n", 0, &line), YAML::Error::UNEXPECTED_CHAR);
  CHECK_EQ(line, 3);
  CHECK_EQ(parseError("a: 1\r\nb: 2\r\nc: &x 3\r\n", 0, &line), YAML::Error::UNEXPECTED_CHAR);
  CHECK_EQ(line, 3);
  CHECK_EQ(parseError("a: [1,\n2,\n&x]\n", 0, &line), YAML::Error::UNEXPECTED_CHAR);
  CHECK_EQ(line, 3);
  // line breaks inside quoted strings are counted
  CHECK_EQ(parseError("a: \"x\ny\"\nb: 'p\nq'\nc: \"x\\\ny\"\nd: &x\n", 0, &line), YAML::Error::UNEXPECTED_CHAR);
  CHECK_EQ(line, 7);
  // endptr points to error
  YAML::ParseResult res;
  const char* src = "a: 1\nb: *x\n";
  Node doc;
  res = YAML::parseTo(src, 0, &doc);
  CHECK_EQ(res.error, YAML::Error::UNEXPECTED_CHAR);
  CHECK_EQ(int(res.endptr - src), 8);
  // error is logged w/ line number and rest of line
  parseExact("a: 1\nb: *x y\nc: 2\n");
  CHECK_EQ(lastLog, std::string("YAML parse error (line 2): unexpected character at *x y\n"));
  // bad indentation
  CHECK(parseError("a:\n  b: 1\n c: 2\n") != YAML::Error::OK);
  // error messages
  CHECK_EQ(std::string(YAML::jsonStrError(YAML::Error::OK)), std::string("ok"));
  CHECK_EQ(std::string(YAML::jsonStrError(YAML::Error::BAD_STRING)), std::string("bad string"));
  CHECK_EQ(std::string(YAML::jsonStrError(YAML::Error(100))), std::string("invalid error code"));
}

static void testJson()
{
  section = "json";
  int J = YAML::PARSE_JSON;
  CHECK_PARSE_FLAGS("{\"a\": 1, \"b\": [true, false, null, -2.5e1, \"s\"]}", J,
      "~{\"a\": #1, \"b\": ~[true!, false!, null!, #-25, \"s\"]}");
  CHECK_PARSE_FLAGS("[]", J, "~[]");
  CHECK_PARSE_FLAGS("{}", J, "~{}");
  CHECK_PARSE_FLAGS("123", J, "#123");
  CHECK_PARSE_FLAGS("\"str\"", J, "\"str\"");
  CHECK_PARSE_FLAGS("{\n  \"a\": {\n    \"b\": [\n      1,\n      2\n    ]\n  }\n}\n", J, "~{\"a\": ~{\"b\": ~[#1, #2]}}");
  CHECK_PARSE_FLAGS("{\"a\":1,\"b\":2}", J, "~{\"a\": #1, \"b\": #2}");
  CHECK_PARSE_FLAGS("{\"url\":\"http://x/y\"}", J, "~{\"url\": \"http://x/y\"}");
  CHECK_PARSE_FLAGS("[1e-21474836311]", J, "~[#0]");
  CHECK_EQ(parseError("{\"a\": abc}", J), YAML::Error::BAD_NUMBER);
  CHECK_EQ(parseError("[1.2.3]", J), YAML::Error::BAD_NUMBER);
  CHECK_EQ(parseError("['single']", J), YAML::Error::UNEXPECTED_CHAR);
  CHECK_EQ(parseError("{\"a\": 1", J), YAML::Error::MISMATCH_BRACKET);
  CHECK_EQ(parseError("[1, 2", J), YAML::Error::MISMATCH_BRACKET);
  // missing separators
  CHECK_EQ(parseError("{\"a\" 1}", J), YAML::Error::UNEXPECTED_CHAR);
  CHECK_EQ(parseError("[\"a\" \"b\"]", J), YAML::Error::UNEXPECTED_CHAR);
  CHECK(parseError("{\"a\": 1 \"b\": 2}", J) != YAML::Error::OK);  // '1 "b"' is read as one (bad) number
  CHECK_EQ(parseError("{\"a\": 1, \"b\": [1] \"c\": 2}", J), YAML::Error::UNEXPECTED_CHAR);
  CHECK_EQ(parseError("[{\"a\": 1} {\"b\": 2}]", J), YAML::Error::UNEXPECTED_CHAR);
  CHECK_ERROR("{a: 'x' b: 1}", UNEXPECTED_CHAR);
  CHECK_ERROR("['a' 'b']", UNEXPECTED_CHAR);
  CHECK_ERROR("[[a] [b]]", UNEXPECTED_CHAR);
  // gason test-suite style inputs
  CHECK_PARSE_FLAGS("[\"\\u0041\\u00e9\"]", J, "~[\"A\xC3\xA9\"]");
  CHECK_PARSE_FLAGS("[\"tab\\tnl\\n\"]", J, "~[\"tab\\tnl\\n\"]");
  CHECK_PARSE_FLAGS("{\"\": 1}", J, "~{\"\": #1}");
  // typed accessors
  Node doc = parseExact("{\"n\": 2.5, \"t\": true, \"f\": false, \"z\": null}", J);
  CHECK_EQ(doc["n"].as<double>(), 2.5);
  CHECK_EQ(doc["t"].as<bool>(false), true);
  CHECK_EQ(doc["f"].as<bool>(true), false);
  CHECK_EQ(doc["t"].getBoolean(), true);
  CHECK_EQ(doc["z"].getTag(), Tag::JSON_NULL);
  CHECK_EQ(doc["n"].as<std::string>(), std::string("2.5"));
}

static void testLength()
{
  section = "length";
  // len limits the parsed text
  Node doc;
  const char* src = "a: 1\nb: 2\nGARBAGE[[[";
  YAML::ParseResult res = YAML::parseTo(src, 10, &doc);
  CHECK_EQ(res.error, YAML::Error::OK);
  CHECK_EQ(repr(doc), std::string("{a: 1, b: 2}"));
  // len = 0 means use strlen
  res = YAML::parseTo("a: [1, 2]", 0, &doc);
  CHECK_EQ(repr(doc), std::string("{a: ~[1, 2]}"));
  // std::string w/ embedded data after the end
  std::string s("x: y");
  CHECK_EQ(repr(YAML::parse(s)), std::string("{x: y}"));
}

// reads past the end of an unterminated input buffer: ASan reports are counted (needs -fsanitize-recover=address
//  and ASAN_OPTIONS=halt_on_error=0, as set by gaml.mk; full reports go to build/Gaml/asan.*)
static std::vector<std::string> asanLocations;  // one parse can read past the end more than once
static void asanReport(const char* report)
{
  // first stack frame in yaml.cpp identifies the overread
  const char* loc = strstr(report, "yaml.cpp:");
  const char* end = loc ? strpbrk(loc, " \n") : nullptr;
  asanLocations.push_back(loc ? std::string(loc, end ? end : loc + strlen(loc)) : std::string("unknown"));
}

static void testUnterminated()
{
  section = "unterminated input";
#if defined(__SANITIZE_ADDRESS__)
  __asan_set_error_report_callback(asanReport);
  std::vector<std::pair<std::string, int>> inputs;
  inputs.swap(allInputs);
  // also inputs ending at every possible position
  std::string full = "a:\n  b: [1, {c: 'd'}]\n  e: \"f\\n\"\n  g: |\n    h\n  i: 'j'\n- k\n---\n# x\n";
  for(size_t ii = 0; ii <= full.size(); ++ii)
    inputs.emplace_back(full.substr(0, ii), 0);
  std::map<std::string, std::pair<int, std::string>> overreads;  // location -> count, example input
  for(auto& input : inputs) {
    asanLocations.clear();
    ++ncheck;
    parseExact(input.first, input.second, nullptr, false);
    for(auto& loc : asanLocations) {
      auto& entry = overreads[loc];
      if(entry.first++ == 0) entry.second = input.first;
    }
  }
  for(auto& entry : overreads) {
    fail(__LINE__, "read past end of input at " + entry.first + " for " + toStr(entry.second.first)
        + " inputs, e.g.: \"" + escStr(entry.second.second) + "\"");
  }
  __asan_set_error_report_callback(nullptr);
#else
  printf("unterminated input tests skipped (needs ASan)\n");
#endif
}

static void testNodeApi()
{
  section = "node api";
  // constructors
  CHECK_EQ(repr(Node("abc")), std::string("abc"));
  CHECK_EQ(repr(Node(std::string("abc"))), std::string("abc"));
  CHECK_EQ(repr(Node(1.5)), std::string("#1.5"));
  CHECK_EQ(repr(Node(3)), std::string("#3"));
  CHECK_EQ(repr(Node(int64_t(1) << 40)), std::string("#1099511627776"));
  CHECK_EQ(repr(Node(true)), std::string("true!"));
  CHECK_EQ(repr(Node()), std::string("<undef>"));
  CHECK_EQ(repr(Node("x", Tag::YAML_SINGLEQUOTED)), std::string("'x'"));
  CHECK_EQ(repr(YAML::Map({{"a", 1}, {"b", "x"}})), std::string("{a: #1, b: x}"));
  CHECK_EQ(repr(YAML::Map()), std::string("{}"));
  CHECK_EQ(repr(YAML::Array({1, "x", YAML::Array({2})})), std::string("[#1, x, [#2]]"));
  CHECK_EQ(repr(Node({{"a", {{"b", {{"c", 1}}}}}})), std::string("{a: {b: {c: #1}}}"));

  // non-const [] creates
  Node doc;
  doc["a"]["b"] = "x";
  CHECK_EQ(repr(doc), std::string("{a: {b: x}}"));
  doc["a"]["c"] = 2;
  doc["d"] = YAML::Array({1});
  CHECK_EQ(repr(doc), std::string("{a: {b: x, c: #2}, d: [#1]}"));
  doc["a"]["b"] = "y";  // replace existing
  CHECK_EQ(repr(doc["a"]), std::string("{b: y, c: #2}"));
  // add() w/ replace
  doc.add("a", true)["z"] = 1;
  CHECK_EQ(repr(doc["a"]), std::string("{z: #1}"));
  CHECK_EQ(repr(doc), std::string("{a: {z: #1}, d: [#1]}"));
  // add() / [] on non-object returns INVALID
  Node str("s");
  CHECK_EQ(str["x"].getTag(), Tag::INVALID);
  CHECK_EQ(repr(str), std::string("s"));

  // arrays
  Node arr;
  arr.push_back("a");  // push_back on undefined -> array
  arr.push_back("b");
  CHECK_EQ(repr(arr), std::string("[a, b]"));
  arr[2] = "c";  // [size] appends
  CHECK_EQ(repr(arr), std::string("[a, b, c]"));
  CHECK_EQ(arr[5].getTag(), Tag::INVALID);  // [> size] does not
  CHECK_EQ(arr.size(), 3);
  arr.insert(0, "first");
  CHECK_EQ(repr(arr), std::string("[first, a, b, c]"));
  arr.insert(2, "mid");
  CHECK_EQ(repr(arr), std::string("[first, a, mid, b, c]"));
  arr.insert(100, "last");
  CHECK_EQ(repr(arr), std::string("[first, a, mid, b, c, last]"));
  CHECK(arr.remove(0));
  CHECK_EQ(repr(arr), std::string("[a, mid, b, c, last]"));
  CHECK(arr.remove(1));
  CHECK_EQ(repr(arr), std::string("[a, b, c, last]"));
  CHECK(arr.remove(3));
  CHECK_EQ(repr(arr), std::string("[a, b, c]"));
  CHECK(!arr.remove(3));
  CHECK(!arr.remove(10));
  CHECK_EQ(repr(arr), std::string("[a, b, c]"));
  CHECK(!arr.remove("a"));  // key remove on array
  Node empty;
  CHECK(!empty.remove(0));
  Node one = YAML::Array({1});
  CHECK(one.remove(0));
  CHECK_EQ(one.size(), 0);
  one.push_back(2);
  CHECK_EQ(repr(one), std::string("[#2]"));
  CHECK_EQ(str.push_back(1).getTag(), Tag::INVALID);  // push_back on string

  // object remove
  Node obj = YAML::Map({{"a", 1}, {"b", 2}, {"c", 3}});
  CHECK(obj.remove("b"));
  CHECK_EQ(repr(obj), std::string("{a: #1, c: #3}"));
  CHECK(!obj.remove("b"));
  CHECK(obj.remove(std::string("c")));
  CHECK(obj.remove("a"));
  CHECK_EQ(obj.size(), 0);
  CHECK(!obj.remove(0));  // index remove on object
  obj["n"] = 1;  // still usable
  CHECK_EQ(repr(obj), std::string("{n: #1}"));

  // iteration
  Node it = parseExact("{a: 1, b: 2, c: 3}");
  std::string keys, vals;
  for(auto kv : it.pairs()) { keys += kv.first.Scalar(); vals += kv.second.Scalar(); }
  CHECK_EQ(keys, std::string("abc"));
  CHECK_EQ(vals, std::string("123"));
  vals.clear();
  for(const Node& v : it) vals += v.Scalar();
  CHECK_EQ(vals, std::string("123"));
  const Node& cit = it;
  keys.clear();
  for(auto kv : cit.pairs()) keys += kv.first.Scalar();
  CHECK_EQ(keys, std::string("abc"));
  for(auto kv : it.pairs()) kv.second = Node(kv.second.as<int>() * 10);
  CHECK_EQ(repr(it), std::string("~{a: #10, b: #20, c: #30}"));
  int count = 0;
  for(auto& v : Node()) { (void)v; ++count; }
  for(auto& v : Node("str")) { (void)v; ++count; }
  CHECK_EQ(count, 0);

  // clone is deep
  Node orig = parseExact("a: {b: [1, 2]}\nc: 'x'\n");
  Node copy = orig.clone();
  CHECK_EQ(repr(copy), repr(orig));
  copy["a"]["b"].push_back(3);
  copy["c"] = "y";
  CHECK_EQ(repr(orig), std::string("{a: ~{b: ~[1, 2]}, c: 'x'}"));
  CHECK_EQ(repr(copy), std::string("{a: ~{b: ~[1, 2, #3]}, c: y}"));
  CHECK_EQ(Node(2.5).clone().getNumber(), 2.5);

  // move
  Node src = parseExact("[1, 2]");
  Node dst(std::move(src));
  CHECK_EQ(repr(dst), std::string("~[1, 2]"));
  Node dst2;
  dst2 = std::move(dst);
  CHECK_EQ(repr(dst2), std::string("~[1, 2]"));
  doc = Node();
  doc["sub"] = std::move(dst2);
  CHECK_EQ(repr(doc), std::string("{sub: ~[1, 2]}"));

  // assigning to the shared UNDEFINED/INVALID nodes must not change them (asserts in debug builds)
#ifdef NDEBUG
  Node s2("s");
  s2["x"] = 5;
  CHECK_EQ(Node("s")["x"].getTag(), Tag::INVALID);
  CHECK_EQ(repr(static_cast<const Node&>(doc)["nope"]), std::string("<undef>"));
#endif

  // setNoWrite
  Node nw = YAML::Map({{"a", 1}, {"b", 2}});
  nw["b"].setNoWrite();
  CHECK(!!(nw["b"].getFlags() & Tag::NO_WRITE));
  nw["b"].setNoWrite(false);
  CHECK(!(nw["b"].getFlags() & Tag::NO_WRITE));
}

static void testMerge()
{
  section = "merge";
  Node doc = parseExact("a: {x: 1, y: 2}\nb: [1, 2]\nc: s\n");
  doc.merge(parseExact("a: {y: 3, z: 4}\nb: [5]\nd: new\n"));
  CHECK_EQ(repr(doc), std::string("{a: ~{x: 1, y: 3, z: 4}, b: ~[5], c: s, d: new}"));
  // object replaces scalar and vice versa
  doc.merge(parseExact("c: {k: v}\na: scalar\n"));
  CHECK_EQ(repr(doc), std::string("{a: scalar, b: ~[5], c: ~{k: v}, d: new}"));
  // merge into undefined
  Node empty;
  empty.merge(parseExact("a: 1"));
  CHECK_EQ(repr(empty), std::string("{a: 1}"));
  // merging non-object or into non-object does nothing
  Node arr = parseExact("[1]");
  arr.merge(parseExact("a: 1"));
  CHECK_EQ(repr(arr), std::string("~[1]"));
  doc.merge(parseExact("[1]"));
  doc.merge(Node());
  CHECK_EQ(repr(doc), std::string("{a: scalar, b: ~[5], c: ~{k: v}, d: new}"));
  // deep
  Node deep = YAML::Map({{"l1", {{"l2", {{"l3", {{"a", 1}}}}}}}});
  deep.merge(YAML::Map({{"l1", {{"l2", {{"l3", {{"b", 2}}}}}}}}));
  CHECK_EQ(repr(deep), std::string("{l1: {l2: {l3: {a: #1, b: #2}}}}"));
}

// writer

static std::string writeYaml(const Node& n, int indent = 2, int flowLevel = 10, int extraLines = 0)
{
  YAML::Writer w;
  w.indent = indent;
  w.flowLevel = flowLevel;
  w.extraLines = extraLines;
  return w.convert(n);
}

#define CHECK_WRITE(node, expected) CHECK_EQ(writeYaml(node), std::string(expected))

// parse -> write -> parse gives same tree; for block style output, also same quoting style and flow/block style
static void checkRoundTrip(int line, const std::string& src, bool contentOnly, int indent, int flowLevel, int extraLines = 0)
{
  ++ncheck;
  Node doc = parseExact(src);
  std::string out = writeYaml(doc, indent, flowLevel, extraLines);
  YAML::ParseResult res;
  Node doc2 = parseExact(out, indent ? 0 : YAML::PARSE_JSON, &res);
  std::string r1 = contentOnly ? reprContent(doc) : repr(doc), r2 = contentOnly ? reprContent(doc2) : repr(doc2);
  if(res.error != YAML::Error::OK || r1 != r2) {
    fail(line, "round trip (indent " + toStr(indent) + ", flowLevel " + toStr(flowLevel) + ") of:\n" + src
        + "\n    wrote:\n" + out + "\n    error: " + YAML::jsonStrError(res.error)
        + "\n    before: " + r1 + "\n    after:  " + r2);
  }
}

#define CHECK_ROUNDTRIP(src) do { \
  checkRoundTrip(__LINE__, src, false, 2, 10); \
  checkRoundTrip(__LINE__, src, false, 4, 10, 1); \
  checkRoundTrip(__LINE__, src, true, 2, 1); \
  checkRoundTrip(__LINE__, src, true, 2, 0); \
  checkRoundTrip(__LINE__, src, true, 0, 10); } while(0)

static void testWriter()
{
  section = "writer";
  CHECK_WRITE(parseExact("a: 1\nb: x\n"), "a: 1\nb: x\n");
  CHECK_WRITE(parseExact("a:\n  b: 1\n  c: [1, 2]\nd:\n  - x\n  - y: z\n"),
      "a:\n  b: 1\n  c: [1, 2]\nd:\n  - x\n  - y: z\n");
  CHECK_WRITE(parseExact("- a\n- - b\n  - c\n"), "- a\n- - b\n  - c\n");
  CHECK_WRITE(parseExact("{a: 1, b: {c: 2}}"), "{ a: 1, b: { c: 2 } }");
  CHECK_WRITE(parseExact("a: 'q'\nb: \"dq\"\n"), "a: 'q'\nb: \"dq\"\n");
  CHECK_WRITE(parseExact("a: |\n  x\n  y\n"), "a: |\n  x\n  y\n");
  CHECK_WRITE(parseExact("a: |\n  x\nb: 1\n"), "a: |\n  x\nb: 1\n");
  CHECK_WRITE(parseExact("a: |-\n  x\nb: 1\n"), "a: |-\n  x\nb: 1\n");
  CHECK_WRITE(parseExact("a: |+\n  x\n\nb: 1\n"), "a: \"x\\n\\n\"\nb: 1\n");  // |+ conflicts w/ extraLines
  CHECK_WRITE(parseExact("a: |\n  x\n\n  y\n"), "a: |\n  x\n\n  y\n");  // no trailing spaces on blank line
  CHECK_WRITE(parseExact("a: \"  x\\ny\\n\"\n"), "a: \"  x\\ny\\n\"\n");
  Node bs = parseExact("a: |\n  x\n");
  bs["a"] = Node("  x\n", Tag::STRING | Tag::YAML_BLOCKSTRING);  // leading space needs indentation indicator
  CHECK_WRITE(bs, "a: \"  x\\n\"\n");
  CHECK_WRITE(YAML::Map({{"a", YAML::Map()}, {"b", YAML::Array()}}), "a: {}\nb: []\n");
  // indent
  CHECK_EQ(writeYaml(parseExact("a:\n  b:\n    - c\n"), 4), std::string("a:\n    b:\n        -   c\n"));
  // flowLevel
  CHECK_EQ(writeYaml(parseExact("a:\n  b:\n    c: 1\n  d: [1]\n"), 2, 2), std::string("a:\n  b: { c: 1 }\n  d: [1]\n"));
  CHECK_EQ(writeYaml(parseExact("a:\n  b:\n    c: 1\n  d: [1]\n"), 2, 1), std::string("a: { b: { c: 1 }, d: [1] }\n"));
  CHECK_EQ(writeYaml(parseExact("a:\n  b: 1\n"), 2, 0), std::string("{ a: { b: 1 } }"));
  // extraLines
  CHECK_EQ(writeYaml(parseExact("a:\n  b: 1\n  c: 2\nd: 3\n"), 2, 10, 1), std::string("a:\n  b: 1\n  c: 2\n\nd: 3\n"));

  // numbers
  CHECK_WRITE(Node(5), "5");
  CHECK_WRITE(Node(-5), "-5");
  CHECK_WRITE(Node(0.25), "0.25");
  CHECK_WRITE(Node(0.1), "0.1");
  CHECK_WRITE(Node(1.0/3), "0.3333333333333333");
  CHECK_WRITE(Node(1e21), "1e+21");
  CHECK_WRITE(Node(1e-7), "1e-7");
  CHECK_WRITE(Node(1.45435515E-45), "1.45435515e-45");
  CHECK_WRITE(Node(int64_t(1) << 53), "9007199254740992");
  CHECK_WRITE(Node(1e19), "10000000000000000000");
  CHECK_WRITE(Node(-1e300), "-1e+300");
  CHECK_WRITE(Node(1e300*1e300), "null");
  CHECK_WRITE(Node(-1e300*1e300), "null");
  CHECK_WRITE(Node(0.0*(1e300*1e300)), "null");
  CHECK_WRITE(Node(true), "true");
  CHECK_WRITE(Node(false), "false");
  CHECK_WRITE(Node(Tag::JSON_NULL), "null");
  CHECK_EQ(Node(0.1).as<std::string>(), std::string("0.1"));
  CHECK_EQ(Node(1e-7).as<std::string>(), std::string("1e-7"));

  // strings created in code are quoted if needed
  CHECK_WRITE(Node("plain"), "plain");
  CHECK_WRITE(Node(""), "\"\"");
  CHECK_WRITE(Node(" lead"), "\" lead\"");
  CHECK_WRITE(Node("a # b"), "\"a # b\"");
  CHECK_WRITE(Node("a\nb"), "\"a\\nb\"");
  CHECK_WRITE(Node("\"q\""), "\"\\\"q\\\"\"");
  CHECK_WRITE(Node("'q'"), "\"'q'\"");
  CHECK_WRITE(Node("5"), "\"5\"");  // string that looks like number
  CHECK_WRITE(Node("-x"), "\"-x\"");
  CHECK_WRITE(YAML::Array({"true", "False", "null", "~", ".5", "truex"}),
      "- \"true\"\n- \"False\"\n- \"null\"\n- \"~\"\n- \".5\"\n- truex\n");
  CHECK_WRITE(parseExact("- true\n- ~\n"), "- true\n- ~\n");  // parsed: unchanged
  CHECK_WRITE(parseExact("a:\nb: 1\n"), "a: ~\nb: 1\n");
  CHECK_WRITE(Node("a: b"), "\"a: b\"");
  CHECK_WRITE(YAML::Map({{"k", "a: b"}}), "k: \"a: b\"\n");
  CHECK_WRITE(YAML::Map({{"k", "x #y"}}), "k: \"x #y\"\n");
  CHECK_WRITE(YAML::Map({{"k", "a:"}}), "k: \"a:\"\n");
  CHECK_WRITE(YAML::Map({{"k", "a:b"}}), "k: a:b\n");
  CHECK_WRITE(YAML::Map({{"k", "x "}}), "k: \"x \"\n");
  CHECK_WRITE(YAML::Map({{"k", "---x"}}), "k: \"---x\"\n");
  CHECK_WRITE(YAML::Map({{"k", "...x"}}), "k: \"...x\"\n");
  CHECK_WRITE(YAML::Map({{"k", "[x"}}), "k: \"[x\"\n");
  CHECK_WRITE(YAML::Map({{"k", "&x"}}), "k: \"&x\"\n");
  CHECK_WRITE(YAML::Map({{"k", "? x"}}), "k: \"? x\"\n");
  CHECK_WRITE(YAML::Map({{"k", ":x"}}), "k: :x\n");
  CHECK_WRITE(parseExact("k: -x\n"), "k: -x\n");
  CHECK_EQ(writeYaml(YAML::Array({"a[b", "c{"}), 2, 0), std::string("[\"a[b\", \"c{\"]"));
  CHECK_WRITE(YAML::Map({{"k", "5"}}), "k: \"5\"\n");
  CHECK_WRITE(YAML::Map({{"a:b", 1}}), "\"a:b\": 1\n");
  CHECK_WRITE(YAML::Map({{"-k", 1}}), "\"-k\": 1\n");
  CHECK_WRITE(YAML::Map({{"[k", 1}}), "\"[k\": 1\n");
  CHECK_WRITE(YAML::Map({{"a#b", 1}}), "\"a#b\": 1\n");
  CHECK_WRITE(YAML::Array({"a,b", "c]"}), "- a,b\n- c]\n");
  CHECK_EQ(writeYaml(YAML::Array({"a,b", "c]", "d"}), 2, 0), std::string("[\"a,b\", \"c]\", d]"));
  // parsed unquoted numbers stay unquoted
  CHECK_WRITE(parseExact("a: 5\nb: -1.5\n"), "a: 5\nb: -1.5\n");
  // single quote style
  YAML::Writer sq;
  sq.quote = '\'';
  CHECK_EQ(sq.convert(Node("it's # x")), std::string("'it''s # x'"));

  // NO_WRITE and undefined values are skipped
  Node nw = YAML::Map({{"a", 1}, {"b", 2}, {"c", YAML::Array({1, 2, 3})}});
  nw["b"].setNoWrite();
  nw["c"][1].setNoWrite();
  nw["u"];  // undefined value added by non-const []
  CHECK_WRITE(nw, "a: 1\nc:\n  - 1\n  - 3\n");
  Node allnw = YAML::Map({{"a", 1}});
  allnw["a"].setNoWrite();
  CHECK_WRITE(allnw, "{}");

  // comments (PARSE_COMMENTS) in block style: own line at item indent
  Node cm = parseExact("# top\na: 1  # after a\nb:\n  c: 2\n  # in b\n  s:\n    - x  # after x\n    - y\n",
      YAML::PARSE_COMMENTS);
  CHECK_WRITE(cm, "# top\na: 1\n# after a\nb:\n  c: 2\n  # in b\n  s:\n    - x\n    # after x\n    - y\n");
  CHECK_EQ(repr(parseExact(writeYaml(cm, 4, 10, 1), YAML::PARSE_COMMENTS)), repr(cm));
  // comments (PARSE_COMMENTS) can't be written in flow style
  CHECK_EQ(writeYaml(parseExact("- a # c\n- b\n", YAML::PARSE_COMMENTS), 2, 0), std::string("[a, b]"));
  CHECK_EQ(writeYaml(parseExact("a: 1 # c\nb: 2\n", YAML::PARSE_COMMENTS), 0), std::string("{ \"a\": 1, \"b\": 2 }"));
  CHECK_EQ(writeYaml(parseExact("n: -5\nh: 0x1F\nb: True\nz: ~\ne:\ns: '5'\nd: \"true\"\nt: x\n"), 0),
      std::string("{ \"n\": -5, \"h\": 31, \"b\": true, \"z\": null, \"e\": null, \"s\": \"5\", \"d\": \"true\", \"t\": \"x\" }"));
  CHECK_EQ(writeYaml(parseExact("1: x\ntrue: y\n"), 0), std::string("{ \"1\": \"x\", \"true\": \"y\" }"));  // keys
  CHECK_EQ(writeYaml(YAML::Array({"5", "true"}), 0), std::string("[\"5\", \"true\"]"));  // created in code: strings

  // JSON output (indent = 0)
  Node j = parseExact("{\"a\": [1, true, null, \"s\"], \"b\": {\"c\": 2.5}}", YAML::PARSE_JSON);
  CHECK_EQ(writeYaml(j, 0), std::string("{ \"a\": [1, true, null, \"s\"], \"b\": { \"c\": 2.5 } }"));
  CHECK_EQ(writeYaml(Node(std::string("\x01\x1f\t", 3)), 0), std::string("\"\\u0001\\u001f\\t\""));
  CHECK_EQ(writeYaml(parseExact("a: x\nb: 'y'\nc: |\n  z\n"), 0), std::string("{ \"a\": \"x\", \"b\": \"y\", \"c\": \"z\\n\" }"));
  CHECK_EQ(YAML::Dump(parseExact("a:\n  b: 1\n")), std::string("a:\n    b: 1\n"));

  // round trips
  CHECK_ROUNDTRIP("a: 1\nb: x\n");
  CHECK_ROUNDTRIP("a:\n  b:\n    c: [1, 2, {d: e}]\n  f: 'single'\n  g: \"double\\n\"\n");
  CHECK_ROUNDTRIP("- a\n- - b\n  - c\n- d: e\n  f: [g, h]\n- []\n- {}\n");
  CHECK_ROUNDTRIP("url: http://host:8080/{z}/{x}/{y}.png\nkey with spaces: value with spaces\n");
  CHECK_WRITE(parseExact("url: path/tex.png#frag\n"), "url: \"path/tex.png#frag\"\n");  // conservative: any # is quoted
  CHECK_ROUNDTRIP("text: |\n  line 1\n    indented\n  line 3\nother: 1\n");
  CHECK_ROUNDTRIP("text: |-\n  no trailing newline\n");
  CHECK_ROUNDTRIP("- |-\n  x\n- |\n\n  y\n- |\n  a\n\n  b\n");
  CHECK_ROUNDTRIP("a: 'x: y'\nb: '---'\nc: '- x'\nd: 'x:'\n");
  CHECK_ROUNDTRIP("nested:\n  text: |\n    a\n    b\n  x: 1\n");
  CHECK_ROUNDTRIP("q: \"tab\\tquote\\\" backslash\\\\\"\ns: 'it''s'\n");
  CHECK_ROUNDTRIP("empty: ''\nspace: ' x'\nhash: 'a # b'\n");
  CHECK_ROUNDTRIP("a: [x, 'y, z', \"w]\"]\nb: {'k:': v}\n");
  CHECK_ROUNDTRIP("filter: { $zoom: { min: 14 }, kind: [a, b] }\n");
  CHECK_ROUNDTRIP("unicode: \"\\u00e9\\u20ac\"\nraw: caf\xC3\xA9\n");
  CHECK_ROUNDTRIP("n1: -1\nn2: 1e-5\nn3: 0x1F\nb: true\nz: ~\n");
  CHECK_ROUNDTRIP("js: function() { return a[0] + b; }\n");

  // code created doc round trip
  Node made;
  made["str"] = "a: b";
  made["num"] = 1.5;
  made["numstr"] = "1.5";
  made["arr"] = YAML::Array({"x", 2, YAML::Map({{"k", "v"}})});
  made["nested"]["deep"]["deeper"] = "#hash";
  std::string out = writeYaml(made);
  YAML::ParseResult res;
  Node back = parseExact(out, 0, &res);
  CHECK_EQ(res.error, YAML::Error::OK);
  if(res.error != YAML::Error::OK) return;
  CHECK_EQ(back["str"].Scalar(), std::string("a: b"));
  CHECK_EQ(back["num"].as<double>(), 1.5);
  CHECK_EQ(back["numstr"].as<double>(-1), -1.0);  // quoted, so not a number
  CHECK_EQ(back["numstr"].Scalar(), std::string("1.5"));
  CHECK_EQ(back["arr"][2]["k"].Scalar(), std::string("v"));
  CHECK_EQ(back["nested"]["deep"]["deeper"].Scalar(), std::string("#hash"));
}

static void testLoadFile()
{
  section = "load file";
  CHECK_EQ(YAML::LoadFile("/nonexistent/file.yaml").getTag(), Tag::UNDEFINED);
  std::string path = "build/Gaml/loadfile-test.yaml";
  FILE* f = fopen(path.c_str(), "wb");
  CHECK(f);
  if(f) {
    fputs("a:\n  b: [1, 2]\n", f);
    fclose(f);
    CHECK_EQ(repr(YAML::LoadFile(path)), std::string("{a: {b: ~[1, 2]}}"));
    remove(path.c_str());
  }
}

int main(int argc, char** argv)
{
  testScalars();
  testConversions();
  testBlockCollections();
  testFlowCollections();
  testBlockScalars();
  testComments();
  testDocuments();
  testErrors();
  testJson();
  testLength();
  testNodeApi();
  testMerge();
  testWriter();
  testLoadFile();
  testUnterminated();
  printf("%d checks, %d failed\n", ncheck, nfail);
  return std::min(nfail, 255);
}
