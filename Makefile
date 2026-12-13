CXX := g++
CXXFLAGS := -std=c++17 -Wall -Wextra -Wpedantic -Isrc

TARGET := bin/citu
SOURCES := \
	src/main.cpp \
	src/common/ParseTreeFile.cpp \
	src/common/TokenFile.cpp \
	src/lexer/Lexer.cpp \
	src/parser/Grammar.cpp \
	src/parser/Parser.cpp \
	src/semantic/SemanticAnalyzer.cpp \
	src/codegen/CodeGenerator.cpp

.PHONY: all clean test

all: $(TARGET)

$(TARGET): $(SOURCES)
	@mkdir -p bin
	$(CXX) $(CXXFLAGS) $(SOURCES) -o $(TARGET)

test: $(TARGET)
	@echo "Running CITU compiler tests..."
	@bash scripts/smoke_test.sh $(TARGET)
	@bash scripts/linker_test.sh $(TARGET)

clean:
	@rm -rf bin build
