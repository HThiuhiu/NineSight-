# Build with `make` (Linux/macOS) or `mingw32-make` (Windows, MinGW-w64).
#   make            build the server and both load testers into build/
#   make test       build and run the C++ and Python unit tests
#   make clean      remove build/
# Pick the interpreter with PYTHON=..., e.g. `make test PYTHON=python3.12`.
CXX      ?= g++
CXXFLAGS := -std=c++17 -O2 -Wall -Wextra -pthread
BUILD    := build

ifeq ($(OS),Windows_NT)
  EXE     := .exe
  LDLIBS  := -lws2_32
  PYTHON  ?= python
  RMDIR   := rmdir /s /q
else
  EXE     :=
  LDLIBS  :=
  PYTHON  ?= python3
  RMDIR   := rm -rf
endif

HEADERS := $(wildcard common/*.hpp)
BINS    := $(BUILD)/dummy_server$(EXE) $(BUILD)/closed_loop$(EXE) $(BUILD)/open_loop$(EXE)

all: dirs $(BINS)

# `mkdir <dir>` works in both cmd.exe and sh; make itself checks whether the folder exists.
dirs:
	$(if $(wildcard $(BUILD)),,mkdir $(BUILD))
	$(if $(wildcard results),,mkdir results)

$(BUILD)/dummy_server$(EXE): target/dummy_server.cpp $(HEADERS)
	$(CXX) $(CXXFLAGS) $< -o $@ $(LDLIBS)

$(BUILD)/closed_loop$(EXE): harness/closed_loop.cpp $(HEADERS)
	$(CXX) $(CXXFLAGS) $< -o $@ $(LDLIBS)

$(BUILD)/open_loop$(EXE): harness/open_loop.cpp $(HEADERS)
	$(CXX) $(CXXFLAGS) $< -o $@ $(LDLIBS)

$(BUILD)/test_core$(EXE): tests/test_core.cpp $(HEADERS)
	$(CXX) $(CXXFLAGS) $< -o $@

test: dirs $(BUILD)/test_core$(EXE)
	$(BUILD)/test_core$(EXE)
	$(PYTHON) -m unittest discover -s tests

clean:
	$(if $(wildcard $(BUILD)),$(RMDIR) $(BUILD),)

.PHONY: all dirs test clean
