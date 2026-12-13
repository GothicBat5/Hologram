CXX      ?= g++
CXXFLAGS ?= -std=c++17 -O2 -Wall -Wextra

OBJS := main.o
# The SSE routine only exists for x86-64; other CPUs use the C++ fallback.
ifeq ($(shell uname -m),x86_64)
OBJS += project_sse.o
endif

holo: $(OBJS)
	$(CXX) $(CXXFLAGS) -o $@ $(OBJS)

main.o: main.cpp
	$(CXX) $(CXXFLAGS) -c $< -o $@

project_sse.o: project_sse.s
	$(CXX) -c $< -o $@

clean:
	rm -f holo *.o

.PHONY: clean
