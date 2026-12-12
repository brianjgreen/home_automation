CXX      ?= g++
CXXFLAGS := -std=c++23 -O3 -march=native -flto=auto -DNDEBUG \
            -Wall -Wextra -Wpedantic
LDFLAGS  := -flto=auto

EXIV_DEPS     := sqlite3 libcrypto exiv2
EXIV_INCLUDES := $(shell pkg-config --cflags $(EXIV_DEPS))
EXIV_LIBS     := $(shell pkg-config --libs $(EXIV_DEPS))

CHECK_DEPS     := sqlite3 libcrypto
CHECK_INCLUDES := $(shell pkg-config --cflags $(CHECK_DEPS))
CHECK_LIBS     := $(shell pkg-config --libs $(CHECK_DEPS))

TARGETS  := photo_archive photo_check photo_verify
OBJS     := photo_archive.o photo_check.o photo_verify.o

PREFIX   ?= /usr/local

.PHONY: all clean install uninstall

all: $(TARGETS)

photo_archive: photo_archive.o
	$(CXX) $(LDFLAGS) -o $@ $^ $(EXIV_LIBS)

photo_archive.o: photo_archive.cpp
	$(CXX) $(CXXFLAGS) $(EXIV_INCLUDES) -c $< -o $@

photo_verify: photo_verify.o
	$(CXX) $(LDFLAGS) -o $@ $^ $(EXIV_LIBS)

photo_verify.o: photo_verify.cpp
	$(CXX) $(CXXFLAGS) $(EXIV_INCLUDES) -c $< -o $@

photo_check: photo_check.o
	$(CXX) $(LDFLAGS) -o $@ $^ $(CHECK_LIBS)

photo_check.o: photo_check.cpp
	$(CXX) $(CXXFLAGS) $(CHECK_INCLUDES) -c $< -o $@

install: $(TARGETS)
	install -Dm755 photo_archive $(DESTDIR)$(PREFIX)/bin/photo_archive
	install -Dm755 photo_check $(DESTDIR)$(PREFIX)/bin/photo_check
	install -Dm755 photo_verify $(DESTDIR)$(PREFIX)/bin/photo_verify

uninstall:
	rm -f $(DESTDIR)$(PREFIX)/bin/photo_archive
	rm -f $(DESTDIR)$(PREFIX)/bin/photo_check
	rm -f $(DESTDIR)$(PREFIX)/bin/photo_verify

clean:
	rm -f $(OBJS) $(TARGETS)