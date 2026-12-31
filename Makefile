# make              build the library, CLI, tests and benchmark
# make test         run every test program (add -j to run them in parallel)
# make bench        run the benchmark
# MODE=release (default) | asan (address + undefined behavior) | tsan (threads)

MODE ?= release
BUILD := build/$(MODE)
OBJ := $(BUILD)/obj

CXXFLAGS += -std=c++20 -g -Wall -Wextra -Wpedantic -Wshadow -Iinclude -Isrc -MMD -MP
ifeq ($(MODE),release)
  CXXFLAGS += -O2
else ifeq ($(MODE),asan)
  CXXFLAGS += -O1 -fsanitize=address,undefined -fno-sanitize-recover=all -fno-omit-frame-pointer
  LDFLAGS += -fsanitize=address,undefined
else ifeq ($(MODE),tsan)
  CXXFLAGS += -O1 -fsanitize=thread
  LDFLAGS += -fsanitize=thread
else
  $(error unknown MODE '$(MODE)')
endif
ifeq ($(WERROR),1)
  CXXFLAGS += -Werror
endif
ifeq ($(OS),Windows_NT)
  EXE := .exe
  LDFLAGS += -static
else
  LDFLAGS += -pthread
endif

LIB_OBJS := $(patsubst %.cpp,$(OBJ)/%.o,$(wildcard src/*.cpp))
TESTS := $(patsubst tests/%.cpp,%,$(wildcard tests/*_test.cpp))
PROGRAMS := $(TESTS:%=$(BUILD)/%$(EXE)) $(BUILD)/apexkv$(EXE) $(BUILD)/bench$(EXE)

.PHONY: all test bench clean $(TESTS:%=run-%)
.SECONDARY:

all: $(PROGRAMS)

test: $(TESTS:%=run-%)

$(TESTS:%=run-%): run-%: $(BUILD)/%$(EXE)
	@$< > $(BUILD)/$*.log 2>&1 && { echo "PASS $*"; cat $(BUILD)/$*.log; } || { echo "FAIL $*"; cat $(BUILD)/$*.log; exit 1; }

bench: $(BUILD)/bench$(EXE)
	$<

$(BUILD)/%_test$(EXE): $(OBJ)/tests/%_test.o $(LIB_OBJS)
	$(CXX) $^ $(LDFLAGS) -o $@

$(BUILD)/apexkv$(EXE): $(OBJ)/tools/apexkv_cli.o $(LIB_OBJS)
	$(CXX) $^ $(LDFLAGS) -o $@

$(BUILD)/bench$(EXE): $(OBJ)/bench/bench.o $(LIB_OBJS)
	$(CXX) $^ $(LDFLAGS) -o $@

$(OBJ)/%.o: %.cpp
	@mkdir -p $(@D)
	$(CXX) $(CXXFLAGS) -c $< -o $@

clean:
	rm -rf build

-include $(shell find build -name '*.d' 2>/dev/null)
