CXX := clang++
AR ?= ar
CPPFLAGS ?= -Isrc/include
CXXFLAGS ?= -std=c++20 -Wall -Wextra

SRC := $(shell find src/core -name '*.cpp' | sort)
OBJ := $(patsubst src/%.cpp,build/%.o,$(SRC))
TEST_SRC := $(shell find tests -name '*.cpp' | sort)
TEST_OBJ := $(patsubst tests/%.cpp,build/tests/%.o,$(TEST_SRC))
LIB := lib/libNovaC.a

.PHONY: all test clean re
all: $(LIB) bin/novac

$(LIB): $(OBJ)
	@mkdir -p $(@D)
	@rm -f $@
	$(AR) rcs $@ $^

build/%.o: src/%.cpp
	@mkdir -p $(@D)
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) -MMD -MP -c $< -o $@

build/tests/%.o: tests/%.cpp
	@mkdir -p $(@D)
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) -Itests -MMD -MP -c $< -o $@

bin/novac: app/main.cpp $(LIB)
	@mkdir -p $(@D)
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) $< $(LIB) -o $@

bin/tests: $(TEST_OBJ) $(LIB)
	@mkdir -p $(@D)
	$(CXX) $(CXXFLAGS) $^ -o $@

test: bin/tests
	./bin/tests

clean:
	rm -rf build lib bin

re:
	$(MAKE) clean
	$(MAKE) all

-include $(OBJ:.o=.d) $(TEST_OBJ:.o=.d)
