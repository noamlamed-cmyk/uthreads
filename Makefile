CXX      = g++
CXXFLAGS = -std=c++14 -Wall -I.
TESTS    = test1 test2 test2_two_thread test3 test4 test6 test7 test_fixes

.PHONY: all test asan clean
all: libuthreads.a

libuthreads.a: uthreads.o
	ar rcs $@ $^

uthreads.o: uthreads.cpp uthreads.h
	$(CXX) $(CXXFLAGS) -c $< -o $@

build/%: tests/%.cpp uthreads.cpp uthreads.h
	@mkdir -p build
	$(CXX) $(CXXFLAGS) $< uthreads.cpp -o $@

test: $(addprefix build/,$(TESTS))
	@for t in $(TESTS); do echo "== $$t"; ./build/$$t || exit 1; echo; done

# AddressSanitizer needs much larger stacks than STACK_SIZE (4096) allows.
ASAN_TESTS = test_fixes asan_spawn_terminate asan_spawn_terminate2
asan:
	@mkdir -p build
	@for t in $(ASAN_TESTS); do echo "== $$t (ASan)"; \
		$(CXX) -std=c++14 -I. -DSTACK_SIZE_OVERRIDE=100000 -fsanitize=address -fno-omit-frame-pointer -g \
			tests/$$t.cpp uthreads.cpp -o build/asan_$$t || exit 1; \
		ASAN_OPTIONS=detect_stack_use_after_return=true ./build/asan_$$t || exit 1; done; echo "ASan: all clean"

clean:
	rm -rf build *.o *.a
