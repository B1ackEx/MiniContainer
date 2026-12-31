CXX      ?= g++
VERSION  ?= $(shell git describe --tags --always 2>/dev/null || echo dev)
CXXFLAGS ?= -std=c++20 -Wall -Wextra -O2
CXXFLAGS += -DMINIC_VERSION='"$(VERSION)"'
LDLIBS   ?= -larchive

minic: src/main.cpp $(wildcard src/*.h)
	$(CXX) $(CXXFLAGS) src/main.cpp -o minic $(LDLIBS)

test: minic
	sudo bash tests/run_tests.sh

clean:
	rm -f minic

.PHONY: test clean
