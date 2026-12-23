# BOTKILL V12 experimental
CXX ?= clang++
ARCH := $(shell uname -m)
ifeq ($(ARCH),x86_64)
NATIVE := -march=native
else
NATIVE := -mcpu=native
endif
CXXFLAGS ?= -O3 $(NATIVE) -std=c++17 -Wall -Wextra -fno-exceptions -DNDEBUG
SRC := $(wildcard src/*.cpp)
BUILD ?= build
CONFIG := $(BUILD)/.compiler-config
OBJ := $(patsubst src/%.cpp,$(BUILD)/%.o,$(SRC)) $(BUILD)/tbprobe.o
EXE ?= bin/botkill-v12
CONFIG_CMD = { printf '%s\n' 'CXX=$(CXX)' 'CC=$(CC)' 'CXXFLAGS=$(CXXFLAGS)' 'NATIVE=$(NATIVE)'; $(CXX) --version; $(CC) --version; }
CONFIG_CHANGED := $(shell $(CONFIG_CMD) | cmp -s - $(CONFIG) 2>/dev/null || echo yes)

all: $(EXE)

# O make do macOS pode comparar timestamps com resolução de um segundo.
# Uma alteração de flags exige recompilar mesmo dentro desse segundo.
ifneq ($(CONFIG_CHANGED),)
$(OBJ) $(EXE): FORCE
endif

$(CONFIG): FORCE
	@mkdir -p $(BUILD)
	@$(CONFIG_CMD) > $@.tmp
	@cmp -s $@.tmp $@ && rm $@.tmp || mv $@.tmp $@

$(BUILD)/%.o: src/%.cpp $(wildcard src/*.h) $(CONFIG) Makefile
	@mkdir -p $(BUILD)
	$(CXX) $(CXXFLAGS) -Iexterno/fathom -c $< -o $@

$(BUILD)/tbprobe.o: externo/fathom/tbprobe.c externo/fathom/tbchess.c externo/fathom/tbprobe.h $(CONFIG) Makefile
	@mkdir -p $(BUILD)
	$(CC) -O3 $(NATIVE) -std=gnu11 -DNDEBUG -w -Iexterno/fathom -c $< -o $@

$(EXE): $(OBJ)
	@mkdir -p bin
	$(CXX) $(CXXFLAGS) $(OBJ) -o $@ -lpthread

debug:
	$(MAKE) CXXFLAGS="-O1 -g -std=c++17 -Wall -Wextra -fsanitize=address,undefined" EXE=bin/botkill-v9-debug BUILD=build-debug

clean:
	rm -rf build bin

FORCE:
.PHONY: all clean debug FORCE
