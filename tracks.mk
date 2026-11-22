# Linux makefile for track statistics tests (tracks/trackstats.cpp); run from the styluslabs/maps root
# - make -f testing/tracks.mk   builds build/Tracks/trackstats and runs it on synthetic tracks
# - make -f testing/tracks.mk GPX="a.gpx b.gpx"   also tests the given GPX files
# - only needs headers from tangram (plus data/properties.cpp, #included by the test), so builds in seconds

BUILDDIR ?= build/Tracks
TARGET = $(BUILDDIR)/trackstats

INC = tangram-es/core/include/tangram tangram-es/core/src tangram-es/core/deps tangram-es/core/deps/stb \
  tangram-es/core/deps/variant/include tangram-es/core/deps/glm tangram-es/core/deps/sqlite3 \
  styluslabs styluslabs/pugixml/src app/src app/include
CXXFLAGS = -std=c++14 -O2 -g -Wall -DPUGIXML_NO_XPATH -DPUGIXML_NO_EXCEPTIONS -DGLM_FORCE_CTOR_INIT $(INC:%=-I%)

.PHONY: run
run: $(TARGET)
	$(TARGET) $(GPX)

$(TARGET): testing/tracks/trackstats.cpp app/src/gpxfile.cpp app/include/gpxfile.h
	@mkdir -p $(BUILDDIR)
	$(CXX) $(CXXFLAGS) -o $@ $<
