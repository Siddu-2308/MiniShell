CXX ?= g++
DETECT_LEAKS ?= 0
CPPFLAGS += -Iinclude
CXXFLAGS ?= -O2 -g
CXXFLAGS += -std=c++17 -Wall -Wextra -Wpedantic -Wshadow
BUILD := build/release
BIN := minishell
ifeq ($(SANITIZE),1)
BUILD := build/sanitize
BIN := $(BUILD)/minishell
CXXFLAGS += -O1 -fno-omit-frame-pointer -fsanitize=address,undefined -fno-pie
LDFLAGS += -fsanitize=address,undefined -no-pie
endif

OBJECTS := $(patsubst src/%.cpp,$(BUILD)/%.o,$(wildcard src/*.cpp))
UNIT := $(BUILD)/unit

.PHONY: all clean test unit integration sanitize
all: $(BIN)

$(BIN): $(OBJECTS)
	$(CXX) $(LDFLAGS) $^ -o $@

$(BUILD)/%.o: src/%.cpp | $(BUILD)
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) -MMD -MP -c $< -o $@

$(BUILD):
	mkdir -p $@

$(UNIT): tests/unit.cpp $(BUILD)/parser.o
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) $(LDFLAGS) $^ -o $@

unit: $(UNIT)
	$(UNIT)

integration: $(BIN)
	python3 tests/integration.py ./$(BIN)

test: unit integration

sanitize:
	ASAN_OPTIONS=detect_leaks=$(DETECT_LEAKS):halt_on_error=1 UBSAN_OPTIONS=halt_on_error=1 $(MAKE) SANITIZE=1 test

clean:
	rm -rf build minishell

-include $(OBJECTS:.o=.d)

.PHONY: benchmark demo
benchmark: minishell
	python3 benchmarks/benchmark.py

demo: minishell
	./minishell examples/demo.msh
