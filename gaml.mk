# Linux makefile for gaml YAML/JSON parser + writer tests (gaml/gamltest.cpp); run from the styluslabs/maps root
# - make -f testing/gaml.mk   builds build/Gaml/gamltest (w/ ASan + UBSan) and runs it; ASan/LSan reports (incl. leaks) go to build/Gaml/asan.* and fail the run
# - make -f testing/gaml.mk SANITIZE=   builds w/o sanitizers
# - make -f testing/gaml.mk GAML=path/to/src BUILDDIR=...   tests a copy of yaml.cpp (+ yaml.h)
# - make -f testing/gaml.mk fuzz [FUZZN=30000 FUZZSEED=1 FUZZARGS=--all]   round trip property fuzz (gaml/gamlfuzz.cpp)
# - testing/gaml/realcheck.sh [REV]: compare parsing of real YAML files w/ yaml.cpp from REV;
#   testing/gaml/charcheck.sh [REV]: characters added/removed in yaml.cpp vs. REV
# - only needs gaml and double-conversion, so builds in seconds

BUILDDIR ?= build/Gaml
TARGET = $(BUILDDIR)/gamltest
SANITIZE ?= -fsanitize=address,undefined -fsanitize-recover=address -fno-omit-frame-pointer

GAML ?= tangram-es/core/deps/gaml/src
DCONV = tangram-es/core/deps/double-conversion
DCONV_SRC = $(addprefix $(DCONV)/src/, bignum-dtoa.cc bignum.cc cached-powers.cc diy-fp.cc double-conversion.cc \
  fast-dtoa.cc fixed-dtoa.cc strtod.cc)

CXXFLAGS = -std=c++14 -O1 -g -Wall $(SANITIZE) -I$(GAML) -I$(DCONV)/include -DGAML_YAML_CPP=\"$(abspath $(GAML))/yaml.cpp\" -I$(DCONV)/src

.PHONY: run
run: $(TARGET)
	@rm -f $(BUILDDIR)/asan.*
	ASAN_OPTIONS=halt_on_error=0:suppress_equal_pcs=0:log_path=$(BUILDDIR)/asan $(TARGET); rc=$$?; \
	  if ls $(BUILDDIR)/asan.* > /dev/null 2>&1; then grep -h "^SUMMARY" $(BUILDDIR)/asan.*; exit 1; fi; exit $$rc

FUZZN ?= 30000
FUZZSEED ?= 1
FUZZ = $(BUILDDIR)/gamlfuzz

.PHONY: fuzz
fuzz: $(FUZZ)
	@rm -f $(BUILDDIR)/asan.*
	python3 testing/gaml/fuzzgen.py $(FUZZSEED) $(FUZZN) | \
	  ASAN_OPTIONS=halt_on_error=0:log_path=$(BUILDDIR)/asan $(FUZZ) $(FUZZARGS); rc=$$?; \
	  if ls $(BUILDDIR)/asan.* > /dev/null 2>&1; then grep -h "^SUMMARY" $(BUILDDIR)/asan.*; exit 1; fi; exit $$rc

$(FUZZ): testing/gaml/gamlfuzz.cpp $(GAML)/yaml.cpp $(GAML)/yaml.h
	@mkdir -p $(BUILDDIR)
	$(CXX) $(CXXFLAGS) -o $@ $< $(DCONV_SRC)

$(TARGET): testing/gaml/gamltest.cpp $(GAML)/yaml.cpp $(GAML)/yaml.h
	@mkdir -p $(BUILDDIR)
	$(CXX) $(CXXFLAGS) -o $@ $< $(DCONV_SRC)
