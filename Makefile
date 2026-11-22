CXX := g++
CXXFLAGS := -std=c++17 -Wall -Wextra -Wpedantic -Isrc

TARGET := bin/citu
SOURCES := \
	src/main.cpp \
	src/common/TokenFile.cpp \
	src/lexer/Lexer.cpp \
	src/parser/Grammar.cpp \
	src/parser/Parser.cpp

.PHONY: all clean test

all: $(TARGET)

$(TARGET): $(SOURCES)
	@mkdir -p bin
	$(CXX) $(CXXFLAGS) $(SOURCES) -o $(TARGET)

test: $(TARGET)
	@echo "Running CITU compiler tests..."
	@$(TARGET) grammar >/dev/null
	@$(TARGET) front docs/examples/program.citu --out-dir build --trace >/dev/null
	@set -e; for source in docs/examples/invalid/*.citu; do \
		if $(TARGET) front "$$source" --out-dir build >/dev/null 2>&1; then \
			echo "Test failed: $$source should be rejected"; \
			exit 1; \
		fi; \
	done
	@echo "All tests passed."

clean:
	@rm -rf bin build
