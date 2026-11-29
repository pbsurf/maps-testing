// Round trip property fuzz for gaml: inputs from fuzzgen.py (separated by \x01) on stdin
// build and run (from explore root): make -f testing/gaml.mk fuzz  [FUZZN=30000 FUZZSEED=1]
// - each input is parsed from an unterminated buffer (ASan catches reads past the end) w/ flags 0, PARSE_JSON
//  and PARSE_COMMENTS
// - if it parses (flags 0), it is written as YAML (indent 2 and 4) and reparsed; the content (JSON output) of
//  both trees must match
// - failures from known writer bugs are counted separately (KNOWN_* below; remove when fixed): block chomping
//  (|- and |+ lost) and plain scalars starting w/ "---" (written unquoted -> document marker)
// - exit code is the number of other failures (capped at 255); --all prints known ones too
#define GAML_LIB_ONLY 1
#define GAML_DOUBLE_CONV 1
#define GAML_LOG(msg, ...) do {} while (0)
#ifndef GAML_YAML_CPP
#define GAML_YAML_CPP "../../tangram-es/core/deps/gaml/src/yaml.cpp"
#endif
#include GAML_YAML_CPP
#include <iostream>
#include <algorithm>

#define KNOWN_CHOMPING 0
#define KNOWN_DOCSTART 0

static std::string escape(const std::string& s)
{
  std::string res;
  for(char c : s) { if(c == '\n') res += "\\n"; else if(c == '\r') res += "\\r"; else res.push_back(c); }
  return res;
}

static std::string removeAll(std::string s, const std::string& pat)
{
  for(size_t p; (p = s.find(pat)) != std::string::npos;) s.erase(p, pat.size());
  return s;
}

int main(int argc, char** argv)
{
  bool all = argc > 1 && std::string(argv[1]) == "--all";
  std::string input((std::istreambuf_iterator<char>(std::cin)), std::istreambuf_iterator<char>());
  size_t nin = 0, nok = 0, nknown = 0, nbad = 0;
  YAML::Writer json;
  json.indent = 0;
  for(size_t p = 0; p < input.size();) {
    size_t q = std::min(input.find('\x01', p), input.size());
    std::string in = input.substr(p, q - p);
    p = q + 1;
    ++nin;
    if(in.empty()) continue;
    std::vector<char> buf(in.begin(), in.end());  // no terminating '\0'
    for(int flags : {0, int(YAML::PARSE_JSON), int(YAML::PARSE_COMMENTS)}) {
      YAML::Node doc;
      if(YAML::parseTo(buf.data(), buf.size(), &doc, flags).error != YAML::Error::OK || flags != 0) continue;
      ++nok;
      std::string json1 = json.convert(doc);
      for(int indent : {2, 4}) {
        YAML::Writer writer;
        writer.indent = indent;
        std::string yaml = writer.convert(doc);
        YAML::Node doc2;
        YAML::ParseResult res = YAML::parseTo(yaml.data(), yaml.size(), &doc2, 0);
        std::string json2 = res.error == YAML::Error::OK ? json.convert(doc2) :
            std::string("ERROR ") + YAML::jsonStrError(res.error);
        if(json1 == json2) continue;
        bool known = (KNOWN_CHOMPING && res.error == YAML::Error::OK && removeAll(json1, "\\n") == removeAll(json2, "\\n"))
            || (KNOWN_DOCSTART && yaml.find("---") != std::string::npos);
        known ? ++nknown : ++nbad;
        if(!known || all) {
          printf("%s\n  input:   %s\n  written: %s\n  before:  %s\n  after:   %s\n", known ? "KNOWN" : "FAIL",
              escape(in).c_str(), escape(yaml).c_str(), json1.c_str(), json2.c_str());
        }
      }
    }
  }
  printf("%zu inputs, %zu parsed, %zu round trip failures from known writer bugs, %zu other\n", nin, nok, nknown, nbad);
  return std::min(nbad, size_t(255));
}
