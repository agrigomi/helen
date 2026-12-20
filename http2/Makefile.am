bin_PROGRAMS = http2

AUTOMAKE_OPTIONS = foreign subdir-objects
LIBS += ../lib/libtools.a
CXXFLAGS += -Wall -Wextra -Isrc -pthread -I../lib/include
LDFLAGS = -lpthread -lssl -lcrypto -Wl,--copy-dt-needed-entries

nobase_include_HEADERS = src/http2.h
http2_SOURCES = src/main.cpp

http2_DEPENDENCIES = $(LIBS)
