# Standalone test program of the wind module (SECURITY.md, "Testing").
# It does not touch LK8000's own build. Targets:
#   make test    plain build, runs the tests
#   make asan    address and undefined-behaviour sanitizers
#   make tsan    thread sanitizer
DOCTEST = ../../../../lib/doctest
SRC = ../Estimator.cpp ../WindFilter.cpp test_estimator.cpp
CXXFLAGS = -std=c++20 -O2 -g -Wall -Wextra -I$(DOCTEST)

test: build/test
	./build/test

build/test: $(SRC) $(wildcard *.h ../*.h)
	mkdir -p build
	$(CXX) $(CXXFLAGS) $(SRC) -o $@

asan: $(SRC)
	mkdir -p build
	$(CXX) $(CXXFLAGS) -fsanitize=address,undefined -fno-sanitize-recover=undefined $(SRC) -o build/test-asan
	./build/test-asan

tsan: $(SRC)
	mkdir -p build
	$(CXX) $(CXXFLAGS) -fsanitize=thread $(SRC) -o build/test-tsan -pthread
	./build/test-tsan

clean:
	rm -rf build
